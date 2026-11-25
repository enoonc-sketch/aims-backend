// JWT + time tests. The JWT vectors are cross-checked against PyJWT by
// /tmp/jwt_crosscheck.py (C++-issued tokens decoded by PyJWT and vice versa).
#include <gtest/gtest.h>

#include <string>

#include "crypto_jwt.h"
#include "util_time.h"

using namespace aims::crypto;
using namespace aims::util;

static const char *kSecret = "TESTSECRETKEY0123456789abcdefghijklmnopqrstuvwxyz0123456789ABCD";

TEST(TimeFormat, DbAndIso) {
    auto tp = parse_datetime("2026-11-24 07:45:58.140167");
    ASSERT_TRUE(tp.has_value());
    EXPECT_EQ(format_db(*tp), "2026-11-24 07:45:58.140167");
    EXPECT_EQ(format_iso(*tp), "2026-11-24T07:45:58.140167");
    auto tp2 = parse_datetime("2026-11-24T07:45:50");
    ASSERT_TRUE(tp2.has_value());
    EXPECT_EQ(format_db(*tp2), "2026-11-24 07:45:50");
    EXPECT_EQ(format_iso(*tp2), "2026-11-24T07:45:50");
    EXPECT_EQ(to_epoch_seconds(*tp2), 1795506350);
    EXPECT_FALSE(parse_datetime("not-a-date").has_value());
    EXPECT_FALSE(parse_datetime("2026-13-01 00:00:00").has_value());
    EXPECT_TRUE(parse_datetime("2026-11-24 07:45:58.1").has_value());
    EXPECT_EQ(format_db(*parse_datetime("2026-11-24 07:45:58.1")), "2026-11-24 07:45:58.100000");
}

TEST(Jwt, RoundTrip) {
    auto now = parse_datetime("2026-11-24 08:00:00").value();
    std::string tok = create_access_token(kSecret, 42, 15, "aims-backend", "aims-api",
                                          "admin", true, now);
    ASSERT_EQ(std::count(tok.begin(), tok.end(), '.'), 2);
    auto claims = decode_access_token(tok, kSecret, "aims-backend", "aims-api", now);
    ASSERT_TRUE(claims.has_value());
    EXPECT_EQ(claims->sub, "42");
    EXPECT_EQ(claims->username, "admin");
    EXPECT_TRUE(claims->pwd_default);
    EXPECT_EQ(claims->exp, claims->iat + 900);
    EXPECT_EQ(claims->iss, "aims-backend");
    EXPECT_EQ(claims->aud, "aims-api");
    // Header is exactly PyJWT's: {"alg":"HS256","typ":"JWT"}.
    std::string header_json;
    ASSERT_TRUE(b64url_decode(tok.substr(0, tok.find('.')), header_json));
    EXPECT_EQ(header_json, R"({"alg":"HS256","typ":"JWT"})");
}

TEST(Jwt, RejectsBadTokens) {
    auto now = parse_datetime("2026-11-24 08:00:00").value();
    std::string tok = create_access_token(kSecret, 1, 15, "aims-backend", "aims-api", "", false, now);
    EXPECT_FALSE(decode_access_token(tok, "wrong-secret", "aims-backend", "aims-api", now).has_value());
    EXPECT_FALSE(decode_access_token(tok, kSecret, "other-iss", "aims-api", now).has_value());
    EXPECT_FALSE(decode_access_token(tok, kSecret, "aims-backend", "other-aud", now).has_value());
    // Expired (16 minutes later).
    EXPECT_FALSE(decode_access_token(tok, kSecret, "aims-backend", "aims-api",
                                     add_minutes(now, 16)).has_value());
    // Not yet valid (1 minute before iat).
    EXPECT_FALSE(decode_access_token(tok, kSecret, "aims-backend", "aims-api",
                                     add_minutes(now, -1)).has_value());
    // Tampered payload.
    std::string bad = tok;
    bad[bad.find('.') + 5] = (bad[bad.find('.') + 5] == 'A' ? 'B' : 'A');
    EXPECT_FALSE(decode_access_token(bad, kSecret, "aims-backend", "aims-api", now).has_value());
    // alg=none style: only two segments.
    EXPECT_FALSE(decode_access_token("abc.def", kSecret, "aims-backend", "aims-api", now).has_value());
    EXPECT_FALSE(decode_access_token("", kSecret, "aims-backend", "aims-api", now).has_value());
}

TEST(Jwt, RefreshTokenShape) {
    std::string rt = generate_refresh_token();
    EXPECT_EQ(rt.size(), 64u);
    EXPECT_EQ(hash_refresh_token(kSecret, rt).size(), 64u);
    EXPECT_NE(hash_refresh_token(kSecret, rt), hash_refresh_token("other", rt));
    EXPECT_EQ(hash_refresh_token(kSecret, rt), hash_refresh_token(kSecret, rt));
}
