// Fernet-compatible encryption — see crypto_fernet.h.
#include "crypto_fernet.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <cstring>
#include <ctime>

namespace aims::crypto {
namespace {

const char *kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string b64url_encode(const std::string &in) {
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        uint32_t n = static_cast<unsigned char>(in[i]) << 16;
        int rem = static_cast<int>(in.size()) - static_cast<int>(i);
        if (rem > 1) n |= static_cast<unsigned char>(in[i + 1]) << 8;
        if (rem > 2) n |= static_cast<unsigned char>(in[i + 2]);
        out += kB64[(n >> 18) & 63];
        out += kB64[(n >> 12) & 63];
        out += rem > 1 ? kB64[(n >> 6) & 63] : '=';
        out += rem > 2 ? kB64[n & 63] : '=';
    }
    for (char &c : out) {
        if (c == '+') c = '-';
        if (c == '/') c = '_';
    }
    // NOTE: do NOT strip '=' padding — standard Fernet tokens (Python
    // `cryptography` lib, which this must interop with) keep it, and
    // Python's urlsafe_b64decode rejects the unpadded form
    // ("Incorrect padding").
    return out;
}

bool b64url_decode(const std::string &in, std::string &out) {
    std::string s = in;
    for (char &c : s) {
        if (c == '-') c = '+';
        if (c == '_') c = '/';
    }
    while (s.size() % 4) s += '=';
    out.clear();
    for (size_t i = 0; i < s.size(); i += 4) {
        auto val = [&](char c) -> int {
            if (c >= 'A' && c <= 'Z') return c - 'A';
            if (c >= 'a' && c <= 'z') return c - 'a' + 26;
            if (c >= '0' && c <= '9') return c - '0' + 52;
            if (c == '+') return 62;
            if (c == '/') return 63;
            return -1;
        };
        int a = val(s[i]), b = val(s[i + 1]), c = val(s[i + 2]), d = val(s[i + 3]);
        if (a < 0 || b < 0) return false;
        uint32_t n = (a << 18) | (b << 12);
        out += static_cast<char>((n >> 16) & 0xFF);
        if (c >= 0) {
            n |= c << 6;
            out += static_cast<char>((n >> 8) & 0xFF);
            if (d >= 0) {
                n |= d;
                out += static_cast<char>(n & 0xFF);
            }
        }
    }
    return true;
}

std::string sha256_hex(const std::string &in) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char *>(in.data()), in.size(), digest);
    static const char *hex = "0123456789abcdef";
    std::string out;
    for (unsigned char b : digest) {
        out += hex[b >> 4];
        out += hex[b & 0xF];
    }
    return out;
}

std::string sha256_bytes(const std::string &in) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char *>(in.data()), in.size(), digest);
    return std::string(reinterpret_cast<char *>(digest), SHA256_DIGEST_LENGTH);
}

bool hmac_sha256(const std::string &key, const std::string &msg, std::string &out) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
              reinterpret_cast<const unsigned char *>(msg.data()), msg.size(), digest,
              &len))
        return false;
    out.assign(reinterpret_cast<char *>(digest), len);
    return true;
}

bool hkdf_sha256(const std::string &secret, std::string &key_out) {
    // HKDF(salt=None -> zeros, IKM=secret bytes, info="aims/fernet/v2", L=32).
    // Implemented directly on HMAC-SHA256 (RFC 5869): the one-shot HKDF
    // helpers are not declared by every OpenSSL 3.x header set, and L=32
    // needs only the first expand block T(1) = HMAC(PRK, info || 0x01).
    std::string zero_salt(32, '\0');
    std::string prk;
    if (!hmac_sha256(zero_salt, secret, prk)) return false;
    static const std::string info = "aims/fernet/v2";
    std::string t1_input = info + std::string(1, '\x01');
    std::string t1;
    if (!hmac_sha256(prk, t1_input, t1)) return false;
    key_out = t1.substr(0, 32);
    return true;
}

bool aes_cbc_encrypt(const std::string &key, const std::string &iv,
                     const std::string &plain, std::string &cipher) {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return false;
    bool ok = false;
    if (EVP_EncryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr,
                           reinterpret_cast<const unsigned char *>(key.data()),
                           reinterpret_cast<const unsigned char *>(iv.data())) == 1) {
        std::string buf(plain.size() + 16, '\0');
        int out_len = 0, tmp = 0;
        if (EVP_EncryptUpdate(ctx, reinterpret_cast<unsigned char *>(buf.data()), &out_len,
                              reinterpret_cast<const unsigned char *>(plain.data()),
                              static_cast<int>(plain.size())) == 1 &&
            EVP_EncryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(buf.data()) + out_len,
                                &tmp) == 1) {
            buf.resize(out_len + tmp);
            cipher = buf;
            ok = true;
        }
    }
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

bool aes_cbc_decrypt(const std::string &key, const std::string &iv,
                     const std::string &cipher, std::string &plain) {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return false;
    bool ok = false;
    if (EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr,
                           reinterpret_cast<const unsigned char *>(key.data()),
                           reinterpret_cast<const unsigned char *>(iv.data())) == 1) {
        std::string buf(cipher.size() + 16, '\0');
        int out_len = 0, tmp = 0;
        if (EVP_DecryptUpdate(ctx, reinterpret_cast<unsigned char *>(buf.data()), &out_len,
                              reinterpret_cast<const unsigned char *>(cipher.data()),
                              static_cast<int>(cipher.size())) == 1 &&
            EVP_DecryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(buf.data()) + out_len,
                                &tmp) == 1) {
            buf.resize(out_len + tmp);
            plain = buf;
            ok = true;
        }
    }
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

std::string fernet_encrypt(const std::string &key, const std::string &plain) {
    // signing key = key[0:16], encryption key = key[16:32]
    std::string signing_key = key.substr(0, 16);
    std::string enc_key = key.substr(16, 16);
    std::string iv(16, '\0');
    RAND_bytes(reinterpret_cast<unsigned char *>(iv.data()), 16);
    std::string cipher;
    if (!aes_cbc_encrypt(enc_key, iv, plain, cipher)) return "";
    uint64_t ts = static_cast<uint64_t>(std::time(nullptr));
    std::string header;
    header += static_cast<char>(0x80);
    for (int i = 7; i >= 0; --i)
        header += static_cast<char>((ts >> (8 * i)) & 0xFF);
    header += iv;
    header += cipher;
    std::string sig;
    if (!hmac_sha256(signing_key, header, sig)) return "";
    return b64url_encode(header + sig);
}

std::optional<std::string> fernet_decrypt(const std::string &key,
                                          const std::string &token) {
    std::string raw;
    if (!b64url_decode(token, raw)) return std::nullopt;
    if (raw.size() < 1 + 8 + 16 + 32) return std::nullopt;
    if (static_cast<unsigned char>(raw[0]) != 0x80) return std::nullopt;
    std::string signing_key = key.substr(0, 16);
    std::string enc_key = key.substr(16, 16);
    std::string header = raw.substr(0, raw.size() - 32);
    std::string sig = raw.substr(raw.size() - 32);
    std::string expect;
    if (!hmac_sha256(signing_key, header, expect)) return std::nullopt;
    if (expect.size() != sig.size() ||
        CRYPTO_memcmp(expect.data(), sig.data(), sig.size()) != 0)
        return std::nullopt;
    std::string iv = raw.substr(9, 16);
    std::string cipher = raw.substr(25, raw.size() - 25 - 32);
    std::string plain;
    if (!aes_cbc_decrypt(enc_key, iv, cipher, plain)) return std::nullopt;
    return plain;
}

}  // namespace

std::string encrypt_secret(const std::string &plaintext, const std::string &secret) {
    std::string key;
    if (!hkdf_sha256(secret, key)) return "";
    return fernet_encrypt(key, plaintext);
}

std::optional<std::string> decrypt_secret(const std::string &token,
                                          const std::string &secret) {
    // v2 first
    {
        std::string key;
        if (hkdf_sha256(secret, key)) {
            auto r = fernet_decrypt(key, token);
            if (r) return r;
        }
    }
    // v1 fallback: key = SHA-256(secret) as raw bytes; token = 64-char hex
    // HMAC (key=hex digest, message=hex digest) + standard Fernet token.
    {
        std::string key = sha256_bytes(secret);
        if (token.size() > 64) {
            std::string key_hex = sha256_hex(secret);
            std::string expected_hex;
            {
                unsigned char digest[EVP_MAX_MD_SIZE];
                unsigned int len = 0;
                HMAC(EVP_sha256(), key_hex.data(), key_hex.size(),
                     reinterpret_cast<const unsigned char *>(key_hex.data()), key_hex.size(),
                     digest, &len);
                static const char *hex = "0123456789abcdef";
                for (unsigned int i = 0; i < len; ++i) {
                    expected_hex += hex[digest[i] >> 4];
                    expected_hex += hex[digest[i] & 0xF];
                }
            }
            if (token.compare(0, 64, expected_hex) == 0) {
                return fernet_decrypt(key, token.substr(64));
            }
        }
    }
    return std::nullopt;
}

}  // namespace aims::crypto
