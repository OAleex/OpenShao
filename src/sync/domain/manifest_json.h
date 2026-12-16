#pragma once
#include "sync/domain/types.h"
#include <string>
#include <string_view>

namespace openshao::sync {

enum class ManifestError {
    None,
    InvalidJson,
    NotAnObject,
    MissingField,
    WrongType,
    UnsupportedSchema,
    WrongLogicalId,
    InvalidSnapshotId,
    InvalidDeviceId,
    InvalidTime,
    InvalidDigest,
    InvalidPath,
    DuplicatePath,
    NegativeSize,
};

struct ManifestResult {
    ManifestError error = ManifestError::None;
    std::string field;

    explicit operator bool() const { return error != ManifestError::None; }
};

const char* ToString(ManifestError error);

// Parses a remote or inner manifest. Unknown fields are ignored; bounds are
// enforced separately by the bundle reader.
bool ParseManifest(std::string_view text, SnapshotManifest& manifest,
                   ManifestResult& result);

}  // namespace openshao::sync
