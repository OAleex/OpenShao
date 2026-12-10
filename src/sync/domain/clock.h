#pragma once
#include <chrono>
#include <string>
#include <string_view>

namespace openshao::sync {

class Clock {
public:
    virtual ~Clock() = default;
    virtual std::chrono::system_clock::time_point Now() const = 0;
};

class SystemClock final : public Clock {
public:
    std::chrono::system_clock::time_point Now() const override;
};

// Formats a UTC instant as RFC 3339 with a trailing Z.
std::string Rfc3339(std::chrono::system_clock::time_point time);
std::string NowUtc();

// Accepts only the canonical "YYYY-MM-DDTHH:MM:SSZ" form.
bool UtcFromRfc3339(std::string_view text, std::chrono::system_clock::time_point& out);

}  // namespace openshao::sync
