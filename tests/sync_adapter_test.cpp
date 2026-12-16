#include "file_ops.h"
#include "sync/domain/manifest_json.h"
#include "sync/adapters/state.h"
#include "sync/domain/manifest.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

using namespace openshao::sync;

SnapshotManifest Fixture() {
    SnapshotManifest manifest;
    manifest.snapshotId = "AAECAwQFBgcICQoLDA0ODw";
    manifest.parentSnapshotId = "EREREREREREREREREREREQ";
    manifest.deviceId = "00010203-0405-4607-8809-0a0b0c0d0e0f";
    manifest.updatedAt = "2026-12-06T12:00:00Z";
    manifest.checksum =
        "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    manifest.bundleSize = 704;
    manifest.files.push_back({"E/UDATA/4d570029/slot/save.dat", 10,
                              "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"});
    manifest.files.push_back({"openshao-save-page-01.bin", 4,
                              "sha256:9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08"});
    return manifest;
}

bool SameManifest(const SnapshotManifest& a, const SnapshotManifest& b) {
    if (a.schemaVersion != b.schemaVersion || a.logicalId != b.logicalId ||
        a.snapshotId != b.snapshotId || a.parentSnapshotId != b.parentSnapshotId ||
        a.deviceId != b.deviceId || a.updatedAt != b.updatedAt || a.checksum != b.checksum ||
        a.bundleSize != b.bundleSize || a.files.size() != b.files.size())
        return false;
    for (std::size_t i = 0; i < a.files.size(); ++i) {
        if (a.files[i].path != b.files[i].path || a.files[i].size != b.files[i].size ||
            a.files[i].sha256 != b.files[i].sha256)
            return false;
    }
    return true;
}

}  // namespace

int main() {
    const SnapshotManifest manifest = Fixture();

    SnapshotManifest parsed;
    ManifestResult result;
    Check(ParseManifest(SerializeManifest(manifest, true), parsed, result) &&
              SameManifest(manifest, parsed),
          "the outer manifest round-trips through JSON");
    Check(ParseManifest(SerializeManifest(manifest, false), parsed, result) &&
              parsed.checksum.empty() && parsed.bundleSize == 0,
          "the inner manifest parses without bundle fields");

    const std::string withUnknown =
        "{\"extra\":{\"a\":1}," + SerializeManifest(manifest, true).substr(1);
    Check(ParseManifest(withUnknown, parsed, result), "unknown fields are ignored");

    Check(!ParseManifest("not json", parsed, result) &&
              result.error == ManifestError::InvalidJson,
          "invalid JSON is rejected");
    Check(!ParseManifest("[]", parsed, result) &&
              result.error == ManifestError::NotAnObject,
          "a non-object manifest is rejected");
    Check(!ParseManifest("{\"schemaVersion\":2,\"logicalId\":\"openshao-saves-v1\"}", parsed,
                         result) &&
              result.error == ManifestError::UnsupportedSchema,
          "a different schema version is rejected");
    Check(!ParseManifest("{\"schemaVersion\":1,\"logicalId\":\"other\"}", parsed, result) &&
              result.error == ManifestError::WrongLogicalId,
          "a different logical ID is rejected");
    Check(!ParseManifest("{\"schemaVersion\":1,\"logicalId\":\"openshao-saves-v1\"}", parsed,
                         result) &&
              result.error == ManifestError::MissingField && result.field == "snapshotId",
          "a missing field is reported by name");
    Check(!ParseManifest(
              "{\"schemaVersion\":1,\"logicalId\":\"openshao-saves-v1\",\"snapshotId\":"
              "\"AAECAwQFBgcICQoLDA0ODw\",\"deviceId\":\"BAD\",\"updatedAt\":"
              "\"2026-12-06T12:00:00Z\",\"files\":[]}",
              parsed, result) &&
              result.error == ManifestError::InvalidDeviceId,
          "an invalid device ID is rejected");
    Check(!ParseManifest(
              "{\"schemaVersion\":1,\"logicalId\":\"openshao-saves-v1\",\"snapshotId\":"
              "\"AAECAwQFBgcICQoLDA0ODw\",\"deviceId\":"
              "\"00010203-0405-4607-8809-0a0b0c0d0e0f\",\"updatedAt\":"
              "\"2026-13-06T12:00:00Z\",\"files\":[]}",
              parsed, result) &&
              result.error == ManifestError::InvalidTime,
          "an invalid time is rejected");
    Check(!ParseManifest(
              "{\"schemaVersion\":1,\"logicalId\":\"openshao-saves-v1\",\"snapshotId\":"
              "\"AAECAwQFBgcICQoLDA0ODw\",\"deviceId\":"
              "\"00010203-0405-4607-8809-0a0b0c0d0e0f\",\"updatedAt\":"
              "\"2026-12-06T12:00:00Z\",\"files\":[{\"path\":\"../x\",\"size\":1,"
              "\"sha256\":\"sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9c"
              "b410ff61f20015ad\"}]}",
              parsed, result) &&
              result.error == ManifestError::InvalidPath,
          "an unsafe file path is rejected");

    SnapshotManifest duplicated = manifest;
    duplicated.files[1].path = "e/udata/4D570029/SLOT/SAVE.DAT";
    Check(!ParseManifest(SerializeManifest(duplicated, true), parsed, result) &&
              result.error == ManifestError::DuplicatePath,
          "case-folded duplicate files are rejected");

    duplicated = manifest;
    duplicated.files[0].size = 0;
    std::string negative = SerializeManifest(duplicated, true);
    const std::string needle = "\"size\":0";
    const std::size_t at = negative.find(needle);
    Check(at != std::string::npos, "the fixture contains a size field");
    negative.replace(at, needle.size(), "\"size\":-1");
    Check(!ParseManifest(negative, parsed, result) &&
              result.error == ManifestError::NegativeSize,
          "a negative size is rejected");

    SyncState state;
    state.deviceId = manifest.deviceId;
    state.baseRemoteVersion = "42";
    state.baseSnapshotId = manifest.snapshotId;
    state.lastLocalHash = manifest.checksum;
    state.lastRemoteChecksum = manifest.checksum;
    state.lastSuccessUtc = "2026-12-06T12:00:00Z";
    state.lastResult = "success";
    SyncState stateParsed;
    StateResult stateResult;
    Check(ParseState(SerializeState(state), stateParsed, stateResult) &&
              stateParsed.deviceId == state.deviceId &&
              stateParsed.baseRemoteVersion == "42" &&
              stateParsed.baseSnapshotId == state.baseSnapshotId &&
              stateParsed.lastLocalHash == state.lastLocalHash &&
              stateParsed.lastRemoteChecksum == state.lastRemoteChecksum &&
              stateParsed.lastSuccessUtc == state.lastSuccessUtc &&
              stateParsed.lastResult == state.lastResult,
          "the sync state round-trips");
    Check(!ParseState("{}", stateParsed, stateResult) &&
              stateResult.error == StateError::MissingField,
          "a state without a schema version is rejected");

    const fs::path root = fs::temp_directory_path() /
                          ("openshao-sync-adapter-" + std::to_string(
                              std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path statePath = root / "sync-state.json";
    Check(SaveStateFile(statePath, state, stateResult) && fs::exists(statePath),
          "the state file writes with its parent directory");
    SyncState loaded;
    Check(LoadStateFile(statePath, loaded, stateResult) && loaded.deviceId == state.deviceId &&
              loaded.baseSnapshotId == state.baseSnapshotId,
          "the state file loads");
    std::ofstream(statePath, std::ios::binary | std::ios::trunc) << "corrupt";
    Check(!LoadStateFile(statePath, loaded, stateResult) &&
              stateResult.error == StateError::InvalidJson,
          "a corrupt state file is reported");
    Check(!LoadStateFile(root / "missing.json", loaded, stateResult) &&
              stateResult.error == StateError::Io,
          "a missing state file is reported");
    fs::remove_all(root);

    if (failures)
        std::cerr << failures << " sync adapter check(s) failed\n";
    else
        std::cout << "PASS: verified manifest JSON parsing and sync state persistence\n";
    return failures ? 1 : 0;
}
