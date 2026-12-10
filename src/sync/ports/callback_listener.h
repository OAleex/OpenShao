#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace openshao::sync {

// One-shot loopback listener for the OAuth redirect. Implemented by
// LoopbackServer and by test fakes.
class CallbackListener {
public:
    virtual ~CallbackListener() = default;
    virtual bool Listen(std::uint16_t port, std::string& error) = 0;
    virtual std::uint16_t port() const = 0;
    // Returns the request target for one matching request. A timeout is a
    // false return, so callers can poll and check cancellation.
    virtual bool Accept(std::string_view path, int timeoutMs, std::string& target,
                        std::string& error) = 0;
    virtual void Close() = 0;
};

}  // namespace openshao::sync
