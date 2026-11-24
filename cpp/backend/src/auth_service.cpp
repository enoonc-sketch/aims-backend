// Auth service — see auth_service.h.
#include "auth_service.h"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <set>

#include "audit.h"
#include "crypto_bcrypt.h"
#include "crypto_jwt.h"
#include "logger.h"
#include "password_policy.h"

namespace aims::auth {
namespace {

std::string trim_ws(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\n\r");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\n\r");
    return s.substr(a, b - a + 1);
}

std::string username_key(const std::string &username) {
    // Python: username.strip().lower()[:100] — strip only the ends.
    std::string k = trim_ws(username);
    for (char &c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (k.size() > 100) k.resize(100);
    return k;
}

std::string uuid_hex() {
    static const char kHex[] = "0123456789abcdef";
    uint8_t raw[16];
    // Reuse bcrypt's RNG via gensalt-independent path: /dev/urandom.
    std::string out;
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) {
        if (fread(raw, 1, sizeof(raw), f) == sizeof(raw)) {
            for (uint8_t b : raw) {
                out += kHex[b >> 4];
                out += kHex[b & 0x0f];
            }
        }
        fclose(f);
    }
    if (out.size() != 32) {
        // Fallback: deterministic-ish from time+pid (only if urandom unreadable).
        uint64_t v = static_cast<uint64_t>(util::to_epoch_seconds(util::now_utc())) * 2654435761u;
        for (int i = 0; i < 32; ++i) {
            v = v * 6364136223846793005ULL + 1442695040888963407ULL;
            out += kHex[(v >> 60) & 0x0f];
        }
    }
    return out;
}

UserRow row_to_user(const db::Row &r) {
    UserRow u;
    auto get = [&](size_t i) -> std::string {
        return (r.size() > i && r[i]) ? *r[i] : "";
    };
    auto get_bool = [&](size_t i) -> bool {
        return get(i) == "1" || get(i) == "true" || get(i) == "True";
    };
    u.id = std::stoll(get(0));
    u.username = get(1);
    u.hashed_password = get(2);
    u.full_name = get(3);
    u.email = get(4);
    u.is_active = get_bool(5);
    u.is_superuser = get_bool(6);
    u.must_change_password = get_bool(7);
    if (r.size() > 8 && r[8]) u.last_login_at = *r[8];
    if (r.size() > 9 && r[9]) u.created_at = *r[9];
    return u;
}

const char *kUserCols =
    "id, username, hashed_password, full_name, email, is_active, is_superuser, "
    "must_change_password, last_login_at, created_at";

// Seconds until the next attempt is allowed, or nullopt when not locked.
std::optional<int> lock_status(db::Db &db, const Settings &settings, const std::string &key,
                               const std::string &ip, util::TimePoint now) {
    util::TimePoint window_start = util::add_minutes(now, -settings.login_lockout_minutes);
    std::string since = util::format_db(window_start);
    std::vector<util::TimePoint> retry_candidates;

    auto check = [&](const std::string &sql, const db::Params &params, int limit) {
        auto rows = db.query(sql, params);
        if (static_cast<int>(rows.size()) >= limit) {
            const auto &stamp_row = rows[rows.size() - static_cast<size_t>(limit)];
            if (!stamp_row.empty() && stamp_row[0]) {
                auto t = util::parse_datetime(*stamp_row[0]);
                if (t) {
                    retry_candidates.push_back(
                        util::add_minutes(*t, settings.login_lockout_minutes));
                }
            }
        }
    };
    // (ip, username) pair.
    if (ip.empty()) {
        check("SELECT created_at FROM login_failures WHERE username=? AND ip_address IS NULL "
              "AND created_at >= ? ORDER BY created_at ASC",
              {key, since}, settings.login_max_failures);
    } else {
        check("SELECT created_at FROM login_failures WHERE username=? AND ip_address=? "
              "AND created_at >= ? ORDER BY created_at ASC",
              {key, ip, since}, settings.login_max_failures);
        // Per-IP ceiling.
        check("SELECT created_at FROM login_failures WHERE ip_address=? "
              "AND created_at >= ? ORDER BY created_at ASC",
              {ip, since}, settings.login_max_failures_per_ip);
    }
    if (retry_candidates.empty()) return std::nullopt;
    util::TimePoint latest = *std::max_element(retry_candidates.begin(), retry_candidates.end());
    int64_t secs = util::to_epoch_seconds(latest) - util::to_epoch_seconds(now) + 1;
    if (secs < 1) secs = 1;
    return static_cast<int>(secs);
}

void purge_stale(db::Db &db, util::TimePoint now) {
    db.exec_params("DELETE FROM login_failures WHERE created_at < ?",
                   {util::format_db(util::add_days(now, -1))});
    db.exec_params("DELETE FROM refresh_tokens WHERE expires_at < ?",
                   {util::format_db(util::add_days(now, -30))});
}

Outcome blocked(int retry_after) {
    Outcome o;
    o.status = 429;
    o.retry_after = std::to_string(retry_after);
    o.body = {{"detail", "Too many failed attempts. Try again later."}};
    return o;
}

Outcome unauthorized(const std::string &detail) {
    Outcome o;
    o.status = 401;
    o.body = {{"detail", detail}};
    return o;
}

// Issue a fresh token pair and store the refresh token (mirrors _issue_tokens).
Outcome issue_tokens(db::Db &db, const Settings &settings, const UserRow &user,
                     const std::string &family_id, const std::string &ip,
                     const std::string &user_agent, util::TimePoint now) {
    std::string refresh_plain = crypto::generate_refresh_token();
    db.exec_params(
        "INSERT INTO refresh_tokens (user_id, token_hash, family_id, expires_at, ip_address, "
        "user_agent, created_at) VALUES (?, ?, ?, ?, ?, ?, ?)",
        {std::to_string(user.id),
         crypto::hash_refresh_token(settings.secret_key, refresh_plain), family_id,
         util::format_db(util::add_days(now, settings.refresh_token_expire_days)),
         ip.empty() ? std::optional<std::string>(std::nullopt) : std::optional<std::string>(ip),
         user_agent.substr(0, 255), util::format_db(now)});
    bool pwd_default = uses_default_password(user.username, user.hashed_password, settings);
    bool must_change = user_must_change_password(user.username, user.must_change_password,
                                                  user.hashed_password, settings) ||
                       pwd_default;
    std::string access = crypto::create_access_token(
        settings.secret_key, user.id, settings.access_token_expire_minutes, settings.jwt_issuer,
        settings.jwt_audience, user.username, pwd_default, now);
    Outcome o;
    o.status = 200;
    o.body = {{"access_token", access},
              {"token_type", "bearer"},
              {"expires_in", settings.access_token_expire_minutes * 60},
              {"refresh_token", refresh_plain},
              {"refresh_expires_in", settings.refresh_token_expire_days * 86400},
              {"must_change_password", must_change}};
    return o;
}

bool revoked_within_grace(const std::optional<std::string> &revoked_at, util::TimePoint now,
                          int grace_seconds) {
    if (grace_seconds <= 0 || !revoked_at) return false;
    auto t = util::parse_datetime(*revoked_at);
    if (!t) return false;
    int64_t age = std::llabs(util::to_epoch_seconds(now) - util::to_epoch_seconds(*t));
    // Python uses sub-second precision; our stored strings keep microseconds,
    // so second-granularity abs() is a safe approximation of the same window.
    return age <= grace_seconds;
}

}  // namespace

std::optional<UserRow> find_user_by_username(db::Db &db, const std::string &username) {
    auto row = db.query_one(std::string("SELECT ") + kUserCols + " FROM users WHERE username=?",
                            {username});
    if (!row) return std::nullopt;
    return row_to_user(*row);
}

std::optional<UserRow> find_user_by_id(db::Db &db, int64_t id) {
    auto row = db.query_one(std::string("SELECT ") + kUserCols + " FROM users WHERE id=?",
                            {std::to_string(id)});
    if (!row) return std::nullopt;
    return row_to_user(*row);
}

bool verify_password(const std::string &plain, const std::string &hashed) {
    if (plain.empty() || hashed.empty()) return false;
    if (hashed.rfind("$2", 0) != 0) return false;
    if (plain.size() > 72) return false;
    return crypto::bcrypt_checkpw(plain, hashed);
}

void burn_password_check(const std::string &plain) {
    static std::string dummy_hash;
    static std::once_flag flag;
    std::call_once(flag, [] {
        dummy_hash = crypto::bcrypt_hashpw(
            crypto::generate_refresh_token().substr(0, 22), crypto::bcrypt_gensalt(12));
    });
    (void)crypto::bcrypt_checkpw(plain, dummy_hash);
}

void revoke_family(db::Db &db, const std::string &family_id, util::TimePoint now) {
    db.exec_params(
        "UPDATE refresh_tokens SET revoked_at=? WHERE family_id=? AND revoked_at IS NULL",
        {util::format_db(now), family_id});
}

int revoke_all_for_user(db::Db &db, int64_t user_id, util::TimePoint now) {
    db.exec_params(
        "UPDATE refresh_tokens SET revoked_at=? WHERE user_id=? AND revoked_at IS NULL",
        {util::format_db(now), std::to_string(user_id)});
    return static_cast<int>(db.changes());
}

Outcome login(db::Db &db, const Settings &settings, const std::string &username,
              const std::string &password, const std::string &ip,
              const std::string &user_agent, util::TimePoint now) {
    std::string key = username_key(username);
    purge_stale(db, now);
    if (auto retry = lock_status(db, settings, key, ip, now)) {
        audit::record(db, std::nullopt, "AUTH_LOGIN_BLOCKED", "auth", "",
                      audit::detail({{"username", key}, {"retry_after", std::to_string(*retry)}}),
                      ip);
        return blocked(*retry);
    }
    auto user = find_user_by_username(db, username);
    bool password_ok = false;
    if (!user) {
        burn_password_check(password);
    } else {
        password_ok = verify_password(password, user->hashed_password);
    }
    if (!password_ok) {
        db.exec_params("INSERT INTO login_failures (username, ip_address, created_at) VALUES (?, ?, ?)",
                       {key, ip.empty() ? std::optional<std::string>(std::nullopt)
                                        : std::optional<std::string>(ip),
                        util::format_db(now)});
        audit::record(db, user ? std::optional<int64_t>(user->id) : std::nullopt,
                      "AUTH_LOGIN_FAILED", "auth", "", audit::detail({{"username", key}}), ip);
        return unauthorized("Incorrect username or password");
    }
    if (!user->is_active) {
        audit::record(db, user->id, "AUTH_LOGIN_DISABLED_ACCOUNT", "auth", "",
                      audit::detail({{"username", key}}), ip);
        Outcome o;
        o.status = 403;
        o.body = {{"detail", "User is disabled"}};
        return o;
    }
    if (ip.empty()) {
        db.exec_params("DELETE FROM login_failures WHERE username=? AND ip_address IS NULL", {key});
    } else {
        db.exec_params("DELETE FROM login_failures WHERE username=? AND ip_address=?", {key, ip});
    }
    db.exec_params("UPDATE users SET last_login_at=? WHERE id=?",
                   {util::format_db(now), std::to_string(user->id)});
    Outcome tokens = issue_tokens(db, settings, *user, uuid_hex(), ip, user_agent, now);
    audit::record(db, user->id, "AUTH_LOGIN_SUCCESS", "auth", "",
                  audit::detail({{"username", user->username}}), ip);
    return tokens;
}

Outcome refresh(db::Db &db, const Settings &settings, const std::string &refresh_token,
                const std::string &ip, util::TimePoint now) {
    std::string hash = crypto::hash_refresh_token(settings.secret_key, refresh_token);
    auto row = db.query_one(
        "SELECT id, user_id, family_id, expires_at, revoked_at FROM refresh_tokens "
        "WHERE token_hash=?",
        {hash});
    auto invalid = [] {
        Outcome o = unauthorized("Invalid refresh token");
        o.www_authenticate = true;
        return o;
    };
    if (!row) {
        audit::record(db, std::nullopt, "AUTH_REFRESH_INVALID", "auth", "", "{}", ip);
        return invalid();
    }
    int64_t token_id = std::stoll(*(*row)[0]);
    int64_t user_id = std::stoll(*(*row)[1]);
    std::string family_id = (*row)[2].value_or("");
    std::optional<std::string> expires_at = (*row)[3];
    std::optional<std::string> revoked_at = (*row)[4];

    if (revoked_at.has_value()) {
        revoke_family(db, family_id, now);
        audit::record(db, user_id, "AUTH_REFRESH_REUSE_DETECTED", "auth", "",
                      audit::detail({{"family", family_id}}), ip);
        return invalid();
    }
    if (expires_at) {
        auto exp = util::parse_datetime(*expires_at);
        if (!exp || *exp <= now) {
            audit::record(db, user_id, "AUTH_REFRESH_EXPIRED", "auth", "", "{}", ip);
            return invalid();
        }
    }
    db.exec_params(
        "UPDATE refresh_tokens SET revoked_at=? WHERE id=? AND revoked_at IS NULL",
        {util::format_db(now), std::to_string(token_id)});
    if (db.changes() == 0) {
        // Lost the race: re-read the row and apply the grace window.
        auto fresh = db.query_one(
            "SELECT revoked_at FROM refresh_tokens WHERE id=?", {std::to_string(token_id)});
        std::optional<std::string> fresh_revoked;
        if (fresh && !fresh->empty()) fresh_revoked = (*fresh)[0];
        if (!revoked_within_grace(fresh_revoked, now, settings.refresh_grace_seconds)) {
            revoke_family(db, family_id, now);
            audit::record(db, user_id, "AUTH_REFRESH_REUSE_DETECTED", "auth", "",
                          audit::detail({{"family", family_id}, {"reason", "concurrent"}}), ip);
            return invalid();
        }
        audit::record(db, user_id, "AUTH_REFRESH_CONCURRENT_GRACE", "auth", "",
                      audit::detail({{"family", family_id}}), ip);
    }
    auto user = find_user_by_id(db, user_id);
    if (!user || !user->is_active) {
        revoke_family(db, family_id, now);
        audit::record(db, user_id, "AUTH_REFRESH_DENIED_INACTIVE", "auth", "", "{}", ip);
        return invalid();
    }
    Outcome tokens = issue_tokens(db, settings, *user, family_id, ip, "", now);
    audit::record(db, user->id, "AUTH_REFRESH", "auth", "", "{}", ip);
    return tokens;
}

Outcome logout(db::Db &db, const Settings &settings,
               const std::optional<std::string> &refresh_token,
               const std::optional<UserRow> &user, const std::string &ip, util::TimePoint now) {
    std::optional<int64_t> user_id;
    int revoked = 0;
    if (refresh_token && !refresh_token->empty()) {
        std::string hash = crypto::hash_refresh_token(settings.secret_key, *refresh_token);
        auto row = db.query_one("SELECT user_id, family_id FROM refresh_tokens WHERE token_hash=?",
                                {hash});
        if (row && row->size() >= 2 && (*row)[0] && (*row)[1]) {
            user_id = std::stoll(*(*row)[0]);
            revoke_family(db, *(*row)[1], now);
            revoked = 1;
        }
    } else if (user) {
        user_id = user->id;
        revoked = revoke_all_for_user(db, user->id, now);
    } else {
        return unauthorized("Not authenticated");
    }
    audit::record(db, user_id, "AUTH_LOGOUT", "auth", "",
                  audit::detail({{"sessions_revoked", std::to_string(revoked)}}), ip);
    Outcome o;
    o.status = 204;
    return o;
}

Outcome change_password(db::Db &db, const Settings &settings, const UserRow &user,
                        const std::string &current_password, const std::string &new_password,
                        const std::string &ip, const std::string &user_agent, util::TimePoint now) {
    std::string key = username_key(user.username);
    if (auto retry = lock_status(db, settings, key, ip, now)) {
        return blocked(*retry);
    }
    if (!verify_password(current_password, user.hashed_password)) {
        db.exec_params("INSERT INTO login_failures (username, ip_address, created_at) VALUES (?, ?, ?)",
                       {key, ip.empty() ? std::optional<std::string>(std::nullopt)
                                        : std::optional<std::string>(ip),
                        util::format_db(now)});
        audit::record(db, user.id, "AUTH_PASSWORD_CHANGE_FAILED", "auth", "", "{}", ip);
        Outcome o;
        o.status = 400;
        o.body = {{"detail", "Current password is incorrect"}};
        return o;
    }
    std::string err;
    if (!validate_password_strength(new_password, user.username, &err)) {
        Outcome o;
        o.status = 422;
        o.body = {{"detail", err}};
        return o;
    }
    if (verify_password(new_password, user.hashed_password)) {
        Outcome o;
        o.status = 422;
        o.body = {{"detail", "New password must differ from the current one"}};
        return o;
    }
    std::string hash = crypto::bcrypt_hashpw(new_password, crypto::bcrypt_gensalt(12));
    db.exec_params("UPDATE users SET hashed_password=?, must_change_password=0 WHERE id=?",
                   {hash, std::to_string(user.id)});
    revoke_all_for_user(db, user.id, now);
    UserRow updated = user;
    updated.hashed_password = hash;
    updated.must_change_password = false;
    Outcome tokens = issue_tokens(db, settings, updated, uuid_hex(), ip, user_agent, now);
    audit::record(db, user.id, "AUTH_PASSWORD_CHANGE", "users", std::to_string(user.id), "{}", ip);
    return tokens;
}

std::optional<Authenticated> authenticate(db::Db &db, const Settings &settings,
                                          const std::string &bearer_token, util::TimePoint now) {
    if (bearer_token.empty()) return std::nullopt;
    auto claims = crypto::decode_access_token(bearer_token, settings.secret_key,
                                              settings.jwt_issuer, settings.jwt_audience, now);
    if (!claims) return std::nullopt;
    int64_t uid = 0;
    try {
        uid = std::stoll(claims->sub);
    } catch (...) {
        return std::nullopt;
    }
    auto user = find_user_by_id(db, uid);
    if (!user || !user->is_active) return std::nullopt;
    Authenticated a;
    a.user = *user;
    a.pwd_default = claims->pwd_default;
    return a;
}

bool has_permission(db::Db &db, const UserRow &user, const std::string &code) {
    if (user.is_superuser) return true;
    auto row = db.query_one(
        "SELECT p.id FROM permissions p "
        "JOIN role_permissions rp ON rp.permission_id = p.id "
        "JOIN user_roles ur ON ur.role_id = rp.role_id "
        "WHERE ur.user_id = ? AND p.code = ?",
        {std::to_string(user.id), code});
    return row.has_value();
}

std::vector<std::string> role_codes_for(db::Db &db, int64_t user_id) {
    std::vector<std::string> out;
    auto rows = db.query(
        "SELECT r.code FROM user_roles ur JOIN roles r ON r.id = ur.role_id "
        "WHERE ur.user_id = ? ORDER BY r.code",
        {std::to_string(user_id)});
    for (const auto &r : rows) {
        if (!r.empty() && r[0]) out.push_back(*r[0]);
    }
    return out;
}

std::optional<std::vector<std::string>> allowed_pages(db::Db &db, const UserRow &user) {
    if (user.is_superuser) return std::nullopt;
    auto any_role = db.query_scalar("SELECT role_id FROM user_roles WHERE user_id=? LIMIT 1",
                                    {std::to_string(user.id)});
    if (!any_role) return std::nullopt;
    static const char *kPageIds[] = {"dash", "dev", "comm", "alarm", "data", "danal",
                                     "ai",   "know", "tpl", "maint", "asset", "lab", "ext"};
    std::set<std::string> allowed;
    auto rows = db.query(
        "SELECT p.code FROM permissions p "
        "JOIN role_permissions rp ON rp.permission_id = p.id "
        "JOIN user_roles ur ON ur.role_id = rp.role_id "
        "WHERE ur.user_id = ? AND p.code LIKE 'page.%'",
        {std::to_string(user.id)});
    for (const auto &r : rows) {
        if (!r.empty() && r[0]) allowed.insert(r[0]->substr(5));
    }
    std::vector<std::string> out;
    for (const char *p : kPageIds) {
        if (allowed.count(p)) out.push_back(p);
    }
    return out;
}

std::vector<std::string> permission_codes_for(db::Db &db, const UserRow &user) {
    if (user.is_superuser) return {"*"};
    std::set<std::string> codes;
    auto rows = db.query(
        "SELECT p.code FROM permissions p "
        "JOIN role_permissions rp ON rp.permission_id = p.id "
        "JOIN user_roles ur ON ur.role_id = rp.role_id "
        "WHERE ur.user_id = ?",
        {std::to_string(user.id)});
    for (const auto &r : rows) {
        if (!r.empty() && r[0]) codes.insert(*r[0]);
    }
    return std::vector<std::string>(codes.begin(), codes.end());
}

std::string permission_label(db::Db &db, const UserRow &user) {
    if (user.is_superuser) return "超级管理员（全部权限）";
    auto rows = db.query(
        "SELECT r.name FROM roles r JOIN user_roles ur ON ur.role_id = r.id "
        "WHERE ur.user_id = ? ORDER BY r.code",
        {std::to_string(user.id)});
    std::vector<std::string> names;
    for (const auto &r : rows) {
        if (!r.empty() && r[0]) names.push_back(*r[0]);
    }
    if (names.empty()) return "未分配角色";
    std::string out;
    for (size_t i = 0; i < names.size(); ++i) {
        if (i) out += "、";
        out += names[i];
    }
    return out;
}

nlohmann::json user_out(db::Db &db, const Settings &settings, const UserRow &user,
                        bool pwd_default_from_token) {
    nlohmann::json j;
    j["id"] = user.id;
    j["username"] = user.username;
    j["full_name"] = user.full_name.empty() ? nullptr : nlohmann::json(user.full_name);
    j["email"] = user.email.empty() ? nullptr : nlohmann::json(user.email);
    j["is_active"] = user.is_active;
    j["is_superuser"] = user.is_superuser;
    j["last_login_at"] = nullptr;
    if (user.last_login_at) {
        auto t = util::parse_datetime(*user.last_login_at);
        j["last_login_at"] = t ? util::format_iso(*t) : nullptr;
    }
    j["created_at"] = nullptr;
    if (user.created_at) {
        auto t = util::parse_datetime(*user.created_at);
        j["created_at"] = t ? util::format_iso(*t) : nullptr;
    }
    bool must_change = user_must_change_password(user.username, user.must_change_password,
                                                  user.hashed_password, settings) ||
                       pwd_default_from_token;
    j["must_change_password"] = must_change;
    j["roles"] = role_codes_for(db, user.id);
    auto pages = allowed_pages(db, user);
    j["pages"] = pages ? nlohmann::json(*pages) : nlohmann::json(nullptr);
    j["permission"] = permission_label(db, user);
    j["permissions"] = permission_codes_for(db, user);
    return j;
}

bool password_change_required(const Settings &settings, const UserRow &user,
                              bool pwd_default_from_token, const std::string &path) {
    bool must = user_must_change_password(user.username, user.must_change_password,
                                          user.hashed_password, settings) ||
                pwd_default_from_token;
    if (!must) return false;
    // _PWCHANGE_ALLOWED (after stripping the /api/v1 prefix). Non-API paths
    // are always allowed (Python _is_pwchange_allowed returns True there).
    if (path.rfind("/api/", 0) != 0) return false;
    static const char *kAllowed[] = {"/auth/me", "/auth/change-password", "/auth/logout",
                                     "/auth/refresh", "/auth/login", "/auth/ui-state"};
    std::string tail = path.substr(5);  // after "/api/"
    size_t slash = tail.find('/');
    tail = (slash == std::string::npos) ? "/" : "/" + tail.substr(slash + 1);
    while (!tail.empty() && tail.back() == '/' && tail.size() > 1) tail.pop_back();
    for (const char *a : kAllowed) {
        if (tail == a) return false;
    }
    return true;
}

}  // namespace aims::auth
