#include "checksum.h"
#include "mods/sha256.h"
#include <algorithm>
#include <stdexcept>

namespace openshao::sync {
namespace {

std::uint8_t Nibble(char value) {
    if (value >= '0' && value <= '9') return static_cast<std::uint8_t>(value - '0');
    if (value >= 'a' && value <= 'f') return static_cast<std::uint8_t>(value - 'a' + 10);
    if (value >= 'A' && value <= 'F') return static_cast<std::uint8_t>(value - 'A' + 10);
    throw std::runtime_error("Invalid SHA-256 hex digit");
}

std::string Prefix(std::string hex) {
    return "sha256:" + hex;
}

char Lower(char value) {
    return value >= 'A' && value <= 'Z' ? static_cast<char>(value - 'A' + 'a') : value;
}

bool EqualFold(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i)
        if (Lower(left[i]) != Lower(right[i])) return false;
    return true;
}

}  // namespace

std::string Sha256Hex(std::span<const std::uint8_t> data) {
    return openshao::mods::Sha256(data);
}

std::string Sha256Hex(std::string_view data) {
    return Sha256Hex(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(data.data()), data.size()));
}

std::vector<std::uint8_t> Sha256Raw(std::string_view data) {
    const std::string hex = Sha256Hex(data);
    if (hex.size() % 2 != 0) throw std::runtime_error("Invalid SHA-256 length");
    std::vector<std::uint8_t> bytes(hex.size() / 2);
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<std::uint8_t>((Nibble(hex[i * 2]) << 4) | Nibble(hex[i * 2 + 1]));
    return bytes;
}

std::string Digest(std::span<const std::uint8_t> data) {
    return Prefix(Sha256Hex(data));
}

std::string Digest(std::string_view data) {
    return Prefix(Sha256Hex(data));
}

std::string DigestFile(const std::filesystem::path& path) {
    return Prefix(openshao::mods::Sha256File(path));
}

bool VerifyDigest(std::span<const std::uint8_t> data, std::string_view expected) {
    // Remote manifests from other clients may use uppercase hex.
    return EqualFold(Digest(data), expected);
}

bool VerifyDigest(std::string_view data, std::string_view expected) {
    return VerifyDigest(std::span<const std::uint8_t>(
                            reinterpret_cast<const std::uint8_t*>(data.data()), data.size()),
                        expected);
}

bool IsDigest(std::string_view value) {
    if (value.size() != 71) return false;
    if (value.compare(0, 7, "sha256:") != 0) return false;
    for (std::size_t i = 7; i < value.size(); ++i) {
        const char c = value[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    }
    return true;
}

}  // namespace openshao::sync
