#include "oauth_config.h"

#ifndef OPENSHAO_GOOGLE_CLIENT_ID
#define OPENSHAO_GOOGLE_CLIENT_ID ""
#endif
#ifndef OPENSHAO_GOOGLE_CLIENT_SECRET
#define OPENSHAO_GOOGLE_CLIENT_SECRET ""
#endif

namespace openshao::sync {

OAuthConfig DefaultOAuthConfig() {
    OAuthConfig config;
    config.clientId = OPENSHAO_GOOGLE_CLIENT_ID;
    config.clientSecret = OPENSHAO_GOOGLE_CLIENT_SECRET;
    return config;
}

}  // namespace openshao::sync
