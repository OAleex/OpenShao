#include "sync/application/login_service.h"
#include "sync/domain/url.h"
#include "support/fake_ports.h"
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

int failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

using namespace openshao::sync;

std::string QueryValue(const std::string& url, const char* key) {
    const std::size_t question = url.find('?');
    if (question == std::string::npos) return {};
    std::vector<std::pair<std::string, std::string>> pairs;
    ParseQuery(std::string_view(url).substr(question + 1), pairs);
    for (const auto& [name, value] : pairs)
        if (name == key) return value;
    return {};
}

OAuthConfig Config() {
    OAuthConfig config;
    config.clientId = "openshao-test";
    config.clientSecret = "openshao-secret";
    return config;
}

struct Harness {
    testing::FakeHttpTransport http;
    testing::FakeVault vault;
    testing::FakeClock clock;
    testing::FakeBrowser browser;
    testing::FakeCallbackListener listener;
    testing::FakeRandomSource random{std::vector<std::uint8_t>(32, 7)};
    OAuthSession session{http, clock, vault, Config()};
    LoginService login{session, browser, listener, random, 1000};

    std::string State() const { return QueryValue(browser.urls.back(), "state"); }

    // Google answers a usable authorization request with a redirect to the sign-in page.
    void Preflight() {
        http.Enqueue({302,
                      {{"Location", "https://accounts.google.com/v3/signin/identifier"}},
                      ""});
    }
};

}  // namespace

int main() {
    {
        Harness h;
        h.Preflight();
        h.http.Enqueue({200,
                        {},
                        R"({"access_token":"access-1","refresh_token":"refresh-1",)"
                        R"("expires_in":3600,"scope":"drive.appdata"})"});
        h.listener.onAccept = [&]() -> std::optional<std::string> {
            return std::string(LoginService::kCallbackPath) + "?code=code-1&state=" + h.State();
        };

        const LoginResult result = h.login.SignIn();
        Check(result.status == LoginStatus::SignedIn, "a valid callback signs in");
        Check(h.browser.urls.size() == 1 &&
                  QueryValue(h.browser.urls[0], "code_challenge_method") == "S256" &&
                  QueryValue(h.browser.urls[0], "redirect_uri").starts_with("http://127.0.0.1:"),
              "the consent page uses PKCE and a loopback redirect");
        Check(h.vault.stored() && h.http.requests.size() == 2 && !h.http.requests[0].followRedirects,
              "the keys are checked first, then the code is exchanged and stored");
        Check(!h.listener.open_, "the callback listener is closed after the callback");
    }

    {
        Harness h;
        h.http.Enqueue({302,
                        {{"Location",
                          "https://accounts.google.com/signin/oauth/error?authError=invalid_client"}},
                        ""});
        const LoginResult result = h.login.SignIn();
        Check(result.status == LoginStatus::Failed &&
                  result.message == "Google rejected the API keys",
              "rejected keys fail before the browser opens");
        Check(h.browser.urls.empty() && !h.listener.open_ && h.http.requests.size() == 1,
              "rejected keys stop the flow without a browser or a second request");
    }

    {
        Harness h;
        h.http.Enqueue({400, {}, ""});
        const LoginResult result = h.login.SignIn();
        Check(result.status == LoginStatus::Failed &&
                  result.message == "Google refused the sign-in request",
              "a refused key check stops the flow");
        Check(h.browser.urls.empty() && !h.listener.open_,
              "a refused key check opens no browser");
    }

    {
        Harness h;
        const LoginResult result = h.login.SignIn();
        Check(result.status == LoginStatus::Failed &&
                  result.message == "the network request failed",
              "a failed key check reports the network instead of waiting for a callback");
        Check(h.browser.urls.empty() && !h.listener.open_,
              "a failed key check opens no browser");
    }

    {
        Harness h;
        h.Preflight();
        h.listener.onAccept = [&]() -> std::optional<std::string> {
            return std::string(LoginService::kCallbackPath) + "?code=code-1&state=wrong";
        };

        const LoginResult result = h.login.SignIn();
        Check(result.status == LoginStatus::Failed && h.http.requests.size() == 1,
              "a mismatched state stops before the token exchange");
    }

    {
        Harness h;
        h.Preflight();
        h.listener.onAccept = [&]() -> std::optional<std::string> {
            return std::string(LoginService::kCallbackPath) + "?error=access_denied&state=" +
                   h.State();
        };

        const LoginResult result = h.login.SignIn();
        Check(result.status == LoginStatus::Failed && h.http.requests.size() == 1 &&
                  result.message.find("code") == std::string::npos,
              "a denied consent is reported without leaking the code");
    }

    {
        Harness h;
        h.Preflight();
        h.browser.succeed = false;
        const LoginResult result = h.login.SignIn();
        Check(result.status == LoginStatus::Failed &&
                  result.message == "no system browser launcher is available" &&
                  !h.listener.open_,
              "a missing browser is reported and the listener is closed");
    }

    {
        Harness h;
        h.Preflight();
        h.listener.onAccept = [&]() -> std::optional<std::string> {
            h.login.Cancel();
            return std::nullopt;
        };
        const LoginResult result = h.login.SignIn();
        Check(result.status == LoginStatus::Cancelled && h.http.requests.size() == 1,
              "cancellation stops the callback wait");
    }

    {
        testing::FakeHttpTransport http;
        testing::FakeVault vault;
        testing::FakeClock clock;
        testing::FakeBrowser browser;
        testing::FakeCallbackListener listener;
        testing::FakeRandomSource random{std::vector<std::uint8_t>(32, 9)};
        OAuthConfig config;
        OAuthSession session{http, clock, vault, config};
        LoginService login{session, browser, listener, random, 1000};
        const LoginResult result = login.SignIn();
        Check(result.status == LoginStatus::NotConfigured,
              "an empty client id reports an unconfigured build");
        Check(browser.urls.empty() && listener.listens == 0 && http.requests.empty(),
              "an unconfigured build opens no browser and starts no loopback listener");
    }

    {
        testing::FakeHttpTransport http;
        testing::FakeVault vault;
        testing::FakeClock clock;
        testing::FakeBrowser browser;
        testing::FakeCallbackListener listener;
        testing::FakeRandomSource random{std::vector<std::uint8_t>(32, 9)};
        OAuthConfig config = Config();
        config.clientSecret.clear();
        OAuthSession session{http, clock, vault, config};
        LoginService login{session, browser, listener, random, 1000};
        const LoginResult result = login.SignIn();
        Check(result.status == LoginStatus::NotConfigured,
              "a build without the installed-app secret reports an unconfigured build");
        Check(browser.urls.empty() && listener.listens == 0,
              "a build without the secret opens no browser and starts no loopback listener");
    }

    {
        testing::FakeHttpTransport http;
        testing::FakeVault vault;
        testing::FakeClock clock;
        testing::FakeBrowser browser;
        testing::FakeCallbackListener listener;
        testing::FakeRandomSource random{std::vector<std::uint8_t>(32, 9)};
        http.Enqueue({302,
                      {{"Location", "https://accounts.google.com/v3/signin/identifier"}},
                      ""});
        OAuthSession session{http, clock, vault, Config()};
        LoginService login{session, browser, listener, random, 0};
        const LoginResult result = login.SignIn();
        Check(result.status == LoginStatus::Failed &&
                  result.message == "the sign-in callback timed out",
              "an expired callback wait reports a timeout");
    }

    if (failures)
        std::cerr << failures << " sync login check(s) failed\n";
    else
        std::cout << "PASS: verified the PKCE sign-in orchestration\n";
    return failures ? 1 : 0;
}
