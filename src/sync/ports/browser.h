#pragma once
#include <string>
#include <string_view>

namespace openshao::sync {

// Opens the system browser for the OAuth consent page. Never embeds a web view.
class Browser {
public:
    virtual ~Browser() = default;
    // Returns false when no browser can be opened; the caller falls back to
    // showing the URL for manual use.
    virtual bool Open(std::string_view url, std::string& error) = 0;
};

// True for an https URL without control characters.
bool ValidBrowserUrl(std::string_view url);

}  // namespace openshao::sync
