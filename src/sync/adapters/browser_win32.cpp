#include "browser.h"
#include <string>

#define NOMINMAX
#include <windows.h>

namespace openshao::sync {
namespace {

class ShellBrowser final : public Browser {
public:
    bool Open(std::string_view url, std::string& error) override {
        error.clear();
        if (!ValidBrowserUrl(url)) {
            error = "the sign-in address is not a valid HTTPS URL";
            return false;
        }
        const std::wstring wide(url.begin(), url.end());
        const auto result =
            ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32) {
            error = "cannot open the system browser";
            return false;
        }
        return true;
    }
};

}  // namespace

std::unique_ptr<Browser> MakeBrowser() { return std::make_unique<ShellBrowser>(); }

}  // namespace openshao::sync
