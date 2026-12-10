#include "manifest.h"
#include <cstddef>
#include <cstdio>
#include <string_view>

namespace openshao::sync {
namespace {

void AppendEscaped(std::string& out, std::string_view value) {
    out.push_back('"');
    for (const char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char escaped[7]{};
                    std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(c));
                    out += escaped;
                } else {
                    out.push_back(c);
                }
        }
    }
    out.push_back('"');
}

}  // namespace

std::string SerializeManifest(const SnapshotManifest& manifest, bool includeBundleFields) {
    std::string out;
    out += "{\"schemaVersion\":";
    out += std::to_string(manifest.schemaVersion);
    out += ",\"logicalId\":";
    AppendEscaped(out, manifest.logicalId);
    out += ",\"snapshotId\":";
    AppendEscaped(out, manifest.snapshotId);
    out += ",\"parentSnapshotId\":";
    AppendEscaped(out, manifest.parentSnapshotId);
    out += ",\"deviceId\":";
    AppendEscaped(out, manifest.deviceId);
    out += ",\"updatedAt\":";
    AppendEscaped(out, manifest.updatedAt);
    if (includeBundleFields) {
        out += ",\"checksum\":";
        AppendEscaped(out, manifest.checksum);
        out += ",\"bundleSize\":";
        out += std::to_string(manifest.bundleSize);
    }
    out += ",\"files\":[";
    for (std::size_t i = 0; i < manifest.files.size(); ++i) {
        if (i) out.push_back(',');
        out += "{\"path\":";
        AppendEscaped(out, manifest.files[i].path);
        out += ",\"size\":";
        out += std::to_string(manifest.files[i].size);
        out += ",\"sha256\":";
        AppendEscaped(out, manifest.files[i].sha256);
        out.push_back('}');
    }
    out += "]}";
    return out;
}

}  // namespace openshao::sync
