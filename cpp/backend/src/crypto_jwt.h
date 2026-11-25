// JWT access tokens (HS256) + opaque refresh tokens.
//
// Mirrors app/core/security.py exactly:
//   * create_access_token: claims in insertion order sub, type, iat, nbf, exp,
//     iss, aud, jti, then extra keys (username, pwd_default); header
//     {"alg":"HS256","typ":"JWT"}; compact separators; base64url, no padding.
//     iat/nbf/exp are integer epoch seconds.
//   * decode_access_token: verifies signature with SECRET_KEY (HS256 only),
//     requires exp/iat/nbf/sub/iss/aud/jti, checks type=="access", iss, aud,
//     exp > now, nbf <= now, iat <= now. Returns nullopt otherwise.
//   * generate_refresh_token: 48 random bytes, base64url (64 chars).
//   * hash_refresh_token: HMAC-SHA256(SECRET_KEY, token) hex digest.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "util_time.h"

namespace aims::crypto {

struct AccessClaims {
    std::string sub;        // user id as string
    std::string username;   // extra claim, may be empty
    bool pwd_default = false;
    int64_t iat = 0;
    int64_t nbf = 0;
    int64_t exp = 0;
    std::string jti;
    std::string iss;
    std::string aud;
};

// Create an access token for `user_id`. `extra_username` / `pwd_default` are
// the optional extra claims (see _issue_tokens in app/api/v1/auth.py).
std::string create_access_token(const std::string &secret_key, int64_t user_id,
                                int access_expire_minutes,
                                const std::string &issuer, const std::string &audience,
                                const std::string &extra_username, bool pwd_default,
                                util::TimePoint now);

// Verify + decode. `now` is the verification time (injectable for tests).
std::optional<AccessClaims> decode_access_token(const std::string &token,
                                                const std::string &secret_key,
                                                const std::string &issuer,
                                                const std::string &audience,
                                                util::TimePoint now);

// Opaque refresh token (64 chars) and its keyed digest (hex HMAC-SHA256).
std::string generate_refresh_token();
std::string hash_refresh_token(const std::string &secret_key, const std::string &token);

// base64url (no padding) helpers, exposed for tests.
std::string b64url_encode(const uint8_t *data, size_t len);
bool b64url_decode(const std::string &text, std::string &out);

}  // namespace aims::crypto
