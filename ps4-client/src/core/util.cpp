#include "util.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace op {

bool IsValidTitleId(const std::string& s) {
    if (s.size() != 9) return false;
    for (int i = 0; i < 4; i++) if (s[i] < 'A' || s[i] > 'Z') return false;
    for (int i = 4; i < 9; i++) if (s[i] < '0' || s[i] > '9') return false;
    return true;
}

bool IsValidVersion(const std::string& s) {
    if (s.empty() || s.size() > 19) return false;
    int segs = 1, digits = 0;
    for (char c : s) {
        if (c == '.') { if (!digits) return false; segs++; digits = 0; }
        else if (c >= '0' && c <= '9') { if (++digits > 4) return false; }
        else return false;
    }
    return digits > 0 && segs >= 2 && segs <= 4;
}

bool IsSafeFilename(const std::string& s) {
    if (s.size() < 5 || s.size() > 205 || !EndsWithNoCase(s, ".pkg")) return false;
    if (!isalnum((unsigned char)s[0])) return false;
    if (s.find("..") != std::string::npos) return false;
    for (char c : s) {
        if (!(isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-' || c == ' ' || c == '(' || c == ')' || c == '[' || c == ']')) return false;
    }
    return true;
}

bool IsValidSha256(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s) if (!isxdigit((unsigned char)c)) return false;
    return true;
}

std::string SanitizeText(const std::string& s, size_t maxLen) {
    std::string o;
    for (unsigned char c : s) {
        if (c < 0x20 && c != '\n') continue;
        if (c == 0x7f) continue;
        o += (char)c;
    }
    if (o.size() > maxLen) {
        o.resize(maxLen);
        while (!o.empty() && ((unsigned char)o.back() & 0xC0) == 0x80) o.pop_back();    // drop partial UTF-8 sequence
        if (!o.empty() && (unsigned char)o.back() >= 0xC0) o.pop_back();
    }
    return o;
}

static std::vector<int> Segs(const std::string& v) {
    std::vector<int> r;
    int cur = 0; bool any = false;
    for (char c : v) {
        if (c == '.') { r.push_back(cur); cur = 0; any = false; }
        else if (c >= '0' && c <= '9') { cur = cur * 10 + (c - '0'); any = true; if (cur > 1000000) cur = 1000000; }
    }
    if (any || r.empty()) r.push_back(cur);
    return r;
}

int CompareVersions(const std::string& a, const std::string& b) {
    auto x = Segs(a), y = Segs(b);
    size_t n = x.size() > y.size() ? x.size() : y.size();
    for (size_t i = 0; i < n; i++) {
        int p = i < x.size() ? x[i] : 0, q = i < y.size() ? y[i] : 0;
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}

bool ParseUrl(const std::string& url, ParsedUrl* out, std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    if (url.empty() || url.size() > 2048) return fail("URL is empty or too long");
    for (unsigned char c : url) if (c <= 32 || c == 127) return fail("URL contains spaces or control characters");
    size_t p = url.find("://");
    if (p == std::string::npos) return fail("URL needs http:// or https://");
    std::string scheme = url.substr(0, p);
    for (auto& c : scheme) c = (char)tolower((unsigned char)c);
    if (scheme != "http" && scheme != "https") return fail("Only http and https URLs are supported");
    size_t hs = p + 3, he = url.find_first_of("/?#", hs);
    std::string auth = url.substr(hs, he == std::string::npos ? std::string::npos : he - hs);
    if (auth.empty()) return fail("URL has no host");
    if (auth.find('@') != std::string::npos) return fail("URLs with credentials are not allowed");
    std::string host = auth; int port = scheme == "https" ? 443 : 80;
    if (auth[0] == '[') {
        size_t rb = auth.find(']');
        if (rb == std::string::npos) return fail("Malformed IPv6 host");
        host = auth.substr(0, rb + 1);
        if (rb + 1 < auth.size()) { if (auth[rb + 1] != ':') return fail("Malformed host"); port = atoi(auth.c_str() + rb + 2); }
    } else {
        size_t c = auth.rfind(':');
        if (c != std::string::npos) {
            host = auth.substr(0, c);
            std::string ps = auth.substr(c + 1);
            if (ps.empty() || ps.size() > 5) return fail("Invalid port");
            for (char ch : ps) if (!isdigit((unsigned char)ch)) return fail("Invalid port");
            port = atoi(ps.c_str());
        }
    }
    if (host.empty() || port < 1 || port > 65535) return fail("Invalid host or port");
    std::string path = he == std::string::npos ? "/" : url.substr(he);
    size_t hash = path.find('#');
    if (hash != std::string::npos) path.resize(hash);
    if (path.empty() || path[0] != '/') path = "/" + path;
    if (out) { out->scheme = scheme; out->host = host; out->port = port; out->path = path; }
    return true;
}

std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

std::string ToUpper(const std::string& s) { std::string r = s; for (auto& c : r) c = (char)toupper((unsigned char)c); return r; }

std::string FormatBytes(int64_t n) {
    if (n < 0) return "unknown";
    char b[32];
    if (n < 1024) snprintf(b, sizeof b, "%lld B", (long long)n);
    else if (n < 1024LL * 1024) snprintf(b, sizeof b, "%.1f KB", n / 1024.0);
    else if (n < 1024LL * 1024 * 1024) snprintf(b, sizeof b, "%.1f MB", n / 1048576.0);
    else snprintf(b, sizeof b, "%.2f GB", n / 1073741824.0);
    return b;
}

std::string FormatDuration(int64_t s) {
    if (s < 0) return "--";
    char b[32];
    if (s >= 3600) snprintf(b, sizeof b, "%lldh %02lldm", (long long)(s / 3600), (long long)((s % 3600) / 60));
    else if (s >= 60) snprintf(b, sizeof b, "%lldm %02llds", (long long)(s / 60), (long long)(s % 60));
    else snprintf(b, sizeof b, "%llds", (long long)s);
    return b;
}

std::string FormatSpeed(double bps) { return FormatBytes((int64_t)bps) + "/s"; }

bool StartsWith(const std::string& s, const std::string& p) { return s.size() >= p.size() && !s.compare(0, p.size(), p); }

bool EndsWithNoCase(const std::string& s, const std::string& suf) {
    if (s.size() < suf.size()) return false;
    for (size_t i = 0; i < suf.size(); i++)
        if (tolower((unsigned char)s[s.size() - suf.size() + i]) != tolower((unsigned char)suf[i])) return false;
    return true;
}

bool FileExists(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; }
int64_t FileSize(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 ? (int64_t)st.st_size : -1; }
bool IsDirectory(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }

bool MakeDirs(const std::string& path) {
    if (path.empty()) return false;
    std::string cur;
    for (size_t i = 0; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') {
            if (!cur.empty() && !IsDirectory(cur)) {
                if (mkdir(cur.c_str(), 0777) != 0 && errno != EEXIST) return false;
            }
        }
        if (i < path.size()) cur += path[i];
    }
    return IsDirectory(path);
}

std::string JoinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    return a.back() == '/' ? a + b : a + "/" + b;
}

bool ReadFile(const std::string& path, std::string* out, size_t maxBytes) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    out->clear();
    char buf[8192]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        out->append(buf, n);
        if (out->size() > maxBytes) { fclose(f); out->clear(); return false; }
    }
    bool ok = !ferror(f);
    fclose(f);
    return ok;
}

bool WriteFileAtomic(const std::string& path, const std::string& data) {
    std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = (fflush(f) == 0) && ok;
    fclose(f);
    if (!ok) { remove(tmp.c_str()); return false; }
    if (rename(tmp.c_str(), path.c_str()) != 0) { remove(tmp.c_str()); return false; }
    return true;
}

bool RemoveFile(const std::string& p) { return remove(p.c_str()) == 0; }
bool RenameFile(const std::string& a, const std::string& b) { return rename(a.c_str(), b.c_str()) == 0; }

std::vector<std::string> ListDir(const std::string& path) {
    std::vector<std::string> r;
    DIR* d = opendir(path.c_str());
    if (!d) return r;
    while (struct dirent* e = readdir(d)) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        r.push_back(e->d_name);
    }
    closedir(d);
    return r;
}

int64_t NowSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

}  // namespace op
