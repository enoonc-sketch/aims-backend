// Auth service — mirrors app/api/v1/auth.py, app/api/deps.py,
// app/core/security.py and app/services/auth_sessions.py.
//
// All functions take an explicit `now` (testable) and return a result struct
// carrying the HTTP status + JSON-ready payload, so the Drogon controller is
// a thin adapter. Every write is followed by an audit row; the caller commits
// (the service commits internally after each endpoint flow, like FastAPI's
// per-request commit in auth.py).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "config.h"
#include "db.h"
#include "util_time.h"

namespace aims::auth {

struct UserRow {
    int64_t id = 0;
    std::string username;
    std::string hashed_password;
    std::string full_name;
    std::string email;
    bool is_active = true;
    bool is_superuser = false;
    bool must_change_password = false;
    std::optional<std::string> last_login_at;
    std::optional<std::string> created_at;
};

struct Outcome {
    int status = 200;
    nlohmann::json body = nlohmann::json::object();
    std::string retry_after;  // set for 429
    bool www_authenticate = false;  // set for 401 on refresh
};

// --- lookups ---
std::optional<UserRow> find_user_by_username(db::Db &db, const std::string &username);
std::optional<UserRow> find_user_by_id(db::Db &db, int64_t id);

// --- password verification (mirrors security.verify_password) ---
bool verify_password(const std::string &plain, const std::string &hashed);
void burn_password_check(const std::string &plain);

// --- sessions ---
void revoke_family(db::Db &db, const std::string &family_id, util::TimePoint now);
int revoke_all_for_user(db::Db &db, int64_t user_id, util::TimePoint now);

// --- endpoints ---
Outcome login(db::Db &db, const Settings &settings, const std::string &username,
              const std::string &password, const std::string &ip,
              const std::string &user_agent, util::TimePoint now);
Outcome refresh(db::Db &db, const Settings &settings, const std::string &refresh_token,
                const std::string &ip, util::TimePoint now);
Outcome logout(db::Db &db, const Settings &settings,
               const std::optional<std::string> &refresh_token,
               const std::optional<UserRow> &user, const std::string &ip, util::TimePoint now);
Outcome change_password(db::Db &db, const Settings &settings, const UserRow &user,
                        const std::string &current_password, const std::string &new_password,
                        const std::string &ip, const std::string &user_agent, util::TimePoint now);

// --- /auth/me payload ---
nlohmann::json user_out(db::Db &db, const Settings &settings, const UserRow &user,
                        bool pwd_default_from_token);

// --- token -> user (get_current_user_optional) ---
struct Authenticated {
    UserRow user;
    bool pwd_default = false;
};
std::optional<Authenticated> authenticate(db::Db &db, const Settings &settings,
                                          const std::string &bearer_token, util::TimePoint now);

// --- permissions (deps.has_permission / access.py) ---
bool has_permission(db::Db &db, const UserRow &user, const std::string &code);
std::vector<std::string> role_codes_for(db::Db &db, int64_t user_id);
// None = unrestricted (superuser or no roles); otherwise PAGE_IDS order.
std::optional<std::vector<std::string>> allowed_pages(db::Db &db, const UserRow &user);
std::vector<std::string> permission_codes_for(db::Db &db, const UserRow &user);
std::string permission_label(db::Db &db, const UserRow &user);

// Password-change gate (deps.enforce_password_change): true when the request
// path is NOT in the allowed list while the user must change password.
bool password_change_required(const Settings &settings, const UserRow &user,
                              bool pwd_default_from_token, const std::string &path);

}  // namespace aims::auth
