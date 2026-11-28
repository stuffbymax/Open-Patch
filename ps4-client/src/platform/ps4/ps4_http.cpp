#include "ps4_http.h"

#include <orbis/Http.h>
#include <orbis/Net.h>
#include <orbis/Ssl.h>
#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace op {

namespace {
constexpr int kNetPool = 16 * 1024, kSslPool = 304 * 1024, kHttpPool = 1024 * 1024;

int32_t AcceptAnyCert(int32_t, uint32_t, void* const[], int32_t, void*) { return 0; }   // only installed when the user disabled verification

std::string Hex(int v) { char b[16]; snprintf(b, sizeof b, "0x%08X", (unsigned)v); return b; }

// The stub header declares these two without prototypes; the real signatures are (id, value).
int32_t SetRecvTimeout(int32_t id, uint32_t usec) { return ((int32_t(*)(int32_t, uint32_t))sceHttpSetRecvTimeOut)(id, usec); }
int32_t SetAutoRedirect(int32_t id, int32_t on) { return ((int32_t(*)(int32_t, int32_t))sceHttpSetAutoRedirect)(id, on); }

int64_t ParseTotal(const char* hdr, size_t len) {            // "Content-Range: bytes 100-199/1000"
    std::string h(hdr, len);
    for (auto& c : h) c = (char)tolower((unsigned char)c);
    size_t p = h.find("content-range:");
    if (p == std::string::npos) return -1;
    size_t slash = h.find('/', p), eol = h.find('\r', p);
    if (slash == std::string::npos || (eol != std::string::npos && slash > eol)) return -1;
    return atoll(h.c_str() + slash + 1);
}
}  // namespace

bool Ps4Http::Init(std::string* err) {
    if (sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET) < 0 || sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP) < 0 ||
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL) < 0) { *err = "Could not load the network system modules"; return false; }
    int rc = sceNetInit();
    if (rc < 0) { *err = "sceNetInit failed " + Hex(rc); return false; }
    netPool_ = sceNetPoolCreate("openpatch", kNetPool, 0);
    if (netPool_ < 0) { *err = "sceNetPoolCreate failed " + Hex(netPool_); return false; }
    sslCtx_ = sceSslInit(kSslPool);
    if (sslCtx_ < 0) { *err = "sceSslInit failed " + Hex(sslCtx_); return false; }
    httpCtx_ = sceHttpInit(netPool_, sslCtx_, kHttpPool);
    if (httpCtx_ < 0) { *err = "sceHttpInit failed " + Hex(httpCtx_); return false; }
    ready_ = true;
    return true;
}

Ps4Http::~Ps4Http() { if (ready_) sceHttpTerm(httpCtx_); }

HttpResponse Ps4Http::Get(const HttpRequest& rq, const ByteSink& sink) {
    HttpResponse out;
    if (!ready_) { out.error = "Network is not initialised"; return out; }
    int tpl = sceHttpCreateTemplate(httpCtx_, "OpenPatch/1.0", ORBIS_HTTP_VERSION_1_1, 1);
    if (tpl < 0) { out.error = "HTTP template error " + Hex(tpl); out.transient = true; return out; }
    int conn = -1, req = -1;
    auto cleanup = [&] { if (req >= 0) sceHttpDeleteRequest(req); if (conn >= 0) sceHttpDeleteConnection(conn); sceHttpDeleteTemplate(tpl); };

    if (!rq.verifyTls) sceHttpsSetSslCallback(tpl, AcceptAnyCert, nullptr);
    sceHttpSetConnectTimeOut(tpl, (uint32_t)rq.connectTimeoutSec * 1000000u);
    sceHttpSetResolveTimeOut(tpl, (uint32_t)rq.connectTimeoutSec * 1000000u);
    SetRecvTimeout(tpl, (uint32_t)rq.recvTimeoutSec * 1000000u);
    SetAutoRedirect(tpl, 1);

    conn = sceHttpCreateConnectionWithURL(tpl, rq.url.c_str(), true);
    if (conn < 0) { out.error = "Could not open a connection " + Hex(conn); out.transient = true; cleanup(); return out; }
    req = sceHttpCreateRequestWithURL(conn, ORBIS_METHOD_GET, rq.url.c_str(), 0);
    if (req < 0) { out.error = "Could not create the request " + Hex(req); cleanup(); return out; }
    if (rq.rangeStart > 0) {
        char range[64]; snprintf(range, sizeof range, "bytes=%lld-", (long long)rq.rangeStart);
        sceHttpAddRequestHeader(req, "Range", range, 0);
    }
    int rc = sceHttpSendRequest(req, nullptr, 0);
    if (rc < 0) {
        out.error = "Connection failed " + Hex(rc) + (rq.url.compare(0, 8, "https://") == 0 && rq.verifyTls ? ". If this keeps happening, check the HTTPS certificate setting." : "");
        out.transient = true; cleanup(); return out;
    }
    int32_t status = 0;
    if (sceHttpGetStatusCode(req, &status) < 0) { out.error = "No HTTP status received"; out.transient = true; cleanup(); return out; }
    out.status = status;
    int32_t lenKind = 0; size_t len = 0;
    if (sceHttpGetResponseContentLength(req, &lenKind, &len) >= 0 && lenKind == 0) out.contentLength = (int64_t)len;
    if (status == 206) {
        char* hdr = nullptr; size_t hsz = 0;
        if (sceHttpGetAllResponseHeaders(req, &hdr, &hsz) >= 0 && hdr) out.totalLength = ParseTotal(hdr, hsz);
    } else if (status == 200) out.totalLength = out.contentLength;
    out.transient = status == 408 || status == 429 || status >= 500;
    if (status != 200 && status != 206) { cleanup(); return out; }
    if (rq.onHeaders && !rq.onHeaders(out)) { out.aborted = true; cleanup(); return out; }

    std::vector<char> bufv(64 * 1024);          // heap, not stack or TLS
    char* buf = bufv.data();
    for (;;) {
        int n = sceHttpReadData(req, buf, bufv.size());
        if (n == 0) break;
        if (n < 0) { out.error = "Connection lost " + Hex(n); out.transient = true; break; }
        if (!sink((const uint8_t*)buf, (size_t)n)) { out.aborted = true; break; }
    }
    cleanup();
    return out;
}

}  // namespace op
