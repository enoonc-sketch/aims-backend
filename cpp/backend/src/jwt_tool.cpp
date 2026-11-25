// Dev-only helper for cross-checking JWT interop with PyJWT.
//   jwt_tool issue <secret>            -> prints a fresh access token (user 7)
//   jwt_tool decode <secret> <token> <epoch_seconds> -> prints claims or INVALID
// Not part of the server; used by the comparison harness.
#include <iostream>

#include "crypto_jwt.h"
#include "util_time.h"

int main(int argc, char **argv) {
    using namespace aims::crypto;
    using namespace aims::util;
    if (argc >= 3 && std::string(argv[1]) == "issue") {
        std::string tok = create_access_token(argv[2], 7, 15, "aims-backend", "aims-api",
                                              "admin", false, now_utc());
        std::cout << tok << "\n";
        return 0;
    }
    if (argc >= 5 && std::string(argv[1]) == "decode") {
        auto now = from_epoch_seconds(std::stoll(argv[4]));
        auto claims = decode_access_token(argv[3], argv[2], "aims-backend", "aims-api", now);
        if (!claims) {
            std::cout << "INVALID\n";
            return 1;
        }
        std::cout << "sub=" << claims->sub << " username=" << claims->username
                  << " pwd_default=" << (claims->pwd_default ? "true" : "false")
                  << " iat=" << claims->iat << " exp=" << claims->exp
                  << " jti=" << claims->jti << "\n";
        return 0;
    }
    std::cerr << "usage: jwt_tool issue <secret> | decode <secret> <token> <epoch>\n";
    return 2;
}
