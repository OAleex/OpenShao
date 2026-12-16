#include "http_transport.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#define NOMINMAX
#include <windows.h>
#include <winhttp.h>

namespace openshao::sync {
namespace {

constexpr std::size_t kMaxResponseBytes = 512ull * 1024 * 1024;

std::wstring Widen(std::string_view text) {
    return std::wstring(text.begin(), text.end());
}

std::string Narrow(const wchar_t* text, DWORD length) {
    std::string out;
    out.reserve(length);
    for (DWORD i = 0; i < length; ++i) {
        if (text[i] == L'\0') break;
        out.push_back(static_cast<char>(text[i]));
    }
    return out;
}

std::string HeaderBlob(const std::vector<HttpHeader>& headers) {
    std::string blob;
    for (const auto& header : headers) {
        if (header.name == "Host" || header.name == "Content-Length" ||
            header.name == "Transfer-Encoding")
            continue;
        if (header.name.find_first_of("\r\n") != std::string::npos ||
            header.value.find_first_of("\r\n") != std::string::npos)
            throw std::runtime_error("invalid HTTP header");
        blob += header.name;
        blob += ": ";
        blob += header.value;
        blob += "\r\n";
    }
    return blob;
}

void ParseRawHeaders(const std::string& raw, std::vector<HttpHeader>& headers) {
    headers.clear();
    std::size_t at = raw.find("\r\n");
    if (at == std::string::npos) return;
    at += 2;
    while (at < raw.size()) {
        const std::size_t end = raw.find("\r\n", at);
        if (end == std::string::npos || end == at) break;
        const std::string line = raw.substr(at, end - at);
        const std::size_t colon = line.find(':');
        if (colon != std::string::npos && colon > 0) {
            std::string value = line.substr(colon + 1);
            const std::size_t first = value.find_first_not_of(" \t");
            headers.push_back({line.substr(0, colon),
                               first == std::string::npos ? std::string{} : value.substr(first)});
        }
        at = end + 2;
    }
}

class WinHttpTransport final : public HttpTransport {
public:
    void SetCancelFlag(const std::atomic<bool>* cancel) override { cancel_ = cancel; }

    HttpResponse Send(const HttpRequest& request) override {
        if (Cancelled()) throw std::runtime_error("the sync was cancelled");
        if (!request.url.starts_with("https://") ||
            request.url.find_first_of("\r\n") != std::string::npos)
            throw std::runtime_error("only HTTPS requests are supported");

        const std::wstring wide = Widen(request.url);
        URL_COMPONENTS parts{sizeof(parts)};
        parts.dwHostNameLength = DWORD(-1);
        parts.dwUrlPathLength = DWORD(-1);
        parts.dwExtraInfoLength = DWORD(-1);
        if (!WinHttpCrackUrl(wide.c_str(), DWORD(wide.size()), 0, &parts) ||
            parts.nScheme != INTERNET_SCHEME_HTTPS)
            throw std::runtime_error("invalid HTTPS URL");

        const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
        path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
        const std::string headers = HeaderBlob(request.headers);

        Handle session(WinHttpOpen(L"OpenShao", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session) throw std::runtime_error("cannot start the HTTPS client");
        WinHttpSetTimeouts(session.get(), 10000, 10000, 30000, 30000);

        Handle connection(WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0));
        if (!connection) throw std::runtime_error("cannot reach the server");

        Handle handle(WinHttpOpenRequest(connection.get(), Widen(request.method).c_str(),
                                         path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
        if (!handle) throw std::runtime_error("cannot create the HTTPS request");

        DWORD redirects = request.followRedirects ? WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP
                                                  : WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(handle.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirects,
                         sizeof(redirects));

        const void* body = request.body.empty() ? nullptr : request.body.data();
        if (request.body.size() > 64ull * 1024 * 1024)
            throw std::runtime_error("the HTTPS request body is too large");
        const DWORD bodySize = static_cast<DWORD>(request.body.size());
        if (!WinHttpSendRequest(handle.get(),
                                headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : Widen(headers).c_str(),
                                headers.empty() ? 0 : DWORD(-1), const_cast<void*>(body), bodySize,
                                bodySize, 0) ||
            !WinHttpReceiveResponse(handle.get(), nullptr))
            throw std::runtime_error("the HTTPS request failed");
        if (Cancelled()) throw std::runtime_error("the sync was cancelled");

        HttpResponse response;
        DWORD status = 0, statusSize = sizeof(status);
        if (!WinHttpQueryHeaders(handle.get(),
                                 WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                                 WINHTTP_NO_HEADER_INDEX))
            throw std::runtime_error("cannot read the response status");
        response.status = static_cast<int>(status);

        DWORD rawSize = 0;
        WinHttpQueryHeaders(handle.get(), WINHTTP_QUERY_RAW_HEADERS_CRLF,
                            WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &rawSize, WINHTTP_NO_HEADER_INDEX);
        if (rawSize > 0 && rawSize < 1024 * 1024) {
            std::vector<wchar_t> raw(rawSize / sizeof(wchar_t) + 1, L'\0');
            if (WinHttpQueryHeaders(handle.get(), WINHTTP_QUERY_RAW_HEADERS_CRLF,
                                    WINHTTP_HEADER_NAME_BY_INDEX, raw.data(), &rawSize,
                                    WINHTTP_NO_HEADER_INDEX))
                ParseRawHeaders(Narrow(raw.data(), rawSize / sizeof(wchar_t)), response.headers);
        }

        std::array<char, 65536> buffer;
        while (true) {
            if (Cancelled()) throw std::runtime_error("the sync was cancelled");
            DWORD got = 0;
            if (!WinHttpReadData(handle.get(), buffer.data(), DWORD(buffer.size()), &got))
                throw std::runtime_error("the HTTPS response was interrupted");
            if (got == 0) break;
            if (response.body.size() + got > kMaxResponseBytes)
                throw std::runtime_error("the HTTPS response is too large");
            response.body.append(buffer.data(), got);
        }
        return response;
    }

private:
    bool Cancelled() const { return cancel_ && cancel_->load(std::memory_order_relaxed); }

    const std::atomic<bool>* cancel_ = nullptr;

    struct Handle {
        HINTERNET handle = nullptr;
        explicit Handle(HINTERNET value) : handle(value) {}
        ~Handle() {
            if (handle) WinHttpCloseHandle(handle);
        }
        Handle(const Handle&) = delete;
        Handle& operator=(const Handle&) = delete;
        explicit operator bool() const { return handle != nullptr; }
        HINTERNET get() const { return handle; }
    };
};

}  // namespace

std::unique_ptr<HttpTransport> MakeHttpTransport() {
    return std::make_unique<WinHttpTransport>();
}

}  // namespace openshao::sync
