// Stage-4 controller helpers — see stage4_common.h.
#include "controllers/stage4_common.h"

#include <openssl/rand.h>
#include <openssl/sha.h>

namespace aims::http {

std::string sha256_hex(const std::string &s) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char *>(s.data()), s.size(), digest);
    static const char *hex = "0123456789abcdef";
    std::string out;
    for (unsigned char b : digest) {
        out += hex[b >> 4];
        out += hex[b & 0xF];
    }
    return out;
}

std::string random_hex_token() {
    unsigned char buf[32];
    RAND_bytes(buf, sizeof(buf));
    static const char *hex = "0123456789abcdef";
    std::string out;
    for (unsigned char b : buf) {
        out += hex[b >> 4];
        out += hex[b & 0xF];
    }
    return out;
}

}  // namespace aims::http
