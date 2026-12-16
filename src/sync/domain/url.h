#pragma once
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openshao::sync {

// Encodes a form value with the RFC 3986 unreserved set left intact.
std::string FormEncode(std::string_view value);

// Decodes %XX escapes. A literal '+' is preserved so authorization codes are
// not corrupted; query strings from Google percent-encode real plus signs.
bool PercentDecode(std::string_view value, std::string& out);

// Splits "a=1&b=2" without the leading '?'. Duplicate keys stay in the list.
bool ParseQuery(std::string_view query, std::vector<std::pair<std::string, std::string>>& pairs);

}  // namespace openshao::sync
