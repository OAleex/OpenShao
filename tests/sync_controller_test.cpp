#include "sync/application/login_service.h"
#include "sync/application/oauth_session.h"
#include "sync/application/sync_controller.h"
#include "sync/domain/url.h"
#include "support/fake_ports.h"
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

int failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

using namespace openshao::sync;

std::string QueryValue(const std::string& url, const char* key) {
    const std::size_t question = url.find('?');
    if (question == std::string::npos) return {};
    std::vector<std::pair<std::string, std::string>> pairs;
    ParseQuery(std::string_view(url).substr(question + 1), pairs);
    for (const auto& [name, value] : pairs)
        if (name == key) return value;
    return {};
}

OAuthConfig Config(bool configured = true) {
    OAuthConfig config;
    if (configured) {
        config.clientId = "openshao-test";
        config.clientSecret = "openshao-secret";
    }
    return config;
}

void Put(testing::FakeSaveStore& store, const std::string& path, const std::string& text) {
    std::string error;
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(text.data());
    store.Write(path, std::span<const std::uint8_t>(bytes, text.size()), error);
}

struct Harness {
    testing::FakeSaveStore store;
    testing::FakeSaveStoreFactory factory{store};
    testing::FakeDriveGateway drive;
    testing::FakeHttpTransport http;
    testing::FakeVault vault;
    testing::FakeClock clock;
    testing::FakeBrowser browser;
    testing::FakeCallbackListener listener;
    testing::FakeRandomSource random{std::vector<std::uint8_t>(32, 7)};
    OAuthConfig config = Config();
    OAuthSession session{http, clock, vault, config};
    LoginService login{session, browser, listener, random, 2000};
    bool automatic = false;
    int autoWrites = 0;
    std::filesystem::path statePath;
    std::unique_ptr<SyncController> controller;

    explicit Harness(const char* name, bool configured = true)
        : config(Config(configured)), session{http, clock, vault, config} {
        statePath = std::filesystem::temp_directory_path() /
                    (std::string("openshao-sync-controller-") + name + ".json");
        std::error_code ignored;
        std::filesystem::remove(statePath, ignored);
    }

    ~Harness() {
        controller.reset();
        std::error_code ignored;
        std::filesystem::remove(statePath, ignored);
    }

    void Create() {
        controller = std::make_unique<SyncController>(
            session, login, drive, factory, clock, random, statePath,
            [this] { return automatic; },
            [this](bool value, std::string& error) {
                automatic = value;
                ++autoWrites;
                error.clear();
                return true;
            });
    }

    std::shared_ptr<const SyncView> View() const { return controller->View(); }
};

void SignIn(Harness& h) {
    h.http.Enqueue({302,
                    {{"Location", "https://accounts.google.com/v3/signin/identifier"}},
                    ""});
    h.http.Enqueue({200,
                    {},
                    R"({"access_token":"access-1","refresh_token":"refresh-1",)"
                    R"("expires_in":3600,"scope":"drive.appdata"})"});
    h.listener.onAccept = [&h]() -> std::optional<std::string> {
        return std::string(LoginService::kCallbackPath) + "?code=code-1&state=" +
               QueryValue(h.browser.urls.back(), "state");
    };
    h.controller->SignIn();
    Check(h.controller->WaitForIdle(std::chrono::milliseconds(5000)),
          "the sign-in job finishes");
}

}  // namespace

int main() {
    {
        Harness h("signed-out");
        Put(h.store, "E/UDATA/a.dat", "alpha");
        h.Create();
        h.controller->Initialize();

        auto view = h.View();
        Check(view && !view->signedIn && view->status == SyncStatus::SignedOut &&
                  view->account.empty() && !view->automatic && !view->busy,
              "a fresh controller starts signed out with automatic off");

        h.controller->SyncNow();
        view = h.View();
        Check(view->dialog && view->status == SyncStatus::SignedOut && !view->busy &&
                  h.factory.opens == 0,
              "sync while signed out opens the sign-in dialog without a job");
        h.controller->CloseDialog();

        SignIn(h);
        view = h.View();
        Check(view->signedIn && view->status == SyncStatus::Success &&
                  view->account == "Google Drive" && !view->busy && !view->dialog,
              "a completed sign-in runs the first sync");
        Check(h.vault.stored() && h.store.files_.count("E/UDATA/a.dat") == 1,
              "the first sync publishes the local saves and keeps the refresh token");

        const int writes = h.drive.writes;
        h.controller->SetAutomatic(true);
        view = h.View();
        Check(view->automatic && h.automatic && h.autoWrites == 1,
              "the automatic preference is persisted");
        h.controller->RunAutomatic();
        Check(h.controller->WaitForIdle(std::chrono::milliseconds(5000)),
              "the automatic job finishes");
        view = h.View();
        Check(view->status == SyncStatus::Success && h.drive.writes == writes,
              "automatic sync makes no remote write when nothing changed");

        h.controller->SignOut();
        h.controller->WaitForIdle(std::chrono::seconds(5));
        view = h.View();
        Check(!view->signedIn && view->status == SyncStatus::SignedOut && !h.vault.stored(),
              "sign out removes the vault entry and returns to the signed-out row");
    }

    {
        Harness h("not-configured", false);
        h.Create();
        h.controller->Initialize();
        h.controller->SignIn();
        Check(h.controller->WaitForIdle(std::chrono::milliseconds(5000)),
              "the unconfigured sign-in job finishes");
        const auto view = h.View();
        Check(view && !view->signedIn && view->status == SyncStatus::SignedOut && !view->busy &&
                  view->dialog && view->messageKey == "sync.message_not_configured" &&
                  view->message == "sign-in is not configured",
              "an unconfigured build reports the missing client id in the dialog");
        Check(h.browser.urls.empty() && h.listener.listens == 0,
              "an unconfigured build opens no browser and starts no loopback listener");
        h.controller->CloseDialog();
    }

    {
        Harness h("busy");
        std::string ignored;
        h.vault.Save("refresh-1", ignored);
        Put(h.store, "E/UDATA/a.dat", "alpha");
        h.Create();
        h.controller->Initialize();
        auto view = h.View();
        Check(view->signedIn && view->status == SyncStatus::Idle,
              "a vaulted refresh token restores the signed-in row");

        h.factory.folderBusy = true;
        h.controller->SyncNow();
        Check(h.controller->WaitForIdle(std::chrono::milliseconds(5000)),
              "the busy check completes");
        view = h.View();
        Check(view->status == SyncStatus::Busy && view->messageKey == "sync.status_busy" &&
                  view->lastResult == "busy",
              "a locked save folder reports busy without failing the session");

        h.factory.folderBusy = false;
        h.controller->SyncNow();
        Check(h.controller->WaitForIdle(std::chrono::milliseconds(5000)),
              "the retry completes");
        view = h.View();
        Check(view->status == SyncStatus::Success && view->signedIn,
              "the retry publishes the saves");
    }

    {
        Harness h("throwing");
        std::string ignored;
        h.vault.Save("refresh-1", ignored);
        Put(h.store, "E/UDATA/a.dat", "alpha");
        h.store.throwOnList = true;
        h.Create();
        h.controller->Initialize();

        h.controller->SyncNow();
        Check(h.controller->WaitForIdle(std::chrono::milliseconds(5000)),
              "the throwing sync job finishes");
        const auto view = h.View();
        Check(view->status == SyncStatus::Error && view->lastResult == "error",
              "an adapter exception reports a sync error");
        Check(h.factory.opens == 1 && h.factory.closes == 1,
              "an adapter exception still releases the save folder");
    }

    {
        Harness h("offline");
        std::string ignored;
        h.vault.Save("refresh-1", ignored);
        Put(h.store, "E/UDATA/a.dat", "alpha");
        h.drive.failSnapshotCreate = true;
        h.Create();
        h.controller->Initialize();

        h.controller->SyncNow();
        Check(h.controller->WaitForIdle(std::chrono::milliseconds(5000)),
              "the failing upload completes");
        auto view = h.View();
        Check(view->status == SyncStatus::Offline &&
                  view->messageKey == "sync.status_offline" && view->signedIn,
              "a network failure keeps the session and reports offline");

        h.drive.failSnapshotCreate = false;
        h.controller->SyncNow();
        Check(h.controller->WaitForIdle(std::chrono::milliseconds(5000)),
              "the retry after a network failure completes");
        view = h.View();
        Check(view->status == SyncStatus::Success && view->lastResult == "success",
              "a retry after a network failure succeeds");
    }

    {
        Harness h("unauthorized");
        std::string ignored;
        h.vault.Save("refresh-1", ignored);
        Put(h.store, "E/UDATA/a.dat", "alpha");
        h.Create();
        h.controller->Initialize();
        h.drive.failFind = SyncErrorCode::Unauthorized;
        h.controller->SyncNow();
        Check(h.controller->WaitForIdle(std::chrono::milliseconds(5000)),
              "the rejected token check completes");
        const auto view = h.View();
        Check(!view->signedIn && view->status == SyncStatus::SignedOut &&
                  view->lastResult == "signed_out" && !view->signInFailed,
              "a rejected token returns to the signed-out row without flagging the keys");
    }

    {
        Harness h("rejected-keys");
        h.http.Enqueue({302,
                        {{"Location",
                          "https://accounts.google.com/signin/oauth/error?authError=invalid_client"}},
                        ""});
        h.Create();
        h.controller->Initialize();
        h.controller->SignIn();
        Check(h.controller->WaitForIdle(std::chrono::milliseconds(5000)),
              "the rejected-key sign-in finishes");
        auto view = h.View();
        Check(!view->signedIn && view->status == SyncStatus::SignedOut && view->signInFailed &&
                  view->messageKey == "sync.message_sign_in_failed" &&
                  view->message == "Google rejected the API keys",
              "rejected keys are reported as a sign-in failure");
        SignIn(h);
        view = h.View();
        Check(view->signedIn && !view->signInFailed,
              "a successful sign-in clears the failure flag");
    }

    {
        Harness h("cancel-login");
        h.http.Enqueue({302,
                        {{"Location", "https://accounts.google.com/v3/signin/identifier"}},
                        ""});
        h.listener.onAccept = [&h]() -> std::optional<std::string> {
            h.controller->Cancel();
            return std::nullopt;
        };
        h.Create();
        h.controller->Initialize();
        h.controller->SignIn();
        Check(h.controller->WaitForIdle(std::chrono::milliseconds(5000)),
              "the cancelled sign-in finishes");
        const auto view = h.View();
        Check(!view->signedIn && view->status == SyncStatus::SignedOut &&
                  view->messageKey.empty() && !h.vault.stored() && !view->signInFailed,
              "cancelling sign-in returns to the signed-out row without an error");
    }

    if (failures)
        std::cerr << failures << " sync controller check(s) failed\n";
    else
        std::cout << "PASS: verified the sync controller, sign-in, automation and sign-out\n";
    return failures ? 1 : 0;
}
