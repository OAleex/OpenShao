#pragma once
#include "sync/application/sync_controller.h"
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace openshao::sync {

// Owns the platform adapters and the controller. The launcher depends only on
// this facade, so it never includes Drive, OAuth or credential-vault headers.
class SyncRuntime {
public:
    static std::unique_ptr<SyncRuntime> Create(
        std::filesystem::path saveRoot, std::filesystem::path statePath,
        SyncController::AutomaticReader readAutomatic,
        SyncController::AutomaticWriter writeAutomatic);
    ~SyncRuntime();

    SyncRuntime(const SyncRuntime&) = delete;
    SyncRuntime& operator=(const SyncRuntime&) = delete;

    void Initialize();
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
    bool WaitForIdle(std::chrono::milliseconds timeout);
    bool Busy() const;
    bool SignedIn() const;
    bool Automatic() const;
    std::shared_ptr<const SyncView> View() const;

private:
    SyncRuntime();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace openshao::sync
