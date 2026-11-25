// bcrypt — see crypto_bcrypt.h for the rationale.
#include "crypto_bcrypt.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <random>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace aims::crypto {
namespace {

// ---------------------------------------------------------------- BBP pi ---
// Hex digits of pi via Bailey-Borwein-Plouffe. Digit n (0-based, after the
// point) = floor(16 * frac(16^n * pi)) mod 16, with
//   pi = sum_k 16^-k * (4/(8k+1) - 2/(8k+4) - 1/(8k+5) - 1/(8k+6)).
// S_j(n) = sum_k 16^(n-k)/(8k+j) mod 1 is computed as head (k<=n, exact
// modular arithmetic) + tail (k>n, first ~14 terms, doubles). The per-k
// powers 16^(n-k) mod (8k+j) are maintained incrementally when n grows:
// advancing n multiplies every stored power by 16 mod (8k+j).
// Total work for N digits is O(N^2); N=8336 here, well under a second.
double bbp_frac_head(const std::vector<uint32_t> &powmod, int j, int n) {
    double sum = 0.0;
    for (int k = 0; k <= n; ++k) {
        sum += static_cast<double>(powmod[static_cast<size_t>(k)]) /
               static_cast<double>(8 * k + j);
    }
    return sum - std::floor(sum);
}

double bbp_frac_tail(int j, int n) {
    double sum = 0.0;
    double pow16 = 1.0 / 16.0;  // 16^-i
    for (int i = 1; i <= 14; ++i) {
        sum += pow16 / static_cast<double>(8 * (n + i) + j);
        pow16 /= 16.0;
    }
    return sum;
}

// Generate `count` hex digits of pi (after the point), packed 8 per word.
std::vector<uint32_t> pi_hex_words(size_t word_count) {
    const size_t ndigits = word_count * 8;
    std::vector<uint32_t> words;
    words.reserve(word_count);
    // powmod[j_index][k] = 16^(n-k) mod (8k+j), maintained for current n.
    const int js[4] = {1, 4, 5, 6};
    std::vector<std::vector<uint32_t>> powmod(4);
    for (auto &v : powmod) v.reserve(ndigits);
    std::vector<uint32_t> cur_word_digits;
    cur_word_digits.reserve(8);
    for (size_t n = 0; n < ndigits; ++n) {
        // advance stored powers to digit n and append the new k=n term (=1)
        for (int ji = 0; ji < 4; ++ji) {
            auto &v = powmod[static_cast<size_t>(ji)];
            const int j = js[ji];
            for (size_t k = 0; k < v.size(); ++k) {
                const uint32_t m = static_cast<uint32_t>(8 * static_cast<int>(k) + j);
                v[k] = static_cast<uint32_t>((static_cast<uint64_t>(v[k]) * 16) % m);
            }
            v.push_back(1u);  // 16^(n-n) mod (8n+j) == 1
        }
        double frac = 0.0;
        const double coeff[4] = {4.0, -2.0, -1.0, -1.0};
        for (int ji = 0; ji < 4; ++ji) {
            const int j = js[ji];
            double sj = bbp_frac_head(powmod[static_cast<size_t>(ji)], j, static_cast<int>(n));
            sj += bbp_frac_tail(j, static_cast<int>(n));
            frac += coeff[ji] * sj;
        }
        frac -= std::floor(frac);  // frac in [0,1)
        int digit = static_cast<int>(frac * 16.0);
        if (digit < 0) digit = 0;
        if (digit > 15) digit = 15;
        cur_word_digits.push_back(static_cast<uint32_t>(digit));
        if (cur_word_digits.size() == 8) {
            uint32_t w = 0;
            for (uint32_t d : cur_word_digits) w = (w << 4) | d;
            words.push_back(w);
            cur_word_digits.clear();
        }
    }
    return words;
}

struct BlowfishTables {
    std::array<uint32_t, 18> p{};
    std::array<uint32_t, 1024> s{};
    bool ready = false;
};

BlowfishTables &tables() {
    static BlowfishTables t;
    static std::once_flag flag;
    std::call_once(flag, [&] {
        // 18 P words + 4*256 S words = 1042 words = 8336 hex digits.
        std::vector<uint32_t> w = pi_hex_words(18 + 1024);
        for (size_t i = 0; i < 18; ++i) t.p[i] = w[i];
        for (size_t i = 0; i < 1024; ++i) t.s[i] = w[18 + i];
        t.ready = true;
    });
    return t;
}

// --------------------------------------------------------------- Blowfish --
struct Blowfish {
    std::array<uint32_t, 18> p{};
    std::array<uint32_t, 1024> s{};

    Blowfish() {
        const BlowfishTables &t = tables();
        p = t.p;
        s = t.s;
    }

    uint32_t f(uint32_t x) const {
        const uint32_t a = (x >> 24) & 0xff;
        const uint32_t b = (x >> 16) & 0xff;
        const uint32_t c = (x >> 8) & 0xff;
        const uint32_t d = x & 0xff;
        return ((s[a] + s[256 + b]) ^ s[512 + c]) + s[768 + d];
    }

    // Encrypt one 64-bit block (L, R) in place.
    void encrypt(uint32_t &l, uint32_t &r) const {
        for (int i = 0; i < 16; i += 2) {
            l ^= p[static_cast<size_t>(i)];
            r ^= f(l);
            r ^= p[static_cast<size_t>(i + 1)];
            l ^= f(r);
        }
        // undo the last swap: after the loop the halves are swapped once
        // more than the textbook layout expects; the two lines below are the
        // standard final whitening (P[16], P[17]) on the swapped halves.
        std::swap(l, r);
        r ^= p[16];
        l ^= p[17];
    }

    // Key stream: `key` bytes cycled big-endian, 4 bytes per P word.
    // `key_len` is the cycle length (password bytes + NUL, see bcrypt_hashpw).
    void xor_key(const uint8_t *key, size_t key_len) {
        size_t j = 0;
        for (size_t i = 0; i < 18; ++i) {
            uint32_t w = 0;
            for (int k = 0; k < 4; ++k) {
                w = (w << 8) | key[j];
                if (++j >= key_len) j = 0;
            }
            p[i] ^= w;
        }
    }

    // Expand with salt: P and S are replaced by encryptions of the running
    // block, XORed with the cyclic salt byte stream (16 bytes, big-endian).
    void expand_with_salt(const uint8_t *salt, size_t salt_len,
                          const uint8_t *key, size_t key_len) {
        xor_key(key, key_len);
        uint32_t l = 0, r = 0;
        size_t j = 0;
        auto next_salt_word = [&]() {
            uint32_t w = 0;
            for (int k = 0; k < 4; ++k) {
                w = (w << 8) | salt[j];
                if (++j >= salt_len) j = 0;
            }
            return w;
        };
        for (size_t i = 0; i < 18; i += 2) {
            l ^= next_salt_word();
            r ^= next_salt_word();
            encrypt(l, r);
            p[i] = l;
            p[i + 1] = r;
        }
        for (size_t i = 0; i < 1024; i += 2) {
            l ^= next_salt_word();
            r ^= next_salt_word();
            encrypt(l, r);
            s[i] = l;
            s[i + 1] = r;
        }
    }

    // Expand without salt: P-XOR with the given key bytes (cycled), then
    // re-encrypt P and S. Used for the 2^cost rounds — once per round with
    // the password, once per round with the salt as the key (OpenBSD
    // bcrypt.c __bcrypt).
    void expand_no_salt(const uint8_t *key, size_t key_len) {
        xor_key(key, key_len);
        uint32_t l = 0, r = 0;
        for (size_t i = 0; i < 18; i += 2) {
            encrypt(l, r);
            p[i] = l;
            p[i + 1] = r;
        }
        for (size_t i = 0; i < 1024; i += 2) {
            encrypt(l, r);
            s[i] = l;
            s[i + 1] = r;
        }
    }
};

// ------------------------------------------------------- bcrypt base64 -----
const char kB64Alphabet[] =
    "./ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";

int b64_index(char c) {
    // bcrypt alphabet: "./A-Za-z0-9" — '.'=0, '/'=1, 'A'-'Z'=2..27,
    // 'a'-'z'=28..53, '0'-'9'=54..63. (Digits are at the END, not after '.'.)
    if (c == '.') return 0;
    if (c == '/') return 1;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 2;
    if (c >= 'a' && c <= 'z') return c - 'a' + 28;
    if (c >= '0' && c <= '9') return c - '0' + 54;
    return -1;
}

void random_bytes(uint8_t *out, size_t len) {
#ifdef _WIN32
    NTSTATUS st = BCryptGenRandom(nullptr, out, static_cast<ULONG>(len),
                                  BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (!BCRYPT_SUCCESS(st)) {
        // Fall back to std::random_device (still OS-seeded); salts are not
        // secrets by themselves, but keep the primary path strong.
        std::random_device rd;
        for (size_t i = 0; i < len; ++i) out[i] = static_cast<uint8_t>(rd());
    }
#else
    int fd = ::open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        size_t got = 0;
        while (got < len) {
            ssize_t r = ::read(fd, out + got, len - got);
            if (r <= 0) break;
            got += static_cast<size_t>(r);
        }
        ::close(fd);
        if (got == len) return;
    }
    std::random_device rd;
    for (size_t i = 0; i < len; ++i) out[i] = static_cast<uint8_t>(rd());
#endif
}

}  // namespace

const uint32_t *blowfish_p_array() { return tables().p.data(); }
const uint32_t *blowfish_s_boxes() { return tables().s.data(); }

std::string bcrypt_b64_encode(const uint8_t *data, size_t len) {
    std::string out;
    size_t i = 0;
    while (i < len) {
        uint32_t c1 = data[i++];
        out += kB64Alphabet[(c1 >> 2) & 0x3f];
        c1 = (c1 & 0x03) << 4;
        if (i >= len) {
            out += kB64Alphabet[c1 & 0x3f];
            break;
        }
        uint32_t c2 = data[i++];
        c1 |= (c2 >> 4) & 0x0f;
        out += kB64Alphabet[c1 & 0x3f];
        c1 = (c2 & 0x0f) << 2;
        if (i >= len) {
            out += kB64Alphabet[c1 & 0x3f];
            break;
        }
        c2 = data[i++];
        c1 |= (c2 >> 6) & 0x03;
        out += kB64Alphabet[c1 & 0x3f];
        out += kB64Alphabet[c2 & 0x3f];
    }
    return out;
}

bool bcrypt_b64_decode(const std::string &text, std::vector<uint8_t> &out) {
    out.clear();
    size_t i = 0;
    const size_t n = text.size();
    while (i < n) {
        int c1 = b64_index(text[i++]);
        if (c1 < 0) return false;
        if (i >= n) return false;
        int c2 = b64_index(text[i++]);
        if (c2 < 0) return false;
        out.push_back(static_cast<uint8_t>((c1 << 2) | ((c2 & 0x30) >> 4)));
        if (i >= n) break;
        int c3 = b64_index(text[i++]);
        if (c3 < 0) return false;
        out.push_back(static_cast<uint8_t>(((c2 & 0x0f) << 4) | ((c3 & 0x3c) >> 2)));
        if (i >= n) break;
        int c4 = b64_index(text[i++]);
        if (c4 < 0) return false;
        out.push_back(static_cast<uint8_t>(((c3 & 0x03) << 6) | c4));
    }
    return true;
}

// Parse "$2b$12$<22 chars>" (also accepts $2a$/$2y$ on input, like the
// reference implementation). Returns false unless the shape is exact.
bool parse_salt(const std::string &salt_str, int &cost, std::vector<uint8_t> &salt) {
    if (salt_str.size() != 29) return false;
    if (salt_str[0] != '$' || salt_str[1] != '2') return false;
    if (salt_str[2] != 'a' && salt_str[2] != 'b' && salt_str[2] != 'y') return false;
    if (salt_str[3] != '$') return false;
    if (salt_str[4] < '0' || salt_str[4] > '9' || salt_str[5] < '0' || salt_str[5] > '9') return false;
    cost = (salt_str[4] - '0') * 10 + (salt_str[5] - '0');
    if (cost < 4 || cost > 31) return false;
    if (salt_str[6] != '$') return false;
    std::string enc = salt_str.substr(7, 22);
    if (!bcrypt_b64_decode(enc, salt)) return false;
    if (salt.size() != 16) return false;
    return true;
}

std::string bcrypt_hashpw(const std::string &password, const std::string &salt_str) {
    if (password.size() > 72) return "";
    int cost = 0;
    std::vector<uint8_t> salt;
    if (!parse_salt(salt_str, cost, salt)) return "";

    // Key stream: password bytes + NUL terminator (the NUL is part of the
    // key for passwords shorter than 72 bytes; for exactly 72 bytes the
    // expansion consumes only the 72 password bytes).
    std::vector<uint8_t> key(password.begin(), password.end());
    key.push_back(0);
    const size_t key_len = key.size();  // 73 for a 72-byte password; harmless:
                                        // expansion consumes at most 72 bytes

    Blowfish bf;
    bf.expand_with_salt(salt.data(), salt.size(), key.data(), key_len);
    // OpenBSD bcrypt.c __bcrypt: each of the 2^cost rounds expands TWICE —
    // once with the password as the key, once with the salt as the key.
    // (The single-expansion-per-round form in the 1999 paper's pseudocode
    // omits the salt re-expansion; the reference implementation does both.)
    const uint32_t rounds = 1u << cost;
    for (uint32_t i = 0; i < rounds; ++i) {
        bf.expand_no_salt(key.data(), key_len);
        bf.expand_no_salt(salt.data(), salt.size());
    }

    // "OrpheanBeholderScryDoubt" (24 bytes) encrypted 64 times, ECB.
    static const char kMagic[] = "OrpheanBeholderScryDoubt";
    uint32_t blocks[6];
    for (int i = 0; i < 6; ++i) {
        blocks[static_cast<size_t>(i)] =
            (static_cast<uint32_t>(static_cast<uint8_t>(kMagic[i * 4])) << 24) |
            (static_cast<uint32_t>(static_cast<uint8_t>(kMagic[i * 4 + 1])) << 16) |
            (static_cast<uint32_t>(static_cast<uint8_t>(kMagic[i * 4 + 2])) << 8) |
            static_cast<uint32_t>(static_cast<uint8_t>(kMagic[i * 4 + 3]));
    }
    for (int r = 0; r < 64; ++r) {
        for (int b = 0; b < 3; ++b) {
            bf.encrypt(blocks[static_cast<size_t>(b * 2)], blocks[static_cast<size_t>(b * 2 + 1)]);
        }
    }
    uint8_t cipher[24];
    for (int i = 0; i < 6; ++i) {
        cipher[i * 4] = static_cast<uint8_t>(blocks[static_cast<size_t>(i)] >> 24);
        cipher[i * 4 + 1] = static_cast<uint8_t>(blocks[static_cast<size_t>(i)] >> 16);
        cipher[i * 4 + 2] = static_cast<uint8_t>(blocks[static_cast<size_t>(i)] >> 8);
        cipher[i * 4 + 3] = static_cast<uint8_t>(blocks[static_cast<size_t>(i)]);
    }
    // Output is the first 23 bytes of the ciphertext (31 base64 chars).
    std::string out = "$2b$";
    out += (cost < 10 ? "0" : "") + std::to_string(cost);
    out += "$";
    out += bcrypt_b64_encode(salt.data(), salt.size());
    out += bcrypt_b64_encode(cipher, 23);
    return out;
}

bool bcrypt_checkpw(const std::string &password, const std::string &stored_hash) {
    if (password.empty() && stored_hash.empty()) return false;
    if (password.size() > 72) return false;
    if (stored_hash.size() != 60) return false;
    if (stored_hash.compare(0, 3, "$2b") != 0 && stored_hash.compare(0, 3, "$2a") != 0 &&
        stored_hash.compare(0, 3, "$2y") != 0) {
        return false;
    }
    std::string recomputed = bcrypt_hashpw(password, stored_hash.substr(0, 29));
    if (recomputed.empty()) return false;
    // Constant-time compare.
    uint8_t diff = 0;
    for (size_t i = 0; i < 60; ++i) {
        diff |= static_cast<uint8_t>(recomputed[i] ^ stored_hash[i]);
    }
    return diff == 0;
}

std::string bcrypt_gensalt(int cost) {
    if (cost < 4) cost = 4;
    if (cost > 31) cost = 31;
    uint8_t raw[16];
    random_bytes(raw, sizeof(raw));
    std::string out = "$2b$";
    out += (cost < 10 ? "0" : "") + std::to_string(cost);
    out += "$";
    out += bcrypt_b64_encode(raw, sizeof(raw));
    return out;
}

}  // namespace aims::crypto
