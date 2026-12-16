#include "http_transport.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <dlfcn.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openshao::sync {
namespace {

// libcurl's curl_off_t is a 64-bit integer on every supported Linux target.
using CurlOffT = long long;

constexpr std::size_t kMaxResponseBytes = 512ull * 1024 * 1024;

// Stable libcurl easy-option and info identifiers; no development headers.
constexpr int kOptUrl = 10002;
constexpr int kOptWriteData = 10001;
constexpr int kOptWriteFunction = 20011;
constexpr int kOptHeaderData = 10029;
constexpr int kOptHeaderFunction = 20079;
constexpr int kOptCustomRequest = 10036;
constexpr int kOptHttpHeader = 10023;
constexpr int kOptPostFields = 10015;
constexpr int kOptPostFieldsSizeLarge = 30120;
constexpr int kOptFollowLocation = 52;
constexpr int kOptMaxRedirs = 68;
constexpr int kOptNoSignal = 99;
constexpr int kOptProtocols = 101;
constexpr int kOptRedirProtocols = 102;
constexpr int kOptProtocolsStr = 10318;
constexpr int kOptRedirProtocolsStr = 10319;
constexpr int kUnknownOption = 48;
constexpr int kOptConnectTimeout = 78;
constexpr int kOptLowSpeedLimit = 19;
constexpr int kOptLowSpeedTime = 20;
constexpr int kOptSslVerifyPeer = 64;
constexpr int kOptSslVerifyHost = 81;
constexpr int kOptNoProgress = 43;
constexpr int kOptXferInfoData = 10057;
constexpr int kOptXferInfoFunction = 20219;
constexpr int kInfoResponseCode = 0x200002;
constexpr int kAbortedByCallback = 42;
constexpr long kProtoHttps = 2;
constexpr long kVerifyHost = 2;
constexpr const char* kHttpsScheme = "https";

struct CurlApi {
    void* library = nullptr;
    void* (*init)() = nullptr;
    void (*cleanup)(void*) = nullptr;
    int (*setopt)(void*, int, ...) = nullptr;
    int (*perform)(void*) = nullptr;
    int (*getinfo)(void*, int, ...) = nullptr;
    const char* (*strerror)(int) = nullptr;
    void* (*slistAppend)(void*, const char*) = nullptr;
    void (*slistFreeAll)(void*) = nullptr;

    CurlApi() {
        library = dlopen("libcurl.so.4", RTLD_NOW | RTLD_LOCAL);
        if (!library) throw std::runtime_error("install libcurl.so.4 to sync with Google Drive");
        init = reinterpret_cast<decltype(init)>(dlsym(library, "curl_easy_init"));
        cleanup = reinterpret_cast<decltype(cleanup)>(dlsym(library, "curl_easy_cleanup"));
        setopt = reinterpret_cast<decltype(setopt)>(dlsym(library, "curl_easy_setopt"));
        perform = reinterpret_cast<decltype(perform)>(dlsym(library, "curl_easy_perform"));
        getinfo = reinterpret_cast<decltype(getinfo)>(dlsym(library, "curl_easy_getinfo"));
        strerror = reinterpret_cast<decltype(strerror)>(dlsym(library, "curl_easy_strerror"));
        slistAppend = reinterpret_cast<decltype(slistAppend)>(dlsym(library, "curl_slist_append"));
        slistFreeAll = reinterpret_cast<decltype(slistFreeAll)>(dlsym(library, "curl_slist_free_all"));
        if (!init || !cleanup || !setopt || !perform || !getinfo || !strerror || !slistAppend ||
            !slistFreeAll) {
            dlclose(library);
            throw std::runtime_error("the installed libcurl is incompatible");
        }
    }

    ~CurlApi() {
        if (library) dlclose(library);
    }

    CurlApi(const CurlApi&) = delete;
    CurlApi& operator=(const CurlApi&) = delete;
};

struct Transfer {
    HttpResponse response;
    std::string error;
    bool tooLarge = false;
};

// Returning non-zero aborts the transfer, which is how a launcher Cancel stops
// a stalled request instead of waiting for the network timeout.
int Progress(void* user, CurlOffT, CurlOffT, CurlOffT, CurlOffT) {
    const auto* cancel = static_cast<const std::atomic<bool>*>(user);
    return cancel && cancel->load(std::memory_order_relaxed) ? 1 : 0;
}

std::size_t Receive(char* bytes, std::size_t size, std::size_t count, void* user) {
    if (count && size > SIZE_MAX / count) return 0;
    auto& transfer = *static_cast<Transfer*>(user);
    const std::size_t total = size * count;
    if (transfer.response.body.size() + total > kMaxResponseBytes) {
        transfer.tooLarge = true;
        return 0;
    }
    transfer.response.body.append(bytes, total);
    return total;
}

std::size_t ReceiveHeader(char* bytes, std::size_t size, std::size_t count, void* user) {
    if (count && size > SIZE_MAX / count) return 0;
    auto& transfer = *static_cast<Transfer*>(user);
    std::string_view line(bytes, size * count);
    if (line.starts_with("HTTP/")) {
        // A redirect or interim response restarts the header block.
        transfer.response.headers.clear();
        return size * count;
    }
    const auto colon = line.find(':');
    if (colon != std::string_view::npos && colon > 0 && colon < 128) {
        std::string name(line.substr(0, colon));
        std::string_view value = line.substr(colon + 1);
        const auto first = value.find_first_not_of(" \t");
        if (first != std::string_view::npos)
            value = value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
        else
            value = {};
        transfer.response.headers.push_back({std::move(name), std::string(value)});
    }
    return size * count;
}

class CurlTransport final : public HttpTransport {
public:
    void SetCancelFlag(const std::atomic<bool>* cancel) override { cancel_ = cancel; }

    HttpResponse Send(const HttpRequest& request) override {
        if (!request.url.starts_with("https://") ||
            request.url.find_first_of("\r\n") != std::string::npos)
            throw std::runtime_error("only HTTPS requests are supported");
        if (request.body.size() > 64ull * 1024 * 1024)
            throw std::runtime_error("the HTTPS request body is too large");
        for (const auto& header : request.headers) {
            if (header.name.find_first_of("\r\n") != std::string::npos ||
                header.value.find_first_of("\r\n") != std::string::npos)
                throw std::runtime_error("invalid HTTP header");
        }

        CurlApi api;
        void* easy = api.init();
        if (!easy) throw std::runtime_error("cannot create the HTTPS request");

        void* headers = nullptr;
        auto fail = [&](const std::string& message) {
            if (headers) api.slistFreeAll(headers);
            api.cleanup(easy);
            throw std::runtime_error(message);
        };

        for (const auto& header : request.headers) {
            const std::string line = header.name + ": " + header.value;
            void* next = api.slistAppend(headers, line.c_str());
            if (!next) fail("cannot configure the HTTPS request");
            headers = next;
        }

        Transfer transfer;
        const std::string url = request.url;
        // An empty custom request would produce an empty method line; curl needs GET.
        const std::string method = request.method.empty() ? "GET" : request.method;
        const std::string body = request.body;
        const CurlOffT bodySizeLarge = static_cast<CurlOffT>(body.size());

        auto set = [&](int option, auto value) {
            const int code = api.setopt(easy, option, value);
            if (code != 0)
                fail(std::string("cannot configure the HTTPS request: ") + api.strerror(code));
        };
        // libcurl 8.18 removed the numeric form; older releases lack the string form.
        auto restrictProtocols = [&](int stringOption, int legacyOption) {
            int code = api.setopt(easy, stringOption, kHttpsScheme);
            if (code == 0) return;
            if (code != kUnknownOption)
                fail(std::string("cannot configure the HTTPS request: ") + api.strerror(code));
            code = api.setopt(easy, legacyOption, kProtoHttps);
            if (code != 0 && code != kUnknownOption)
                fail(std::string("cannot configure the HTTPS request: ") + api.strerror(code));
        };
        set(kOptUrl, url.c_str());
        set(kOptCustomRequest, method.c_str());
        set(kOptWriteFunction, &Receive);
        set(kOptWriteData, &transfer);
        set(kOptHeaderFunction, &ReceiveHeader);
        set(kOptHeaderData, &transfer);
        set(kOptFollowLocation, request.followRedirects ? 1L : 0L);
        set(kOptMaxRedirs, 5L);
        set(kOptNoSignal, 1L);
        restrictProtocols(kOptProtocolsStr, kOptProtocols);
        restrictProtocols(kOptRedirProtocolsStr, kOptRedirProtocols);
        set(kOptConnectTimeout, 10L);
        set(kOptLowSpeedLimit, 1L);
        set(kOptLowSpeedTime, 120L);
        set(kOptSslVerifyPeer, 1L);
        set(kOptSslVerifyHost, kVerifyHost);
        if (cancel_) {
            set(kOptNoProgress, 0L);
            set(kOptXferInfoFunction, &Progress);
            set(kOptXferInfoData, static_cast<void*>(const_cast<std::atomic<bool>*>(cancel_)));
        }
        if (!body.empty()) {
            set(kOptPostFields, body.c_str());
            set(kOptPostFieldsSizeLarge, bodySizeLarge);
        } else if (method == "POST" || method == "PUT" || method == "PATCH") {
            set(kOptPostFields, "");
            set(kOptPostFieldsSizeLarge, static_cast<CurlOffT>(0));
        }
        if (headers) set(kOptHttpHeader, headers);

        const int status = api.perform(easy);
        long code = 0;
        api.getinfo(easy, kInfoResponseCode, &code);
        transfer.response.status = static_cast<int>(code);

        if (headers) api.slistFreeAll(headers);
        api.cleanup(easy);

        if (transfer.tooLarge) throw std::runtime_error("the HTTPS response is too large");
        if (status != 0)
            throw std::runtime_error(status == kAbortedByCallback
                                         ? "the sync was cancelled"
                                         : std::string("HTTPS request failed: ") + api.strerror(status));
        return std::move(transfer.response);
    }

private:
    const std::atomic<bool>* cancel_ = nullptr;
};

}  // namespace

std::unique_ptr<HttpTransport> MakeHttpTransport() {
    return std::make_unique<CurlTransport>();
}

}  // namespace openshao::sync
