// JWT — see crypto_jwt.h for the contract.
#include "crypto_jwt.h"

#include <openssl/hmac.h>

#include <nlohmann/json.hpp>
#include <random>

namespace aims::crypto {
namespace {

std::string hmac_sha256_hex(const std::string &key, const std::string &data) {
    unsigned char out[32];
    unsigned int out_len = 0;
    HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
         reinterpret_cast<const unsigned char *>(data.data()), data.size(), out, &out_len);
    static const char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(64);
    for (unsigned int i = 0; i < out_len; ++i) {
        hex += kHex[out[i] >> 4];
        hex += kHex[out[i] & 0x0f];
    }
    return hex;
}

std::string hmac_sha256_raw(const std::string &key, const std::string &data) {
    unsigned char out[32];
    unsigned int out_len = 0;
    HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
         reinterpret_cast<const unsigned char *>(data.data()), data.size(), out, &out_len);
    return std::string(reinterpret_cast<const char *>(out), out_len);
}

void random_bytes(uint8_t *out, size_t len) {
    // Same OS sources as bcrypt_gensalt's random_bytes (see crypto_bcrypt.cpp).
    static std::random_device rd;
    for (size_t i = 0; i < len; ++i) out[i] = static_cast<uint8_t>(rd());
}

}  // namespace

std::string b64url_encode(const uint8_t *data, size_t len) {
    static const char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    size_t i = 0;
    while (i < len) {
        uint32_t c1 = data[i++];
        out += kAlphabet[(c1 >> 2) & 0x3f];
        c1 = (c1 & 0x03) << 4;
        if (i >= len) {
            out += kAlphabet[c1 & 0x3f];
            break;
        }
        uint32_t c2 = data[i++];
        c1 |= (c2 >> 4) & 0x0f;
        out += kAlphabet[c1 & 0x3f];
        c1 = (c2 & 0x0f) << 2;
        if (i >= len) {
            out += kAlphabet[c1 & 0x3f];
            break;
        }
        c2 = data[i++];
        c1 |= (c2 >> 6) & 0x03;
        out += kAlphabet[c1 & 0x3f];
        out += kAlphabet[c2 & 0x3f];
    }
    return out;
}

bool b64url_decode(const std::string &text, std::string &out) {
    auto idx = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-') return 62;
        if (c == '_') return 63;
        return -1;
    };
    out.clear();
    size_t i = 0, n = text.size();
    while (i < n) {
        int c1 = idx(text[i++]);
        if (c1 < 0) return false;
        if (i >= n) return false;
        int c2 = idx(text[i++]);
        if (c2 < 0) return false;
        out += static_cast<char>((c1 << 2) | ((c2 & 0x30) >> 4));
        if (i >= n) break;
        int c3 = idx(text[i++]);
        if (c3 < 0) return false;
        out += static_cast<char>(((c2 & 0x0f) << 4) | ((c3 & 0x3c) >> 2));
        if (i >= n) break;
        int c4 = idx(text[i++]);
        if (c4 < 0) return false;
        out += static_cast<char>(((c3 & 0x03) << 6) | c4);
    }
    return true;
}

std::string create_access_token(const std::string &secret_key, int64_t user_id,
                                int access_expire_minutes,
                                const std::string &issuer, const std::string &audience,
                                const std::string &extra_username, bool pwd_default,
                                util::TimePoint now) {
    const int64_t iat = util::to_epoch_seconds(now);
    const int64_t exp = iat + static_cast<int64_t>(access_expire_minutes) * 60;
    uint8_t jti_bytes[16];
    random_bytes(jti_bytes, sizeof(jti_bytes));
    static const char kHex[] = "0123456789abcdef";
    std::string jti;
    for (uint8_t b : jti_bytes) {
        jti += kHex[b >> 4];
        jti += kHex[b & 0x0f];
    }
    // ordered_json keeps PyJWT's insertion order (sub, type, iat, nbf, exp,
    // iss, aud, jti, username[, pwd_default]).
    nlohmann::ordered_json payload;
    payload["sub"] = std::to_string(user_id);
    payload["type"] = "access";
    payload["iat"] = iat;
    payload["nbf"] = iat;
    payload["exp"] = exp;
    payload["iss"] = issuer;
    payload["aud"] = audience;
    payload["jti"] = jti;
    if (!extra_username.empty()) payload["username"] = extra_username;
    if (pwd_default) payload["pwd_default"] = true;

    const std::string header = R"({"alg":"HS256","typ":"JWT"})";
    const std::string header_b64 = b64url_encode(
        reinterpret_cast<const uint8_t *>(header.data()), header.size());
    const std::string payload_str = payload.dump();
    const std::string payload_b64 = b64url_encode(
        reinterpret_cast<const uint8_t *>(payload_str.data()), payload_str.size());
    const std::string signing_input = header_b64 + "." + payload_b64;
    const std::string sig = hmac_sha256_raw(secret_key, signing_input);
    return signing_input + "." +
           b64url_encode(reinterpret_cast<const uint8_t *>(sig.data()), sig.size());
}

std::optional<AccessClaims> decode_access_token(const std::string &token,
                                                const std::string &secret_key,
                                                const std::string &issuer,
                                                const std::string &audience,
                                                util::TimePoint now) {
    if (token.empty()) return std::nullopt;
    size_t p1 = token.find('.');
    if (p1 == std::string::npos) return std::nullopt;
    size_t p2 = token.find('.', p1 + 1);
    if (p2 == std::string::npos || token.find('.', p2 + 1) != std::string::npos) {
        return std::nullopt;
    }
    const std::string header_b64 = token.substr(0, p1);
    const std::string payload_b64 = token.substr(p1 + 1, p2 - p1 - 1);
    const std::string sig_b64 = token.substr(p2 + 1);

    // Header must say HS256 (rejects alg=none and algorithm confusion).
    std::string header_json;
    if (!b64url_decode(header_b64, header_json)) return std::nullopt;
    try {
        auto header = nlohmann::json::parse(header_json);
        if (!header.is_object() || header.value("alg", "") != "HS256") return std::nullopt;
    } catch (...) {
        return std::nullopt;
    }

    // Signature (constant-time compare).
    std::string sig;
    if (!b64url_decode(sig_b64, sig)) return std::nullopt;
    const std::string expected =
        hmac_sha256_raw(secret_key, token.substr(0, p2));
    if (sig.size() != expected.size()) return std::nullopt;
    uint8_t diff = 0;
    for (size_t i = 0; i < sig.size(); ++i) diff |= static_cast<uint8_t>(sig[i] ^ expected[i]);
    if (diff != 0) return std::nullopt;

    std::string payload_json;
    if (!b64url_decode(payload_b64, payload_json)) return std::nullopt;
    nlohmann::json payload;
    try {
        payload = nlohmann::json::parse(payload_json);
    } catch (...) {
        return std::nullopt;
    }
    if (!payload.is_object()) return std::nullopt;
    // Required claims (PyJWT options.require).
    for (const char *k : {"exp", "iat", "nbf", "sub", "iss", "aud", "jti"}) {
        if (!payload.contains(k)) return std::nullopt;
    }
    if (!payload["exp"].is_number_integer() || !payload["iat"].is_number_integer() ||
        !payload["nbf"].is_number_integer() || !payload["sub"].is_string() ||
        !payload["iss"].is_string() || !payload["aud"].is_string() ||
        !payload["jti"].is_string()) {
        return std::nullopt;
    }
    if (payload.value("type", "") != "access") return std::nullopt;
    if (payload["iss"].get<std::string>() != issuer) return std::nullopt;
    if (payload["aud"].get<std::string>() != audience) return std::nullopt;
    const int64_t now_s = util::to_epoch_seconds(now);
    const int64_t exp = payload["exp"].get<int64_t>();
    const int64_t iat = payload["iat"].get<int64_t>();
    const int64_t nbf = payload["nbf"].get<int64_t>();
    if (exp <= now_s || nbf > now_s || iat > now_s) return std::nullopt;

    AccessClaims claims;
    claims.sub = payload["sub"].get<std::string>();
    claims.username = payload.value("username", "");
    claims.pwd_default = payload.value("pwd_default", false);
    claims.iat = iat;
    claims.nbf = nbf;
    claims.exp = exp;
    claims.jti = payload["jti"].get<std::string>();
    claims.iss = payload["iss"].get<std::string>();
    claims.aud = payload["aud"].get<std::string>();
    return claims;
}

std::string generate_refresh_token() {
    uint8_t raw[48];
    random_bytes(raw, sizeof(raw));
    return b64url_encode(raw, sizeof(raw));  // 64 chars
}

std::string hash_refresh_token(const std::string &secret_key, const std::string &token) {
    return hmac_sha256_hex(secret_key, token);
}

}  // namespace aims::crypto
