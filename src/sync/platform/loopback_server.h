#pragma once
#include "sync/ports/callback_listener.h"
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace openshao::sync {

struct LoopbackRequest {
    std::string method;
    std::string target;  // Path and query, as sent by the browser.
};

// One-shot HTTP listener bound to 127.0.0.1. It never echoes request data in
// the response, so a hostile redirect cannot inject content into the page.
class LoopbackServer final : public CallbackListener {
public:
    struct Impl;

    LoopbackServer();
    ~LoopbackServer();
    LoopbackServer(const LoopbackServer&) = delete;
    LoopbackServer& operator=(const LoopbackServer&) = delete;

    // `port` 0 binds an ephemeral port; read it back with port().
    bool Listen(std::uint16_t port, std::string& error) override;
    std::uint16_t port() const override;

    // Waits for one GET/HEAD request whose target starts with `path`, ignoring
    // other requests such as a browser's favicon probe. Bounded by `timeoutMs`.
    bool Accept(std::string_view path, int timeoutMs, LoopbackRequest& request,
                std::string& error);
    bool Accept(std::string_view path, int timeoutMs, std::string& target,
                std::string& error) override;

    void Close() override;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace openshao::sync
