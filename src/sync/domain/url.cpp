#include "url.h"
#include <cctype>
#include <cstddef>

namespace openshao::sync {
namespace {

int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool Unreserved(unsigned char c) {
    return std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~';
}

}  // namespace

std::string FormEncode(std::string_view value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size());
    for (const char raw : value) {
        const auto c = static_cast<unsigned char>(raw);
        if (Unreserved(c)) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

bool PercentDecode(std::string_view value, std::string& out) {
    out.clear();
    out.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '%') {
            out.push_back(value[i]);
            continue;
        }
        if (i + 2 >= value.size()) return false;
        const int high = HexDigit(value[i + 1]);
        const int low = HexDigit(value[i + 2]);
        if (high < 0 || low < 0) return false;
        out.push_back(static_cast<char>((high << 4) | low));
        i += 2;
    }
    return true;
}

bool ParseQuery(std::string_view query, std::vector<std::pair<std::string, std::string>>& pairs) {
    pairs.clear();
    while (!query.empty()) {
        const std::size_t amp = query.find('&');
        const std::string_view part = query.substr(0, amp);
        query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1);
        if (part.empty()) continue;
        const std::size_t equals = part.find('=');
        const std::string_view rawKey = part.substr(0, equals);
        const std::string_view rawValue =
            equals == std::string_view::npos ? std::string_view{} : part.substr(equals + 1);
        std::pair<std::string, std::string> decoded;
        if (!PercentDecode(rawKey, decoded.first) || !PercentDecode(rawValue, decoded.second))
            return false;
        pairs.push_back(std::move(decoded));
    }
    return true;
}

}  // namespace openshao::sync
