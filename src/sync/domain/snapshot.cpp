#include "snapshot.h"
#include "checksum.h"
#include <algorithm>
#include <cstddef>
#include <string>

namespace openshao::sync {

std::string FilesDigest(const std::vector<SaveEntry>& files) {
    std::vector<SaveEntry> sorted = files;
    std::sort(sorted.begin(), sorted.end(),
              [](const SaveEntry& left, const SaveEntry& right) { return left.path < right.path; });
    std::string canonical;
    for (const SaveEntry& file : sorted) {
        canonical += file.path;
        canonical.push_back('\0');
        canonical += std::to_string(file.size);
        canonical.push_back('\0');
        canonical += file.sha256;
        canonical.push_back('\n');
    }
    return Digest(canonical);
}

bool SameFiles(std::vector<SaveEntry> left, std::vector<SaveEntry> right) {
    const auto byPath = [](const SaveEntry& a, const SaveEntry& b) { return a.path < b.path; };
    std::sort(left.begin(), left.end(), byPath);
    std::sort(right.begin(), right.end(), byPath);
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (left[i].path != right[i].path || left[i].size != right[i].size ||
            left[i].sha256 != right[i].sha256)
            return false;
    }
    return true;
}

bool IsSortedByPath(const std::vector<SaveEntry>& files) {
    return std::is_sorted(files.begin(), files.end(),
                          [](const SaveEntry& a, const SaveEntry& b) { return a.path < b.path; });
}

}  // namespace openshao::sync
