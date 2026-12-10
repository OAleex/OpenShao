#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openshao::sync {

// Bump only for breaking manifest changes; readers ignore unknown fields.
inline constexpr int kSchemaVersion = 1;
inline constexpr std::string_view kLogicalId = "openshao-saves-v1";

struct SaveEntry {
    std::string path;  // POSIX path relative to the save root.
    std::uint64_t size = 0;
    std::string sha256;  // "sha256:<hex>"
};

// Raw save bytes carried between the save store and a snapshot.
struct SaveData {
    std::string path;
    std::string bytes;
};

struct SnapshotManifest {
    int schemaVersion = kSchemaVersion;
    std::string logicalId{kLogicalId};
    std::string snapshotId;    // Validated by ids.h.
    std::string parentSnapshotId;
    std::string deviceId;      // Canonical UUID v4; validated by ids.h.
    std::string updatedAt;     // RFC 3339 UTC.
    std::string checksum;      // "sha256:<hex>" of the bundle bytes.
    std::uint64_t bundleSize = 0;
    std::vector<SaveEntry> files;
};

enum class SyncStatus { SignedOut, Authorizing, Idle, Syncing, Success, Conflict, Offline, Busy, Error };

// The player's explicit choice when both sides changed.
enum class ConflictChoice { KeepLocal, KeepRemote, KeepBoth };

enum class SyncErrorCode { None, Offline, Unauthorized, Forbidden, Conflict, CorruptRemote, Busy, DiskFull, Io, Protocol, Cancelled, Unknown };

struct SyncError {
    SyncErrorCode code = SyncErrorCode::None;
    std::string message;
    explicit operator bool() const { return code != SyncErrorCode::None; }
};

struct SyncState {
    int schemaVersion = kSchemaVersion;
    std::string deviceId;
    std::string logicalId{kLogicalId};
    std::string baseRemoteVersion;
    std::string baseSnapshotId;
    std::string lastLocalHash;
    std::string lastRemoteChecksum;
    std::string lastSuccessUtc;
    std::string lastResult;
};

struct SyncResult {
    SyncStatus status = SyncStatus::Idle;
    SyncError error;
    std::uint64_t bytes = 0;
    std::size_t files = 0;
};

const char* ToString(SyncStatus status);
const char* ToString(SyncErrorCode code);

}  // namespace openshao::sync
