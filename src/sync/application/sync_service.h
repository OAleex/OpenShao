#pragma once
#include "sync/domain/clock.h"
#include "sync/domain/types.h"
#include "sync/ports/drive_gateway.h"
#include "sync/ports/random_source.h"
#include "sync/ports/save_store.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openshao::sync {

enum class SyncAction { None, Pull, Push };

struct SyncOutcome {
    SyncStatus status = SyncStatus::Idle;
    SyncError error;
    SyncAction action = SyncAction::None;
    std::string remoteDeviceId;
    std::string remoteUpdatedAt;
    std::string remoteSnapshotId;
    std::uint64_t bytes = 0;
    std::size_t files = 0;
};

// Pull-before-push synchronization over a locked save store. Progress is never
// discarded: an ambiguous change returns Conflict until the caller resolves it.
class SyncService {
public:
    SyncService(SaveStore& store, DriveGateway& drive, Clock& clock, RandomSource& random,
                SyncState& state);

    // Runs the decision matrix. Retries once when the manifest changed between
    // the read and the conditional write.
    SyncOutcome Run();

    // Cooperative cancellation checked between files and before network calls.
    void SetCancelFlag(const std::atomic<bool>* cancel) { cancel_ = cancel; }

    // Resolves a pending conflict. KeepRemote replaces local with the remote
    // snapshot. KeepLocal publishes local. KeepBoth publishes local with the
    // remote snapshot as its parent, so neither side is lost.
    SyncOutcome Resolve(ConflictChoice choice);

private:
    struct LocalTree {
        std::vector<std::string> paths;
        std::vector<SaveEntry> files;
        std::vector<SaveData> payload;
    };

    struct RemoteTree {
        RemoteFile object;
        SnapshotManifest manifest;
        std::vector<SaveData> files;
    };

    bool Enumerate(LocalTree& tree, SyncOutcome& outcome);
    bool ReadRemote(RemoteTree& tree, bool& present, SyncOutcome& outcome);
    bool LoadRemote(const RemoteFile& object, RemoteTree& tree, SyncOutcome& outcome);
    SyncOutcome Decide(const LocalTree& local, const RemoteTree& remote, bool present);
    SyncOutcome Pull(const RemoteTree& remote, const std::vector<std::string>& localPaths,
                     SyncOutcome& outcome);
    SyncOutcome Push(const LocalTree& local, const RemoteTree* remote, const std::string& parent);
    bool Apply(const RemoteTree& remote, const std::vector<std::string>& localPaths,
               bool removeExtras, SyncOutcome& outcome);
    SyncOutcome Pending(const RemoteTree& remote);
    void RecordSuccess(const std::vector<SaveEntry>& files, const std::string& snapshotId,
                       const std::string& version, const std::string& checksum,
                       const char* result);

    bool Cancelled() const { return cancel_ && cancel_->load(); }

    SaveStore& store_;
    DriveGateway& drive_;
    Clock& clock_;
    RandomSource& random_;
    SyncState& state_;
    const std::atomic<bool>* cancel_ = nullptr;
};

// True when the inner manifest matches the remote one apart from the fields
// that describe the bundle itself.
bool SameManifest(const SnapshotManifest& left, const SnapshotManifest& right);

}  // namespace openshao::sync
