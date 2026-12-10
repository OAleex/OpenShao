#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace openshao::sync {

class RandomSource;

// Fills the buffer from the operating-system CSPRNG. Throws on failure.
void FillRandom(std::span<std::uint8_t> bytes);
std::vector<std::uint8_t> RandomBytes(std::size_t count);
std::string RandomToken(std::size_t bytes);
std::string NewUuidV4();

// Deterministic seams used by tests and by callers that choose a source.
std::string RandomToken(RandomSource& source, std::size_t bytes);
std::string NewUuidV4(RandomSource& source);

}  // namespace openshao::sync
