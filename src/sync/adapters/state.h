#pragma once
#include "sync/domain/types.h"
#include <filesystem>
#include <string>
#include <string_view>

namespace openshao::sync {

enum class StateError {
    None,
    InvalidJson,
    NotAnObject,
    MissingField,
    WrongType,
    UnsupportedSchema,
    InvalidDeviceId,
    InvalidSnapshotId,
    InvalidTime,
    InvalidDigest,
    Io,
};

struct StateResult {
    StateError error = StateError::None;
    std::string detail;

    explicit operator bool() const { return error != StateError::None; }
};

const char* ToString(StateError error);

std::string SerializeState(const SyncState& state);
bool ParseState(std::string_view text, SyncState& state, StateResult& result);

// The caller supplies the root; the launcher passes paths::Root().
bool LoadStateFile(const std::filesystem::path& path, SyncState& state, StateResult& result);
bool SaveStateFile(const std::filesystem::path& path, const SyncState& state,
                   StateResult& result);

}  // namespace openshao::sync
