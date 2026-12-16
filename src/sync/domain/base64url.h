#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openshao::sync {

// RFC 4648 base64url alphabet without padding.
std::string Base64UrlEncode(std::span<const std::uint8_t> bytes);
std::string Base64UrlEncode(std::string_view bytes);
bool Base64UrlDecode(std::string_view text, std::vector<std::uint8_t>& bytes);

// PKCE S256: BASE64URL(SHA256(verifier)).
std::string CodeChallenge(std::string_view verifier);

}  // namespace openshao::sync
