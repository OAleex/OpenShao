#include "sync_service.h"
#include "sync/domain/bundle.h"
#include "sync/domain/manifest_json.h"
#include "sync/domain/checksum.h"
#include "sync/domain/ids.h"
#include "sync/domain/manifest.h"
#include "sync/domain/snapshot.h"
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openshao::sync {
namespace {

SyncOutcome Failure(SyncStatus status, SyncErrorCode code, std::string message) {
    SyncOutcome outcome;
    outcome.status = status;
    outcome.error.code = code;
    outcome.error.message = std::move(message);
    return outcome;
}

SyncOutcome Noop() {
    SyncOutcome outcome;
    outcome.status = SyncStatus::Success;
    return outcome;
}

SyncOutcome CancelledOutcome() {
    SyncOutcome outcome;
    outcome.status = SyncStatus::Error;
    outcome.error.code = SyncErrorCode::Cancelled;
    outcome.error.message = "the sync was cancelled";
    return outcome;
}

SyncOutcome StaleManifest(std::string message) {
    SyncOutcome outcome;
    outcome.status = SyncStatus::Conflict;
    outcome.error.code = SyncErrorCode::Conflict;
    outcome.error.message = std::move(message);
    return outcome;
}

bool Contains(const std::vector<std::string>& values, std::string_view value) {
    return std::binary_search(values.begin(), values.end(), value);
}

struct RollbackEntry {
    std::string path;
    bool existed = false;
    std::string bytes;
};

}  // namespace

SyncOutcome SyncService::Pending(const RemoteTree& remote) {
    SyncOutcome outcome;
    outcome.status = SyncStatus::Conflict;
    outcome.error.message = "choose which saves to keep";
    outcome.remoteDeviceId = remote.manifest.deviceId;
    outcome.remoteUpdatedAt = remote.manifest.updatedAt;
    outcome.remoteSnapshotId = remote.manifest.snapshotId;
    return outcome;
}

bool SameManifest(const SnapshotManifest& left, const SnapshotManifest& right) {
    return left.schemaVersion == right.schemaVersion && left.logicalId == right.logicalId &&
           left.snapshotId == right.snapshotId &&
           left.parentSnapshotId == right.parentSnapshotId && left.deviceId == right.deviceId &&
           left.updatedAt == right.updatedAt && SameFiles(left.files, right.files);
}

SyncService::SyncService(SaveStore& store, DriveGateway& drive, Clock& clock, RandomSource& random,
                         SyncState& state)
    : store_(store), drive_(drive), clock_(clock), random_(random), state_(state) {}

bool SyncService::Enumerate(LocalTree& tree, SyncOutcome& outcome) {
    tree = {};
    std::string error;
    if (!store_.List(tree.paths, error)) {
        outcome = Failure(SyncStatus::Error, SyncErrorCode::Io, std::move(error));
        return false;
    }
    std::sort(tree.paths.begin(), tree.paths.end());
    if (std::adjacent_find(tree.paths.begin(), tree.paths.end()) != tree.paths.end()) {
        outcome = Failure(SyncStatus::Error, SyncErrorCode::Protocol,
                          "the save folder reported a duplicate path");
        return false;
    }
    for (const std::string& path : tree.paths) {
        if (Cancelled()) {
            outcome = CancelledOutcome();
            return false;
        }
        std::vector<std::uint8_t> raw;
        if (!store_.Read(path, raw, error)) {
            outcome = Failure(SyncStatus::Error, SyncErrorCode::Io, std::move(error));
            return false;
        }
        tree.payload.push_back({path, std::string(raw.begin(), raw.end())});
        const SaveData& data = tree.payload.back();
        tree.files.push_back({path, data.bytes.size(), Digest(data.bytes)});
    }
    return true;
}

bool SyncService::LoadRemote(const RemoteFile& object, RemoteTree& tree, SyncOutcome& outcome) {
    if (Cancelled()) {
        outcome = CancelledOutcome();
        return false;
    }
    std::string bytes;
    DriveFailure failure;
    if (!drive_.Download(object.id, bytes, failure)) {
        outcome = Failure(SyncStatus::Error, failure.code, std::move(failure.message));
        return false;
    }

    SnapshotManifest manifest;
    ManifestResult parsed;
    if (!ParseManifest(bytes, manifest, parsed)) {
        outcome = Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                          "the remote manifest is not valid");
        return false;
    }
    if (manifest.schemaVersion != kSchemaVersion) {
        outcome = Failure(SyncStatus::Error, SyncErrorCode::Protocol, "update OpenShao");
        return false;
    }
    if (manifest.logicalId != state_.logicalId) {
        outcome = Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                          "the remote manifest belongs to another save set");
        return false;
    }
    if (!object.snapshotId.empty() && object.snapshotId != manifest.snapshotId) {
        outcome = Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                          "the remote manifest does not match its snapshot");
        return false;
    }
    if (!object.checksum.empty() && object.checksum != manifest.checksum) {
        outcome = Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                          "the remote manifest checksum does not match");
        return false;
    }
    if (!IsDigest(manifest.checksum)) {
        outcome = Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                          "the remote manifest has no checksum");
        return false;
    }

    tree.object = object;
    tree.manifest = std::move(manifest);
    return true;
}

bool SyncService::ReadRemote(RemoteTree& tree, bool& present, SyncOutcome& outcome) {
    tree = {};
    present = false;
    RemoteFile object;
    DriveFailure failure;
    if (!drive_.FindManifest(state_.logicalId, object, failure)) {
        outcome = Failure(SyncStatus::Error, failure.code, std::move(failure.message));
        return false;
    }
    if (object.id.empty()) return true;
    present = true;
    return LoadRemote(object, tree, outcome);
}

SyncOutcome SyncService::Decide(const LocalTree& local, const RemoteTree& remote, bool present) {
    SyncOutcome outcome;
    const bool baseExists = !state_.baseSnapshotId.empty();
    const bool localChanged =
        baseExists ? FilesDigest(local.files) != state_.lastLocalHash : !local.files.empty();

    if (!present) {
        if (local.files.empty() && !baseExists) return Noop();
        return Push(local, nullptr, state_.baseSnapshotId);
    }
    if (!baseExists) {
        if (local.files.empty()) return Pull(remote, local.paths, outcome);
        return Pending(remote);
    }
    const bool remoteChanged = remote.manifest.snapshotId != state_.baseSnapshotId;
    if (!remoteChanged) {
        if (!localChanged) return Noop();
        return Push(local, &remote, remote.manifest.snapshotId);
    }
    if (!localChanged) return Pull(remote, local.paths, outcome);
    return Pending(remote);
}

SyncOutcome SyncService::Pull(const RemoteTree& remote, const std::vector<std::string>& localPaths,
                              SyncOutcome& outcome) {
    if (Cancelled()) {
        outcome = CancelledOutcome();
        return outcome;
    }
    RemoteFile snapshot;
    DriveFailure failure;
    if (!drive_.FindSnapshot(state_.logicalId, remote.manifest.snapshotId, snapshot, failure)) {
        return Failure(SyncStatus::Error, failure.code, std::move(failure.message));
    }
    if (Cancelled()) {
        outcome = CancelledOutcome();
        return outcome;
    }
    std::string bundle;
    if (!drive_.Download(snapshot.id, bundle, failure))
        return Failure(SyncStatus::Error, failure.code, std::move(failure.message));
    if (bundle.size() != remote.manifest.bundleSize)
        return Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                       "the remote bundle size does not match its manifest");
    if (!VerifyDigest(bundle, remote.manifest.checksum))
        return Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                       "the remote bundle checksum does not match its manifest");

    std::string innerText;
    std::vector<SaveData> files;
    BundleResult bundleResult;
    if (!ReadBundle(bundle, innerText, files, bundleResult))
        return Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                       std::string("the remote bundle is not valid: ") +
                           ToString(bundleResult.error));
    SnapshotManifest inner;
    ManifestResult parsed;
    if (!ParseManifest(innerText, inner, parsed) || !SameManifest(inner, remote.manifest))
        return Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                       "the bundle manifest does not match the remote manifest");
    if (files.size() != remote.manifest.files.size())
        return Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                       "the remote bundle file list does not match its manifest");
    for (const SaveData& file : files) {
        const auto found = std::find_if(
            remote.manifest.files.begin(), remote.manifest.files.end(),
            [&](const SaveEntry& entry) { return entry.path == file.path; });
        if (found == remote.manifest.files.end() || found->size != file.bytes.size() ||
            found->sha256 != Digest(file.bytes))
            return Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                           "a remote save does not match its manifest");
    }

    RemoteTree staged = remote;
    staged.files = std::move(files);
    if (!Apply(staged, localPaths, true, outcome)) return outcome;

    RecordSuccess(remote.manifest.files, remote.manifest.snapshotId, snapshot.version,
                  remote.manifest.checksum, "success");
    SyncOutcome done;
    done.status = SyncStatus::Success;
    done.action = SyncAction::Pull;
    done.bytes = bundle.size();
    done.files = remote.manifest.files.size();
    return done;
}

bool SyncService::Apply(const RemoteTree& remote, const std::vector<std::string>& localPaths,
                        bool removeExtras, SyncOutcome& outcome) {
    std::vector<std::string> incoming;
    incoming.reserve(remote.files.size());
    for (const SaveData& file : remote.files) incoming.push_back(file.path);
    std::sort(incoming.begin(), incoming.end());

    std::vector<std::string> affected = incoming;
    if (removeExtras) {
        for (const std::string& path : localPaths)
            if (!Contains(incoming, path)) affected.push_back(path);
        std::sort(affected.begin(), affected.end());
        affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
    }

    std::vector<RollbackEntry> rollback;
    for (const std::string& path : affected) {
        RollbackEntry entry;
        entry.path = path;
        entry.existed = Contains(localPaths, path);
        if (entry.existed) {
            std::vector<std::uint8_t> raw;
            std::string error;
            if (!store_.Read(path, raw, error)) {
                outcome = Failure(SyncStatus::Error, SyncErrorCode::Io, std::move(error));
                return false;
            }
            entry.bytes.assign(raw.begin(), raw.end());
        }
        rollback.push_back(std::move(entry));
    }

    const auto restore = [&] {
        for (const RollbackEntry& entry : rollback) {
            std::string ignored;
            if (entry.existed) {
                store_.Write(entry.path, std::span<const std::uint8_t>(
                                              reinterpret_cast<const std::uint8_t*>(entry.bytes.data()),
                                              entry.bytes.size()),
                             ignored);
            } else {
                store_.Remove(entry.path, ignored);
            }
        }
    };

    std::string error;
    for (const SaveData& file : remote.files) {
        if (Cancelled()) {
            restore();
            outcome = CancelledOutcome();
            return false;
        }
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(file.bytes.data());
        if (!store_.Write(file.path, std::span<const std::uint8_t>(bytes, file.bytes.size()),
                          error)) {
            restore();
            outcome = Failure(SyncStatus::Error, SyncErrorCode::Io, std::move(error));
            return false;
        }
    }
    if (removeExtras) {
        for (const std::string& path : localPaths) {
            if (Cancelled()) {
                restore();
                outcome = CancelledOutcome();
                return false;
            }
            if (Contains(incoming, path)) continue;
            if (!store_.Remove(path, error)) {
                restore();
                outcome = Failure(SyncStatus::Error, SyncErrorCode::Io, std::move(error));
                return false;
            }
        }
    }

    for (const SaveData& file : remote.files) {
        std::vector<std::uint8_t> raw;
        if (!store_.Read(file.path, raw, error)) {
            restore();
            outcome = Failure(SyncStatus::Error, SyncErrorCode::Io,
                              "the published save could not be read");
            return false;
        }
        if (Digest(std::string(raw.begin(), raw.end())) != Digest(file.bytes)) {
            restore();
            outcome = Failure(SyncStatus::Error, SyncErrorCode::Io,
                              "the published save could not be verified");
            return false;
        }
    }
    return true;
}

SyncOutcome SyncService::Push(const LocalTree& local, const RemoteTree* remote,
                              const std::string& parent) {
    SnapshotManifest manifest;
    manifest.snapshotId = NewSnapshotId(random_);
    manifest.parentSnapshotId = parent;
    manifest.deviceId = state_.deviceId;
    manifest.updatedAt = Rfc3339(clock_.Now());
    manifest.files = local.files;

    const std::string inner = SerializeManifest(manifest, false);
    std::string bundle;
    BundleResult bundleResult;
    if (!WriteBundle(inner, local.payload, bundle, bundleResult))
        return Failure(SyncStatus::Error, SyncErrorCode::Protocol,
                       std::string("cannot build the snapshot: ") +
                           ToString(bundleResult.error));
    manifest.checksum = Digest(bundle);
    manifest.bundleSize = bundle.size();

    DriveMetadata snapshotMetadata;
    snapshotMetadata.name = "openshao-saves-" + manifest.snapshotId + ".zip";
    snapshotMetadata.kind = "snapshot";
    snapshotMetadata.logicalId = state_.logicalId;
    snapshotMetadata.snapshotId = manifest.snapshotId;
    snapshotMetadata.deviceId = state_.deviceId;
    snapshotMetadata.checksum = manifest.checksum;
    snapshotMetadata.schemaVersion = kSchemaVersion;

    if (Cancelled()) return CancelledOutcome();
    DriveFailure failure;
    RemoteFile created;
    if (!drive_.CreateSnapshot(snapshotMetadata, bundle, created, failure))
        return Failure(SyncStatus::Error, failure.code, std::move(failure.message));
    if (!created.snapshotId.empty() && created.snapshotId != manifest.snapshotId)
        return Failure(SyncStatus::Error, SyncErrorCode::CorruptRemote,
                       "the remote snapshot does not match the uploaded one");

    DriveMetadata manifestMetadata;
    manifestMetadata.name = "openshao-saves-manifest.json";
    manifestMetadata.kind = "manifest";
    manifestMetadata.logicalId = state_.logicalId;
    manifestMetadata.snapshotId = manifest.snapshotId;
    manifestMetadata.deviceId = state_.deviceId;
    manifestMetadata.checksum = manifest.checksum;
    manifestMetadata.schemaVersion = kSchemaVersion;

    RemoteFile current;
    if (remote) current = remote->object;
    const std::string outer = SerializeManifest(manifest, true);
    if (Cancelled()) return CancelledOutcome();
    RemoteFile written;
    if (!drive_.WriteManifest(current, manifestMetadata, outer, written, failure)) {
        if (failure.code == SyncErrorCode::Conflict)
            return StaleManifest(std::move(failure.message));
        return Failure(SyncStatus::Error, failure.code, std::move(failure.message));
    }

    RecordSuccess(local.files, manifest.snapshotId, written.version, manifest.checksum, "success");
    SyncOutcome done;
    done.status = SyncStatus::Success;
    done.action = SyncAction::Push;
    done.bytes = bundle.size();
    done.files = local.files.size();
    return done;
}

void SyncService::RecordSuccess(const std::vector<SaveEntry>& files,
                                const std::string& snapshotId, const std::string& version,
                                const std::string& checksum, const char* result) {
    state_.baseSnapshotId = snapshotId;
    state_.baseRemoteVersion = version;
    state_.lastLocalHash = FilesDigest(files);
    state_.lastRemoteChecksum = checksum;
    state_.lastSuccessUtc = Rfc3339(clock_.Now());
    state_.lastResult = result;
}

SyncOutcome SyncService::Run() {
    if (state_.deviceId.empty())
        return Failure(SyncStatus::Error, SyncErrorCode::Protocol, "the sync state has no device id");
    if (state_.logicalId.empty()) state_.logicalId = std::string(kLogicalId);

    // An aborted request reports a transport failure; the caller asked to cancel.
    const auto finish = [this](SyncOutcome outcome) {
        if (Cancelled() && outcome.status == SyncStatus::Error &&
            outcome.error.code != SyncErrorCode::Cancelled)
            return CancelledOutcome();
        return outcome;
    };
    SyncOutcome outcome;
    for (int attempt = 0; attempt < 2; ++attempt) {
        LocalTree local;
        if (!Enumerate(local, outcome)) return finish(std::move(outcome));
        RemoteTree remote;
        bool present = false;
        if (!ReadRemote(remote, present, outcome)) return finish(std::move(outcome));
        outcome = Decide(local, remote, present);
        if (attempt == 0 && outcome.status == SyncStatus::Conflict &&
            outcome.error.code == SyncErrorCode::Conflict)
            continue;
        return finish(std::move(outcome));
    }
    return finish(std::move(outcome));
}

SyncOutcome SyncService::Resolve(ConflictChoice choice) {
    if (state_.deviceId.empty())
        return Failure(SyncStatus::Error, SyncErrorCode::Protocol, "the sync state has no device id");
    if (state_.logicalId.empty()) state_.logicalId = std::string(kLogicalId);

    // Keep a conflict outcome intact; only a failed request becomes a cancellation.
    const auto finish = [this](SyncOutcome outcome) {
        if (Cancelled() && outcome.status == SyncStatus::Error &&
            outcome.error.code != SyncErrorCode::Cancelled)
            return CancelledOutcome();
        return outcome;
    };
    SyncOutcome outcome;
    LocalTree local;
    if (!Enumerate(local, outcome)) return finish(std::move(outcome));
    RemoteTree remote;
    bool present = false;
    if (!ReadRemote(remote, present, outcome)) return finish(std::move(outcome));

    if (!present) {
        if (choice == ConflictChoice::KeepRemote) return Noop();
        return finish(Push(local, nullptr, state_.baseSnapshotId));
    }
    switch (choice) {
        case ConflictChoice::KeepRemote: return finish(Pull(remote, local.paths, outcome));
        case ConflictChoice::KeepLocal:
            return finish(Push(local, &remote, state_.baseSnapshotId));
        case ConflictChoice::KeepBoth:
            return finish(Push(local, &remote, remote.manifest.snapshotId));
    }
    return Failure(SyncStatus::Error, SyncErrorCode::Protocol, "unknown conflict choice");
}

}  // namespace openshao::sync
