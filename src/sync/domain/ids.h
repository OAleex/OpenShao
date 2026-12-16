#pragma once
#include <string>
#include <string_view>

namespace openshao::sync {

class RandomSource;

// Device IDs are canonical lowercase UUID v4 strings.
bool IsDeviceId(std::string_view value);

// Snapshot IDs are 128-bit random values in unpadded base64url form.
bool IsSnapshotId(std::string_view value);

std::string NewDeviceId();
std::string NewSnapshotId();
std::string NewDeviceId(RandomSource& source);
std::string NewSnapshotId(RandomSource& source);

}  // namespace openshao::sync
