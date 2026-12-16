#include "login_service.h"
#include "sync/domain/base64url.h"
#include "sync/domain/random.h"
#include "sync/domain/url.h"
#include <chrono>
#include <string>
#include <string_view>
#include <utility>

namespace openshao::sync {
namespace {

constexpr int kPollMs = 200;

LoginResult Failed(std::string message) {
    LoginResult result;
    result.status = LoginStatus::Failed;
    result.message = std::move(message);
    return result;
}

LoginResult Cancelled() {
    LoginResult result;
    result.status = LoginStatus::Cancelled;
    result.message = "the sign-in was cancelled";
    return result;
}

LoginResult NotConfigured() {
    LoginResult result;
    result.status = LoginStatus::NotConfigured;
    result.message = "sign-in is not configured";
    return result;
}

std::string QueryOf(std::string_view target) {
    const std::size_t question = target.find('?');
    if (question == std::string_view::npos) return {};
    return std::string(target.substr(question + 1));
}

class CloseGuard {
public:
    explicit CloseGuard(CallbackListener& listener) : listener_(listener) {}
    ~CloseGuard() { listener_.Close(); }
    CloseGuard(const CloseGuard&) = delete;
    CloseGuard& operator=(const CloseGuard&) = delete;

private:
    CallbackListener& listener_;
};

}  // namespace

LoginService::LoginService(OAuthSession& oauth, Browser& browser, CallbackListener& listener,
                           RandomSource& random, int timeoutMs)
    : oauth_(oauth), browser_(browser), listener_(listener), random_(random),
      timeoutMs_(timeoutMs) {}

void LoginService::Cancel() { cancel_ = true; }

void LoginService::Reset() { cancel_ = false; }

LoginResult LoginService::SignIn() {
    // The caller resets the cancel flag before starting the job so a cancel
    // that arrives first is not lost.
    if (!oauth_.Configured()) return NotConfigured();
    std::string error;
    if (!listener_.Listen(0, error)) return Failed(std::move(error));
    CloseGuard guard(listener_);

    const std::string redirectUri = "http://127.0.0.1:" +
                                    std::to_string(listener_.port()) +
                                    std::string(kCallbackPath);
    const std::string state = RandomToken(random_, 32);
    const std::string verifier = RandomToken(random_, 32);
    const std::string challenge = CodeChallenge(verifier);
    const std::string url = oauth_.AuthorizationUrl(state, challenge, redirectUri);

    if (!oauth_.CheckAuthorization(url, error)) {
        // A cancel during the key check aborts the request like any other transfer.
        if (cancel_) return Cancelled();
        return Failed(std::move(error));
    }
    if (!browser_.Open(url, error)) return Failed(std::move(error));

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs_);
    std::string target;
    while (true) {
        if (cancel_) return Cancelled();
        if (std::chrono::steady_clock::now() >= deadline)
            return Failed("the sign-in callback timed out");
        std::string acceptError;
        if (listener_.Accept(kCallbackPath, kPollMs, target, acceptError)) break;
    }
    if (cancel_) return Cancelled();

    AuthorizationCallback callback;
    CallbackError callbackError = CallbackError::None;
    if (!ParseAuthorizationCallback(QueryOf(target), state, callback, callbackError)) {
        if (callbackError == CallbackError::ProviderError)
            return Failed("Google did not authorize the sign-in");
        return Failed("the sign-in response is not valid");
    }

    OAuthFailure failure;
    if (!oauth_.ExchangeCode(callback.code, verifier, redirectUri, failure))
        return Failed(failure.message.empty() ? "the sign-in failed" : failure.message);

    LoginResult result;
    result.status = LoginStatus::SignedIn;
    return result;
}

}  // namespace openshao::sync
