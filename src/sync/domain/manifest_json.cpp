#include "manifest_json.h"
#include "mods/json.h"
#include "file_ops.h"
#include "sync/domain/checksum.h"
#include "sync/domain/clock.h"
#include "sync/domain/ids.h"
#include "sync/domain/path.h"
#include <chrono>
#include <cstdint>
#include <exception>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace openshao::sync {
namespace {

bool Fail(ManifestResult& result, ManifestError error, std::string field = {}) {
    result.error = error;
    result.field = std::move(field);
    return false;
}

const mods::Json* Member(const mods::Json& object, const char* key) {
    return object.Has(key) ? &object.At(key) : nullptr;
}

bool RequiredString(const mods::Json& object, const char* key, std::string& value,
                    ManifestResult& result) {
    const mods::Json* member = Member(object, key);
    if (!member) return Fail(result, ManifestError::MissingField, key);
    const auto* text = std::get_if<std::string>(&member->value);
    if (!text) return Fail(result, ManifestError::WrongType, key);
    value = *text;
    return true;
}

bool RequiredNumber(const mods::Json& object, const char* key, std::int64_t& value,
                    ManifestResult& result) {
    const mods::Json* member = Member(object, key);
    if (!member) return Fail(result, ManifestError::MissingField, key);
    const auto* number = std::get_if<std::int64_t>(&member->value);
    if (!number) return Fail(result, ManifestError::WrongType, key);
    value = *number;
    return true;
}

}  // namespace

const char* ToString(ManifestError error) {
    switch (error) {
        case ManifestError::None: return "none";
        case ManifestError::InvalidJson: return "invalid_json";
        case ManifestError::NotAnObject: return "not_an_object";
        case ManifestError::MissingField: return "missing_field";
        case ManifestError::WrongType: return "wrong_type";
        case ManifestError::UnsupportedSchema: return "unsupported_schema";
        case ManifestError::WrongLogicalId: return "wrong_logical_id";
        case ManifestError::InvalidSnapshotId: return "invalid_snapshot_id";
        case ManifestError::InvalidDeviceId: return "invalid_device_id";
        case ManifestError::InvalidTime: return "invalid_time";
        case ManifestError::InvalidDigest: return "invalid_digest";
        case ManifestError::InvalidPath: return "invalid_path";
        case ManifestError::DuplicatePath: return "duplicate_path";
        case ManifestError::NegativeSize: return "negative_size";
    }
    return "invalid_json";
}

bool ParseManifest(std::string_view text, SnapshotManifest& manifest,
                   ManifestResult& result) {
    result = {};
    manifest = {};
    mods::Json root;
    try {
        root = mods::Json::Parse(text);
    } catch (const std::exception&) {
        return Fail(result, ManifestError::InvalidJson);
    }
    if (!std::holds_alternative<mods::Json::Object>(root.value))
        return Fail(result, ManifestError::NotAnObject);

    std::int64_t schemaVersion = 0;
    if (!RequiredNumber(root, "schemaVersion", schemaVersion, result)) return false;
    if (schemaVersion != kSchemaVersion)
        return Fail(result, ManifestError::UnsupportedSchema, "schemaVersion");
    manifest.schemaVersion = static_cast<int>(schemaVersion);

    if (!RequiredString(root, "logicalId", manifest.logicalId, result)) return false;
    if (manifest.logicalId != kLogicalId)
        return Fail(result, ManifestError::WrongLogicalId, "logicalId");

    if (!RequiredString(root, "snapshotId", manifest.snapshotId, result)) return false;
    if (!IsSnapshotId(manifest.snapshotId))
        return Fail(result, ManifestError::InvalidSnapshotId, "snapshotId");

    if (const mods::Json* parent = Member(root, "parentSnapshotId")) {
        const auto* value = std::get_if<std::string>(&parent->value);
        if (!value) return Fail(result, ManifestError::WrongType, "parentSnapshotId");
        manifest.parentSnapshotId = *value;
        if (!value->empty() && !IsSnapshotId(*value))
            return Fail(result, ManifestError::InvalidSnapshotId, "parentSnapshotId");
    }

    if (!RequiredString(root, "deviceId", manifest.deviceId, result)) return false;
    if (!IsDeviceId(manifest.deviceId))
        return Fail(result, ManifestError::InvalidDeviceId, "deviceId");

    if (!RequiredString(root, "updatedAt", manifest.updatedAt, result)) return false;
    std::chrono::system_clock::time_point updatedAt;
    if (!UtcFromRfc3339(manifest.updatedAt, updatedAt))
        return Fail(result, ManifestError::InvalidTime, "updatedAt");

    if (const mods::Json* checksum = Member(root, "checksum")) {
        const auto* value = std::get_if<std::string>(&checksum->value);
        if (!value) return Fail(result, ManifestError::WrongType, "checksum");
        manifest.checksum = *value;
        if (!IsDigest(*value))
            return Fail(result, ManifestError::InvalidDigest, "checksum");
    }

    if (const mods::Json* bundleSize = Member(root, "bundleSize")) {
        const auto* value = std::get_if<std::int64_t>(&bundleSize->value);
        if (!value) return Fail(result, ManifestError::WrongType, "bundleSize");
        if (*value < 0) return Fail(result, ManifestError::NegativeSize, "bundleSize");
        manifest.bundleSize = static_cast<std::uint64_t>(*value);
    }

    const mods::Json* files = Member(root, "files");
    if (!files) return Fail(result, ManifestError::MissingField, "files");
    const auto* items = std::get_if<mods::Json::Array>(&files->value);
    if (!items) return Fail(result, ManifestError::WrongType, "files");

    std::vector<std::string> paths;
    paths.reserve(items->size());
    manifest.files.reserve(items->size());
    for (std::size_t i = 0; i < items->size(); ++i) {
        const std::string index = "files[" + std::to_string(i) + "]";
        const mods::Json& item = (*items)[i];
        if (!std::holds_alternative<mods::Json::Object>(item.value))
            return Fail(result, ManifestError::WrongType, index);

        SaveEntry entry;
        if (!RequiredString(item, "path", entry.path, result)) return false;
        if (!files::SafeRelative(entry.path))
            return Fail(result, ManifestError::InvalidPath, index + ".path");
        std::int64_t size = 0;
        if (!RequiredNumber(item, "size", size, result)) return false;
        if (size < 0) return Fail(result, ManifestError::NegativeSize, index + ".size");
        entry.size = static_cast<std::uint64_t>(size);
        if (!RequiredString(item, "sha256", entry.sha256, result)) return false;
        if (!IsDigest(entry.sha256))
            return Fail(result, ManifestError::InvalidDigest, index + ".sha256");

        paths.push_back(entry.path);
        manifest.files.push_back(std::move(entry));
    }

    const PathCheck check = ValidateSavePaths(paths);
    if (check) return Fail(result, ManifestError::DuplicatePath, check.first);
    return true;
}

}  // namespace openshao::sync
