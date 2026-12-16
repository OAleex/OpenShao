#pragma once
#include "sync/ports/auth_transport.h"
#include "sync/ports/drive_gateway.h"
#include <string>

namespace openshao::sync {

// Google Drive v3 client restricted to the app data folder.
class GoogleDriveClient final : public DriveGateway {
public:
    explicit GoogleDriveClient(AuthTransport& auth);

    bool FindManifest(std::string_view logicalId, RemoteFile& out,
                      DriveFailure& failure) override;
    bool FindSnapshot(std::string_view logicalId, std::string_view snapshotId, RemoteFile& out,
                      DriveFailure& failure) override;
    bool Download(std::string_view fileId, std::string& bytes, DriveFailure& failure) override;
    bool CreateSnapshot(const DriveMetadata& metadata, std::string_view bytes, RemoteFile& out,
                        DriveFailure& failure) override;
    bool WriteManifest(const RemoteFile& current, const DriveMetadata& metadata,
                       std::string_view bytes, RemoteFile& out, DriveFailure& failure) override;

private:
    bool Send(const HttpRequest& request, HttpResponse& response, DriveFailure& failure);
    bool ListByProperty(const std::string& query, const char* kind, RemoteFile& out,
                        DriveFailure& failure);
    bool Upload(const std::string& url, const std::string& method, const DriveMetadata& metadata,
                bool includeParents, std::string_view bytes, RemoteFile& out,
                DriveFailure& failure);

    AuthTransport& auth_;
};

// True for a Drive object id made of URL-safe characters only.
bool SafeDriveId(std::string_view id);

}  // namespace openshao::sync
