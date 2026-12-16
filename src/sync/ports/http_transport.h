#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openshao::sync {

struct HttpHeader {
    std::string name;
    std::string value;
};

struct HttpRequest {
    std::string method;
    std::string url;
    std::vector<HttpHeader> headers;
    std::string body;
    // The sign-in preflight needs to read Google's redirect target.
    bool followRedirects = true;
};

struct HttpResponse {
    int status = 0;
    std::vector<HttpHeader> headers;
    std::string body;
};

// Drive and OAuth calls need methods, headers and bodies, which the mod
// downloader does not provide. Transport failures throw; HTTP errors return.
class HttpTransport {
public:
    virtual ~HttpTransport() = default;
    virtual HttpResponse Send(const HttpRequest& request) = 0;
    // Lets the owner abort an in-flight transfer so starting the game never
    // waits for a stalled request. Null clears the flag.
    virtual void SetCancelFlag(const std::atomic<bool>* cancel) { (void)cancel; }
};

}  // namespace openshao::sync
