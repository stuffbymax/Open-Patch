// Transport abstraction. The PS4 build implements it with libSceHttp; tests use a mock.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace op {

struct HttpResponse;
struct HttpRequest {
    std::string url;
    int64_t rangeStart = 0;        // >0 asks for "Range: bytes=N-"
    int connectTimeoutSec = 15;
    int recvTimeoutSec = 30;
    bool verifyTls = true;
    // Called once, after the status line and headers and before any body bytes.
    // Return false to abort the request. Optional.
    std::function<bool(const HttpResponse&)> onHeaders;
};

struct HttpResponse {
    int status = 0;                // HTTP status, 0 when the request never completed
    int64_t contentLength = -1;    // length of the body that follows (not the whole file for 206)
    int64_t totalLength = -1;      // whole resource size when known (from Content-Range for 206)
    bool transient = false;        // true for network errors, 408, 429, 5xx: retrying may help
    bool aborted = false;          // the sink asked to stop
    std::string error;             // human-readable, set when the request failed
};

// Return false from the sink to abort the transfer.
using ByteSink = std::function<bool(const uint8_t*, size_t)>;

class IHttpClient {
public:
    virtual ~IHttpClient() = default;
    virtual HttpResponse Get(const HttpRequest& req, const ByteSink& sink) = 0;
};

// Convenience: fetch a small document into memory with a hard size cap.
HttpResponse FetchToString(IHttpClient* http, const std::string& url, size_t maxBytes, std::string* body, bool verifyTls = true);

// Maps an HTTP status to a clear message for users.
std::string DescribeHttpStatus(int status);

}  // namespace op
