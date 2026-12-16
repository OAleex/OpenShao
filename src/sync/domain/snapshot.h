#pragma once
#include "types.h"
#include <string>
#include <vector>

namespace openshao::sync {

// Stable digest of a file list, independent of JSON key order. Used as the
// sync-state local hash so a change is detected without trusting timestamps.
std::string FilesDigest(const std::vector<SaveEntry>& files);

// True when both lists describe the same paths, sizes and digests.
bool SameFiles(std::vector<SaveEntry> left, std::vector<SaveEntry> right);

bool IsSortedByPath(const std::vector<SaveEntry>& files);

}  // namespace openshao::sync
