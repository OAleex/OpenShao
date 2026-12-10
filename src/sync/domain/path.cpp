#include "path.h"
#include "file_ops.h"
#include <algorithm>
#include <cctype>

namespace openshao::sync {
namespace {

std::string Fold(std::string_view value) {
    std::string out(value);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

}  // namespace

std::string BundleEntry(std::string_view savePath) {
    if (!files::SafeRelative(savePath)) return {};
    return std::string(kFilesPrefix) + std::string(savePath);
}

bool SavePath(std::string_view entry, std::string& savePath) {
    savePath.clear();
    if (entry == kManifestEntry) return false;
    if (entry.size() <= kFilesPrefix.size()) return false;
    if (entry.compare(0, kFilesPrefix.size(), kFilesPrefix) != 0) return false;
    const std::string_view relative = entry.substr(kFilesPrefix.size());
    if (!files::SafeRelative(relative)) return false;
    savePath.assign(relative);
    return true;
}

PathCheck ValidateSavePaths(const std::vector<std::string>& savePaths) {
    PathCheck result;
    for (std::size_t i = 0; i < savePaths.size(); ++i) {
        if (!files::SafeRelative(savePaths[i])) {
            result.issue = PathIssue::Unsafe;
            result.first = savePaths[i];
            return result;
        }
        const std::string folded = Fold(savePaths[i]);
        for (std::size_t j = 0; j < i; ++j) {
            if (savePaths[j] == savePaths[i]) {
                result.issue = PathIssue::Duplicate;
                result.first = savePaths[j];
                result.second = savePaths[i];
                return result;
            }
            if (Fold(savePaths[j]) == folded) {
                result.issue = PathIssue::CaseDuplicate;
                result.first = savePaths[j];
                result.second = savePaths[i];
                return result;
            }
        }
    }
    return result;
}

std::vector<std::string> SortedBundleEntries(const std::vector<std::string>& savePaths) {
    std::vector<std::string> entries;
    entries.reserve(savePaths.size() + 1);
    entries.emplace_back(kManifestEntry);
    for (const auto& save : savePaths) {
        const std::string entry = BundleEntry(save);
        if (!entry.empty()) entries.push_back(entry);
    }
    std::sort(entries.begin(), entries.end());
    return entries;
}

}  // namespace openshao::sync
