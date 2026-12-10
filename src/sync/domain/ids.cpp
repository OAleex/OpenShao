#include "ids.h"
#include "base64url.h"
#include "random.h"
#include "sync/ports/random_source.h"
#include <cstdint>
#include <vector>

namespace openshao::sync {
namespace {

int HexDigit(char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    return -1;
}

}  // namespace

bool IsDeviceId(std::string_view value) {
    if (value.size() != 36) return false;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (value[i] != '-') return false;
            continue;
        }
        if (HexDigit(value[i]) < 0) return false;
    }
    if (value[14] != '4') return false;
    return value[19] == '8' || value[19] == '9' || value[19] == 'a' || value[19] == 'b';
}

bool IsSnapshotId(std::string_view value) {
    if (value.size() != 22) return false;
    std::vector<std::uint8_t> bytes;
    return Base64UrlDecode(value, bytes) && bytes.size() == 16;
}

std::string NewDeviceId() {
    return NewUuidV4();
}

std::string NewSnapshotId() {
    return Base64UrlEncode(RandomBytes(16));
}

std::string NewDeviceId(RandomSource& source) {
    return NewUuidV4(source);
}

std::string NewSnapshotId(RandomSource& source) {
    std::vector<std::uint8_t> bytes(16);
    source.Fill(bytes);
    return Base64UrlEncode(bytes);
}

}  // namespace openshao::sync
