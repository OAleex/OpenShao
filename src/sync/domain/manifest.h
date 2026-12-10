#pragma once
#include "types.h"
#include <string>

namespace openshao::sync {

// Canonical JSON with a fixed key order and no whitespace. The manifest stored
// inside the bundle omits checksum and bundleSize, which describe the bundle
// that contains it.
std::string SerializeManifest(const SnapshotManifest& manifest, bool includeBundleFields);

}  // namespace openshao::sync
