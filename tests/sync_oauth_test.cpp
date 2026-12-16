#include "support/fake_ports.h"
#include "sync/application/oauth_session.h"
#include "sync/domain/url.h"
#include <chrono>
#include <iostream>
#include <string>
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
using testing::FakeClock;
using testing::FakeHttpTransport;
using testing::FakeVault;

OAuthConfig Config() {
    OAuthConfig config;
    config.clientId = "client-123.apps.googleusercontent.com";
    config.clientSecret = "secret-123";
    return config;
}

std::string VaultToken(FakeVault& vault) {
    std::string token, error;
    return vault.Load(token, error) ? token : std::string{};
}

bool Contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

bool NonSensitive(const std::string& message) {
    return !Contains(message, "access-") && !Contains(message, "refresh-") &&
           !Contains(message, "code=") && !Contains(message, "Bearer");
}

struct Harness {
    FakeHttpTransport http;
    FakeClock clock;
    FakeVault vault;
    OAuthSession session;

    explicit Harness(OAuthConfig config = Config())
        : clock(std::chrono::system_clock::time_point(std::chrono::seconds(1000))),
          session(http, clock, vault, std::move(config)) {}

    bool SignIn() {
        http.Enqueue({200,
                      {},
                      R"({"access_token":"access-1","refresh_token":"refresh-1",)"
                      R"("expires_in":3600,"scope":"drive.appdata","token_type":"Bearer"})"});
        OAuthFailure failure;
        return session.ExchangeCode("code-1", "verifier-1",
                                    "http://127.0.0.1:5555/oauth2/callback", failure);
    }
};

}  // namespace

int main() {
    {
        Harness h;
        const std::string url =
            h.session.AuthorizationUrl("state-1", "challenge-1",
                                       "http://127.0.0.1:5555/oauth2/callback");
        Check(url.starts_with("https://accounts.google.com/o/oauth2/v2/auth?"),
              "the authorization URL uses Google's endpoint");
        Check(Contains(url, "response_type=code") && Contains(url, "access_type=offline"),
              "the authorization URL requests a code and an offline grant");
        Check(Contains(url, "client_id=client-123.apps.googleusercontent.com"),
              "the client ID is passed through");
        Check(Contains(url,
                       "redirect_uri=http%3A%2F%2F127.0.0.1%3A5555%2Foauth2%2Fcallback"),
              "the loopback redirect URI is encoded");
        Check(Contains(url,
                       "scope=https%3A%2F%2Fwww.googleapis.com%2Fauth%2Fdrive.appdata"),
              "the scope is limited to the app data folder");
        Check(Contains(url, "code_challenge=challenge-1") &&
                  Contains(url, "code_challenge_method=S256") &&
                  Contains(url, "state=state-1"),
              "the PKCE challenge and state are present");
    }

    {
        AuthorizationCallback callback;
        CallbackError error = CallbackError::None;
        Check(ParseAuthorizationCallback("code=4%2Fabc&state=state-1", "state-1", callback, error) &&
                  callback.code == "4/abc" && error == CallbackError::None,
              "a valid callback decodes the authorization code");
        Check(!ParseAuthorizationCallback("code=abc&state=other", "state-1", callback, error) &&
                  error == CallbackError::StateMismatch,
              "a different state is rejected");
        Check(!ParseAuthorizationCallback("code=abc", "state-1", callback, error) &&
                  error == CallbackError::MissingState,
              "a callback without state is rejected");
        Check(!ParseAuthorizationCallback("code=abc&state=state-1&state=state-1", "state-1",
                                          callback, error) &&
                  error == CallbackError::DuplicateParameter,
              "a repeated state is rejected");
        Check(!ParseAuthorizationCallback("error=access_denied&state=state-1", "state-1", callback,
                                          error) &&
                  error == CallbackError::ProviderError && callback.error == "access_denied",
              "a provider error is reported");
        Check(!ParseAuthorizationCallback("state=state-1", "state-1", callback, error) &&
                  error == CallbackError::MissingCode,
              "a callback without a code is rejected");
        Check(!ParseAuthorizationCallback("code=abc&state=%zz", "state-1", callback, error) &&
                  error == CallbackError::InvalidEncoding,
              "a malformed escape is rejected");
    }

    {
        Harness h;
        OAuthFailure failure;
        Check(h.SignIn() && !failure,
              "the authorization code exchange succeeds");
        Check(h.session.tokens().accessToken == "access-1" &&
                  h.session.tokens().refreshToken == "refresh-1" &&
                  h.session.tokens().scope == "drive.appdata" &&
                  h.session.tokens().expiresAtUnix == 4600,
              "the token response is parsed");
        Check(h.http.requests.size() == 1 && h.http.requests[0].method == "POST" &&
                  h.http.requests[0].url == "https://oauth2.googleapis.com/token",
              "the token request posts to Google");
        const std::string& body = h.http.requests[0].body;
        Check(Contains(body, "grant_type=authorization_code") &&
                  Contains(body, "code=code-1") && Contains(body, "code_verifier=verifier-1") &&
                  Contains(body, "client_id=client-123.apps.googleusercontent.com") &&
                  Contains(body, "client_secret=secret-123") &&
                  Contains(body, "redirect_uri=http%3A%2F%2F127.0.0.1%3A5555%2Foauth2%2Fcallback"),
              "the token request carries the PKCE fields");
        bool formType = false;
        for (const auto& header : h.http.requests[0].headers)
            if (header.name == "Content-Type" &&
                header.value == "application/x-www-form-urlencoded")
                formType = true;
        Check(formType, "the token request is form encoded");
        Check(VaultToken(h.vault) == "refresh-1",
              "only the refresh token reaches the vault");
        Check(h.session.signed_in(), "the session reports a signed-in account");
    }

    {
        Harness h;
        Check(h.SignIn(), "the harness signs in");
        h.http.Enqueue({200,
                        {},
                        R"({"access_token":"access-2","refresh_token":"refresh-2",)"
                        R"("expires_in":1800})"});
        OAuthFailure failure;
        Check(h.session.Refresh(failure) && !failure,
              "the refresh token obtains a new access token");
        Check(Contains(h.http.requests.back().body, "grant_type=refresh_token") &&
                  Contains(h.http.requests.back().body, "refresh_token=refresh-1") &&
                  Contains(h.http.requests.back().body, "client_secret=secret-123"),
              "the refresh request carries the stored refresh token");
        Check(h.session.tokens().accessToken == "access-2" &&
                  h.session.tokens().refreshToken == "refresh-2" &&
                  h.session.tokens().expiresAtUnix == 2800,
              "the rotated tokens replace the previous session");
        Check(VaultToken(h.vault) == "refresh-2",
              "a rotated refresh token replaces the vault entry");
    }

    {
        Harness h;
        Check(h.SignIn(), "the harness signs in");
        h.http.Enqueue({400,
                        {},
                        R"({"error":"invalid_grant","error_description":"Token revoked"})"});
        OAuthFailure failure;
        Check(!h.session.Refresh(failure) && failure.error == OAuthError::InvalidGrant &&
                  failure.message == "sign in again",
              "invalid_grant asks for a new sign-in");
        Check(NonSensitive(failure.message), "the invalid_grant error is redacted");
        Check(!h.vault.stored() && !h.session.signed_in(),
              "invalid_grant removes the stored credential");
    }

    {
        Harness h;
        Check(h.SignIn(), "the harness signs in");
        h.http.Enqueue({401, {}, R"({"error":"invalid_client"})"});
        OAuthFailure failure;
        Check(!h.session.Refresh(failure) && failure.message == "Google rejected the API keys",
              "a rejected client is reported as rejected keys");
    }

    {
        Harness h;
        Check(h.SignIn(), "the harness signs in");
        h.http.Enqueue({401, {}, ""});
        h.http.Enqueue({200, {}, R"({"access_token":"access-2","expires_in":3600})"});
        h.http.Enqueue({200, {}, R"({"ok":true})"});
        OAuthFailure failure;
        HttpResponse response;
        Check(h.session.AuthorizedSend(
                  {"GET", "https://www.googleapis.com/drive/v3/files?spaces=appDataFolder",
                   {}, {}},
                  response, failure),
              "a 401 is retried after one refresh");
        Check(h.http.requests.size() == 4,
              "exactly one refresh and one retry are made");
        Check(h.http.requests[1].headers.back().value == "Bearer access-1" &&
                  h.http.requests[2].url == "https://oauth2.googleapis.com/token" &&
                  h.http.requests[3].headers.back().value == "Bearer access-2",
              "the retried request uses the refreshed access token");
        Check(response.status == 200 && response.body == R"({"ok":true})",
              "the retried response is returned");
    }

    {
        Harness h;
        Check(h.SignIn(), "the harness signs in");
        h.http.Enqueue({401, {}, ""});
        h.http.Enqueue({200, {}, R"({"access_token":"access-2","expires_in":3600})"});
        h.http.Enqueue({401, {}, ""});
        OAuthFailure failure;
        HttpResponse response;
        Check(!h.session.AuthorizedSend(
                  {"GET", "https://www.googleapis.com/drive/v3/files", {}, {}},
                  response, failure) &&
                  failure.error == OAuthError::Reauthorization,
              "a second 401 asks for sign-in");
        Check(!h.vault.stored() && !h.session.signed_in(),
              "a second 401 clear the credential");
    }

    {
        Harness h;
        Check(h.SignIn(), "the harness signs in");
        h.clock.Advance(std::chrono::seconds(3300));
        h.http.Enqueue({200, {}, R"({"access_token":"access-3","expires_in":3600})"});
        h.http.Enqueue({200, {}, R"({"ok":true})"});
        OAuthFailure failure;
        HttpResponse response;
        Check(h.session.AuthorizedSend(
                  {"GET", "https://www.googleapis.com/drive/v3/files", {}, {}},
                  response, failure),
              "an almost-expired access token is refreshed first");
        Check(h.http.requests.size() == 3 &&
                  h.http.requests[1].url == "https://oauth2.googleapis.com/token" &&
                  h.http.requests[2].headers.back().value == "Bearer access-3",
              "the refresh happens before the drive request");
    }

    {
        Harness h;
        std::string error;
        Check(h.vault.Save("refresh-restored", error), "the vault holds a refresh token");
        OAuthFailure failure;
        Check(h.session.RestoreRefreshToken(failure) && h.http.requests.empty() &&
                  h.session.signed_in() &&
                  h.session.tokens().refreshToken == "refresh-restored",
              "a stored refresh token restores the session without a request");
    }

    {
        Harness h;
        OAuthFailure failure;
        Check(!h.session.ExchangeCode("code-1", "verifier-1",
                                      "http://127.0.0.1:5555/oauth2/callback", failure) &&
                  failure.error == OAuthError::Transport &&
                  failure.message == "network request failed" &&
                  NonSensitive(failure.message),
              "a transport failure is redacted");
    }

    {
        Harness h;
        Check(h.SignIn(), "the harness signs in");
        h.http.Enqueue({200, {}, "{}"});
        std::string error;
        Check(h.session.SignOut(error) && error.empty() && !h.vault.stored() &&
                  !h.session.signed_in(),
              "sign out erases the credential");
        Check(h.http.requests.size() == 2 && h.http.requests.back().method == "POST" &&
                  h.http.requests.back().url == Config().revokeEndpoint &&
                  Contains(h.http.requests.back().body, "token=refresh-1"),
              "sign out asks Google to revoke the refresh token");
    }

    {
        Harness h;
        Check(h.SignIn(), "the harness signs in");
        std::string error;
        // No queued response: the transport throws, but the local session must still close.
        Check(h.session.SignOut(error) && error.empty() && !h.vault.stored() &&
                  !h.session.signed_in(),
              "a failed revocation still erases the local credential");
    }

    {
        OAuthConfig config = Config();
        config.tokenEndpoint = "http://oauth2.googleapis.com/token";
        Harness h(config);
        OAuthFailure failure;
        Check(!h.session.ExchangeCode("code-1", "verifier-1",
                                      "http://127.0.0.1:5555/oauth2/callback", failure) &&
                  failure.error == OAuthError::Configuration,
              "a non-HTTPS token endpoint is refused");
    }

    if (failures)
        std::cerr << failures << " sync OAuth check(s) failed\n";
    else
        std::cout << "PASS: verified PKCE authorization, callback validation, token exchange, "
                     "refresh and redaction\n";
    return failures ? 1 : 0;
}
