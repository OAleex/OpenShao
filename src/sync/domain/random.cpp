#include "random.h"
#include "base64url.h"
#include "sync/ports/random_source.h"
#include <cerrno>
#include <fstream>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <sys/random.h>
#endif

namespace openshao::sync {
namespace {

#ifdef _WIN32
void SystemRandom(std::span<std::uint8_t> bytes) {
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("The operating-system random generator failed");
}
#else
void UrRandom(std::span<std::uint8_t> bytes) {
    std::ifstream source("/dev/urandom", std::ios::binary);
    if (!source) throw std::runtime_error("/dev/urandom is unavailable");
    source.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (source.gcount() != static_cast<std::streamsize>(bytes.size()))
        throw std::runtime_error("Cannot read from /dev/urandom");
}

void SystemRandom(std::span<std::uint8_t> bytes) {
    std::size_t at = 0;
    while (at < bytes.size()) {
        const auto got = ::getrandom(bytes.data() + at, bytes.size() - at, 0);
        if (got > 0) {
            at += static_cast<std::size_t>(got);
            continue;
        }
        if (got < 0 && errno == EINTR) continue;
        if (got < 0 && (errno == ENOSYS || errno == EPERM)) {
            UrRandom(bytes.subspan(at));
            return;
        }
        throw std::runtime_error("The operating-system random generator failed");
    }
}
#endif

}  // namespace

void FillRandom(std::span<std::uint8_t> bytes) {
    if (!bytes.empty()) SystemRandom(bytes);
}

std::vector<std::uint8_t> RandomBytes(std::size_t count) {
    std::vector<std::uint8_t> bytes(count);
    FillRandom(bytes);
    return bytes;
}

std::string RandomToken(std::size_t bytes) {
    return Base64UrlEncode(RandomBytes(bytes));
}

std::string RandomToken(RandomSource& source, std::size_t bytes) {
    std::vector<std::uint8_t> data(bytes);
    source.Fill(data);
    return Base64UrlEncode(data);
}

std::string NewUuidV4(RandomSource& source) {
    std::vector<std::uint8_t> bytes(16);
    source.Fill(bytes);
    bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0F) | 0x40);
    bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3F) | 0x80);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(36);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out.push_back('-');
        out.push_back(kHex[bytes[i] >> 4]);
        out.push_back(kHex[bytes[i] & 0x0F]);
    }
    return out;
}

std::string NewUuidV4() {
    struct SystemSource final : RandomSource {
        void Fill(std::span<std::uint8_t> bytes) override { FillRandom(bytes); }
    } source;
    return NewUuidV4(source);
}

}  // namespace openshao::sync
