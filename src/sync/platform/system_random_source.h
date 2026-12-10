#pragma once
#include "sync/domain/random.h"
#include "sync/ports/random_source.h"

namespace openshao::sync {

class SystemRandomSource final : public RandomSource {
public:
    void Fill(std::span<std::uint8_t> bytes) override { FillRandom(bytes); }
};

}  // namespace openshao::sync
