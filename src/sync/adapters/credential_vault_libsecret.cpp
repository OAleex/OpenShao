#include "credential_vault.h"
#include <dlfcn.h>
#include <memory>
#include <string>
#include <string_view>

namespace openshao::sync {
namespace {

// Mirrored libsecret ABI; the project does not take a development dependency.
struct GError {
    unsigned int domain;
    int code;
    char* message;
};

struct SecretSchemaAttribute {
    const char* name;
    int type;
};

struct SecretSchema {
    const char* name;
    int flags;
    SecretSchemaAttribute attributes[32];
    // libsecret reads `reserved` to tell a static schema from a referenced one.
    int reserved;
    void* reserved1;
    void* reserved2;
    void* reserved3;
    void* reserved4;
    void* reserved5;
    void* reserved6;
    void* reserved7;
};

constexpr int kAttributeString = 0;

// 64-bit libsecret appends a private tail after the 32 attributes.
static_assert(sizeof(SecretSchema) == 0x250, "mirror the libsecret SecretSchema ABI");

const SecretSchema kSchema{
    "openshao.sync",
    0,
    {{"application", kAttributeString}, {"type", kAttributeString}},
    0,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

class LibSecret {
public:
    LibSecret() {
        library_ = dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
        if (!library_) return;
        store_ = reinterpret_cast<decltype(store_)>(dlsym(library_, "secret_password_store_sync"));
        lookup_ = reinterpret_cast<decltype(lookup_)>(dlsym(library_, "secret_password_lookup_sync"));
        clear_ = reinterpret_cast<decltype(clear_)>(dlsym(library_, "secret_password_clear_sync"));
        passwordFree_ =
            reinterpret_cast<decltype(passwordFree_)>(dlsym(library_, "secret_password_free"));
        errorFree_ = reinterpret_cast<decltype(errorFree_)>(dlsym(library_, "g_error_free"));
    }

    ~LibSecret() {
        if (library_) dlclose(library_);
    }

    LibSecret(const LibSecret&) = delete;
    LibSecret& operator=(const LibSecret&) = delete;

    bool available() const {
        return store_ && lookup_ && clear_ && passwordFree_ && errorFree_;
    }

    bool Store(const std::string& token) const {
        GError* error = nullptr;
        const std::string copy = token;
        const int ok =
            store_(&kSchema, "default", "OpenShao Google Drive sign-in", copy.c_str(), nullptr,
                   &error, "application", "openshao", "type", "refresh-token",
                   static_cast<const char*>(nullptr));
        if (error) errorFree_(error);
        return ok != 0;
    }

    bool Lookup(std::string& token) const {
        GError* error = nullptr;
        char* password =
            lookup_(&kSchema, nullptr, &error, "application", "openshao", "type", "refresh-token",
                    static_cast<const char*>(nullptr));
        if (error) errorFree_(error);
        if (!password) return false;
        token.assign(password);
        passwordFree_(password);
        return true;
    }

    bool Clear() const {
        GError* error = nullptr;
        const int ok = clear_(&kSchema, nullptr, &error, "application", "openshao", "type",
                              "refresh-token", static_cast<const char*>(nullptr));
        if (error) errorFree_(error);
        return ok != 0;
    }

private:
    using StoreFn = int (*)(const SecretSchema*, const char*, const char*, const char*, void*,
                            GError**, ...);
    using LookupFn = char* (*)(const SecretSchema*, void*, GError**, ...);
    using ClearFn = int (*)(const SecretSchema*, void*, GError**, ...);
    using PasswordFreeFn = void (*)(char*);
    using ErrorFreeFn = void (*)(GError*);

    void* library_ = nullptr;
    StoreFn store_ = nullptr;
    LookupFn lookup_ = nullptr;
    ClearFn clear_ = nullptr;
    PasswordFreeFn passwordFree_ = nullptr;
    ErrorFreeFn errorFree_ = nullptr;
};

class SecretServiceVault final : public Vault {
public:
    bool Load(std::string& refreshToken, std::string& error) override {
        refreshToken.clear();
        error.clear();
        if (!secret_.available()) {
            error = "no Secret Service provider is available";
            return false;
        }
        if (!secret_.Lookup(refreshToken) || refreshToken.empty()) {
            refreshToken.clear();
            error = "no stored sign-in";
            return false;
        }
        return true;
    }

    bool Save(std::string_view refreshToken, std::string& error) override {
        error.clear();
        if (refreshToken.empty()) {
            error = "the sign-in token is not storable";
            return false;
        }
        if (!secret_.available()) {
            error = "persistent sign-in needs GNOME Keyring, KWallet or another Secret Service provider";
            return false;
        }
        if (!secret_.Store(std::string(refreshToken))) {
            error = "cannot save the sign-in to the Secret Service";
            return false;
        }
        return true;
    }

    bool Erase(std::string& error) override {
        error.clear();
        if (!secret_.available()) return true;
        if (!secret_.Clear()) {
            error = "cannot remove the saved sign-in";
            return false;
        }
        return true;
    }

private:
    LibSecret secret_;
};

}  // namespace

std::unique_ptr<Vault> MakeVault() { return std::make_unique<SecretServiceVault>(); }

}  // namespace openshao::sync
