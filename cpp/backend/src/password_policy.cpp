// Password policy — see password_policy.h.
#include "password_policy.h"

#include <openssl/crypto.h>
#include <openssl/sha.h>

#include <algorithm>
#include <cctype>
#include <regex>
#include <set>
#include <vector>

#include "config.h"
#include "crypto_bcrypt.h"

namespace aims {
namespace {

constexpr const char *kDefaultPwdSalt = "aims-default-pwd-v1:";

// Locally compute SHA256(kDefaultPwdSalt + <lowercase_default_password>) as 64-char hex
// and populate this list before release builds. Never commit plaintext literals.
const std::vector<std::string> &default_password_digests() {
    static const std::vector<std::string> kDigests = {
        "4ea2064741ded78ad4d4962d4cfbc671622879b16b8a7da90116d214161af0bb",
        "7ff9b2b1babfe99f80b238e5616ba9a6e457cd97cf7b94411143acc592241e4d",
    };
    return kDigests;
}

std::string sha256_hex_salted(const std::string &plain) {
    std::string low = plain;
    for (char &c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::string input = std::string(kDefaultPwdSalt) + low;
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char *>(input.data()), input.size(), digest);
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(SHA256_DIGEST_LENGTH * 2);
    for (unsigned char b : digest) {
        out += kHex[b >> 4];
        out += kHex[b & 0x0f];
    }
    return out;
}

bool contains_ci(const std::string &hay, const std::string &needle) {
    std::string h = hay, n = needle;
    for (char &c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char &c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}

std::string strip_digits_nonword(const std::string &s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        unsigned char u = static_cast<unsigned char>(s[i]);
        if (u >= 0x80) {
            size_t len = (u >= 0xf0) ? 4 : (u >= 0xe0) ? 3 : 2;
            out += s.substr(i, len);
            i += len;
            continue;
        }
        bool letter = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z');
        if (letter) out += static_cast<char>(u);
        ++i;
    }
    return out;
}

size_t utf8_char_count(const std::string &s) {
    size_t n = 0;
    for (unsigned char c : s) {
        if ((c & 0xc0) != 0x80) ++n;
    }
    return n;
}

}  // namespace

bool is_default_admin_password(const std::string &plain) {
    if (plain.empty()) return false;
    std::string got = sha256_hex_salted(plain);
    bool matched = false;
    for (const auto &expected : default_password_digests()) {
        if (expected.size() == got.size() &&
            CRYPTO_memcmp(got.data(), expected.data(), got.size()) == 0) {
            matched = true;
        }
    }
    return matched;
}

bool validate_password_strength(const std::string &password, const std::string &username,
                                std::string *err) {
    auto fail = [&](const std::string &msg) {
        if (err) *err = msg;
        return false;
    };
    if (password.empty()) return fail("Password is required");
    if (password.size() > 72) return fail("Password must be at most 72 bytes");
    if (utf8_char_count(password) < 12) return fail("Password must be at least 12 characters");
    if (is_default_admin_password(password)) {
        return fail("Password is too common");
    }
    static const std::set<std::string> kCommon = {
        "password", "password1", "password123", "123456789012", "qwertyuiop12",
        "administrator", "letmein", "welcome", "iloveyou",
        "changeme", "change-me", "aims", "aims123",
        "passw0rd", "p@ssw0rd", "1q2w3e4r5t6y", "abc123456789",
    };
    std::string low = password;
    for (char &c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (kCommon.count(low) || kCommon.count(strip_digits_nonword(low))) {
        return fail("Password is too common");
    }
    if (!username.empty() && username.size() >= 3 && contains_ci(password, username)) {
        return fail("Password must not contain the username");
    }
    std::set<char> uniq(password.begin(), password.end());
    if (uniq.size() < 6) return fail("Password is too repetitive");
    int classes = 0;
    if (std::regex_search(password, std::regex("[a-z]"))) ++classes;
    if (std::regex_search(password, std::regex("[A-Z]"))) ++classes;
    if (std::regex_search(password, std::regex("[0-9]"))) ++classes;
    if (std::regex_search(password, std::regex("[^A-Za-z0-9]"))) ++classes;
    if (classes < 3) {
        return fail("Password must mix at least 3 of: lowercase, uppercase, digits, symbols");
    }
    return true;
}

bool uses_default_password(const std::string &username, const std::string &hashed_password,
                           const Settings &settings) {
    if (!settings.dev_admin_allowed()) return false;
    std::string admin = settings.dev_admin_username.empty() ? "admin" : settings.dev_admin_username;
    if (settings.test_admin_active() && username == admin) return false;
    if (username != admin) return false;
    if (settings.dev_admin_password.empty()) return false;
    return crypto::bcrypt_checkpw(settings.dev_admin_password, hashed_password);
}

bool user_must_change_password(const std::string &username, bool must_change_flag,
                               const std::string &hashed_password, const Settings &settings) {
    std::string admin = settings.dev_admin_username.empty() ? "admin" : settings.dev_admin_username;
    if (settings.test_admin_active() && username == admin) return false;
    if (must_change_flag) return true;
    return uses_default_password(username, hashed_password, settings);
}

}  // namespace aims