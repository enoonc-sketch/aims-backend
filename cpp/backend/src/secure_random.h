// Cryptographically secure randomness (OpenSSL RAND_bytes, OS-seeded CSPRNG).
// Fails closed: throws instead of falling back to a weak generator.
#pragma once
#include <openssl/rand.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace aims::secure {

inline void random_bytes(uint8_t *out, size_t len) {
    if (len == 0) return;
    if (RAND_bytes(out, static_cast<int>(len)) != 1)
        throw std::runtime_error("CSPRNG unavailable (RAND_bytes failed)");
}

// Uniform random string over `alphabet` (rejection sampling, no modulo bias).
inline std::string random_string(std::string_view alphabet, size_t length) {
    if (alphabet.empty() || alphabet.size() > 256)
        throw std::invalid_argument("random_string: bad alphabet");
    const unsigned limit = 256u - (256u % static_cast<unsigned>(alphabet.size()));
    std::string out;
    out.reserve(length);
    uint8_t buf[64];
    while (out.size() < length) {
        random_bytes(buf, sizeof(buf));
        for (uint8_t b : buf) {
            if (b >= limit) continue;
            out += alphabet[b % alphabet.size()];
            if (out.size() == length) break;
        }
    }
    return out;
}

}  // namespace aims::secure
