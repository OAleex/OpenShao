#include "sync/domain/manifest_json.h"
#include "sync/application/sync_service.h"
#include "sync/domain/checksum.h"
#include "sync/domain/snapshot.h"
#include "support/fake_ports.h"
#include <atomic>
#include <iostream>
#include <span>
#include <string>

namespace {

int failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

using namespace openshao::sync;

constexpr char kDeviceA[] = "8a7b6c5d-0000-4000-8000-000000000000";
constexpr char kDeviceB[] = "11111111-2222-4333-8444-555555555555";

class CountingRandom final : public RandomSource {
public:
    explicit CountingRandom(unsigned start = 0) : counter_(start) {}

    void Fill(std::span<std::uint8_t> bytes) override {
        for (auto& byte : bytes) byte = static_cast<std::uint8_t>(++counter_);
    }

private:
    unsigned counter_ = 0;
};

SyncState NewState(const char* device) {
    SyncState state;
    state.deviceId = device;
    state.logicalId = "openshao-saves-v1";
    return state;
}

void Put(testing::FakeSaveStore& store, const std::string& path, const std::string& text) {
    std::string error;
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(text.data());
    store.Write(path, std::span<const std::uint8_t>(bytes, text.size()), error);
}

SnapshotManifest RemoteManifest(const testing::FakeDriveGateway& drive) {
    SnapshotManifest manifest;
    ManifestResult result;
    const auto found = drive.objects.find(drive.ManifestId());
    if (found == drive.objects.end()) return manifest;
    ParseManifest(found->second.bytes, manifest, result);
    return manifest;
}

}  // namespace

int main() {
    {
        testing::FakeSaveStore store;
        testing::FakeDriveGateway drive;
        testing::FakeClock clock;
        CountingRandom random;
        SyncState state = NewState(kDeviceA);
        Put(store, "E/UDATA/a.dat", "alpha");

        SyncService service(store, drive, clock, random, state);
        const SyncOutcome outcome = service.Run();
        Check(outcome.status == SyncStatus::Success && outcome.action == SyncAction::Push &&
                  outcome.files == 1,
              "the first sync uploads a snapshot and a manifest");
        Check(!drive.ManifestId().empty() && state.baseSnapshotId == drive.SnapshotId(),
              "the sync state records the published snapshot");
        const SnapshotManifest manifest = RemoteManifest(drive);
        Check(manifest.files.size() == 1 && manifest.files[0].path == "E/UDATA/a.dat" &&
                  manifest.deviceId == kDeviceA && IsDigest(manifest.checksum) &&
                  manifest.bundleSize > 0,
              "the remote manifest describes the uploaded save");

        const int writes = drive.writes;
        const SyncOutcome second = service.Run();
        Check(second.status == SyncStatus::Success && second.action == SyncAction::None &&
                  drive.writes == writes,
              "a clean sync makes no remote write");
    }

    {
        testing::FakeSaveStore first;
        testing::FakeSaveStore second;
        testing::FakeDriveGateway drive;
        testing::FakeClock clock;
        CountingRandom randomFirst;
        CountingRandom randomSecond(1000);
        SyncState stateFirst = NewState(kDeviceA);
        SyncState stateSecond = NewState(kDeviceB);
        Put(first, "E/UDATA/a.dat", "alpha");

        SyncService serviceFirst(first, drive, clock, randomFirst, stateFirst);
        SyncService serviceSecond(second, drive, clock, randomSecond, stateSecond);
        Check(serviceFirst.Run().action == SyncAction::Push, "device A starts the save set");

        const SyncOutcome pulled = serviceSecond.Run();
        Check(pulled.status == SyncStatus::Success && pulled.action == SyncAction::Pull &&
                  second.files_["E/UDATA/a.dat"] == "alpha",
              "device B fast-forwards to the remote snapshot");

        Put(second, "E/UDATA/a.dat", "beta");
        Put(second, "E/UDATA/c.dat", "gamma");
        Check(serviceSecond.Run().action == SyncAction::Push, "device B pushes a local change");

        Put(first, "E/UDATA/a.dat", "alpha2");
        Put(first, "E/UDATA/d.dat", "delta");
        const int manifestWrites = drive.manifestWrites;
        const SyncOutcome conflict = serviceFirst.Run();
        Check(conflict.status == SyncStatus::Conflict &&
                  conflict.error.code == SyncErrorCode::None &&
                  drive.manifestWrites == manifestWrites &&
                  conflict.remoteDeviceId == kDeviceB,
              "a both-dirty sync reports a conflict without a write");

        const SyncOutcome resolved = serviceFirst.Resolve(ConflictChoice::KeepRemote);
        Check(resolved.status == SyncStatus::Success && resolved.action == SyncAction::Pull &&
                  first.files_["E/UDATA/a.dat"] == "beta" &&
                  first.files_["E/UDATA/c.dat"] == "gamma" &&
                  first.files_.count("E/UDATA/d.dat") == 0,
              "keep remote replaces the local tree with the remote snapshot");
        Check(stateFirst.baseSnapshotId == drive.SnapshotId(),
              "resolving a conflict updates the sync base");
    }

    {
        testing::FakeSaveStore first;
        testing::FakeSaveStore second;
        testing::FakeDriveGateway drive;
        testing::FakeClock clock;
        CountingRandom randomFirst;
        CountingRandom randomSecond(1000);
        SyncState stateFirst = NewState(kDeviceA);
        SyncState stateSecond = NewState(kDeviceB);
        Put(first, "E/UDATA/a.dat", "alpha");

        SyncService serviceFirst(first, drive, clock, randomFirst, stateFirst);
        SyncService serviceSecond(second, drive, clock, randomSecond, stateSecond);
        serviceFirst.Run();
        serviceSecond.Run();
        Put(second, "E/UDATA/a.dat", "beta");
        serviceSecond.Run();

        Put(first, "E/UDATA/a.dat", "alpha2");
        const std::string remoteHead = drive.SnapshotId();
        Check(serviceFirst.Run().status == SyncStatus::Conflict,
              "a both-dirty sync waits for a choice");

        const SyncOutcome both = serviceFirst.Resolve(ConflictChoice::KeepBoth);
        Check(both.status == SyncStatus::Success && both.action == SyncAction::Push,
              "keep both publishes the local tree");
        const SnapshotManifest manifest = RemoteManifest(drive);
        Check(manifest.snapshotId == drive.SnapshotId() &&
                  manifest.parentSnapshotId == remoteHead &&
                  manifest.files.size() == 1 && manifest.files[0].path == "E/UDATA/a.dat",
              "keep both links the local snapshot to the remote head");
        Check(drive.objects.count(drive.SnapshotObjectId()) == 1,
              "the remote snapshot is preserved as history");
    }

    {
        testing::FakeSaveStore first;
        testing::FakeSaveStore second;
        testing::FakeDriveGateway drive;
        testing::FakeClock clock;
        CountingRandom randomFirst;
        CountingRandom randomSecond(1000);
        SyncState stateFirst = NewState(kDeviceA);
        SyncState stateSecond = NewState(kDeviceB);
        Put(first, "E/UDATA/a.dat", "a1");
        Put(first, "E/UDATA/b.dat", "b1");

        SyncService serviceFirst(first, drive, clock, randomFirst, stateFirst);
        SyncService serviceSecond(second, drive, clock, randomSecond, stateSecond);
        serviceFirst.Run();
        Check(serviceSecond.Run().action == SyncAction::Pull, "device B starts from the remote tree");

        Put(first, "E/UDATA/a.dat", "a2");
        Put(first, "E/UDATA/b.dat", "b2");
        Check(serviceFirst.Run().action == SyncAction::Push, "device A publishes two changed saves");

        second.failWritesAfter = 1;
        const SyncOutcome failed = serviceSecond.Run();
        Check(failed.status == SyncStatus::Error &&
                  second.files_["E/UDATA/a.dat"] == "a1" &&
                  second.files_["E/UDATA/b.dat"] == "b1" &&
                  stateSecond.baseSnapshotId != drive.SnapshotId(),
              "a failed publish restores the previous local tree");
    }

    {
        testing::FakeSaveStore store;
        testing::FakeDriveGateway drive;
        testing::FakeClock clock;
        CountingRandom random;
        SyncState state = NewState(kDeviceA);
        state.baseSnapshotId = "AAECAwQFBgcICQoLDA0ODw";
        state.lastLocalHash = FilesDigest({});
        drive.objects["snap_existing"] = {"bundle", "snapshot", "openshao-saves-v1",
                                          "openshao-saves-x.zip", "EREREREREREREREREREREQ",
                                          "sha256:0000000000000000000000000000000000000000000000000000000000000000",
                                          kDeviceB, "2026-12-07T00:00:00Z", 1};
        drive.objects["manifest_1"] = {
            R"({"schemaVersion":1,"logicalId":"openshao-saves-v1","snapshotId":"EREREREREREREREREREREQ","parentSnapshotId":"","deviceId":"11111111-2222-4333-8444-555555555555","updatedAt":"2026-12-07T00:00:00Z","checksum":"sha256:0000000000000000000000000000000000000000000000000000000000000000","bundleSize":6,"files":[]})",
            "manifest", "openshao-saves-v1", "openshao-saves-manifest.json",
            "EREREREREREREREREREREQ",
            "sha256:0000000000000000000000000000000000000000000000000000000000000000",
            kDeviceB, "2026-12-07T00:00:00Z", 1};

        SyncService service(store, drive, clock, random, state);
        const SyncOutcome outcome = service.Run();
        Check(outcome.status == SyncStatus::Error &&
                  outcome.error.code == SyncErrorCode::CorruptRemote &&
                  store.files_.empty() && state.baseSnapshotId == "AAECAwQFBgcICQoLDA0ODw",
              "a corrupt remote checksum is rejected without touching local saves");
    }

    {
        testing::FakeSaveStore store;
        testing::FakeDriveGateway drive;
        testing::FakeClock clock;
        CountingRandom random;
        SyncState state = NewState(kDeviceA);
        Put(store, "E/UDATA/a.dat", "alpha");
        drive.failManifestWrites = 1;

        SyncService service(store, drive, clock, random, state);
        const SyncOutcome outcome = service.Run();
        Check(outcome.status == SyncStatus::Success && outcome.action == SyncAction::Push &&
                  drive.failManifestWrites == 0 && drive.manifestWrites == 2,
              "a stale manifest is re-read and retried once");
    }

    {
        testing::FakeSaveStore store;
        testing::FakeDriveGateway drive;
        testing::FakeClock clock;
        CountingRandom random;
        SyncState state = NewState(kDeviceA);
        drive.failSnapshotCreate = true;
        Put(store, "E/UDATA/a.dat", "alpha");

        SyncService service(store, drive, clock, random, state);
        const SyncOutcome outcome = service.Run();
        Check(outcome.status == SyncStatus::Error && outcome.error.code == SyncErrorCode::Offline &&
                  state.baseSnapshotId.empty(),
              "a failed snapshot upload keeps the previous sync base");
    }

    {
        testing::FakeSaveStore store;
        testing::FakeDriveGateway drive;
        testing::FakeClock clock;
        CountingRandom random;
        SyncState state = NewState(kDeviceA);
        std::atomic<bool> cancel{false};
        drive.failSnapshotCreate = true;
        // The transport aborts the request, which the drive reports as a failure.
        drive.onSnapshotCreate = [&] { cancel = true; };
        Put(store, "E/UDATA/a.dat", "alpha");

        SyncService service(store, drive, clock, random, state);
        service.SetCancelFlag(&cancel);
        const SyncOutcome outcome = service.Run();
        Check(outcome.status == SyncStatus::Error && outcome.error.code == SyncErrorCode::Cancelled,
              "an aborted request reports cancellation instead of a network error");
    }

    if (failures)
        std::cerr << failures << " sync service check(s) failed\n";
    else
        std::cout << "PASS: verified pull-before-push, conflicts and rollback\n";
    return failures ? 1 : 0;
}
