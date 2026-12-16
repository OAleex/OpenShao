#pragma once
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openshao::sync {

std::string Sha256Hex(std::span<const std::uint8_t> data);
std::string Sha256Hex(std::string_view data);
std::vector<std::uint8_t> Sha256Raw(std::string_view data);

// Returns "sha256:<lowercase hex>".
std::string Digest(std::span<const std::uint8_t> data);
std::string Digest(std::string_view data);
std::string DigestFile(const std::filesystem::path& path);

// Compares a computed digest with an expected "sha256:<hex>" value.
bool VerifyDigest(std::span<const std::uint8_t> data, std::string_view expected);
bool VerifyDigest(std::string_view data, std::string_view expected);

// True for "sha256:" followed by 64 hex digits.
bool IsDigest(std::string_view value);

}  // namespace openshao::sync
