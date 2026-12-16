#include "base64url.h"
#include "checksum.h"

namespace openshao::sync {
namespace {

constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

int Decode(char value) {
    if (value >= 'A' && value <= 'Z') return value - 'A';
    if (value >= 'a' && value <= 'z') return value - 'a' + 26;
    if (value >= '0' && value <= '9') return value - '0' + 52;
    if (value == '-') return 62;
    if (value == '_') return 63;
    return -1;
}

}  // namespace

std::string Base64UrlEncode(std::span<const std::uint8_t> bytes) {
    std::string out;
    out.reserve((bytes.size() * 4 + 2) / 3);
    std::size_t at = 0;
    while (at + 3 <= bytes.size()) {
        const std::uint32_t block = (static_cast<std::uint32_t>(bytes[at]) << 16) |
                                    (static_cast<std::uint32_t>(bytes[at + 1]) << 8) |
                                    static_cast<std::uint32_t>(bytes[at + 2]);
        out.push_back(kAlphabet[(block >> 18) & 63]);
        out.push_back(kAlphabet[(block >> 12) & 63]);
        out.push_back(kAlphabet[(block >> 6) & 63]);
        out.push_back(kAlphabet[block & 63]);
        at += 3;
    }
    if (bytes.size() - at == 1) {
        const std::uint32_t block = static_cast<std::uint32_t>(bytes[at]) << 16;
        out.push_back(kAlphabet[(block >> 18) & 63]);
        out.push_back(kAlphabet[(block >> 12) & 63]);
    } else if (bytes.size() - at == 2) {
        const std::uint32_t block = (static_cast<std::uint32_t>(bytes[at]) << 16) |
                                    (static_cast<std::uint32_t>(bytes[at + 1]) << 8);
        out.push_back(kAlphabet[(block >> 18) & 63]);
        out.push_back(kAlphabet[(block >> 12) & 63]);
        out.push_back(kAlphabet[(block >> 6) & 63]);
    }
    return out;
}

std::string Base64UrlEncode(std::string_view bytes) {
    return Base64UrlEncode(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()));
}

bool Base64UrlDecode(std::string_view text, std::vector<std::uint8_t>& bytes) {
    bytes.clear();
    if (text.size() % 4 == 1) return false;
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const char value : text) {
        const int digit = Decode(value);
        if (digit < 0) return false;
        buffer = (buffer << 6) | static_cast<std::uint32_t>(digit);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xFF));
        }
    }
    // Canonical form leaves zero unused low bits.
    return bits == 0 || (buffer & ((1u << bits) - 1)) == 0;
}

std::string CodeChallenge(std::string_view verifier) {
    return Base64UrlEncode(Sha256Raw(verifier));
}

}  // namespace openshao::sync
