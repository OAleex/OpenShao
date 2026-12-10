#pragma once
#include "sync/ports/oauth_client.h"

namespace openshao::sync {

// Google desktop credentials supplied at build time; the secret stays out of source.
OAuthConfig DefaultOAuthConfig();

}  // namespace openshao::sync
