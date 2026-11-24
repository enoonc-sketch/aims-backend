// Stage 0 smoke test: exactly one case.
// The /health payload shape (status=ok + version present) is the contract
// the Drogon handler and any future对照 test rely on.
#include <string>

#include <gtest/gtest.h>

#include "health.h"

TEST(Health, ReturnsOkStatus) {
    const std::string body = aims::healthStatusJson();
    EXPECT_NE(body.find("\"status\":\"ok\""), std::string::npos);
    EXPECT_NE(body.find("\"version\":\""), std::string::npos);
    EXPECT_EQ(body.find("1.0.14"), std::string::npos)
        << "C++ skeleton must not claim to be the Python 1.0.14 build";
}
