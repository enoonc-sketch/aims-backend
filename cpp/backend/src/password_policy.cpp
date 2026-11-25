// Password policy — see password_policy.h.
#include "password_policy.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <set>

#include "config.h"
#include "crypto_bcrypt.h"

namespace aims {
namespace {

bool contains_ci(const std::string &hay, const std::string &needle) {
    std::string h = hay, n = needle;
    for (char &c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char &c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}

// Python: re.sub(r"[\d\W_]+", "", low) — strip digits/non-word/underscore.
// \w is Unicode-aware, so CJK letters are word chars and are KEPT.
std::string strip_digits_nonword(const std::string &s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        unsigned char u = static_cast<unsigned char>(s[i]);
        if (u >= 0x80) {
            // Multi-byte UTF-8 char: keep the whole sequence (a word char).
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

// Count UTF-8 code points (Python len(str) counts characters, not bytes).
size_t utf8_char_count(const std::string &s) {
    size_t n = 0;
    for (unsigned char c : s) {
        if ((c & 0xc0) != 0x80) ++n;
    }
    return n;
}

}  // namespace

bool validate_password_strength(const std::string &password, const std::string &username,
                                std::string *err) {
    auto fail = [&](const std::string &msg) {
        if (err) *err = msg;
        return false;
    };
    if (password.empty()) return fail("Password is required");
    if (password.size() > 72) return fail("Password must be at most 72 bytes");
    if (utf8_char_count(password) < 12) return fail("Password must be at least 12 characters");
    static const std::set<std::string> kCommon = {
        "password", "password1", "password123", "123456789012", "qwertyuiop12",
        "admin", "admin123", "administrator", "letmein", "welcome", "iloveyou",
        "changeme", "change-me", "aims", "aims123", "sys123", "op123", "maint123",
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
    return crypto::bcrypt_checkpw(settings.dev_admin_password, hashed_password) ||
           crypto::bcrypt_checkpw("admin", hashed_password);
}

bool user_must_change_password(const std::string &username, bool must_change_flag,
                               const std::string &hashed_password, const Settings &settings) {
    std::string admin = settings.dev_admin_username.empty() ? "admin" : settings.dev_admin_username;
    if (settings.test_admin_active() && username == admin) return false;
    if (must_change_flag) return true;
    if (!settings.dev_admin_allowed()) return false;
    return username == admin &&
           (crypto::bcrypt_checkpw(settings.dev_admin_password, hashed_password) ||
            crypto::bcrypt_checkpw("admin", hashed_password));
}

}  // namespace aims
