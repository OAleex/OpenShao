#pragma once
#include "sync/domain/clock.h"
#include "sync/ports/auth_transport.h"
#include "sync/ports/http_transport.h"
#include "sync/ports/oauth_client.h"
#include "sync/ports/vault.h"
#include <cstdint>
#include <string>
#include <string_view>

namespace openshao::sync {

struct AuthorizationCallback {
    std::string code;
    std::string error;
    std::string errorDescription;
};

enum class CallbackError {
    None,
    InvalidEncoding,
    MissingState,
    StateMismatch,
    DuplicateParameter,
    ProviderError,
    MissingCode,
};

const char* ToString(CallbackError error);

// Validates the loopback redirect query against the state sent to Google.
bool ParseAuthorizationCallback(std::string_view query, std::string_view expectedState,
                                AuthorizationCallback& callback, CallbackError& error);

// Owns the in-memory access token and the vault-backed refresh token.
class OAuthSession : public AuthTransport {
public:
    static constexpr std::int64_t kExpirySkewSeconds = 300;

    OAuthSession(HttpTransport& http, Clock& clock, Vault& vault, OAuthConfig config);

    // False when the build has no client id or a required endpoint is unsafe.
    bool Configured() const;

    // The system browser opens this URL for the signed-out flow.
    std::string AuthorizationUrl(std::string_view state, std::string_view challenge,
                                 std::string_view redirectUri) const;

    // Rejects keys Google would refuse before the browser opens, so a typo
    // stops the flow instead of waiting for a callback that never arrives.
    bool CheckAuthorization(const std::string& url, std::string& error);

    bool ExchangeCode(std::string_view code, std::string_view verifier,
                      std::string_view redirectUri, OAuthFailure& failure);

    // Uses the stored refresh token. A rotated refresh token replaces the vault entry.
    bool Refresh(OAuthFailure& failure);

    // Loads a refresh token from the vault without contacting Google.
    bool RestoreRefreshToken(OAuthFailure& failure);

    // Adds the bearer token, refreshing near expiry or once after a 401.
    bool AuthorizedSend(const HttpRequest& request, HttpResponse& response,
                        OAuthFailure& failure) override;

    bool SignOut(std::string& error);

    const OAuthTokens& tokens() const { return tokens_; }
    bool signed_in() const {
        return !tokens_.accessToken.empty() || !tokens_.refreshToken.empty();
    }

private:
    bool TokenRequest(const std::string& form, OAuthFailure& failure);
    bool ApplyTokenResponse(const std::string& body, const std::string& previousRefreshToken,
                            OAuthFailure& failure);
    bool Expiring() const;
    void ClearCredentials();

    HttpTransport& http_;
    Clock& clock_;
    Vault& vault_;
    OAuthConfig config_;
    OAuthTokens tokens_;
};

}  // namespace openshao::sync
