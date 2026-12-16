#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace openshao::sync {

// Google OAuth desktop client. The scope stays limited to the app data folder.
struct OAuthConfig {
    std::string clientId;
    // Installed-app secret: public by design, supplied at build time, never in source.
    std::string clientSecret;
    std::string authEndpoint = "https://accounts.google.com/o/oauth2/v2/auth";
    std::string tokenEndpoint = "https://oauth2.googleapis.com/token";
    std::string revokeEndpoint = "https://oauth2.googleapis.com/revoke";
    std::string scope = "https://www.googleapis.com/auth/drive.appdata";
};

struct OAuthTokens {
    std::string accessToken;   // Memory only; never persisted.
    std::string refreshToken;  // Persisted in the OS vault.
    std::string scope;
    std::int64_t expiresAtUnix = 0;  // Absolute UTC seconds.
};

enum class OAuthError {
    None,
    Configuration,
    Transport,
    HttpStatus,
    InvalidResponse,
    InvalidGrant,     // Refresh token revoked or expired.
    Reauthorization,  // The user must sign in again.
};

struct OAuthFailure {
    OAuthError error = OAuthError::None;
    int status = 0;
    std::string message;  // Never contains a code, token or header value.

    explicit operator bool() const { return error != OAuthError::None; }
};

const char* ToString(OAuthError error);

}  // namespace openshao::sync
