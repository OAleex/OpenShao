#include "loopback_server.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <cstdint>

namespace openshao::sync {
namespace {

constexpr std::size_t kMaxRequestBytes = 16 * 1024;
constexpr std::string_view kPage =
    "<!doctype html><meta charset=\"utf-8\"><title>OpenShao</title>"
    "<p>Sign-in finished. You can close this tab and return to OpenShao.</p>";

#ifdef _WIN32
using Socket = SOCKET;
using SockLen = int;
constexpr Socket kInvalid = INVALID_SOCKET;

void EnsureWinsock() {
    static const bool started = [] {
        WSADATA data{};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    (void)started;
}

void CloseSocket(Socket socket) { closesocket(socket); }

bool WouldBlock(int code) { return code == WSAEWOULDBLOCK || code == WSAEINTR; }

int LastSocketError() { return WSAGetLastError(); }

bool SendAll(Socket socket, std::string_view data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const int chunk = send(socket, data.data() + sent,
                               static_cast<int>(std::min<std::size_t>(data.size() - sent, 1 << 20)),
                               0);
        if (chunk <= 0) return false;
        sent += static_cast<std::size_t>(chunk);
    }
    return true;
}

bool WaitReadable(Socket socket, int timeoutMs) {
    WSAPOLLFD entry{};
    entry.fd = socket;
    entry.events = POLLRDNORM;
    return WSAPoll(&entry, 1, timeoutMs) > 0 && (entry.revents & POLLRDNORM) != 0;
}
#else
using Socket = int;
using SockLen = socklen_t;
constexpr Socket kInvalid = -1;

void EnsureWinsock() {}

void CloseSocket(Socket socket) { ::close(socket); }

bool WouldBlock(int code) { return code == EAGAIN || code == EWOULDBLOCK || code == EINTR; }

int LastSocketError() { return errno; }

bool SendAll(Socket socket, std::string_view data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t chunk = ::send(socket, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (chunk < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (chunk == 0) return false;
        sent += static_cast<std::size_t>(chunk);
    }
    return true;
}

bool WaitReadable(Socket socket, int timeoutMs) {
    pollfd entry{};
    entry.fd = socket;
    entry.events = POLLIN;
    return ::poll(&entry, 1, timeoutMs) > 0 && (entry.revents & POLLIN) != 0;
}
#endif

int RemainingMs(std::chrono::steady_clock::time_point deadline) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                          deadline - std::chrono::steady_clock::now())
                          .count();
    return left > 0 ? static_cast<int>(std::min<std::int64_t>(left, 60 * 60 * 1000)) : 0;
}

void Respond(Socket socket, std::string_view status) {
    std::string response = "HTTP/1.1 ";
    response += status;
    response += "\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: ";
    response += std::to_string(kPage.size());
    response += "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    response += kPage;
    SendAll(socket, response);
}

// Reads the request head and returns the first request line, if it is complete.
bool ReadRequestHead(Socket socket, int timeoutMs, std::string& head) {
    head.clear();
    char buffer[4096];
    while (head.size() < kMaxRequestBytes) {
        if (!WaitReadable(socket, timeoutMs)) return false;
        const int got = recv(socket, buffer, static_cast<int>(sizeof(buffer)), 0);
        if (got < 0) {
            if (WouldBlock(LastSocketError())) return false;
            return false;
        }
        if (got == 0) return false;
        head.append(buffer, static_cast<std::size_t>(got));
        if (head.find("\r\n\r\n") != std::string::npos) return true;
    }
    return false;
}

bool ParseRequestLine(const std::string& head, std::string& method, std::string& target) {
    const std::size_t end = head.find("\r\n");
    if (end == std::string::npos) return false;
    const std::string_view line(head.data(), end);
    const std::size_t first = line.find(' ');
    if (first == std::string_view::npos) return false;
    const std::size_t second = line.find(' ', first + 1);
    if (second == std::string_view::npos) return false;
    method = std::string(line.substr(0, first));
    target = std::string(line.substr(first + 1, second - first - 1));
    return method == "GET" || method == "HEAD";
}

}  // namespace

struct LoopbackServer::Impl {
    Socket socket = kInvalid;
    std::uint16_t port = 0;
};

LoopbackServer::LoopbackServer() : impl_(std::make_unique<Impl>()) { EnsureWinsock(); }

LoopbackServer::~LoopbackServer() { Close(); }

bool LoopbackServer::Listen(std::uint16_t port, std::string& error) {
    error.clear();
    if (impl_->socket != kInvalid) {
        error = "the callback listener is already open";
        return false;
    }

    const Socket socket = ::socket(AF_INET, SOCK_STREAM, 0);
    if (socket == kInvalid) {
        error = "cannot create the callback listener";
        return false;
    }

    int reuse = 1;
    setsockopt(socket, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        listen(socket, 4) != 0) {
        CloseSocket(socket);
        error = "cannot bind 127.0.0.1 for the sign-in callback";
        return false;
    }

    SockLen length = static_cast<SockLen>(sizeof(address));    if (getsockname(socket, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
        CloseSocket(socket);
        error = "cannot read the callback port";
        return false;
    }

    impl_->socket = socket;
    impl_->port = ntohs(address.sin_port);
    return true;
}

std::uint16_t LoopbackServer::port() const { return impl_->port; }

bool LoopbackServer::Accept(std::string_view path, int timeoutMs, LoopbackRequest& request,
                            std::string& error) {
    request = {};
    error.clear();
    if (impl_->socket == kInvalid) {
        error = "the callback listener is not open";
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (true) {
        const int remaining = RemainingMs(deadline);
        if (remaining <= 0) {
            error = "the sign-in callback timed out";
            return false;
        }
        if (!WaitReadable(impl_->socket, remaining)) continue;

        const Socket client = accept(impl_->socket, nullptr, nullptr);
        if (client == kInvalid) {
            if (WouldBlock(LastSocketError())) continue;
            error = "cannot accept the sign-in callback";
            return false;
        }

        std::string head;
        std::string method, target;
        const bool complete = ReadRequestHead(client, RemainingMs(deadline), head);
        const bool parsed = complete && ParseRequestLine(head, method, target);
        if (parsed && target.starts_with(path)) {
            request.method = std::move(method);
            request.target = std::move(target);
            Respond(client, "200 OK");
            CloseSocket(client);
            return true;
        }
        Respond(client, parsed ? "404 Not Found" : "400 Bad Request");
        CloseSocket(client);
    }
}

void LoopbackServer::Close() {
    if (impl_->socket != kInvalid) {
        CloseSocket(impl_->socket);
        impl_->socket = kInvalid;
    }
    impl_->port = 0;
}

bool LoopbackServer::Accept(std::string_view path, int timeoutMs, std::string& target,
                            std::string& error) {
    LoopbackRequest request;
    if (!Accept(path, timeoutMs, request, error)) return false;
    target = std::move(request.target);
    return true;
}

}  // namespace openshao::sync
