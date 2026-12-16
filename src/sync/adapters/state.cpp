#include "state.h"
#include "file_ops.h"
#include "mods/json.h"
#include "sync/domain/checksum.h"
#include "sync/domain/clock.h"
#include "sync/domain/ids.h"
#include <chrono>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iterator>
#include <utility>

namespace openshao::sync {
namespace {

void AppendEscaped(std::string& out, std::string_view value) {
    out.push_back('"');
    for (const char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c);
        }
    }
    out.push_back('"');
}

bool Fail(StateResult& result, StateError error, std::string detail = {}) {
    result.error = error;
    result.detail = std::move(detail);
    return false;
}

const mods::Json* Member(const mods::Json& object, const char* key) {
    return object.Has(key) ? &object.At(key) : nullptr;
}

bool RequiredString(const mods::Json& object, const char* key, std::string& value,
                    StateResult& result) {
    const mods::Json* member = Member(object, key);
    if (!member) return Fail(result, StateError::MissingField, key);
    const auto* text = std::get_if<std::string>(&member->value);
    if (!text) return Fail(result, StateError::WrongType, key);
    value = *text;
    return true;
}

bool OptionalString(const mods::Json& object, const char* key, std::string& value,
                    StateResult& result) {
    const mods::Json* member = Member(object, key);
    if (!member) return true;
    const auto* text = std::get_if<std::string>(&member->value);
    if (!text) return Fail(result, StateError::WrongType, key);
    value = *text;
    return true;
}

}  // namespace

const char* ToString(StateError error) {
    switch (error) {
        case StateError::None: return "none";
        case StateError::InvalidJson: return "invalid_json";
        case StateError::NotAnObject: return "not_an_object";
        case StateError::MissingField: return "missing_field";
        case StateError::WrongType: return "wrong_type";
        case StateError::UnsupportedSchema: return "unsupported_schema";
        case StateError::InvalidDeviceId: return "invalid_device_id";
        case StateError::InvalidSnapshotId: return "invalid_snapshot_id";
        case StateError::InvalidTime: return "invalid_time";
        case StateError::InvalidDigest: return "invalid_digest";
        case StateError::Io: return "io";
    }
    return "io";
}

std::string SerializeState(const SyncState& state) {
    std::string out = "{\"schemaVersion\":";
    out += std::to_string(state.schemaVersion);
    out += ",\"deviceId\":";
    AppendEscaped(out, state.deviceId);
    out += ",\"logicalId\":";
    AppendEscaped(out, state.logicalId);
    out += ",\"baseRemoteVersion\":";
    AppendEscaped(out, state.baseRemoteVersion);
    out += ",\"baseSnapshotId\":";
    AppendEscaped(out, state.baseSnapshotId);
    out += ",\"lastLocalHash\":";
    AppendEscaped(out, state.lastLocalHash);
    out += ",\"lastRemoteChecksum\":";
    AppendEscaped(out, state.lastRemoteChecksum);
    out += ",\"lastSuccessUtc\":";
    AppendEscaped(out, state.lastSuccessUtc);
    out += ",\"lastResult\":";
    AppendEscaped(out, state.lastResult);
    out += "}";
    return out;
}

bool ParseState(std::string_view text, SyncState& state, StateResult& result) {
    result = {};
    state = {};
    mods::Json root;
    try {
        root = mods::Json::Parse(text);
    } catch (const std::exception&) {
        return Fail(result, StateError::InvalidJson);
    }
    if (!std::holds_alternative<mods::Json::Object>(root.value))
        return Fail(result, StateError::NotAnObject);

    const mods::Json* schema = Member(root, "schemaVersion");
    if (!schema) return Fail(result, StateError::MissingField, "schemaVersion");
    const auto* version = std::get_if<std::int64_t>(&schema->value);
    if (!version) return Fail(result, StateError::WrongType, "schemaVersion");
    if (*version != kSchemaVersion)
        return Fail(result, StateError::UnsupportedSchema, "schemaVersion");
    state.schemaVersion = static_cast<int>(*version);

    if (!RequiredString(root, "deviceId", state.deviceId, result)) return false;
    if (!IsDeviceId(state.deviceId))
        return Fail(result, StateError::InvalidDeviceId, "deviceId");
    if (!OptionalString(root, "logicalId", state.logicalId, result)) return false;
    if (state.logicalId.empty()) state.logicalId = std::string(kLogicalId);
    if (!OptionalString(root, "baseRemoteVersion", state.baseRemoteVersion, result))
        return false;
    if (!OptionalString(root, "baseSnapshotId", state.baseSnapshotId, result)) return false;
    if (!state.baseSnapshotId.empty() && !IsSnapshotId(state.baseSnapshotId))
        return Fail(result, StateError::InvalidSnapshotId, "baseSnapshotId");
    if (!OptionalString(root, "lastLocalHash", state.lastLocalHash, result)) return false;
    if (!state.lastLocalHash.empty() && !IsDigest(state.lastLocalHash))
        return Fail(result, StateError::InvalidDigest, "lastLocalHash");
    if (!OptionalString(root, "lastRemoteChecksum", state.lastRemoteChecksum, result))
        return false;
    if (!state.lastRemoteChecksum.empty() && !IsDigest(state.lastRemoteChecksum))
        return Fail(result, StateError::InvalidDigest, "lastRemoteChecksum");
    if (!OptionalString(root, "lastSuccessUtc", state.lastSuccessUtc, result)) return false;
    if (!state.lastSuccessUtc.empty()) {
        std::chrono::system_clock::time_point parsed;
        if (!UtcFromRfc3339(state.lastSuccessUtc, parsed))
            return Fail(result, StateError::InvalidTime, "lastSuccessUtc");
    }
    if (!OptionalString(root, "lastResult", state.lastResult, result)) return false;
    return true;
}

bool LoadStateFile(const std::filesystem::path& path, SyncState& state,
                   StateResult& result) {
    result = {};
    std::ifstream input(path, std::ios::binary);
    if (!input) return Fail(result, StateError::Io, "cannot read " + files::Utf8(path));
    const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    return ParseState(text, state, result);
}

bool SaveStateFile(const std::filesystem::path& path, const SyncState& state,
                   StateResult& result) {
    result = {};
    try {
        files::AtomicWrite(path, SerializeState(state));
    } catch (const std::exception& error) {
        return Fail(result, StateError::Io, error.what());
    }
    return true;
}

}  // namespace openshao::sync
