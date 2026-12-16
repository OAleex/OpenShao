#pragma once
#include "sync/ports/http_transport.h"
#include "sync/ports/oauth_client.h"

namespace openshao::sync {

// Adds the bearer token and handles one refresh retry. Implemented by
// OAuthSession; fakes let the Drive client be tested without Google.
class AuthTransport {
public:
    virtual ~AuthTransport() = default;
    virtual bool AuthorizedSend(const HttpRequest& request, HttpResponse& response,
                                OAuthFailure& failure) = 0;
};

}  // namespace openshao::sync
