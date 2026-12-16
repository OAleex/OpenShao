#include "sync_controller.h"
#include "sync/adapters/state.h"
#include "sync/application/login_service.h"
#include "sync/application/oauth_session.h"
#include "sync/application/sync_service.h"
#include "sync/domain/clock.h"
#include "sync/domain/random.h"
#include "sync/ports/drive_gateway.h"
#include "sync/ports/http_transport.h"
#include "sync/ports/random_source.h"
#include "sync/ports/save_store_factory.h"
#include <exception>
#include <string>
#include <utility>
#include <vector>

namespace openshao::sync {
namespace {

constexpr char kAccount[] = "Google Drive";

const char* ResultName(SyncStatus status) {
    switch (status) {
        case SyncStatus::Success: return "success";
        case SyncStatus::Conflict: return "conflict";
        case SyncStatus::Offline: return "offline";
        case SyncStatus::Busy: return "busy";
        case SyncStatus::SignedOut: return "signed_out";
        default: return "error";
    }
}

// Releases the locked save folder even when an adapter throws.
class StoreCloser {
public:
    explicit StoreCloser(SaveStoreFactory& stores) : stores_(stores) {}
    ~StoreCloser() { stores_.Close(); }
    StoreCloser(const StoreCloser&) = delete;
    StoreCloser& operator=(const StoreCloser&) = delete;

private:
    SaveStoreFactory& stores_;
};

}  // namespace

const char* SyncStatusKey(SyncStatus status) {
    switch (status) {
        case SyncStatus::SignedOut: return "sync.status_signed_out";
        case SyncStatus::Authorizing: return "sync.status_authorizing";
        case SyncStatus::Idle: return "sync.status_idle";
        case SyncStatus::Syncing: return "sync.status_syncing";
        case SyncStatus::Success: return "sync.status_success";
        case SyncStatus::Conflict: return "sync.status_conflict";
        case SyncStatus::Offline: return "sync.status_offline";
        case SyncStatus::Busy: return "sync.status_busy";
        case SyncStatus::Error: return "sync.status_error";
    }
    return "sync.status_error";
}

SyncController::SyncController(OAuthSession& oauth, LoginService& login, DriveGateway& drive,
                               SaveStoreFactory& stores, Clock& clock, RandomSource& random,
                               std::filesystem::path statePath, AutomaticReader readAutomatic,
                               AutomaticWriter writeAutomatic, HttpTransport* http)
    : published_(std::make_shared<const SyncView>()),
      oauth_(oauth),
      login_(login),
      drive_(drive),
      stores_(stores),
      clock_(clock),
      random_(random),
      statePath_(std::move(statePath)),
      readAutomatic_(std::move(readAutomatic)),
      writeAutomatic_(std::move(writeAutomatic)) {
    // The transport aborts a stalled request as soon as Cancel() is requested.
    if (http) http->SetCancelFlag(&cancel_);
}

SyncController::~SyncController() {
    cancel_ = true;
    login_.Cancel();
    if (worker_.joinable()) worker_.join();
}

void SyncController::Initialize() {
    LoadOrCreateState();
    OAuthFailure failure;
    const bool signedIn = oauth_.RestoreRefreshToken(failure);
    const bool automatic = readAutomatic_ ? readAutomatic_() : false;
    {
        std::lock_guard guard(mutex_);
        view_ = {};
        view_.signedIn = signedIn;
        view_.account = signedIn ? kAccount : "";
        view_.automatic = automatic;
        view_.lastResult = state_.lastResult;
        view_.lastSuccessUtc = state_.lastSuccessUtc;
        view_.status = signedIn
                           ? (state_.lastResult == "success" ? SyncStatus::Success : SyncStatus::Idle)
                           : SyncStatus::SignedOut;
    }
    Publish();
}

void SyncController::LoadOrCreateState() {
    state_ = {};
    StateResult result;
    if (!LoadStateFile(statePath_, state_, result) || state_.deviceId.empty()) {
        state_ = {};
        state_.deviceId = NewUuidV4(random_);
        state_.logicalId = std::string(kLogicalId);
        SaveStateFile(statePath_, state_, result);
    }
    if (state_.logicalId.empty()) state_.logicalId = std::string(kLogicalId);
}

void SyncController::SyncNow() {
    if (busy_.load()) return;
    bool signedIn = false, conflict = false;
    {
        std::lock_guard guard(mutex_);
        signedIn = view_.signedIn;
        conflict = view_.conflict;
        view_.messageKey.clear();
        view_.message.clear();
        if (!signedIn || conflict) view_.dialog = true;
    }
    if (!signedIn || conflict) {
        Publish();
        return;
    }
    cancel_ = false;
    {
        std::lock_guard guard(mutex_);
        view_.busy = true;
        view_.status = SyncStatus::Syncing;
        view_.conflict = false;
        view_.filesDone = 0;
        view_.filesTotal = 0;
    }
    busy_ = true;
    Publish();
    Start([this] { RunSync(); });
}

void SyncController::RunAutomatic() {
    bool run = false;
    {
        std::lock_guard guard(mutex_);
        run = view_.automatic && view_.signedIn && !view_.conflict;
    }
    if (run) SyncNow();
}

void SyncController::SignIn() {
    if (busy_.load()) return;
    if (SignedIn()) {
        SyncNow();
        return;
    }
    cancel_ = false;
    login_.Reset();
    {
        std::lock_guard guard(mutex_);
        view_.dialog = true;
        view_.messageKey.clear();
        view_.message.clear();
        view_.signInFailed = false;
        view_.status = SyncStatus::Authorizing;
        view_.busy = true;
    }
    busy_ = true;
    Publish();
    Start([this] { RunLogin(); });
}

void SyncController::RunLogin() {
    const LoginResult result = login_.SignIn();
    if (!result) {
        std::lock_guard guard(mutex_);
        view_.signedIn = false;
        view_.account.clear();
        view_.status = SyncStatus::SignedOut;
        view_.conflict = false;
        view_.busy = false;
        view_.signInFailed = result.status == LoginStatus::Failed;
        view_.messageKey =
            result.status == LoginStatus::Cancelled ? "" :
            result.status == LoginStatus::NotConfigured ? "sync.message_not_configured" :
                                                          "sync.message_sign_in_failed";
        view_.message = result.message;
        return;
    }
    {
        std::lock_guard guard(mutex_);
        view_.signedIn = true;
        view_.account = kAccount;
        view_.status = SyncStatus::Syncing;
        view_.signInFailed = false;
        view_.messageKey.clear();
        view_.message.clear();
    }
    Publish();
    RunSync();
}

void SyncController::RunSync() {
    std::string error;
    bool busy = false;
    SaveStore* store = stores_.Open(error, busy);
    if (!store) {
        {
            std::lock_guard guard(mutex_);
            view_.conflict = false;
            view_.messageKey = busy ? "sync.status_busy" : "sync.status_error";
            view_.status = busy ? SyncStatus::Busy : SyncStatus::Error;
            state_.lastResult = busy ? "busy" : "error";
            view_.lastResult = state_.lastResult;
        }
        Publish();
        StateResult saved;
        SaveStateFile(statePath_, state_, saved);
        return;
    }
    SyncService service(*store, drive_, clock_, random_, state_);
    service.SetCancelFlag(&cancel_);
    SyncOutcome outcome;
    {
        StoreCloser close{stores_};
        outcome = service.Run();
    }
    FinishSync(outcome);
}

void SyncController::RunResolve(ConflictChoice choice) {
    std::string error;
    bool busy = false;
    SaveStore* store = stores_.Open(error, busy);
    if (!store) {
        {
            std::lock_guard guard(mutex_);
            view_.messageKey = busy ? "sync.status_busy" : "sync.status_error";
            view_.status = busy ? SyncStatus::Busy : SyncStatus::Error;
        }
        Publish();
        return;
    }
    SyncService service(*store, drive_, clock_, random_, state_);
    service.SetCancelFlag(&cancel_);
    SyncOutcome outcome;
    {
        StoreCloser close{stores_};
        outcome = service.Resolve(choice);
    }
    FinishSync(outcome);
}

void SyncController::FinishSync(const SyncOutcome& outcome) {
    StateResult saved;
    {
        std::lock_guard guard(mutex_);
        view_.busy = false;
        if (outcome.status == SyncStatus::Success) {
            view_.signedIn = true;
            view_.account = kAccount;
            view_.status = SyncStatus::Success;
            view_.conflict = false;
            view_.messageKey.clear();
            view_.lastResult = state_.lastResult = "success";
            view_.lastSuccessUtc = state_.lastSuccessUtc;
            view_.filesDone = static_cast<int>(outcome.files);
            view_.filesTotal = static_cast<int>(outcome.files);
            if (outcome.action != SyncAction::None) view_.dialog = false;
        } else if (outcome.status == SyncStatus::Conflict) {
            view_.status = SyncStatus::Conflict;
            view_.conflict = true;
            view_.dialog = true;
            view_.messageKey = "sync.message_conflict";
            view_.remoteDeviceId = outcome.remoteDeviceId;
            view_.remoteUpdatedAt = outcome.remoteUpdatedAt;
            view_.lastResult = state_.lastResult = "conflict";
        } else if (outcome.error.code == SyncErrorCode::Cancelled) {
            view_.messageKey.clear();
            view_.status = view_.conflict ? SyncStatus::Conflict
                                          : (state_.lastResult == "success" ? SyncStatus::Success
                                                                            : SyncStatus::Idle);
            view_.lastResult = state_.lastResult = "cancelled";
        } else {
            switch (outcome.error.code) {
                case SyncErrorCode::Offline:
                    view_.status = SyncStatus::Offline;
                    view_.messageKey = "sync.status_offline";
                    break;
                case SyncErrorCode::Busy:
                    view_.status = SyncStatus::Busy;
                    view_.messageKey = "sync.status_busy";
                    break;
                case SyncErrorCode::Unauthorized:
                    view_.status = SyncStatus::SignedOut;
                    view_.signedIn = false;
                    view_.account.clear();
                    view_.conflict = false;
                    view_.messageKey = "sync.message_sign_in_failed";
                    break;
                default:
                    view_.status = SyncStatus::Error;
                    view_.messageKey = "sync.status_error";
                    break;
            }
            view_.lastResult = state_.lastResult = ResultName(view_.status);
        }
    }
    Publish();
    SaveStateFile(statePath_, state_, saved);
}

void SyncController::Resolve(ConflictChoice choice) {
    if (busy_.load() || !SignedIn()) return;
    cancel_ = false;
    {
        std::lock_guard guard(mutex_);
        view_.busy = true;
        view_.status = SyncStatus::Syncing;
        view_.messageKey.clear();
    }
    busy_ = true;
    Publish();
    Start([this, choice] { RunResolve(choice); });
}

void SyncController::SignOut() {
    cancel_ = true;
    login_.Cancel();
    if (worker_.joinable()) worker_.join();
    cancel_ = false;
    // The row leaves the signed-in state immediately; revocation and the vault
    // erase finish on the worker so the keyring and network stay off the UI thread.
    {
        std::lock_guard guard(mutex_);
        view_.signedIn = false;
        view_.account.clear();
        view_.status = SyncStatus::SignedOut;
        view_.conflict = false;
        view_.signInFailed = false;
        view_.lastSuccessUtc.clear();
        view_.lastResult = "signed_out";
        view_.remoteDeviceId.clear();
        view_.remoteUpdatedAt.clear();
        view_.messageKey.clear();
        view_.busy = true;
        view_.filesDone = 0;
        view_.filesTotal = 0;
    }
    busy_ = true;
    Publish();
    Start([this] {
        std::string error;
        oauth_.SignOut(error);
        {
            std::lock_guard guard(mutex_);
            view_.signedIn = false;
            view_.account.clear();
            view_.status = SyncStatus::SignedOut;
            view_.conflict = false;
            view_.lastSuccessUtc.clear();
            view_.lastResult = "signed_out";
            view_.remoteDeviceId.clear();
            view_.remoteUpdatedAt.clear();
            view_.messageKey =
                error.empty() ? "sync.message_signed_out" : "sync.message_sign_out_failed";
            if (!error.empty()) view_.dialog = true;
        }
        Publish();
        StateResult saved;
        state_.lastResult = "signed_out";
        state_.lastSuccessUtc.clear();
        SaveStateFile(statePath_, state_, saved);
    });
}

void SyncController::Cancel() {
    cancel_ = true;
    login_.Cancel();
}

void SyncController::SetAutomatic(bool enabled) {
    std::string error;
    if (writeAutomatic_ && !writeAutomatic_(enabled, error)) {
        std::lock_guard guard(mutex_);
        view_.messageKey = "sync.message_failed";
        PublishLocked();
        return;
    }
    std::lock_guard guard(mutex_);
    view_.automatic = enabled;
    PublishLocked();
}

void SyncController::OpenDialog() {
    std::lock_guard guard(mutex_);
    view_.dialog = true;
    PublishLocked();
}

void SyncController::CloseDialog() {
    std::lock_guard guard(mutex_);
    view_.dialog = false;
    view_.messageKey.clear();
    PublishLocked();
}

void SyncController::DismissMessage() {
    std::lock_guard guard(mutex_);
    view_.messageKey.clear();
    view_.message.clear();
    PublishLocked();
}

bool SyncController::WaitForIdle(std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (busy_.load() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    return !busy_.load();
}

bool SyncController::SignedIn() const {
    const auto snapshot = published_.load();
    return snapshot && snapshot->signedIn;
}

bool SyncController::Automatic() const {
    const auto snapshot = published_.load();
    return snapshot && snapshot->automatic;
}

void SyncController::Start(std::function<void()> job) {
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this, job = std::move(job)] {
        try {
            job();
        } catch (...) {
            std::lock_guard guard(mutex_);
            view_.status = SyncStatus::Error;
            view_.messageKey = "sync.status_error";
            view_.lastResult = state_.lastResult = "error";
        }
        busy_ = false;
        {
            std::lock_guard guard(mutex_);
            view_.busy = false;
        }
        Publish();
    });
}

void SyncController::Publish() {
    std::lock_guard guard(mutex_);
    PublishLocked();
}

void SyncController::PublishLocked() {
    published_.store(std::make_shared<const SyncView>(view_));
}

}  // namespace openshao::sync
