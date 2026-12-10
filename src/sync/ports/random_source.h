#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

namespace openshao::sync {

// Seam over the operating-system CSPRNG so tests can be deterministic.
class RandomSource {
public:
    virtual ~RandomSource() = default;
    virtual void Fill(std::span<std::uint8_t> bytes) = 0;
};

}  // namespace openshao::sync
