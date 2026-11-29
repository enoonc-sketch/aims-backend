// Password policy — mirrors app/core/security.py validate_password_strength
// and the default-password detection (uses_default_password).
#pragma once

#include <string>

namespace aims {

// Returns true when the password is acceptable; otherwise false + `err` set
// to the human-readable reason (same messages as Python's ValueError).
bool validate_password_strength(const std::string &password, const std::string &username,
                                std::string *err);

// True when `plain` matches a built-in default admin password, by salted
// SHA-256 digest comparison (constant-time); the plaintext is never stored.
// Digests are populated locally before release builds (see password_policy.cpp).
bool is_default_admin_password(const std::string &plain);

// True when the account still uses a built-in default password
// (admin/admin123 or legacy admin/admin) — only for the dev admin account,
// only when dev admin is allowed and the test-admin exemption does not apply.
bool uses_default_password(const std::string &username, const std::string &hashed_password,
                           const class Settings &settings);

// True when this account must change its password before using other features
// (deps.user_must_change_password): must_change_password flag, or the
// default-password check above. Test admin (admin/admin under
// TEST_ADMIN_DEFAULT) is exempt.
bool user_must_change_password(const std::string &username, bool must_change_flag,
                              const std::string &hashed_password, const class Settings &settings);

}  // namespace aims
