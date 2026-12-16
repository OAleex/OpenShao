#include "sync/platform/loopback_server.h"
#include <chrono>
#include <cstring>
#include <iostream>
#include <string>

#ifdef _WIN32
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

int failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

using namespace openshao::sync;

#ifdef _WIN32
using ClientSocket = SOCKET;
constexpr ClientSocket kBadClient = INVALID_SOCKET;
void CloseClient(ClientSocket socket) { closesocket(socket); }
#else
using ClientSocket = int;
constexpr ClientSocket kBadClient = -1;
void CloseClient(ClientSocket socket) { ::close(socket); }
#endif

ClientSocket Connect(std::uint16_t port) {
    const ClientSocket socket = ::socket(AF_INET, SOCK_STREAM, 0);
    if (socket == kBadClient) return kBadClient;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        CloseClient(socket);
        return kBadClient;
    }
    return socket;
}

bool SendText(ClientSocket socket, const std::string& text) {
    std::size_t sent = 0;
    while (sent < text.size()) {
#ifdef _WIN32
        const int chunk =
            send(socket, text.data() + sent, static_cast<int>(text.size() - sent), 0);
#else
        const auto chunk = ::send(socket, text.data() + sent, text.size() - sent, MSG_NOSIGNAL);
#endif
        if (chunk <= 0) return false;
        sent += static_cast<std::size_t>(chunk);
    }
    return true;
}

std::string ReceiveAll(ClientSocket socket) {
    std::string out;
    char buffer[4096];
    while (true) {
#ifdef _WIN32
        const int got = recv(socket, buffer, static_cast<int>(sizeof(buffer)), 0);
#else
        const auto got = recv(socket, buffer, sizeof(buffer), 0);
#endif
        if (got <= 0) break;
        out.append(buffer, static_cast<std::size_t>(got));
    }
    return out;
}

bool Contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

}  // namespace

int main() {
    {
        LoopbackServer server;
        std::string error;
        Check(server.Listen(0, error) && server.port() != 0,
              "the callback listener binds an ephemeral loopback port");

        ClientSocket client = Connect(server.port());
        Check(client != kBadClient, "the test connects to the listener");
        Check(SendText(client,
                       "GET /oauth2/callback?code=abc&state=s HTTP/1.1\r\n"
                       "Host: 127.0.0.1\r\n\r\n"),
              "the test sends the redirect request");

        LoopbackRequest request;
        Check(server.Accept("/oauth2/callback", 2000, request, error),
              "the listener accepts the redirect");
        Check(request.method == "GET" &&
                  request.target == "/oauth2/callback?code=abc&state=s",
              "the listener returns the request line");

        const std::string response = ReceiveAll(client);
        CloseClient(client);
        Check(Contains(response, "200 OK") && Contains(response, "Sign-in finished"),
              "the listener sends the fixed completion page");
        Check(!Contains(response, "state=s") && !Contains(response, "code=abc"),
              "the page never echoes the redirect data");

        server.Close();
        Check(server.port() == 0, "closing the listener releases the port");
    }

    {
        LoopbackServer server;
        std::string error;
        Check(server.Listen(0, error), "the timeout listener binds");
        LoopbackRequest request;
        Check(!server.Accept("/oauth2/callback", 100, request, error) &&
                  Contains(error, "timed out"),
              "the listener times out with no request");
    }

    {
        LoopbackServer server;
        std::string error;
        Check(server.Listen(0, error), "the skip listener binds");

        ClientSocket probe = Connect(server.port());
        Check(probe != kBadClient, "the browser probe connects");
        Check(SendText(probe, "GET /favicon.ico HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"),
              "the browser probe is sent");

        ClientSocket callback = Connect(server.port());
        Check(callback != kBadClient, "the redirect connects after the probe");
        Check(SendText(callback,
                       "GET /oauth2/callback?code=code-1&state=state-1 HTTP/1.1\r\n"
                       "Host: 127.0.0.1\r\n\r\n"),
              "the redirect is sent");

        LoopbackRequest request;
        Check(server.Accept("/oauth2/callback", 2000, request, error),
              "the listener ignores the favicon probe");
        Check(request.target == "/oauth2/callback?code=code-1&state=state-1",
              "the listener returns the redirect target");

        const std::string probeResponse = ReceiveAll(probe);
        CloseClient(probe);
        Check(Contains(probeResponse, "404"), "the probe receives a not-found response");
        const std::string callbackResponse = ReceiveAll(callback);
        CloseClient(callback);
        Check(Contains(callbackResponse, "200 OK"), "the redirect receives the completion page");
    }

    {
        LoopbackServer server;
        std::string error;
        Check(server.Listen(0, error), "the method listener binds");
        ClientSocket client = Connect(server.port());
        Check(client != kBadClient, "the method client connects");
        Check(SendText(client,
                       "POST /oauth2/callback HTTP/1.1\r\n"
                       "Host: 127.0.0.1\r\nContent-Length: 0\r\n\r\n"),
              "a non-GET request is sent");
        LoopbackRequest request;
        Check(!server.Accept("/oauth2/callback", 200, request, error),
              "a non-GET request is not accepted as the redirect");
        const std::string response = ReceiveAll(client);
        CloseClient(client);
        Check(Contains(response, "400"), "the non-GET request is rejected");
    }

    {
        LoopbackServer server;
        std::string error;
        Check(server.Listen(0, error), "the listener binds once");
        Check(!server.Listen(0, error) && server.port() != 0,
              "a second bind is refused without losing the port");
    }

    if (failures)
        std::cerr << failures << " sync loopback check(s) failed\n";
    else
        std::cout << "PASS: verified the loopback callback listener, timeouts and request filtering\n";
    return failures ? 1 : 0;
}
