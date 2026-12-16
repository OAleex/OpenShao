#include "bundle.h"
#include "sync/domain/path.h"
#include <algorithm>
#include <cstring>
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include <miniz.h>

namespace openshao::sync {
namespace {

constexpr std::uint32_t kSymlinkMode = 0120000;
constexpr std::uint32_t kFileTypeMask = 0170000;
constexpr std::uint16_t kFixedDosTime = 0;
constexpr std::uint16_t kFixedDosDate = 0x21;  // 1980-01-01
constexpr mz_uint kCompressionLevel = 6;

std::uint16_t Read16(std::string_view bytes, std::size_t at) {
    return static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[at]) |
                                      (static_cast<unsigned>(static_cast<unsigned char>(bytes[at + 1])) << 8));
}

std::uint32_t Read32(std::string_view bytes, std::size_t at) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at])) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 1])) << 8) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 2])) << 16) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 3])) << 24);
}

bool Fail(BundleResult& result, BundleError error, std::string detail = {}) {
    result.error = error;
    result.detail = std::move(detail);
    return false;
}

// miniz stamps the local time and defers sizes to data descriptors, so the
// central directory is walked to patch both header copies.
bool NormalizeTimestamps(std::string& bundle) {
    const std::string_view bytes = bundle;
    if (bytes.size() < 22) return false;
    std::size_t eocd = std::string::npos;
    for (std::size_t pos = bytes.size() - 22 + 1; pos-- > 0;) {
        if (std::memcmp(bytes.data() + pos, "PK\x05\x06", 4) != 0) continue;
        if (pos + 22 + Read16(bytes, pos + 20) == bytes.size()) {
            eocd = pos;
            break;
        }
    }
    if (eocd == std::string::npos) return false;
    const std::uint16_t count = Read16(bytes, eocd + 10);
    const std::uint32_t centralOffset = Read32(bytes, eocd + 16);
    if (count == 0xFFFF || centralOffset == 0xFFFFFFFFu) return false;

    std::size_t at = centralOffset;
    for (std::uint16_t i = 0; i < count; ++i) {
        if (at + 46 > bytes.size() || std::memcmp(bytes.data() + at, "PK\x01\x02", 4) != 0)
            return false;
        const std::uint32_t local = Read32(bytes, at + 42);
        if (local + 14 > bytes.size() ||
            std::memcmp(bytes.data() + local, "PK\x03\x04", 4) != 0)
            return false;
        const std::size_t next = at + 46 + Read16(bytes, at + 28) + Read16(bytes, at + 30) +
                                 Read16(bytes, at + 32);
        if (next > bytes.size()) return false;
        bundle[at + 12] = static_cast<char>(kFixedDosTime & 0xFF);
        bundle[at + 13] = static_cast<char>(kFixedDosTime >> 8);
        bundle[at + 14] = static_cast<char>(kFixedDosDate & 0xFF);
        bundle[at + 15] = static_cast<char>(kFixedDosDate >> 8);
        bundle[local + 10] = static_cast<char>(kFixedDosTime & 0xFF);
        bundle[local + 11] = static_cast<char>(kFixedDosTime >> 8);
        bundle[local + 12] = static_cast<char>(kFixedDosDate & 0xFF);
        bundle[local + 13] = static_cast<char>(kFixedDosDate >> 8);
        at = next;
    }
    return true;
}

bool Extract(mz_zip_archive& zip, mz_uint index, std::size_t size, std::string& out) {
    out.resize(size);
    return mz_zip_reader_extract_to_mem(&zip, index, out.data(), size, 0) != MZ_FALSE;
}

}  // namespace

const char* ToString(BundleError error) {
    switch (error) {
        case BundleError::None: return "none";
        case BundleError::EmptyManifest: return "empty_manifest";
        case BundleError::TooManyEntries: return "too_many_entries";
        case BundleError::EntryTooLarge: return "entry_too_large";
        case BundleError::TotalTooLarge: return "total_too_large";
        case BundleError::UnsafePath: return "unsafe_path";
        case BundleError::DuplicatePath: return "duplicate_path";
        case BundleError::MissingManifest: return "missing_manifest";
        case BundleError::UnexpectedEntry: return "unexpected_entry";
        case BundleError::EncryptedEntry: return "encrypted_entry";
        case BundleError::SymlinkEntry: return "symlink_entry";
        case BundleError::CorruptArchive: return "corrupt_archive";
    }
    return "corrupt_archive";
}

bool WriteBundle(const std::string& manifestText, const std::vector<BundleFile>& files,
                 std::string& bundle, BundleResult& result) {
    result = {};
    bundle.clear();
    if (manifestText.empty()) return Fail(result, BundleError::EmptyManifest);
    if (files.size() + 1 > kMaxBundleEntries)
        return Fail(result, BundleError::TooManyEntries, std::to_string(files.size() + 1));
    if (manifestText.size() > kMaxBundleEntryBytes)
        return Fail(result, BundleError::EntryTooLarge, kManifestEntry.data());

    std::vector<std::string> paths;
    paths.reserve(files.size());
    std::uint64_t total = manifestText.size();
    for (const auto& file : files) {
        if (file.bytes.size() > kMaxBundleEntryBytes)
            return Fail(result, BundleError::EntryTooLarge, file.path);
        total += file.bytes.size();
        if (total > kMaxBundleTotalBytes) return Fail(result, BundleError::TotalTooLarge);
        paths.push_back(file.path);
    }
    const PathCheck check = ValidateSavePaths(paths);
    if (check) {
        const BundleError error =
            check.issue == PathIssue::Unsafe ? BundleError::UnsafePath : BundleError::DuplicatePath;
        return Fail(result, error, check.second.empty() ? check.first : check.first + " " + check.second);
    }

    std::vector<const BundleFile*> sorted;
    sorted.reserve(files.size());
    for (const auto& file : files) sorted.push_back(&file);
    std::sort(sorted.begin(), sorted.end(), [](const BundleFile* a, const BundleFile* b) {
        return BundleEntry(a->path) < BundleEntry(b->path);
    });

    mz_zip_archive zip{};
    if (!mz_zip_writer_init_heap(&zip, 0, 0)) return Fail(result, BundleError::CorruptArchive);
    struct End {
        mz_zip_archive* archive;
        ~End() { mz_zip_writer_end(archive); }
    } end{&zip};

    if (!mz_zip_writer_add_mem_ex_v2(&zip, kManifestEntry.data(), manifestText.data(),
                                     manifestText.size(), nullptr, 0, kCompressionLevel, 0, 0,
                                     nullptr, nullptr, 0, nullptr, 0))
        return Fail(result, BundleError::CorruptArchive);

    for (const BundleFile* file : sorted) {
        const std::string entry = BundleEntry(file->path);
        if (entry.empty()) return Fail(result, BundleError::UnsafePath, file->path);
        if (!mz_zip_writer_add_mem_ex_v2(&zip, entry.c_str(), file->bytes.data(), file->bytes.size(),
                                         nullptr, 0, kCompressionLevel, 0, 0, nullptr, nullptr, 0,
                                         nullptr, 0))
            return Fail(result, BundleError::CorruptArchive, file->path);
    }

    void* buffer = nullptr;
    std::size_t size = 0;
    if (!mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size) || !buffer)
        return Fail(result, BundleError::CorruptArchive);
    bundle.assign(static_cast<const char*>(buffer), size);
    mz_free(buffer);
    if (!NormalizeTimestamps(bundle)) return Fail(result, BundleError::CorruptArchive);
    return true;
}

bool ReadBundle(std::string_view bundle, std::string& manifestText,
                std::vector<BundleFile>& files, BundleResult& result) {
    result = {};
    manifestText.clear();
    files.clear();
    if (bundle.empty()) return Fail(result, BundleError::CorruptArchive);

    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, bundle.data(), bundle.size(), 0))
        return Fail(result, BundleError::CorruptArchive);
    struct End {
        mz_zip_archive* archive;
        ~End() { mz_zip_reader_end(archive); }
    } end{&zip};

    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    if (count == 0) return Fail(result, BundleError::CorruptArchive);
    if (count > kMaxBundleEntries) return Fail(result, BundleError::TooManyEntries, std::to_string(count));

    bool sawManifest = false;
    std::uint64_t total = 0;
    std::vector<std::string> paths;
    for (mz_uint index = 0; index < count; ++index) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&zip, index, &stat))
            return Fail(result, BundleError::CorruptArchive);
        if (stat.m_is_directory) return Fail(result, BundleError::UnexpectedEntry, stat.m_filename);
        if (stat.m_is_encrypted) return Fail(result, BundleError::EncryptedEntry, stat.m_filename);
        if (((stat.m_external_attr >> 16) & kFileTypeMask) == kSymlinkMode)
            return Fail(result, BundleError::SymlinkEntry, stat.m_filename);
        if (stat.m_uncomp_size > kMaxBundleEntryBytes)
            return Fail(result, BundleError::EntryTooLarge, stat.m_filename);
        total += stat.m_uncomp_size;
        if (total > kMaxBundleTotalBytes) return Fail(result, BundleError::TotalTooLarge);

        const std::string name = stat.m_filename;
        if (name == kManifestEntry) {
            if (sawManifest) return Fail(result, BundleError::DuplicatePath, name);
            sawManifest = true;
            if (!Extract(zip, index, static_cast<std::size_t>(stat.m_uncomp_size), manifestText))
                return Fail(result, BundleError::CorruptArchive, name);
            continue;
        }
        BundleFile file;
        if (!SavePath(name, file.path))
            return Fail(result, BundleError::UnexpectedEntry, name);
        if (!Extract(zip, index, static_cast<std::size_t>(stat.m_uncomp_size), file.bytes))
            return Fail(result, BundleError::CorruptArchive, name);
        paths.push_back(file.path);
        files.push_back(std::move(file));
    }
    if (!sawManifest) return Fail(result, BundleError::MissingManifest);

    const PathCheck check = ValidateSavePaths(paths);
    if (check) {
        const BundleError error =
            check.issue == PathIssue::Unsafe ? BundleError::UnsafePath : BundleError::DuplicatePath;
        return Fail(result, error,
                    check.second.empty() ? check.first : check.first + " " + check.second);
    }
    std::sort(files.begin(), files.end(),
              [](const BundleFile& a, const BundleFile& b) { return a.path < b.path; });
    return true;
}

}  // namespace openshao::sync
