#pragma once
#include "sync/domain/types.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace openshao::sync {

class Clock;
class DriveGateway;
class HttpTransport;
class LoginService;
class OAuthSession;
class RandomSource;
class SaveStoreFactory;
struct SyncOutcome;

// Immutable display snapshot. The launcher never calls the network or the
// keyring while drawing it.
struct SyncView {
    SyncStatus status = SyncStatus::SignedOut;
    bool signedIn = false;
    bool busy = false;
    bool automatic = false;
    bool dialog = false;
    bool conflict = false;
    // The last sign-in attempt ended with an error, so the stored keys are suspect.
    bool signInFailed = false;
    std::string account;
    std::string messageKey;  // Localized by the launcher; empty when silent.
    std::string message;     // Redacted failure detail for diagnostics; never shown as-is.
    std::string lastResult;
    std::string lastSuccessUtc;
    std::string remoteDeviceId;
    std::string remoteUpdatedAt;
    int filesDone = 0;
    int filesTotal = 0;
};

// Caption key for the row status line and the dialog.
const char* SyncStatusKey(SyncStatus status);

// Runs login and sync jobs on one worker thread and publishes a snapshot after
// every change. All jobs cooperate with Cancel().
class SyncController {
public:
    using AutomaticReader = std::function<bool()>;
    using AutomaticWriter = std::function<bool(bool, std::string&)>;

    SyncController(OAuthSession& oauth, LoginService& login, DriveGateway& drive,
                   SaveStoreFactory& stores, Clock& clock, RandomSource& random,
                   std::filesystem::path statePath, AutomaticReader readAutomatic = {},
                   AutomaticWriter writeAutomatic = {}, HttpTransport* http = nullptr);
    ~SyncController();

    SyncController(const SyncController&) = delete;
    SyncController& operator=(const SyncController&) = delete;

    // Loads the sync state, restores the vaulted refresh token and publishes.
    void Initialize();

    // Starts a manual or automatic sync. Signed out starts the sign-in dialog.
    void SyncNow();
    void RunAutomatic();

    void SignIn();
    void Cancel();
    void SignOut();
    void Resolve(ConflictChoice choice);
    void SetAutomatic(bool enabled);

    void OpenDialog();
    void CloseDialog();
    void DismissMessage();

    // Used by the exit hook; returns true when no job is running.
    bool WaitForIdle(std::chrono::milliseconds timeout);

    bool Busy() const { return busy_.load(); }
    bool SignedIn() const;
    bool Automatic() const;
    std::shared_ptr<const SyncView> View() const { return published_.load(); }

private:
    void Start(std::function<void()> job);
    void RunSync();
    void RunResolve(ConflictChoice choice);
    void RunLogin();
    void FinishSync(const SyncOutcome& outcome);
    void LoadOrCreateState();

    void Publish();
    void PublishLocked();

    std::atomic<std::shared_ptr<const SyncView>> published_;
    mutable std::mutex mutex_;
    SyncView view_;
    SyncState state_;

    OAuthSession& oauth_;
    LoginService& login_;
    DriveGateway& drive_;
    SaveStoreFactory& stores_;
    Clock& clock_;
    RandomSource& random_;
    std::filesystem::path statePath_;
    AutomaticReader readAutomatic_;
    AutomaticWriter writeAutomatic_;

    std::thread worker_;
    std::atomic<bool> busy_{false};
    std::atomic<bool> cancel_{false};
};

}  // namespace openshao::sync
