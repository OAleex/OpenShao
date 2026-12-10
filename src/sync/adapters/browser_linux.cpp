#include "browser.h"
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace openshao::sync {
namespace {

bool OnPath(const char* program) {
    const char* path = std::getenv("PATH");
    if (!path) return false;
    const std::string entries(path);
    std::size_t at = 0;
    while (at <= entries.size()) {
        const std::size_t end = entries.find(':', at);
        const std::string folder =
            entries.substr(at, end == std::string::npos ? std::string::npos : end - at);
        if (!folder.empty()) {
            const std::string candidate = folder + "/" + program;
            if (access(candidate.c_str(), X_OK) == 0) return true;
        }
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return false;
}

class XdgBrowser final : public Browser {
public:
    bool Open(std::string_view url, std::string& error) override {
        error.clear();
        if (!ValidBrowserUrl(url)) {
            error = "the sign-in address is not a valid HTTPS URL";
            return false;
        }
        if (!OnPath("xdg-open")) {
            error = "no system browser launcher is available";
            return false;
        }
        const std::string address(url);
        const pid_t child = fork();
        if (child == 0) {
            // A grandchild launches the browser so the launcher leaves no zombie.
            if (fork() == 0) {
                setsid();
                execlp("xdg-open", "xdg-open", address.c_str(), static_cast<char*>(nullptr));
                _exit(127);
            }
            _exit(0);
        }
        if (child < 0) {
            error = "cannot start the system browser";
            return false;
        }
        waitpid(child, nullptr, 0);
        return true;
    }
};

}  // namespace

std::unique_ptr<Browser> MakeBrowser() { return std::make_unique<XdgBrowser>(); }

}  // namespace openshao::sync
