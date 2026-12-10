#include "sync/domain/bundle.h"
#include "sync/domain/checksum.h"
#include "sync/domain/manifest.h"
#include <iostream>
#include <string>
#include <utility>
#include <vector>
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include <miniz.h>

namespace {

int failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

std::string RawArchive(const std::vector<std::pair<std::string, std::string>>& entries) {
    mz_zip_archive zip{};
    if (!mz_zip_writer_init_heap(&zip, 0, 0)) return {};
    for (const auto& entry : entries) {
        if (!mz_zip_writer_add_mem(&zip, entry.first.c_str(), entry.second.data(),
                                   entry.second.size(), MZ_BEST_SPEED)) {
            mz_zip_writer_end(&zip);
            return {};
        }
    }
    void* buffer = nullptr;
    std::size_t size = 0;
    std::string out;
    if (mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size) && buffer)
        out.assign(static_cast<const char*>(buffer), size);
    if (buffer) mz_free(buffer);
    mz_zip_writer_end(&zip);
    return out;
}

}  // namespace

int main() {
    using namespace openshao::sync;

    SnapshotManifest manifest;
    manifest.snapshotId = "AAECAwQFBgcICQoLDA0ODw";
    manifest.deviceId = "00010203-0405-4607-8809-0a0b0c0d0e0f";
    manifest.updatedAt = "2026-12-06T12:00:00Z";
    manifest.files.push_back({"E/UDATA/4d570029/slot/save.dat", 10,
                              "sha256:0000000000000000000000000000000000000000000000000000000000000000"});
    const std::string inner = SerializeManifest(manifest, false);
    const std::string outer = SerializeManifest(manifest, true);
    Check(inner.find("\"checksum\"") == std::string::npos &&
              inner.find("\"bundleSize\"") == std::string::npos,
          "the inner manifest omits the bundle checksum fields");
    Check(outer.find("\"checksum\"") != std::string::npos &&
              outer.find("\"bundleSize\"") != std::string::npos,
          "the outer manifest carries the bundle checksum fields");
    Check(SerializeManifest(manifest, false) == inner, "manifest serialization is stable");
    Check(inner.find(" ") == std::string::npos, "the canonical manifest has no whitespace");

    std::vector<BundleFile> files{
        {"openshao-save-page-01.bin", "page"},
        {"E/UDATA/4d570029/slot/save.dat", "save-bytes"},
    };
    std::string first;
    std::string second;
    BundleResult result;
    Check(WriteBundle(inner, files, first, result), "the bundle writes");
    Check(WriteBundle(inner, files, second, result), "the bundle writes twice");
    Check(first == second, "the same inputs produce identical bundle bytes");
    Check(first.size() > 14 && first[10] == 0 && first[11] == 0 && first[12] == 0x21 &&
              first[13] == 0,
          "local headers carry the fixed 1980-01-01 timestamp");
    // Golden fixture: bump only with a recorded archive-format change.
    Check(Digest(first) ==
              "sha256:f111cd06c6afe1864d379fe3bbad12ae044927bb8a5fd7b4dfc8a676b4580729",
          "the fixture bundle matches the golden digest");

    std::string readManifest;
    std::vector<BundleFile> readFiles;
    Check(ReadBundle(first, readManifest, readFiles, result), "the bundle reads");
    Check(readManifest == inner, "the inner manifest round-trips");
    Check(readFiles.size() == 2 && readFiles[0].path == "E/UDATA/4d570029/slot/save.dat" &&
              readFiles[0].bytes == "save-bytes" && readFiles[1].bytes == "page",
          "saves round-trip in path order");

    std::vector<BundleFile> unsafe{{"../escape", "x"}};
    Check(!WriteBundle(inner, unsafe, first, result) && result.error == BundleError::UnsafePath,
          "an unsafe save path is rejected when writing");
    std::vector<BundleFile> folded{{"a/save.dat", "1"}, {"A/SAVE.DAT", "2"}};
    Check(!WriteBundle(inner, folded, first, result) && result.error == BundleError::DuplicatePath,
          "a case-folded duplicate is rejected when writing");
    std::vector<BundleFile> many(static_cast<std::size_t>(kMaxBundleEntries), {"a/save.dat", ""});
    for (std::size_t i = 0; i < many.size(); ++i) many[i].path = "a/" + std::to_string(i) + ".bin";
    Check(!WriteBundle(inner, many, first, result) && result.error == BundleError::TooManyEntries,
          "too many entries are rejected when writing");

    const std::string hostile = RawArchive({{"manifest.json", "{}"}, {"evil.txt", "x"}});
    Check(!ReadBundle(hostile, readManifest, readFiles, result) &&
              result.error == BundleError::UnexpectedEntry,
          "an entry outside files/ is rejected when reading");
    const std::string noManifest = RawArchive({{"files/save.dat", "x"}});
    Check(!ReadBundle(noManifest, readManifest, readFiles, result) &&
              result.error == BundleError::MissingManifest,
          "a bundle without a manifest is rejected");
    const std::string traversal = RawArchive({{"manifest.json", "{}"}, {"files/../escape", "x"}});
    Check(!ReadBundle(traversal, readManifest, readFiles, result),
          "a traversal entry is rejected when reading");
    const std::string directory = RawArchive({{"manifest.json", "{}"}, {"files/dir/", ""}});
    Check(!ReadBundle(directory, readManifest, readFiles, result) &&
              result.error == BundleError::UnexpectedEntry,
          "a directory entry is rejected when reading");
    const std::string tooLarge =
        RawArchive({{"manifest.json", "{}"}, {"files/huge.bin", std::string(kMaxBundleEntryBytes + 1, 'x')}});
    Check(!ReadBundle(tooLarge, readManifest, readFiles, result) &&
              result.error == BundleError::EntryTooLarge,
          "an oversized declared entry is rejected before extraction");

    if (failures)
        std::cerr << failures << " sync bundle check(s) failed\n";
    else
        std::cout << "PASS: verified canonical manifest, deterministic bundle, limits and extraction rules\n";
    return failures ? 1 : 0;
}
