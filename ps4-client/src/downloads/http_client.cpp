#include "http_client.h"

namespace op {

HttpResponse FetchToString(IHttpClient* http, const std::string& url, size_t maxBytes, std::string* body, bool verifyTls) {
    body->clear();
    HttpRequest r;
    r.url = url;
    r.verifyTls = verifyTls;
    bool tooBig = false;
    HttpResponse resp = http->Get(r, [&](const uint8_t* d, size_t n) {
        if (body->size() + n > maxBytes) { tooBig = true; return false; }
        body->append((const char*)d, n);
        return true;
    });
    if (tooBig) { resp.error = "Response is larger than the allowed " + std::to_string(maxBytes / 1024) + " KB"; resp.transient = false; resp.status = resp.status ? resp.status : 0; }
    else if (resp.error.empty() && resp.status != 200) resp.error = DescribeHttpStatus(resp.status);
    if (tooBig || resp.status != 200) body->clear();
    return resp;
}

std::string DescribeHttpStatus(int s) {
    if (s == 200 || s == 206) return "OK";
    if (s == 0) return "Could not connect. Check your network and the address.";
    if (s == 401 || s == 403) return "The server refused access (HTTP " + std::to_string(s) + ").";
    if (s == 404) return "File not found on the server (HTTP 404). The link may be outdated.";
    if (s == 410) return "The file is no longer available (HTTP 410).";
    if (s == 416) return "The server could not resume the download (HTTP 416).";
    if (s == 429) return "The server is rate limiting requests (HTTP 429). Try again later.";
    if (s >= 500) return "The server had an error (HTTP " + std::to_string(s) + ").";
    return "Unexpected response (HTTP " + std::to_string(s) + ").";
}

}  // namespace op
