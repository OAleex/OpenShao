#include "google_drive_client.h"
#include "mods/json.h"
#include "sync/domain/url.h"
#include <charconv>
#include <cstddef>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

namespace openshao::sync {
namespace {

constexpr std::string_view kApiBase = "https://www.googleapis.com/drive/v3";
constexpr std::string_view kUploadBase = "https://www.googleapis.com/upload/drive/v3";
constexpr std::string_view kFileFields = "id,name,version,modifiedTime,size,appProperties";
constexpr std::uint64_t kMaxDownloadBytes = 512ull * 1024 * 1024;
constexpr std::string_view kBoundary = "openshao-sync-8f3c1d9a7b2e4c60";

void Reset(DriveFailure& failure) { failure = {}; }

bool Fail(DriveFailure& failure, SyncErrorCode code, std::string message, int status = 0) {
    failure.code = code;
    failure.status = status;
    failure.message = std::move(message);
    return false;
}

void MapStatus(int status, DriveFailure& failure) {
    failure.status = status;
    if (status == 401) {
        failure.code = SyncErrorCode::Unauthorized;
        failure.message = "sign in again";
    } else if (status == 403) {
        failure.code = SyncErrorCode::Forbidden;
        failure.message = "the Google account refused access to its app data";
    } else if (status == 404) {
        failure.code = SyncErrorCode::Protocol;
        failure.message = "the remote file is missing";
    } else if (status == 409) {
        failure.code = SyncErrorCode::Conflict;
        failure.message = "the remote saves changed on another device";
    } else if (status == 429) {
        failure.code = SyncErrorCode::Offline;
        failure.message = "Google Drive asked to slow down";
    } else if (status >= 500) {
        failure.code = SyncErrorCode::Offline;
        failure.message = "Google Drive is unavailable";
    } else {
        failure.code = SyncErrorCode::Protocol;
        failure.message = "Google Drive refused the request";
    }
}

void MapOAuth(const OAuthFailure& oauth, DriveFailure& failure) {
    if (oauth.error == OAuthError::Transport) {
        Fail(failure, SyncErrorCode::Offline, "the network request failed");
    } else if (oauth.error == OAuthError::Reauthorization ||
               oauth.error == OAuthError::InvalidGrant) {
        Fail(failure, SyncErrorCode::Unauthorized, "sign in again");
    } else if (oauth.status) {
        MapStatus(oauth.status, failure);
    } else {
        Fail(failure, SyncErrorCode::Protocol, "the Google sign-in request failed");
    }
}

std::string JsonString(std::string_view value) {
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    for (const char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(static_cast<unsigned char>(c) >> 4) & 0x0F]);
                    out.push_back(kHex[static_cast<unsigned char>(c) & 0x0F]);
                } else {
                    out.push_back(c);
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

void AppendProperty(std::string& json, const char* key, const std::string& value) {
    if (!json.empty()) json += ',';
    json += JsonString(key);
    json += ':';
    json += JsonString(value);
}

std::string MetadataJson(const DriveMetadata& metadata, bool includeParents) {
    std::string app;
    AppendProperty(app, "openshaoKind", metadata.kind);
    AppendProperty(app, "openshaoLogicalId", metadata.logicalId);
    AppendProperty(app, "openshaoSchemaVersion", std::to_string(metadata.schemaVersion));
    if (!metadata.snapshotId.empty())
        AppendProperty(app, "openshaoSnapshotId", metadata.snapshotId);
    if (!metadata.deviceId.empty()) AppendProperty(app, "openshaoDeviceId", metadata.deviceId);
    if (!metadata.checksum.empty()) AppendProperty(app, "openshaoChecksum", metadata.checksum);

    std::string json = "{\"name\":";
    json += JsonString(metadata.name);
    if (includeParents) json += ",\"parents\":[\"appDataFolder\"]";
    json += ",\"appProperties\":{";
    json += app;
    json += "}}";
    return json;
}

std::string MultipartBody(const std::string& metadataJson, std::string_view bytes) {
    std::string body;
    body.reserve(metadataJson.size() + bytes.size() + 256);
    body += "--";
    body += kBoundary;
    body += "\r\nContent-Type: application/json; charset=UTF-8\r\n\r\n";
    body += metadataJson;
    body += "\r\n--";
    body += kBoundary;
    body += "\r\nContent-Type: application/zip\r\n\r\n";
    body.append(bytes.data(), bytes.size());
    body += "\r\n--";
    body += kBoundary;
    body += "--\r\n";
    return body;
}

std::string TextOr(const mods::Json& object, const char* key, std::string fallback = {}) {
    if (!object.Has(key)) return fallback;
    if (const auto* text = std::get_if<std::string>(&object.At(key).value)) return *text;
    return fallback;
}

std::uint64_t SizeOr(const mods::Json& object, const char* key) {
    const std::string text = TextOr(object, key);
    std::uint64_t value = 0;
    const auto* begin = text.data();
    const auto* end = begin + text.size();
    const auto parsed = std::from_chars(begin, end, value);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != end) return 0;
    return value;
}

bool ParseRemoteFile(const mods::Json& json, RemoteFile& out, DriveFailure& failure) {
    try {
        if (!json.Has("id")) return Fail(failure, SyncErrorCode::Protocol, "the Drive reply has no id");
        out = {};
        out.id = TextOr(json, "id");
        out.name = TextOr(json, "name");
        out.version = TextOr(json, "version");
        out.modifiedTime = TextOr(json, "modifiedTime");
        out.size = SizeOr(json, "size");
        if (json.Has("appProperties")) {
            const auto& properties = json.At("appProperties");
            out.snapshotId = TextOr(properties, "openshaoSnapshotId");
            out.checksum = TextOr(properties, "openshaoChecksum");
            out.deviceId = TextOr(properties, "openshaoDeviceId");
        }
        if (out.id.empty()) return Fail(failure, SyncErrorCode::Protocol, "the Drive reply has no id");
        return true;
    } catch (const std::exception&) {
        return Fail(failure, SyncErrorCode::CorruptRemote, "the Drive reply is not valid JSON");
    }
}

std::string VersionOf(std::string_view body) {
    try {
        const mods::Json json = mods::Json::Parse(body);
        return TextOr(json, "version");
    } catch (const std::exception&) {
        return {};
    }
}

}  // namespace

bool SafeDriveId(std::string_view id) {
    if (id.empty() || id.size() > 256) return false;
    for (const char c : id) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                        (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

GoogleDriveClient::GoogleDriveClient(AuthTransport& auth) : auth_(auth) {}

bool GoogleDriveClient::Send(const HttpRequest& request, HttpResponse& response,
                             DriveFailure& failure) {
    Reset(failure);
    OAuthFailure oauth;
    if (!auth_.AuthorizedSend(request, response, oauth)) {
        MapOAuth(oauth, failure);
        return false;
    }
    return true;
}

bool GoogleDriveClient::FindManifest(std::string_view logicalId, RemoteFile& out,
                                     DriveFailure& failure) {
    Reset(failure);
    out = {};
    const std::string query =
        "trashed=false and 'appDataFolder' in parents"
        " and appProperties has { key='openshaoKind' and value='manifest' }"
        " and appProperties has { key='openshaoLogicalId' and value='" +
        std::string(logicalId) + "' }";
    return ListByProperty(query, "manifest", out, failure);
}

bool GoogleDriveClient::FindSnapshot(std::string_view logicalId, std::string_view snapshotId,
                                     RemoteFile& out, DriveFailure& failure) {
    Reset(failure);
    out = {};
    const std::string query =
        "trashed=false and 'appDataFolder' in parents"
        " and appProperties has { key='openshaoKind' and value='snapshot' }"
        " and appProperties has { key='openshaoLogicalId' and value='" +
        std::string(logicalId) +
        "' }"
        " and appProperties has { key='openshaoSnapshotId' and value='" +
        std::string(snapshotId) + "' }";
    if (!ListByProperty(query, "snapshot", out, failure)) return false;
    if (out.id.empty())
        return Fail(failure, SyncErrorCode::CorruptRemote, "the remote snapshot is missing");
    return true;
}

bool GoogleDriveClient::ListByProperty(const std::string& query, const char* kind,
                                       RemoteFile& out, DriveFailure& failure) {
    HttpRequest request;
    request.method = "GET";
    request.url = std::string(kApiBase) + "/files?spaces=appDataFolder&pageSize=10&fields=" +
                  FormEncode(std::string("files(") + std::string(kFileFields) + ")") + "&q=" +
                  FormEncode(query);
    HttpResponse response;
    if (!Send(request, response, failure)) return false;

    try {
        const mods::Json json = mods::Json::Parse(response.body);
        if (!json.Has("files"))
            return Fail(failure, SyncErrorCode::CorruptRemote, "the Drive list reply has no files");
        const auto& files = json.At("files").Items();
        if (files.empty()) return true;
        if (files.size() > 1)
            return Fail(failure, SyncErrorCode::CorruptRemote,
                        std::string("more than one remote ") + kind + " exists for this save set");
        return ParseRemoteFile(files.front(), out, failure);
    } catch (const std::exception&) {
        return Fail(failure, SyncErrorCode::CorruptRemote, "the Drive list reply is not valid JSON");
    }
}

bool GoogleDriveClient::Download(std::string_view fileId, std::string& bytes,
                                 DriveFailure& failure) {
    Reset(failure);
    bytes.clear();
    if (!SafeDriveId(fileId))
        return Fail(failure, SyncErrorCode::Protocol, "the remote file id is not valid");

    HttpRequest request;
    request.method = "GET";
    request.url = std::string(kApiBase) + "/files/" + std::string(fileId) + "?alt=media";
    HttpResponse response;
    if (!Send(request, response, failure)) return false;
    if (response.body.size() > kMaxDownloadBytes)
        return Fail(failure, SyncErrorCode::CorruptRemote, "the remote bundle is too large");
    bytes = std::move(response.body);
    return true;
}

bool GoogleDriveClient::Upload(const std::string& url, const std::string& method,
                               const DriveMetadata& metadata, bool includeParents,
                               std::string_view bytes, RemoteFile& out,
                               DriveFailure& failure) {
    Reset(failure);
    out = {};
    const std::string metadataJson = MetadataJson(metadata, includeParents);
    const std::string body = MultipartBody(metadataJson, bytes);
    const std::string marker = std::string("--") + std::string(kBoundary);
    if (std::string_view(bytes).find(marker) != std::string_view::npos)
        return Fail(failure, SyncErrorCode::Protocol,
                    "the snapshot bytes contain the upload boundary");

    HttpRequest request;
    request.method = method;
    request.url = url;
    request.headers.push_back(
        {"Content-Type", "multipart/related; boundary=" + std::string(kBoundary)});
    request.body = body;
    HttpResponse response;
    if (!Send(request, response, failure)) return false;
    try {
        return ParseRemoteFile(mods::Json::Parse(response.body), out, failure);
    } catch (const std::exception&) {
        return Fail(failure, SyncErrorCode::CorruptRemote, "the Drive reply is not valid JSON");
    }
}

bool GoogleDriveClient::CreateSnapshot(const DriveMetadata& metadata, std::string_view bytes,
                                       RemoteFile& out, DriveFailure& failure) {
    const std::string url = std::string(kUploadBase) + "/files?uploadType=multipart&fields=" +
                            FormEncode(kFileFields);
    return Upload(url, "POST", metadata, true, bytes, out, failure);
}

bool GoogleDriveClient::WriteManifest(const RemoteFile& current, const DriveMetadata& metadata,
                                      std::string_view bytes, RemoteFile& out,
                                      DriveFailure& failure) {
    Reset(failure);
    if (current.id.empty()) {
        const std::string url = std::string(kUploadBase) + "/files?uploadType=multipart&fields=" +
                                FormEncode(kFileFields);
        return Upload(url, "POST", metadata, true, bytes, out, failure);
    }
    if (!SafeDriveId(current.id))
        return Fail(failure, SyncErrorCode::Protocol, "the remote file id is not valid");

    HttpRequest head;
    head.method = "GET";
    head.url = std::string(kApiBase) + "/files/" + current.id + "?fields=version";
    HttpResponse headResponse;
    if (!Send(head, headResponse, failure)) {
        if (failure.status == 404)
            return Fail(failure, SyncErrorCode::Conflict,
                        "the remote saves changed on another device", 404);
        return false;
    }
    const std::string headVersion = VersionOf(headResponse.body);
    if (headVersion.empty())
        return Fail(failure, SyncErrorCode::CorruptRemote, "the Drive reply has no version");
    if (headVersion != current.version)
        return Fail(failure, SyncErrorCode::Conflict,
                    "the remote saves changed on another device", 409);

    const std::string url = std::string(kUploadBase) + "/files/" + current.id +
                            "?uploadType=multipart&fields=" + FormEncode(kFileFields);
    const bool ok = Upload(url, "PATCH", metadata, false, bytes, out, failure);
    if (!ok && failure.status == 404)
        return Fail(failure, SyncErrorCode::Conflict,
                    "the remote saves changed on another device", 404);
    return ok;
}

}  // namespace openshao::sync
