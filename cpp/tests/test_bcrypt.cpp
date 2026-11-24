// bcrypt vectors generated with Python's `bcrypt` package (2026-11-24).
// A single wrong Blowfish constant breaks every vector.
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "crypto_bcrypt.h"

using namespace aims::crypto;

TEST(BcryptTables, PiConstants) {
    // First 18 P-array words are the hex digits of pi (well-known values).
    static const uint32_t kExpected[18] = {
        0x243F6A88, 0x85A308D3, 0x13198A2E, 0x03707344, 0xA4093822, 0x299F31D0,
        0x082EFA98, 0xEC4E6C89, 0x452821E6, 0x38D01377, 0xBE5466CF, 0x34E90C6C,
        0xC0AC29B7, 0xC97C50DD, 0x3F84D5B5, 0xB5470917, 0x9216D5D9, 0x8979FB1B,
    };
    const uint32_t *p = blowfish_p_array();
    for (int i = 0; i < 18; ++i) {
        EXPECT_EQ(p[i], kExpected[i]) << "P[" << i << "]";
    }
}

struct Vector {
    std::string pw;
    std::string salt;
    std::string hash;
};

static const Vector kVectors[] = {
    {"", "$2b$12$LQv3c1yqBWVHxkd0LHAkCO",
     "$2b$12$LQv3c1yqBWVHxkd0LHAkCObEAy3ytFUJxTa9XCUp.SD0pg.KM82q."},
    {"password", "$2b$12$LQv3c1yqBWVHxkd0LHAkCO",
     "$2b$12$LQv3c1yqBWVHxkd0LHAkCOmmCGG0vUDwFasF.zf5ZRzjyV3nepc/O"},
    {"admin123", "$2b$04$abcdefghijklmnopqrstuu",
     "$2b$04$abcdefghijklmnopqrstuur/uCBNBvVl4m8sbz1ePRFisPkMaJiTS"},
    {"hello world", "$2b$12$abcdefghijklmnopqrstuu",
     "$2b$12$abcdefghijklmnopqrstuuL//3fJHcr.gaO6Gbfcekqr.9kIM0jp2"},
    {std::string(71, 'a'), "$2b$12$abcdefghijklmnopqrstuu",
     "$2b$12$abcdefghijklmnopqrstuutAf/UyKOsFIYZh.PyLJkvWrKmDiVhPK"},
    {std::string(72, 'a'), "$2b$12$abcdefghijklmnopqrstuu",
     "$2b$12$abcdefghijklmnopqrstuu54EclbqC8XduEGLYgonKPRJ3bZnTXsi"},
    {"P@ssw0rd!2026", "$2b$10$N9qo8uLOickgx2ZMRZoMye",
     "$2b$10$N9qo8uLOickgx2ZMRZoMyeYgg7fChNMgld.e.ZwAnGgLItrcyUgWy"},
    // UTF-8 multibyte password (bytes, not chars, are hashed).
    {"\xe5\xaf\x86\xe7\xa0\x81\xe5\xbc\xba\xe5\xba\xa6\xe6\xb5\x8b\xe8\xaf\x95\x31\x32",
     "$2b$12$abcdefghijklmnopqrstuu",
     "$2b$12$abcdefghijklmnopqrstuu3jnXf2mHav/8sqhE5EZhX0dFE/CgaKC"},
    {"x", "$2b$05$abcdefghijklmnopqrstuu",
     "$2b$05$abcdefghijklmnopqrstuuhKF09ZYWwH2zP/0fwE1X8e/Q1YNx/hO"},
};

TEST(BcryptHashpw, PythonVectors) {
    for (const auto &v : kVectors) {
        EXPECT_EQ(bcrypt_hashpw(v.pw, v.salt), v.hash)
            << "pw=" << v.pw << " salt=" << v.salt;
    }
}

TEST(BcryptCheckpw, PythonVectors) {
    for (const auto &v : kVectors) {
        EXPECT_TRUE(bcrypt_checkpw(v.pw, v.hash)) << "pw=" << v.pw;
        EXPECT_FALSE(bcrypt_checkpw(v.pw + "!", v.hash)) << "wrong pw=" << v.pw;
    }
}

TEST(BcryptCheckpw, RejectsNonBcrypt) {
    EXPECT_FALSE(bcrypt_checkpw("password", "sha256$deadbeef"));
    EXPECT_FALSE(bcrypt_checkpw("password", ""));
    EXPECT_FALSE(bcrypt_checkpw("password", "$2b$12$short"));
    EXPECT_FALSE(bcrypt_checkpw(std::string(73, 'a'),
                                kVectors[1].hash));  // >72 bytes
    // One-char-off hash must fail.
    std::string bad = kVectors[1].hash;
    bad[59] = (bad[59] == 'O' ? 'P' : 'O');
    EXPECT_FALSE(bcrypt_checkpw("password", bad));
}

TEST(BcryptHashpw, RejectsBadInput) {
    EXPECT_EQ(bcrypt_hashpw(std::string(73, 'a'), kVectors[0].salt), "");
    EXPECT_EQ(bcrypt_hashpw("password", "not-a-salt"), "");
    EXPECT_EQ(bcrypt_hashpw("password", "$2b$03$abcdefghijklmnopqrstuu"), "");  // cost < 4
    EXPECT_EQ(bcrypt_hashpw("password", "$2b$32$abcdefghijklmnopqrstuu"), "");  // cost > 31
}

TEST(BcryptGensalt, FormatAndRoundTrip) {
    std::string salt = bcrypt_gensalt(12);
    ASSERT_EQ(salt.size(), 29u);
    EXPECT_EQ(salt.substr(0, 7), "$2b$12$");
    std::string h = bcrypt_hashpw("roundtrip-password", salt);
    ASSERT_EQ(h.size(), 60u);
    EXPECT_EQ(h.substr(0, 29), salt);
    EXPECT_TRUE(bcrypt_checkpw("roundtrip-password", h));
    EXPECT_FALSE(bcrypt_checkpw("roundtrip-passwor", h));
}

TEST(BcryptB64, RoundTrip) {
    const uint8_t data[16] = {0x00, 0x01, 0x7f, 0x80, 0xff, 0x55, 0xaa,
                              0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde, 0xf0, 0x0f};
    std::string enc = bcrypt_b64_encode(data, sizeof(data));
    EXPECT_EQ(enc.size(), 22u);
    std::vector<uint8_t> dec;
    ASSERT_TRUE(bcrypt_b64_decode(enc, dec));
    ASSERT_EQ(dec.size(), sizeof(data));
    for (size_t i = 0; i < sizeof(data); ++i) EXPECT_EQ(dec[i], data[i]);
    // 23-byte ciphertext encoding (31 chars) — the hash tail shape.
    std::string enc23 = bcrypt_b64_encode(data, 23 - 7);  // 16 bytes -> 22 chars; use 23 below
    std::vector<uint8_t> d23(23, 0x41);
    std::string e23 = bcrypt_b64_encode(d23.data(), d23.size());
    EXPECT_EQ(e23.size(), 31u);
    std::vector<uint8_t> dec23;
    ASSERT_TRUE(bcrypt_b64_decode(e23, dec23));
    ASSERT_EQ(dec23.size(), 23u);
    (void)enc23;
}
