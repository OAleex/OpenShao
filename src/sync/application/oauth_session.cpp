#include "oauth_session.h"
#include "mods/json.h"
#include "sync/domain/url.h"
#include <cctype>
#include <chrono>
#include <cstdint>
#include <exception>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace openshao::sync {
namespace {

constexpr std::string_view kHttps = "https://";

bool SafeHttpsUrl(std::string_view url) {
    return url.starts_with(kHttps) && url.find_first_of("\r\n") == std::string_view::npos;
}

bool Fail(OAuthFailure& failure, OAuthError error, std::string message, int status = 0) {
    failure.error = error;
    failure.status = status;
    failure.message = std::move(message);
    return false;
}

void Reset(OAuthFailure& failure) { failure = {}; }

std::string StringMember(const mods::Json& object, const char* key) {
    if (!object.Has(key)) return {};
    const auto* text = std::get_if<std::string>(&object.At(key).value);
    return text ? *text : std::string{};
}

std::int64_t NumberMember(const mods::Json& object, const char* key) {
    if (!object.Has(key)) return 0;
    const auto* number = std::get_if<std::int64_t>(&object.At(key).value);
    return number ? *number : 0;
}

bool ParseTokenBody(const std::string& body, mods::Json& root) {
    try {
        root = mods::Json::Parse(body);
    } catch (const std::exception&) {
        return false;
    }
    return std::holds_alternative<mods::Json::Object>(root.value);
}

std::string TokenErrorMessage(const mods::Json& root) {
    const std::string error = StringMember(root, "error");
    if (error.empty()) return "token endpoint refused the request";
    // The keys are the only user-supplied part, so name them instead of the OAuth code.
    if (error == "invalid_client" || error == "unauthorized_client")
        return "Google rejected the API keys";
    if (error == "redirect_uri_mismatch") return "the OAuth client does not allow this redirect URI";
    // Only the fixed error code is surfaced; descriptions may echo request data.
    return "token endpoint error: " + error;
}

std::string Header(const HttpResponse& response, std::string_view name) {
    for (const auto& header : response.headers) {
        if (header.name.size() != name.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < name.size() && same; ++i)
            same = std::tolower(static_cast<unsigned char>(header.name[i])) ==
                   std::tolower(static_cast<unsigned char>(name[i]));
        if (same) return header.value;
    }
    return {};
}

}  // namespace

const char* ToString(OAuthError error) {
    switch (error) {
        case OAuthError::None: return "none";
        case OAuthError::Configuration: return "configuration";
        case OAuthError::Transport: return "transport";
        case OAuthError::HttpStatus: return "http_status";
        case OAuthError::InvalidResponse: return "invalid_response";
        case OAuthError::InvalidGrant: return "invalid_grant";
        case OAuthError::Reauthorization: return "reauthorization";
    }
    return "transport";
}

const char* ToString(CallbackError error) {
    switch (error) {
        case CallbackError::None: return "none";
        case CallbackError::InvalidEncoding: return "invalid_encoding";
        case CallbackError::MissingState: return "missing_state";
        case CallbackError::StateMismatch: return "state_mismatch";
        case CallbackError::DuplicateParameter: return "duplicate_parameter";
        case CallbackError::ProviderError: return "provider_error";
        case CallbackError::MissingCode: return "missing_code";
    }
    return "invalid_encoding";
}

bool ParseAuthorizationCallback(std::string_view query, std::string_view expectedState,
                                AuthorizationCallback& callback, CallbackError& error) {
    callback = {};
    error = CallbackError::None;

    std::vector<std::pair<std::string, std::string>> pairs;
    if (!ParseQuery(query, pairs)) {
        error = CallbackError::InvalidEncoding;
        return false;
    }

    std::string state;
    std::size_t stateCount = 0, codeCount = 0;
    bool hasError = false;
    for (const auto& [key, value] : pairs) {
        if (key == "state") {
            ++stateCount;
            state = value;
        } else if (key == "code") {
            ++codeCount;
            callback.code = value;
        } else if (key == "error") {
            hasError = true;
            callback.error = value;
        } else if (key == "error_description") {
            callback.errorDescription = value;
        }
    }

    if (stateCount == 0) {
        error = CallbackError::MissingState;
        return false;
    }
    if (stateCount > 1 || codeCount > 1) {
        error = CallbackError::DuplicateParameter;
        return false;
    }
    if (state != expectedState) {
        error = CallbackError::StateMismatch;
        return false;
    }
    if (hasError) {
        error = CallbackError::ProviderError;
        return false;
    }
    if (callback.code.empty()) {
        error = CallbackError::MissingCode;
        return false;
    }
    return true;
}

OAuthSession::OAuthSession(HttpTransport& http, Clock& clock, Vault& vault, OAuthConfig config)
    : http_(http), clock_(clock), vault_(vault), config_(std::move(config)) {}

bool OAuthSession::Configured() const {
    return !config_.clientId.empty() && !config_.clientSecret.empty() &&
           SafeHttpsUrl(config_.authEndpoint) && SafeHttpsUrl(config_.tokenEndpoint);
}

std::string OAuthSession::AuthorizationUrl(std::string_view state, std::string_view challenge,
                                           std::string_view redirectUri) const {
    std::string url = config_.authEndpoint;
    url += '?';
    url += "response_type=code";
    url += "&client_id=" + FormEncode(config_.clientId);
    url += "&redirect_uri=" + FormEncode(redirectUri);
    url += "&scope=" + FormEncode(config_.scope);
    url += "&state=" + FormEncode(state);
    url += "&code_challenge=" + FormEncode(challenge);
    url += "&code_challenge_method=S256";
    url += "&access_type=offline";
    return url;
}

bool OAuthSession::CheckAuthorization(const std::string& url, std::string& error) {
    error.clear();
    HttpRequest request;
    request.method = "GET";
    request.url = url;
    request.followRedirects = false;
    HttpResponse response;
    try {
        response = http_.Send(request);
    } catch (const std::exception&) {
        error = "the network request failed";
        return false;
    }
    if (response.status >= 300 && response.status < 400) {
        // Google answers bad keys or scopes with an error page instead of the consent page.
        const std::string location = Header(response, "Location");
        if (location.find("oauth/error") != std::string::npos ||
            location.find("authError=") != std::string::npos) {
            error = "Google rejected the API keys";
            return false;
        }
        return true;
    }
    if (response.status >= 400) {
        error = "Google refused the sign-in request";
        return false;
    }
    return true;
}

bool OAuthSession::ExchangeCode(std::string_view code, std::string_view verifier,
                                std::string_view redirectUri, OAuthFailure& failure) {
    Reset(failure);
    if (config_.clientId.empty() || config_.clientSecret.empty() ||
        !SafeHttpsUrl(config_.tokenEndpoint))
        return Fail(failure, OAuthError::Configuration, "sign-in is not configured");
    if (code.empty() || verifier.empty() || redirectUri.empty())
        return Fail(failure, OAuthError::Configuration, "sign-in response is incomplete");

    std::string form = "grant_type=authorization_code";
    form += "&code=" + FormEncode(code);
    form += "&code_verifier=" + FormEncode(verifier);
    form += "&client_id=" + FormEncode(config_.clientId);
    form += "&client_secret=" + FormEncode(config_.clientSecret);
    form += "&redirect_uri=" + FormEncode(redirectUri);
    return TokenRequest(form, failure);
}

bool OAuthSession::Refresh(OAuthFailure& failure) {
    Reset(failure);
    if (config_.clientId.empty() || config_.clientSecret.empty() ||
        !SafeHttpsUrl(config_.tokenEndpoint))
        return Fail(failure, OAuthError::Configuration, "sign-in is not configured");
    if (tokens_.refreshToken.empty())
        return Fail(failure, OAuthError::Reauthorization, "sign in again");

    std::string form = "grant_type=refresh_token";
    form += "&refresh_token=" + FormEncode(tokens_.refreshToken);
    form += "&client_id=" + FormEncode(config_.clientId);
    form += "&client_secret=" + FormEncode(config_.clientSecret);
    return TokenRequest(form, failure);
}

bool OAuthSession::RestoreRefreshToken(OAuthFailure& failure) {
    Reset(failure);
    std::string token, error;
    if (!vault_.Load(token, error) || token.empty()) {
        tokens_ = {};
        return Fail(failure, OAuthError::Reauthorization, "signed out");
    }
    tokens_ = {};
    tokens_.refreshToken = std::move(token);
    return true;
}

bool OAuthSession::AuthorizedSend(const HttpRequest& request, HttpResponse& response,
                                  OAuthFailure& failure) {
    Reset(failure);
    if (!SafeHttpsUrl(request.url))
        return Fail(failure, OAuthError::Configuration, "only HTTPS requests are supported");

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (tokens_.accessToken.empty() || Expiring()) {
            if (!Refresh(failure)) return false;
        }
        HttpRequest authorized = request;
        authorized.headers.push_back({"Authorization", "Bearer " + tokens_.accessToken});

        try {
            response = http_.Send(authorized);
        } catch (const std::exception&) {
            return Fail(failure, OAuthError::Transport, "network request failed");
        }

        if (response.status == 401 && attempt == 0) {
            tokens_.accessToken.clear();
            tokens_.expiresAtUnix = 0;
            if (!Refresh(failure)) return false;
            continue;
        }
        if (response.status == 401) {
            ClearCredentials();
            return Fail(failure, OAuthError::Reauthorization, "sign in again", 401);
        }
        if (response.status >= 400)
            return Fail(failure, OAuthError::HttpStatus, "the server refused the request",
                        response.status);
        return true;
    }
    return Fail(failure, OAuthError::Reauthorization, "sign in again");
}

bool OAuthSession::SignOut(std::string& error) {
    error.clear();
    // Revocation is best effort: a missing network must not keep local tokens.
    const std::string token = tokens_.refreshToken;
    tokens_ = {};
    const bool erased = vault_.Erase(error);
    if (!token.empty() && SafeHttpsUrl(config_.revokeEndpoint)) {
        HttpRequest request;
        request.method = "POST";
        request.url = config_.revokeEndpoint;
        request.headers.push_back({"Content-Type", "application/x-www-form-urlencoded"});
        request.body = "token=" + FormEncode(token);
        try {
            http_.Send(request);
        } catch (const std::exception&) {
            // The local session is already gone; the server token expires on its own.
        }
    }
    return erased;
}

bool OAuthSession::Expiring() const {
    if (tokens_.expiresAtUnix <= 0) return false;
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                         clock_.Now().time_since_epoch())
                         .count();
    return tokens_.expiresAtUnix - kExpirySkewSeconds <= now;
}

void OAuthSession::ClearCredentials() {
    tokens_ = {};
    std::string ignored;
    vault_.Erase(ignored);
}

bool OAuthSession::TokenRequest(const std::string& form, OAuthFailure& failure) {
    HttpRequest request;
    request.method = "POST";
    request.url = config_.tokenEndpoint;
    request.headers.push_back({"Content-Type", "application/x-www-form-urlencoded"});
    request.headers.push_back({"Accept", "application/json"});
    request.body = form;

    HttpResponse response;
    try {
        response = http_.Send(request);
    } catch (const std::exception&) {
        return Fail(failure, OAuthError::Transport, "network request failed");
    }

    mods::Json root;
    const bool parsed = ParseTokenBody(response.body, root);
    const std::string previousRefresh = tokens_.refreshToken;

    if (parsed) {
        const std::string error = StringMember(root, "error");
        if (error == "invalid_grant") {
            ClearCredentials();
            return Fail(failure, OAuthError::InvalidGrant, "sign in again",
                        response.status);
        }
        if (!error.empty())
            return Fail(failure, OAuthError::HttpStatus, TokenErrorMessage(root), response.status);
    }

    if (response.status != 200)
        return Fail(failure, OAuthError::HttpStatus, "token endpoint returned an error",
                    response.status);
    if (!parsed)
        return Fail(failure, OAuthError::InvalidResponse, "invalid sign-in response");

    return ApplyTokenResponse(response.body, previousRefresh, failure);
}

bool OAuthSession::ApplyTokenResponse(const std::string& body,
                                      const std::string& previousRefreshToken,
                                      OAuthFailure& failure) {
    mods::Json root;
    if (!ParseTokenBody(body, root))
        return Fail(failure, OAuthError::InvalidResponse, "invalid sign-in response");

    const std::string access = StringMember(root, "access_token");
    if (access.empty())
        return Fail(failure, OAuthError::InvalidResponse, "the sign-in response has no access token");

    const std::int64_t expiresIn = NumberMember(root, "expires_in");
    const std::string refresh = StringMember(root, "refresh_token");
    const std::string scope = StringMember(root, "scope");

    OAuthTokens updated = tokens_;
    updated.accessToken = access;
    updated.expiresAtUnix =
        expiresIn > 0
            ? std::chrono::duration_cast<std::chrono::seconds>(
                  clock_.Now().time_since_epoch())
                      .count() +
                  expiresIn
            : 0;
    if (!refresh.empty())
        updated.refreshToken = refresh;
    else
        updated.refreshToken = previousRefreshToken;
    if (!scope.empty()) updated.scope = scope;

    if (!updated.refreshToken.empty() && updated.refreshToken != tokens_.refreshToken) {
        std::string error;
        if (!vault_.Save(updated.refreshToken, error)) {
            // Keep the token in memory so the session still works until it closes.
            updated.accessToken = access;
        }
    }
    tokens_ = std::move(updated);
    failure = {};
    return true;
}

}  // namespace openshao::sync
