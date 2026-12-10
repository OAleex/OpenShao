#pragma once
#include "sync/ports/vault.h"
#include <memory>

namespace openshao::sync {

// Returns the OS credential store for the refresh token. When the platform
// store is unavailable, its operations fail and the caller keeps the token in
// memory for the session only.
std::unique_ptr<Vault> MakeVault();

}  // namespace openshao::sync
