// Fernet-compatible symmetric encryption — mirrors app/services/crypto_util.py
// (encrypt_secret / decrypt_secret).
//
// v2 (current): HKDF-SHA256 (info "aims/fernet/v2") derives a 32-byte key
// from SECRET_KEY, then standard Fernet token construction (AES-256-CBC,
// PKCS#7 padding, HMAC-SHA256 over version || timestamp || IV || ciphertext).
// v1 (legacy, decrypt-only): the 32-byte key is SHA-256(secret) and the
// Fernet payload starts with a 32-byte HMAC of the key ("v1 salt" scheme).
// Any other token raises InvalidToken (the caller maps it to a 500).
//
// AES-256-CBC is implemented with OpenSSL EVP; base64url is implemented by
// hand so the module has no extra dependency beyond OpenSSL (already used
// for hashing elsewhere in the backend).
#pragma once

#include <optional>
#include <string>

namespace aims::crypto {

// Encrypt `plaintext` with the current v2 scheme under `secret`.
std::string encrypt_secret(const std::string &plaintext, const std::string &secret);
// Decrypt a token produced by either scheme. Empty on any failure.
std::optional<std::string> decrypt_secret(const std::string &token,
                                          const std::string &secret);

}  // namespace aims::crypto
