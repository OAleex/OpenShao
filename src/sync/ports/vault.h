#pragma once
#include <string>
#include <string_view>

namespace openshao::sync {

// Stores only the refresh token; access tokens stay in memory.
class Vault {
public:
    virtual ~Vault() = default;
    // Returns false when no credential is stored or the vault is unavailable.
    virtual bool Load(std::string& refreshToken, std::string& error) = 0;
    virtual bool Save(std::string_view refreshToken, std::string& error) = 0;
    virtual bool Erase(std::string& error) = 0;
};

}  // namespace openshao::sync
