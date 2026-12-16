#include "credential_vault.h"
#include <string>
#include <string_view>

#define NOMINMAX
#include <windows.h>
#include <wincred.h>

namespace openshao::sync {
namespace {

constexpr wchar_t kTarget[] = L"OpenShao/Sync/GoogleDriveRefreshToken";
constexpr wchar_t kUser[] = L"OpenShao";
constexpr std::size_t kMaxTokenBytes = 8 * 1024;

class WinCredVault final : public Vault {
public:
    bool Load(std::string& refreshToken, std::string& error) override {
        refreshToken.clear();
        error.clear();
        PCREDENTIALW credential = nullptr;
        if (!CredReadW(kTarget, CRED_TYPE_GENERIC, 0, &credential)) {
            error = GetLastError() == ERROR_NOT_FOUND ? "no stored sign-in"
                                                      : "cannot read the stored sign-in";
            return false;
        }
        refreshToken.assign(reinterpret_cast<const char*>(credential->CredentialBlob),
                            credential->CredentialBlobSize);
        CredFree(credential);
        return true;
    }

    bool Save(std::string_view refreshToken, std::string& error) override {
        error.clear();
        if (refreshToken.empty() || refreshToken.size() > kMaxTokenBytes) {
            error = "the sign-in token is not storable";
            return false;
        }
        CREDENTIALW credential{};
        credential.Type = CRED_TYPE_GENERIC;
        credential.TargetName = const_cast<LPWSTR>(kTarget);
        credential.UserName = const_cast<LPWSTR>(kUser);
        credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
        credential.CredentialBlobSize = static_cast<DWORD>(refreshToken.size());
        credential.CredentialBlob =
            reinterpret_cast<LPBYTE>(const_cast<char*>(refreshToken.data()));
        if (!CredWriteW(&credential, 0)) {
            error = "cannot save the sign-in to Windows Credential Manager";
            return false;
        }
        return true;
    }

    bool Erase(std::string& error) override {
        error.clear();
        if (CredDeleteW(kTarget, CRED_TYPE_GENERIC, 0)) return true;
        if (GetLastError() == ERROR_NOT_FOUND) return true;
        error = "cannot remove the saved sign-in";
        return false;
    }
};

}  // namespace

std::unique_ptr<Vault> MakeVault() { return std::make_unique<WinCredVault>(); }

}  // namespace openshao::sync
