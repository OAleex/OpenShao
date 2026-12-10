#include "sync/ports/browser.h"

namespace openshao::sync {

bool ValidBrowserUrl(std::string_view url) {
    if (!url.starts_with("https://")) return false;
    for (const char c : url)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) return false;
    return true;
}

}  // namespace openshao::sync
