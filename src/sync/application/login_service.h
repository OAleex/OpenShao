#pragma once
#include "sync/application/oauth_session.h"
#include "sync/ports/browser.h"
#include "sync/ports/callback_listener.h"
#include "sync/ports/random_source.h"
#include <atomic>
#include <string>

namespace openshao::sync {

enum class LoginStatus { SignedIn, Cancelled, Failed, NotConfigured };

struct LoginResult {
    LoginStatus status = LoginStatus::Failed;
    std::string message;  // Redacted; safe to show in the dialog.

    explicit operator bool() const { return status == LoginStatus::SignedIn; }
};

// Drives the authorization-code flow from a worker thread. The system browser
// opens the consent page; one loopback callback is accepted. No web view.
class LoginService {
public:
    LoginService(OAuthSession& oauth, Browser& browser, CallbackListener& listener,
                 RandomSource& random, int timeoutMs = 300000);

    LoginResult SignIn();

    // Safe to call from the UI thread; SignIn polls this flag between accepts.
    void Cancel();
    void Reset();

    static constexpr std::string_view kCallbackPath = "/oauth2/callback";

private:
    OAuthSession& oauth_;
    Browser& browser_;
    CallbackListener& listener_;
    RandomSource& random_;
    int timeoutMs_;
    std::atomic<bool> cancel_{false};
};

}  // namespace openshao::sync
