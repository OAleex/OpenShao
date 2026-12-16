#include "sync/sync_runtime.h"
#include "sync/adapters/browser.h"
#include "sync/adapters/credential_vault.h"
#include "sync/adapters/file_save_store_factory.h"
#include "sync/adapters/google_drive_client.h"
#include "sync/adapters/http_transport.h"
#include "sync/application/login_service.h"
#include "sync/application/oauth_config.h"
#include "sync/application/oauth_session.h"
#include "sync/domain/clock.h"
#include "sync/platform/loopback_server.h"
#include "sync/platform/system_random_source.h"
#include <utility>

namespace openshao::sync {

struct SyncRuntime::Impl {
    std::unique_ptr<HttpTransport> http;
    std::unique_ptr<Vault> vault;
    std::unique_ptr<Browser> browser;
    std::unique_ptr<LoopbackServer> listener;
    std::unique_ptr<SystemClock> clock;
    std::unique_ptr<SystemRandomSource> random;
    std::unique_ptr<OAuthSession> oauth;
    std::unique_ptr<LoginService> login;
    std::unique_ptr<GoogleDriveClient> drive;
    std::unique_ptr<FileSaveStoreFactory> stores;
    // Declared last so it is destroyed before the adapters it references.
    std::unique_ptr<SyncController> controller;
};

SyncRuntime::SyncRuntime() : impl_(std::make_unique<Impl>()) {}
SyncRuntime::~SyncRuntime() = default;

std::unique_ptr<SyncRuntime> SyncRuntime::Create(
    std::filesystem::path saveRoot, std::filesystem::path statePath,
    SyncController::AutomaticReader readAutomatic,
    SyncController::AutomaticWriter writeAutomatic) {
    const OAuthConfig defaults = DefaultOAuthConfig();
    return Build(std::move(saveRoot), std::move(statePath), std::move(readAutomatic),
                 std::move(writeAutomatic), defaults.clientId, defaults.clientSecret);
}

std::unique_ptr<SyncRuntime> SyncRuntime::CreateWithCredentials(
    std::filesystem::path saveRoot, std::filesystem::path statePath,
    SyncController::AutomaticReader readAutomatic,
    SyncController::AutomaticWriter writeAutomatic, std::string clientId,
    std::string clientSecret) {
    return Build(std::move(saveRoot), std::move(statePath), std::move(readAutomatic),
                 std::move(writeAutomatic), std::move(clientId), std::move(clientSecret));
}

std::unique_ptr<SyncRuntime> SyncRuntime::Build(
    std::filesystem::path saveRoot, std::filesystem::path statePath,
    SyncController::AutomaticReader readAutomatic,
    SyncController::AutomaticWriter writeAutomatic, std::string clientId,
    std::string clientSecret) {
    OAuthConfig config;
    config.clientId = std::move(clientId);
    config.clientSecret = std::move(clientSecret);
    auto runtime = std::unique_ptr<SyncRuntime>(new SyncRuntime());
    Impl& impl = *runtime->impl_;
    impl.http = MakeHttpTransport();
    impl.vault = MakeVault();
    impl.browser = MakeBrowser();
    impl.listener = std::make_unique<LoopbackServer>();
    impl.clock = std::make_unique<SystemClock>();
    impl.random = std::make_unique<SystemRandomSource>();
    impl.oauth = std::make_unique<OAuthSession>(*impl.http, *impl.clock, *impl.vault,
                                                std::move(config));
    impl.login = std::make_unique<LoginService>(*impl.oauth, *impl.browser, *impl.listener,
                                                *impl.random);
    impl.drive = std::make_unique<GoogleDriveClient>(*impl.oauth);
    impl.stores = std::make_unique<FileSaveStoreFactory>(std::move(saveRoot));
    impl.controller = std::make_unique<SyncController>(
        *impl.oauth, *impl.login, *impl.drive, *impl.stores, *impl.clock, *impl.random,
        std::move(statePath), std::move(readAutomatic), std::move(writeAutomatic),
        impl.http.get());
    return runtime;
}

void SyncRuntime::Initialize() { impl_->controller->Initialize(); }
void SyncRuntime::SyncNow() { impl_->controller->SyncNow(); }
void SyncRuntime::RunAutomatic() { impl_->controller->RunAutomatic(); }
void SyncRuntime::SignIn() { impl_->controller->SignIn(); }
void SyncRuntime::Cancel() { impl_->controller->Cancel(); }
void SyncRuntime::SignOut() { impl_->controller->SignOut(); }
void SyncRuntime::Resolve(ConflictChoice choice) { impl_->controller->Resolve(choice); }
void SyncRuntime::SetAutomatic(bool enabled) { impl_->controller->SetAutomatic(enabled); }
void SyncRuntime::OpenDialog() { impl_->controller->OpenDialog(); }
void SyncRuntime::CloseDialog() { impl_->controller->CloseDialog(); }
void SyncRuntime::DismissMessage() { impl_->controller->DismissMessage(); }

bool SyncRuntime::WaitForIdle(std::chrono::milliseconds timeout) {
    return impl_->controller->WaitForIdle(timeout);
}

bool SyncRuntime::Busy() const { return impl_->controller->Busy(); }
bool SyncRuntime::SignedIn() const { return impl_->controller->SignedIn(); }
bool SyncRuntime::Automatic() const { return impl_->controller->Automatic(); }

std::shared_ptr<const SyncView> SyncRuntime::View() const {
    return impl_->controller->View();
}

}  // namespace openshao::sync
