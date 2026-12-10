#pragma once
#include "sync/domain/types.h"
#include <cstdint>
#include <string>
#include <string_view>

namespace openshao::sync {

// One Drive object in the app data folder, with the metadata the sync needs.
struct RemoteFile {
    std::string id;
    std::string name;
    std::string version;       // Drive head revision, used to order writes.
    std::string modifiedTime;  // RFC 3339 from Drive; informational only.
    std::uint64_t size = 0;
    std::string snapshotId;
    std::string checksum;
    std::string deviceId;
};

// Fields written to the Drive object's appProperties.
struct DriveMetadata {
    std::string name;
    std::string kind;  // "manifest" or "snapshot".
    std::string logicalId;
    std::string snapshotId;
    std::string deviceId;
    std::string checksum;
    int schemaVersion = kSchemaVersion;
};

struct DriveFailure {
    SyncErrorCode code = SyncErrorCode::None;
    int status = 0;       // HTTP status, 0 for transport and protocol errors.
    std::string message;  // Never contains a token, file id or header value.

    explicit operator bool() const { return code != SyncErrorCode::None; }
};

// Owns Drive appDataFolder access. Snapshots are immutable; the manifest is the
// single mutable head, replaced only when the caller's version is still current.
class DriveGateway {
public:
    virtual ~DriveGateway() = default;

    // Returns true without a failure when the manifest is absent; out stays empty.
    virtual bool FindManifest(std::string_view logicalId, RemoteFile& out,
                              DriveFailure& failure) = 0;

    // Finds the immutable snapshot for a manifest's snapshot id.
    virtual bool FindSnapshot(std::string_view logicalId, std::string_view snapshotId,
                              RemoteFile& out, DriveFailure& failure) = 0;

    virtual bool Download(std::string_view fileId, std::string& bytes,
                          DriveFailure& failure) = 0;

    // Creates an immutable snapshot. Never replaces an existing object.
    virtual bool CreateSnapshot(const DriveMetadata& metadata, std::string_view bytes,
                                RemoteFile& out, DriveFailure& failure) = 0;

    // Creates the manifest when current.id is empty. Otherwise updates it only
    // when current.version is still the head revision. reports Conflict.
    virtual bool WriteManifest(const RemoteFile& current, const DriveMetadata& metadata,
                               std::string_view bytes, RemoteFile& out,
                               DriveFailure& failure) = 0;
};

}  // namespace openshao::sync
