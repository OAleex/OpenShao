#include "sync/adapters/google_drive_client.h"
#include "support/fake_ports.h"
#include <iostream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

using openshao::sync::DriveFailure;
using openshao::sync::DriveMetadata;
using openshao::sync::GoogleDriveClient;
using openshao::sync::HttpResponse;
using openshao::sync::OAuthFailure;
using openshao::sync::RemoteFile;
using openshao::sync::SyncErrorCode;
using openshao::sync::testing::FakeAuthTransport;

constexpr char kSnapshotJson[] =
    "{\"id\":\"snap_1\",\"name\":\"openshao-saves-x.zip\",\"version\":\"7\","
    "\"modifiedTime\":\"2026-12-07T00:00:00Z\",\"size\":\"3\","
    "\"appProperties\":{\"openshaoSnapshotId\":\"AAECAwQFBgcICQoLDA0ODw\","
    "\"openshaoChecksum\":\"sha256:abc\",\"openshaoDeviceId\":\"device\"}}";

DriveMetadata SnapshotMetadata() {
    DriveMetadata metadata;
    metadata.name = "openshao-saves-x.zip";
    metadata.kind = "snapshot";
    metadata.logicalId = "openshao-saves-v1";
    metadata.snapshotId = "AAECAwQFBgcICQoLDA0ODw";
    metadata.deviceId = "8a7b6c5d-0000-4000-8000-000000000000";
    metadata.checksum = "sha256:abc";
    return metadata;
}

bool Contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

}  // namespace

int main() {
    using namespace openshao::sync;

    {
        FakeAuthTransport auth;
        GoogleDriveClient drive(auth);
        HttpResponse reply;
        reply.status = 200;
        reply.body = std::string("{\"files\":[") + kSnapshotJson + "]}";
        auth.Enqueue(reply);

        RemoteFile manifest;
        DriveFailure failure;
        Check(drive.FindManifest("openshao-saves-v1", manifest, failure) &&
                  !failure && manifest.id == "snap_1" && manifest.version == "7" &&
                  manifest.size == 3 && manifest.snapshotId == "AAECAwQFBgcICQoLDA0ODw" &&
                  manifest.checksum == "sha256:abc",
              "a manifest listing is parsed into the remote file");
        Check(auth.requests.size() == 1 && auth.requests[0].method == "GET" &&
                  Contains(auth.requests[0].url, "spaces=appDataFolder") &&
                  Contains(auth.requests[0].url, "appProperties"),
              "the manifest lookup filters the app data folder by app properties");
    }

    {
        FakeAuthTransport auth;
        GoogleDriveClient drive(auth);
        HttpResponse reply;
        reply.status = 200;
        reply.body = "{\"files\":[]}";
        auth.Enqueue(reply);

        RemoteFile manifest;
        DriveFailure failure;
        Check(drive.FindManifest("openshao-saves-v1", manifest, failure) && !failure &&
                  manifest.id.empty(),
              "an absent manifest is not an error");
    }

    {
        FakeAuthTransport auth;
        GoogleDriveClient drive(auth);
        HttpResponse reply;
        reply.status = 200;
        reply.body = std::string("{\"files\":[") + kSnapshotJson + "," + kSnapshotJson + "]}";
        auth.Enqueue(reply);

        RemoteFile manifest;
        DriveFailure failure;
        Check(!drive.FindManifest("openshao-saves-v1", manifest, failure) &&
                  failure.code == SyncErrorCode::CorruptRemote,
              "two remote manifests are reported as corrupt");
    }

    {
        FakeAuthTransport auth;
        GoogleDriveClient drive(auth);
        HttpResponse reply;
        reply.status = 200;
        reply.body = "bundle-bytes";
        auth.Enqueue(reply);

        std::string bytes;
        DriveFailure failure;
        Check(drive.Download("snap_1", bytes, failure) && !failure && bytes == "bundle-bytes" &&
                  Contains(auth.requests[0].url, "/files/snap_1?alt=media"),
              "a snapshot downloads through the media endpoint");
    }

    {
        FakeAuthTransport auth;
        GoogleDriveClient drive(auth);
        std::string bytes;
        DriveFailure failure;
        Check(!drive.Download("snap_1/../x", bytes, failure) &&
                  failure.code == SyncErrorCode::Protocol && auth.requests.empty(),
              "an unsafe file id is refused before any request");
    }

    {
        FakeAuthTransport auth;
        GoogleDriveClient drive(auth);
        OAuthFailure denied;
        denied.error = OAuthError::HttpStatus;
        denied.status = 403;
        auth.SetFailure(denied);

        std::string bytes;
        DriveFailure failure;
        Check(!drive.Download("snap_1", bytes, failure) &&
                  failure.code == SyncErrorCode::Forbidden && failure.status == 403,
              "a refused account maps to forbidden");
    }

    {
        FakeAuthTransport auth;
        GoogleDriveClient drive(auth);
        HttpResponse reply;
        reply.status = 200;
        reply.body = kSnapshotJson;
        auth.Enqueue(reply);

        const std::string bytes = "zip";
        RemoteFile created;
        DriveFailure failure;
        Check(drive.CreateSnapshot(SnapshotMetadata(), bytes, created, failure) && !failure &&
                  created.id == "snap_1" && auth.requests[0].method == "POST" &&
                  Contains(auth.requests[0].url, "/upload/drive/v3/files") &&
                  Contains(auth.requests[0].url, "uploadType=multipart"),
              "a snapshot is created through the multipart upload endpoint");
        Check(Contains(auth.requests[0].body, "\"parents\":[\"appDataFolder\"]") &&
                  Contains(auth.requests[0].body, "\"openshaoKind\":\"snapshot\"") &&
                  Contains(auth.requests[0].body, "zip"),
              "the upload carries the app data parent, properties and bytes");
    }

    {
        FakeAuthTransport auth;
        GoogleDriveClient drive(auth);
        HttpResponse reply;
        reply.status = 200;
        reply.body = kSnapshotJson;
        auth.Enqueue(reply);

        RemoteFile current;
        RemoteFile written;
        DriveFailure failure;
        Check(drive.WriteManifest(current, SnapshotMetadata(), "manifest", written, failure) &&
                  !failure && auth.requests.size() == 1 &&
                  auth.requests[0].method == "POST" &&
                  Contains(auth.requests[0].body, "\"openshaoKind\":\"snapshot\""),
              "a missing manifest is created");
    }

    {
        FakeAuthTransport auth;
        GoogleDriveClient drive(auth);
        HttpResponse head;
        head.status = 200;
        head.body = "{\"version\":\"7\"}";
        auth.Enqueue(head);
        HttpResponse updated;
        updated.status = 200;
        updated.body = kSnapshotJson;
        auth.Enqueue(updated);

        RemoteFile current;
        current.id = "manifest_1";
        current.version = "7";
        RemoteFile written;
        DriveFailure failure;
        Check(drive.WriteManifest(current, SnapshotMetadata(), "manifest", written, failure) &&
                  !failure && auth.requests.size() == 2 &&
                  auth.requests[0].method == "GET" &&
                  Contains(auth.requests[0].url, "fields=version") &&
                  auth.requests[1].method == "PATCH" &&
                  Contains(auth.requests[1].url, "/files/manifest_1") &&
                  !Contains(auth.requests[1].body, "\"parents\""),
              "a current manifest is replaced conditionally without changing its parent");
    }

    {
        FakeAuthTransport auth;
        GoogleDriveClient drive(auth);
        HttpResponse head;
        head.status = 200;
        head.body = "{\"version\":\"8\"}";
        auth.Enqueue(head);

        RemoteFile current;
        current.id = "manifest_1";
        current.version = "7";
        RemoteFile written;
        DriveFailure failure;
        Check(!drive.WriteManifest(current, SnapshotMetadata(), "manifest", written, failure) &&
                  failure.code == SyncErrorCode::Conflict && auth.requests.size() == 1,
              "a stale manifest version stops the update without a write");
    }

    {
        FakeAuthTransport auth;
        GoogleDriveClient drive(auth);
        HttpResponse missing;
        missing.status = 200;
        missing.body = "{}";
        auth.Enqueue(missing);

        RemoteFile current;
        current.id = "manifest_1";
        current.version = "7";
        RemoteFile written;
        DriveFailure failure;
        Check(!drive.WriteManifest(current, SnapshotMetadata(), "manifest", written, failure) &&
                  failure.code == SyncErrorCode::CorruptRemote,
              "a reply without an id is rejected");
    }

    if (failures)
        std::cerr << failures << " sync Drive check(s) failed\n";
    else
        std::cout << "PASS: verified the Google Drive app data client\n";
    return failures ? 1 : 0;
}
