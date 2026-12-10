#pragma once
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
};

}  // namespace openshao::sync
