// bcrypt password hashing — portable, dependency-free implementation.
//
// Python版 uses bcrypt ONLY ($2b$, cost 12) and never accepts any other
// scheme (see app/core/security.py: "Passwords are hashed with bcrypt ONLY").
// To stay wire-compatible with the existing database (old password hashes
// must keep verifying) the C++ build needs bcrypt too.
//
// There is no bcrypt in OpenSSL and no bcrypt port in vcpkg, and glibc
// crypt() (which does support $2b$ on Linux) does not exist on Windows/MSVC.
// So this file implements bcrypt from scratch:
//
//   * Blowfish (P-array + 4x256 S-boxes) with constants generated at runtime
//     from the hex digits of pi via the Bailey-Borwein-Plouffe formula.
//     (The constants ARE the hex digits of pi: 0x243F6A88, 0x85A308D3, ...)
//   * EksBlowfish key schedule (bcrypt's salted expansion) + 2^cost rounds,
//     each round expanding twice — once with the password as key, once with
//     the salt as key (OpenBSD bcrypt.c __bcrypt; the 1999 paper's pseudocode
//     omits the per-round salt re-expansion, the reference code does both).
//   * bcrypt's own base64 alphabet ("./A-Za-z0-9", LSB-first packing).
//
// Validated against Python's `bcrypt` package (see tests/test_bcrypt.cpp);
// a single wrong constant breaks every vector, so the vectors are the proof.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace aims::crypto {

// Hash `password` with the given full salt string ("$2b$12$<22 chars>").
// Returns the full 60-char hash ("$2b$12$<22 salt chars><31 hash chars>"),
// or "" on invalid input (bad salt format, cost out of range, password > 72 bytes).
std::string bcrypt_hashpw(const std::string &password, const std::string &salt_str);

// Verify `password` against a stored hash. Anything that is not a well-formed
// bcrypt hash is rejected (mirrors Python verify_password: non-"$2" hashes
// and >72-byte passwords are always False).
bool bcrypt_checkpw(const std::string &password, const std::string &stored_hash);

// Generate a random salt string ("$2b$<cost>$<22 chars>"), cost in [4, 31].
// Uses a cryptographic RNG (BCryptGenRandom / /dev/urandom / RAND_bytes).
std::string bcrypt_gensalt(int cost = 12);

// bcrypt base64 (alphabet "./A-Za-z0-9", LSB-first packing) — exposed for tests.
std::string bcrypt_b64_encode(const uint8_t *data, size_t len);
bool bcrypt_b64_decode(const std::string &text, std::vector<uint8_t> &out);

// Blowfish constants (P-array + S-boxes) generated from pi hex digits.
// Exposed for tests: P[0] must be 0x243F6A88, P[1] 0x85A308D3, ...
// Computed once, lazily, on first use.
const uint32_t *blowfish_p_array();
const uint32_t *blowfish_s_boxes();  // 4 * 256 entries, S[0] first

}  // namespace aims::crypto
