#pragma once
#include "sync/domain/clock.h"
#include "sync/ports/auth_transport.h"
#include "sync/ports/browser.h"
#include "sync/ports/callback_listener.h"
#include "sync/ports/drive_gateway.h"
#include "sync/ports/http_transport.h"
#include "sync/ports/random_source.h"
#include "sync/ports/save_store.h"
#include "sync/ports/save_store_factory.h"
#include "sync/ports/vault.h"
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace openshao::sync::testing {

class FakeClock final : public Clock {
public:
    FakeClock() : now_(std::chrono::system_clock::from_time_t(0)) {}
    explicit FakeClock(std::chrono::system_clock::time_point now) : now_(now) {}

    std::chrono::system_clock::time_point Now() const override { return now_; }
    void Set(std::chrono::system_clock::time_point now) { now_ = now; }
    void Advance(std::chrono::seconds by) { now_ += by; }

private:
    std::chrono::system_clock::time_point now_;
};

class FakeRandomSource final : public RandomSource {
public:
    explicit FakeRandomSource(std::vector<std::uint8_t> bytes) : bytes_(std::move(bytes)) {
        if (bytes_.empty()) throw std::invalid_argument("FakeRandomSource needs bytes");
    }

    void Fill(std::span<std::uint8_t> bytes) override {
        for (auto& byte : bytes) {
            byte = bytes_[at_];
            at_ = (at_ + 1) % bytes_.size();
        }
    }

private:
    std::vector<std::uint8_t> bytes_;
    std::size_t at_ = 0;
};

class FakeHttpTransport final : public HttpTransport {
public:
    void Enqueue(HttpResponse response) { queued_.push_back(std::move(response)); }

    HttpResponse Send(const HttpRequest& request) override {
        requests.push_back(request);
        if (queued_.empty()) throw std::runtime_error("FakeHttpTransport has no queued response");
        HttpResponse response = queued_.front();
        queued_.pop_front();
        return response;
    }

    std::vector<HttpRequest> requests;

private:
    std::deque<HttpResponse> queued_;
};

class FakeAuthTransport final : public AuthTransport {
public:
    void Enqueue(HttpResponse response) { queued_.push_back(std::move(response)); }
    void SetFailure(OAuthFailure failure) { failure_ = std::move(failure); }

    bool AuthorizedSend(const HttpRequest& request, HttpResponse& response,
                        OAuthFailure& failure) override {
        requests.push_back(request);
        if (failure_) {
            failure = *failure_;
            return false;
        }
        if (queued_.empty()) throw std::runtime_error("FakeAuthTransport has no queued response");
        response = queued_.front();
        queued_.pop_front();
        if (response.status >= 400) {
            failure.error = OAuthError::HttpStatus;
            failure.status = response.status;
            return false;
        }
        failure = {};
        return true;
    }

    std::vector<HttpRequest> requests;

private:
    std::deque<HttpResponse> queued_;
    std::optional<OAuthFailure> failure_;
};

class FakeBrowser final : public Browser {
public:
    bool Open(std::string_view url, std::string& error) override {
        error.clear();
        urls.emplace_back(url);
        if (!succeed) {
            error = "no system browser launcher is available";
            return false;
        }
        return true;
    }

    std::vector<std::string> urls;
    bool succeed = true;
};

class FakeCallbackListener final : public CallbackListener {
public:
    bool Listen(std::uint16_t port, std::string& error) override {
        error.clear();
        port_ = port ? port : 5555;
        open_ = true;
        ++listens;
        return true;
    }

    std::uint16_t port() const override { return port_; }

    bool Accept(std::string_view, int, std::string& target, std::string& error) override {
        error.clear();
        ++accepts;
        if (onAccept) {
            std::optional<std::string> reply = onAccept();
            if (reply) {
                target = std::move(*reply);
                open_ = false;
                return true;
            }
        }
        error = "the sign-in callback timed out";
        return false;
    }

    void Close() override { open_ = false; }

    // Returns the request target, or nothing to simulate a timeout.
    std::function<std::optional<std::string>()> onAccept;
    std::uint16_t port_ = 0;
    bool open_ = false;
    int listens = 0;
    int accepts = 0;
};

class FakeDriveGateway final : public DriveGateway {
public:
    struct Object {
        std::string bytes;
        std::string kind;
        std::string logicalId;
        std::string name;
        std::string snapshotId;
        std::string checksum;
        std::string deviceId;
        std::string modifiedTime = "2026-12-07T00:00:00Z";
        int version = 1;
    };

    bool FindManifest(std::string_view logicalId, RemoteFile& out,
                      DriveFailure& failure) override {
        return Find("manifest", logicalId, {}, out, failure);
    }

    bool FindSnapshot(std::string_view logicalId, std::string_view snapshotId, RemoteFile& out,
                      DriveFailure& failure) override {
        return Find("snapshot", logicalId, snapshotId, out, failure);
    }

    bool Download(std::string_view fileId, std::string& bytes, DriveFailure& failure) override {
        ++downloads;
        if (failDownload != SyncErrorCode::None) {
            failure.code = failDownload;
            failure.message = "injected download failure";
            return false;
        }
        const auto found = objects.find(std::string(fileId));
        if (found == objects.end()) {
            failure.code = SyncErrorCode::Protocol;
            failure.status = 404;
            failure.message = "the remote file is missing";
            return false;
        }
        bytes = found->second.bytes;
        return true;
    }

    bool CreateSnapshot(const DriveMetadata& metadata, std::string_view bytes, RemoteFile& out,
                        DriveFailure& failure) override {
        ++writes;
        if (onSnapshotCreate) onSnapshotCreate();
        if (failSnapshotCreate) {
            failure.code = SyncErrorCode::Offline;
            failure.message = "injected create failure";
            return false;
        }
        Object object;
        object.bytes = std::string(bytes);
        object.kind = metadata.kind;
        object.logicalId = metadata.logicalId;
        object.name = metadata.name;
        object.snapshotId = metadata.snapshotId;
        object.checksum = metadata.checksum;
        object.deviceId = metadata.deviceId;
        const std::string id = "snap_" + std::to_string(next_++);
        objects[id] = std::move(object);
        Fill(id, objects[id], out);
        return true;
    }

    bool WriteManifest(const RemoteFile& current, const DriveMetadata& metadata,
                       std::string_view bytes, RemoteFile& out, DriveFailure& failure) override {
        ++manifestWrites;
        if (failManifestWrites > 0) {
            --failManifestWrites;
            failure.code = SyncErrorCode::Conflict;
            failure.status = 409;
            failure.message = "the remote saves changed on another device";
            return false;
        }
        if (current.id.empty()) {
            Object object;
            object.bytes = std::string(bytes);
            object.kind = metadata.kind;
            object.logicalId = metadata.logicalId;
            object.name = metadata.name;
            object.snapshotId = metadata.snapshotId;
            object.checksum = metadata.checksum;
            object.deviceId = metadata.deviceId;
            const std::string id = "manifest_" + std::to_string(next_++);
            objects[id] = std::move(object);
            Fill(id, objects[id], out);
            return true;
        }
        const auto found = objects.find(current.id);
        if (found == objects.end() || std::to_string(found->second.version) != current.version) {
            failure.code = SyncErrorCode::Conflict;
            failure.status = 409;
            failure.message = "the remote saves changed on another device";
            return false;
        }
        found->second.bytes = std::string(bytes);
        found->second.kind = metadata.kind;
        found->second.snapshotId = metadata.snapshotId;
        found->second.checksum = metadata.checksum;
        found->second.deviceId = metadata.deviceId;
        ++found->second.version;
        Fill(current.id, found->second, out);
        return true;
    }

    // Appends a byte so the remote checksum no longer matches the manifest.
    void Corrupt(const std::string& id) {
        const auto found = objects.find(id);
        if (found != objects.end()) found->second.bytes.push_back('\x01');
    }

    std::string ManifestId() const {
        for (const auto& [id, object] : objects)
            if (object.kind == "manifest") return id;
        return {};
    }

    std::string SnapshotId() const {
        const auto found = objects.find(ManifestId());
        return found == objects.end() ? std::string() : found->second.snapshotId;
    }

    std::string SnapshotObjectId() const {
        for (const auto& [id, object] : objects)
            if (object.kind == "snapshot") return id;
        return {};
    }

    std::map<std::string, Object> objects;
    int writes = 0;
    int downloads = 0;
    int manifestWrites = 0;
    int failManifestWrites = 0;
    bool failSnapshotCreate = false;
    std::function<void()> onSnapshotCreate;
    SyncErrorCode failDownload = SyncErrorCode::None;
    SyncErrorCode failFind = SyncErrorCode::None;

private:
    bool Find(std::string_view kind, std::string_view logicalId, std::string_view snapshotId,
              RemoteFile& out, DriveFailure& failure) {
        ++finds;
        if (failFind != SyncErrorCode::None) {
            failure.code = failFind;
            failure.message = "injected find failure";
            return false;
        }
        std::vector<std::pair<std::string, const Object*>> matches;
        for (const auto& entry : objects) {
            const Object& object = entry.second;
            if (object.kind != kind || object.logicalId != logicalId) continue;
            if (!snapshotId.empty() && object.snapshotId != snapshotId) continue;
            matches.emplace_back(entry.first, &object);
        }
        out = {};
        if (matches.empty()) return true;
        if (matches.size() > 1) {
            failure.code = SyncErrorCode::CorruptRemote;
            failure.message = "more than one remote object matches";
            return false;
        }
        Fill(matches.front().first, *matches.front().second, out);
        return true;
    }

    static void Fill(const std::string& id, const Object& object, RemoteFile& out) {
        out.id = id;
        out.name = object.name;
        out.version = std::to_string(object.version);
        out.modifiedTime = object.modifiedTime;
        out.size = object.bytes.size();
        out.snapshotId = object.snapshotId;
        out.checksum = object.checksum;
        out.deviceId = object.deviceId;
    }

    int next_ = 1;

public:
    int finds = 0;
};

class FakeVault final : public Vault {
public:
    bool Load(std::string& refreshToken, std::string& error) override {
        error.clear();
        if (!token_) {
            error = "no credential";
            return false;
        }
        refreshToken = *token_;
        return true;
    }

    bool Save(std::string_view refreshToken, std::string& error) override {
        error.clear();
        token_ = std::string(refreshToken);
        return true;
    }

    bool Erase(std::string& error) override {
        error.clear();
        token_.reset();
        return true;
    }

    bool stored() const { return token_.has_value(); }

private:
    std::optional<std::string> token_;
};

class FakeSaveStore final : public SaveStore {
public:
    bool List(std::vector<std::string>& savePaths, std::string& error) override {
        if (throwOnList) throw std::runtime_error("injected adapter failure");
        error.clear();
        savePaths.clear();
        for (const auto& entry : files_) savePaths.push_back(entry.first);
        return true;
    }

    bool Read(std::string_view savePath, std::vector<std::uint8_t>& bytes,
              std::string& error) override {
        error.clear();
        const auto found = files_.find(std::string(savePath));
        if (found == files_.end()) {
            error = "missing save";
            return false;
        }
        bytes.assign(found->second.begin(), found->second.end());
        return true;
    }

    bool Write(std::string_view savePath, std::span<const std::uint8_t> bytes,
               std::string& error) override {
        error.clear();
        if (failWritesAfter == 0) {
            failWritesAfter = -1;
            error = "injected write failure";
            return false;
        }
        if (failWritesAfter > 0) --failWritesAfter;
        files_[std::string(savePath)] = std::string(bytes.begin(), bytes.end());
        return true;
    }

    bool Remove(std::string_view savePath, std::string& error) override {
        error.clear();
        files_.erase(std::string(savePath));
        return true;
    }

    std::map<std::string, std::string> files_;
    // Number of successful writes before one injected failure; -1 disables it.
    int failWritesAfter = -1;
    bool throwOnList = false;
};

class FakeSaveStoreFactory final : public SaveStoreFactory {
public:
    explicit FakeSaveStoreFactory(FakeSaveStore& store) : store_(store) {}

    SaveStore* Open(std::string& error, bool& busy) override {
        error.clear();
        busy = false;
        ++opens;
        if (folderBusy) {
            busy = true;
            error = "the save folder is in use";
            return nullptr;
        }
        if (failOpen) {
            error = "cannot open the save folder";
            return nullptr;
        }
        return &store_;
    }

    void Close() override { ++closes; }

    FakeSaveStore& store_;
    bool folderBusy = false;
    bool failOpen = false;
    int opens = 0;
    int closes = 0;
};

}  // namespace openshao::sync::testing
