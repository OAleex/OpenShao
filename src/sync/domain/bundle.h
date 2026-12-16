#pragma once
#include "sync/domain/types.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openshao::sync {

// Bounds checked before allocation when reading remote bundles.
inline constexpr std::size_t kMaxBundleEntries = 512;
inline constexpr std::uint64_t kMaxBundleEntryBytes = 64ull << 20;
inline constexpr std::uint64_t kMaxBundleTotalBytes = 256ull << 20;

enum class BundleError {
    None,
    EmptyManifest,
    TooManyEntries,
    EntryTooLarge,
    TotalTooLarge,
    UnsafePath,
    DuplicatePath,
    MissingManifest,
    UnexpectedEntry,
    EncryptedEntry,
    SymlinkEntry,
    CorruptArchive,
};

// Historical name kept for callers that build a bundle directly.
using BundleFile = SaveData;

struct BundleResult {
    BundleError error = BundleError::None;
    std::string detail;

    explicit operator bool() const { return error != BundleError::None; }
};

const char* ToString(BundleError error);

// Deterministic archive: fixed 1980-01-01 timestamps, fixed compression and
// entries sorted by name. The manifest must be the inner manifest text.
bool WriteBundle(const std::string& manifestText, const std::vector<BundleFile>& files,
                 std::string& bundle, BundleResult& result);

// Rejects unsafe paths, duplicates, directories, encrypted entries and links.
bool ReadBundle(std::string_view bundle, std::string& manifestText,
                std::vector<BundleFile>& files, BundleResult& result);

}  // namespace openshao::sync
