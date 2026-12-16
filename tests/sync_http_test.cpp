#include "sync/adapters/http_transport.h"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

int failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

template <typename Callable>
bool Throws(Callable&& callable) {
    try {
        callable();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

}  // namespace

int main() {
    using namespace openshao::sync;

    auto transport = MakeHttpTransport();
    Check(transport != nullptr, "the platform HTTPS client is created");

    HttpRequest request;
    request.method = "GET";
    request.url = "http://www.googleapis.com/drive/v3/files";
    Check(Throws([&] { transport->Send(request); }),
          "a plain HTTP URL is refused");

    request.url = "https://www.googleapis.com/drive/v3/files\r\nHost: evil";
    Check(Throws([&] { transport->Send(request); }),
          "a URL with a line break is refused");

    request.url = "https://127.0.0.1:9/";
    request.headers.push_back({"X-Test", "value\r\nInjected: yes"});
    Check(Throws([&] { transport->Send(request); }),
          "a header with a line break is refused");

    request.headers.clear();
    Check(Throws([&] { transport->Send(request); }),
          "a refused loopback connection reports a failure");

    if (failures)
        std::cerr << failures << " sync HTTP check(s) failed\n";
    else
        std::cout << "PASS: verified the platform HTTPS client rejects unsafe input\n";
    return failures ? 1 : 0;
}
