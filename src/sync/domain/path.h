#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace openshao::sync {

// Archive layout: "manifest.json" at the root and saves under "files/".
inline constexpr std::string_view kManifestEntry = "manifest.json";
inline constexpr std::string_view kFilesPrefix = "files/";

// Maps a save-relative path to its archive entry name. The save path must be
// valid for files::SafeRelative; returns an empty string otherwise.
std::string BundleEntry(std::string_view savePath);

// Maps an archive entry back to a save-relative path. Rejects the manifest,
// unknown prefixes and unsafe names.
bool SavePath(std::string_view entry, std::string& savePath);

enum class PathIssue { None, Unsafe, Duplicate, CaseDuplicate };

struct PathCheck {
    PathIssue issue = PathIssue::None;
    std::string first;
    std::string second;

    explicit operator bool() const { return issue != PathIssue::None; }
};

// Rejects unsafe paths, duplicates and case-folded duplicates, because the
// Windows save folder is case-insensitive.
PathCheck ValidateSavePaths(const std::vector<std::string>& savePaths);

// Archive entry names sorted by byte value; the manifest sorts last.
std::vector<std::string> SortedBundleEntries(const std::vector<std::string>& savePaths);

}  // namespace openshao::sync
