// SystemController — see system_controller.h.
#include "controllers/system_controller.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <regex>
#include <set>

#ifdef _WIN32
// Winsock2 provides the socket APIs (inet_pton/getaddrinfo/socket/...);
// the POSIX headers do not exist on MSVC (C1083). winsock2.h comes before
// windows.h (see Microsoft's documented include order). sys/stat.h and
// sys/types.h exist in the MSVC CRT and are kept.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <io.h>
#include <sys/stat.h>
#include <sys/types.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <unistd.h>
#endif

#include <cstring>

#include "audit.h"
#include "auth_service.h"
#include "controllers/stage4_common.h"
#include "crypto_bcrypt.h"
#include "metrics.h"
#include "settings_registry.h"
#include "ssrf_guard.h"

namespace aims::http {
namespace {

// --- row JSON -------------------------------------------------------------
nlohmann::json user_json(db::Db &db, const db::Row &u,
                         std::optional<std::vector<std::string>> roles = std::nullopt) {
    int64_t id = sql::cell_int(u, 0).value_or(0);
    std::vector<std::string> rcodes;
    if (roles) {
        rcodes = *roles;
    } else {
        for (const auto &r : db.query(
                 "SELECT r.code FROM user_roles ur JOIN roles r ON r.id = ur.role_id "
                 "WHERE ur.user_id = ? ORDER BY r.code",
                 {std::to_string(id)}))
            rcodes.push_back(sql::cell_str(r, 0).value_or(""));
    }
    nlohmann::json out;
    out["id"] = id;
    out["username"] = sql::cell_str(u, 1).value_or("");
    out["full_name"] = j_str(sql::cell_str(u, 3));
    out["email"] = j_str(sql::cell_str(u, 4));
    out["is_active"] = sql::cell_bool(u, 5);
    out["is_superuser"] = sql::cell_bool(u, 6);
    out["last_login_at"] = j_iso(sql::cell_str(u, 8));
    out["created_at"] = j_iso(sql::cell_str(u, 9));
    out["must_change_password"] = sql::cell_bool(u, 7);
    out["roles"] = rcodes;
    out["pages"] = nullptr;
    out["permission"] = nullptr;
    // UserOut.permissions defaults to [] and is only computed for
    // /auth/me; every other user endpoint returns an empty list.
    out["permissions"] = nlohmann::json::array();
    return out;
}

nlohmann::json role_json(const db::Row &r) {
    nlohmann::json out;
    out["id"] = sql::cell_int(r, 0).value_or(0);
    out["code"] = sql::cell_str(r, 1).value_or("");
    out["name"] = sql::cell_str(r, 2).value_or("");
    out["description"] = j_str(sql::cell_str(r, 3));
    return out;
}

nlohmann::json setting_json(const db::Row &r) {
    nlohmann::json out;
    out["id"] = sql::cell_int(r, 0).value_or(0);
    out["key"] = sql::cell_str(r, 1).value_or("");
    out["value"] = j_str(sql::cell_str(r, 2));
    out["description"] = j_str(sql::cell_str(r, 3));
    out["updated_at"] = j_iso(sql::cell_str(r, 4));
    return out;
}

nlohmann::json audit_json(const db::Row &r) {
    nlohmann::json out;
    out["id"] = sql::cell_int(r, 0).value_or(0);
    out["user_id"] = sql::cell_json_int(r, 1);
    out["action"] = sql::cell_str(r, 2).value_or("");
    out["entity"] = j_str(sql::cell_str(r, 3));
    out["entity_id"] = j_str(sql::cell_str(r, 4));
    auto detail = sql::cell_str(r, 5);
    if (detail && !detail->empty()) {
        try {
            out["detail"] = nlohmann::json::parse(*detail);
        } catch (...) {
            out["detail"] = *detail;
        }
    } else {
        out["detail"] = nullptr;
    }
    out["ip_address"] = j_str(sql::cell_str(r, 6));
    out["created_at"] = j_iso(sql::cell_str(r, 7));
    return out;
}

std::optional<auth::Authenticated> require_superuser(const drogon::HttpRequestPtr &req,
                                                     drogon::HttpResponsePtr &err) {
    auto authed = require_user(req, err);
    if (!authed) return std::nullopt;
    if (!authed->user.is_superuser) {
        err = error_response(403, "Superuser required");
        return std::nullopt;
    }
    return authed;
}

constexpr const char *kUserCols =
    "id, username, hashed_password, full_name, email, is_active, is_superuser, "
    "must_change_password, last_login_at, created_at";

std::optional<db::Row> load_user(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kUserCols + " FROM users WHERE id = ?",
                        {std::to_string(id)});
}

// --- password strength (mirrors app/core/security.py) ----------------------
std::string password_strength_error(const std::string &pw,
                                    const std::optional<std::string> &username) {
    static const std::set<std::string> kCommon = {
        "password", "password1", "password123", "123456789012", "qwertyuiop12",
        "admin", "admin123", "administrator", "letmein", "welcome", "iloveyou",
        "changeme", "change-me", "aims", "aims123", "sys123", "op123", "maint123",
        "passw0rd", "p@ssw0rd", "1q2w3e4r5t6y", "abc123456789",
    };
    if (pw.empty()) return "Password is required";
    if (pw.size() > 72) return "Password must be at most 72 bytes";
    if (sql::char_count(pw) < 12) return "Password must be at least 12 characters";
    std::string low = sql::lower_ascii(pw);
    std::string letters;
    for (char c : low)
        if ((c >= 'a' && c <= 'z') || static_cast<unsigned char>(c) >= 0x80)
            letters += c;
    if (kCommon.count(low) || kCommon.count(letters)) return "Password is too common";
    if (username && username->size() >= 3) {
        std::string un = sql::lower_ascii(*username);
        if (low.find(un) != std::string::npos)
            return "Password must not contain the username";
    }
    std::set<char> uniq(pw.begin(), pw.end());
    if (uniq.size() < 6) return "Password is too repetitive";
    int classes = 0;
    bool has_lower = false, has_upper = false, has_digit = false, has_symbol = false;
    for (char c : pw) {
        if (c >= 'a' && c <= 'z') has_lower = true;
        else if (c >= 'A' && c <= 'Z') has_upper = true;
        else if (c >= '0' && c <= '9') has_digit = true;
        else has_symbol = true;
    }
    classes = (has_lower ? 1 : 0) + (has_upper ? 1 : 0) + (has_digit ? 1 : 0) +
              (has_symbol ? 1 : 0);
    if (classes < 3)
        return "Password must mix at least 3 of: lowercase, uppercase, digits, symbols";
    return "";
}

void check_password_strength(const nlohmann::json &body, const std::string &field,
                             const std::optional<std::string> &username,
                             nlohmann::json &problems, bool &ok) {
    if (!body.contains(field) || body[field].is_null() ||
        !body[field].is_string())
        return;
    std::string err = password_strength_error(body[field].get<std::string>(), username);
    if (!err.empty()) {
        val::add_problem(problems, "value_error", val::loc("body", field),
                         "Value error, " + err, body[field]);
        ok = false;
    }
}

bool pattern_problem(const nlohmann::json &body, const std::string &field,
                     const std::string &pattern, const std::string &value,
                     nlohmann::json &problems) {
    try {
        if (!std::regex_match(value, std::regex(pattern))) {
            val::add_problem(problems, "string_pattern_mismatch", val::loc("body", field),
                             "String should match pattern '" + pattern + "'", body[field]);
            return false;
        }
    } catch (...) {
    }
    return true;
}

// Parse a JSON array of strings (Pydantic list[str]); on failure add a
// problem and return false.
bool req_string_list(const nlohmann::json &body, const std::string &field,
                     std::vector<std::string> &out, nlohmann::json &problems,
                     bool required = true, size_t max_len = 0) {
    if (!body.contains(field)) {
        if (required) {
            val::missing(problems, "body", field, body);
            return false;
        }
        out.clear();
        return true;
    }
    if (!body[field].is_array()) {
        val::add_problem(problems, "list_type", val::loc("body", field),
                         "Input should be a valid list", body[field]);
        return false;
    }
    if (max_len && body[field].size() > max_len) {
        val::add_problem(problems, "too_long", val::loc("body", field),
                         "List should have at most " + std::to_string(max_len) + " items",
                         body[field], nlohmann::json{{"max_length", max_len}});
        return false;
    }
    out.clear();
    for (size_t i = 0; i < body[field].size(); ++i) {
        if (!body[field][i].is_string()) {
            val::add_problem(problems, "string_type",
                             nlohmann::json::array({"body", field, static_cast<int>(i)}),
                             "Input should be a valid string", body[field][i]);
            return false;
        }
        out.push_back(body[field][i].get<std::string>());
    }
    return true;
}

// roles_by_code: dedupe preserving order, strip blanks; unknown -> 422.
bool roles_by_code(db::Db &db, const std::vector<std::string> &codes,
                   std::vector<db::Row> &out, std::string &missing_err) {
    std::vector<std::string> uniq;
    for (auto c : codes) {
        c = sql::trim_ascii(c);
        if (c.empty()) continue;
        if (std::find(uniq.begin(), uniq.end(), c) == uniq.end()) uniq.push_back(c);
    }
    out.clear();
    std::vector<std::string> missing;
    for (const auto &c : uniq) {
        auto row = db.query_one("SELECT id, code, name, description FROM roles WHERE code = ?",
                                {c});
        if (row) out.push_back(*row);
        else missing.push_back(c);
    }
    if (!missing.empty()) {
        std::sort(missing.begin(), missing.end());
        std::string s;
        for (size_t i = 0; i < missing.size(); ++i) {
            if (i) s += ", ";
            s += missing[i];
        }
        missing_err = "Unknown role: " + s;
        return false;
    }
    return true;
}

void replace_user_roles(db::Db &db, int64_t user_id, const std::vector<db::Row> &roles) {
    db.exec_params("DELETE FROM user_roles WHERE user_id = ?", {std::to_string(user_id)});
    for (const auto &r : roles)
        db.exec_params("INSERT INTO user_roles (user_id, role_id) VALUES (?,?)",
                       {std::to_string(user_id),
                        std::to_string(sql::cell_int(r, 0).value_or(0))});
}

// --- settings registry helpers (mirror app/services/settings_registry.py) ---
// Python repr() of a JSON value (single quotes for strings).
std::string py_repr(const nlohmann::json &v) {
    if (v.is_string()) {
        std::string s = v.get<std::string>();
        std::string out = "'";
        for (char c : s) {
            if (c == '\'') out += "\\'";
            else if (c == '\\') out += "\\\\";
            else out += c;
        }
        return out + "'";
    }
    if (v.is_boolean()) return v.get<bool>() ? "True" : "False";
    if (v.is_null()) return "None";
    return v.dump();
}

// Returns {normalized_string, error_message}. Empty error = ok.
std::pair<std::optional<std::string>, std::string>
normalize_setting(const settings::SettingDef &def, const nlohmann::json &value) {
    auto fail = [&](const std::string &msg) {
        return std::make_pair(std::optional<std::string>{}, msg);
    };
    if (value.is_null() || (value.is_string() && sql::trim_ascii(value.get<std::string>()).empty()))
        return fail(def.key + " 为空");
    if (def.type == "int") {
        if (value.is_boolean()) return fail(def.key + " 不是合法的 int 值：" + py_repr(value));
        int64_t v = 0;
        if (value.is_number_integer() || value.is_number_unsigned()) {
            v = value.get<int64_t>();
        } else if (value.is_number_float()) {
            double d = value.get<double>();
            if (d != std::floor(d))
                return fail(def.key + " 不是合法的 int 值：" + py_repr(value));
            v = static_cast<int64_t>(d);
        } else if (value.is_string()) {
            std::string s = sql::trim_ascii(value.get<std::string>());
            try {
                size_t used = 0;
                long long n = std::stoll(s, &used);
                if (used != s.size())
                    return fail(def.key + " 不是合法的 int 值：" + py_repr(value));
                v = n;
            } catch (...) {
                return fail(def.key + " 不是合法的 int 值：" + py_repr(value));
            }
        } else {
            return fail(def.key + " 不是合法的 int 值：" + py_repr(value));
        }
        if (def.min_v && v < *def.min_v)
            return fail(def.key + " 不能小于 " + sql::fmt_g(static_cast<double>(*def.min_v)) +
                        "（收到 " + sql::fmt_g(static_cast<double>(v)) + "）");
        if (def.max_v && v > *def.max_v)
            return fail(def.key + " 不能大于 " + sql::fmt_g(static_cast<double>(*def.max_v)) +
                        "（收到 " + sql::fmt_g(static_cast<double>(v)) + "）");
        return {std::to_string(v), ""};
    }
    // str / choice
    std::string s;
    if (value.is_string()) {
        s = value.get<std::string>();
    } else if (value.is_boolean()) {
        s = value.get<bool>() ? "True" : "False";
    } else if (value.is_number_integer() || value.is_number_unsigned()) {
        s = std::to_string(value.get<int64_t>());
    } else if (value.is_number_float()) {
        double d = value.get<double>();
        s = d == std::floor(d) ? std::to_string(static_cast<int64_t>(d)) + ".0"
                               : sql::fmt_double(d);
    } else {
        s = value.dump();
    }
    if (def.choices) {
        bool found = false;
        for (const auto &c : *def.choices)
            if (c == s) found = true;
        if (!found) {
            std::string opts;
            for (size_t i = 0; i < def.choices->size(); ++i) {
                if (i) opts += " / ";
                opts += (*def.choices)[i];
            }
            return fail(def.key + " 只能是以下之一：" + opts + "（收到 '" + s + "'）");
        }
    }
    return {s, ""};
}

// effective() for one def + stored string; also reports stored_invalid.
std::pair<nlohmann::json, bool> effective_setting(const settings::SettingDef &def,
                                                 const std::optional<std::string> &stored) {
    if (!stored || sql::trim_ascii(*stored).empty()) return {def.def, false};
    auto [norm, err] = normalize_setting(def, nlohmann::json(*stored));
    if (!err.empty()) return {def.def, true};
    if (def.type == "int") {
        try {
            return {std::stoll(*norm), false};
        } catch (...) {
            return {def.def, true};
        }
    }
    return {*norm, false};
}

// validate_many mirror: returns {ok normalized strings, errors, ignored}.
void validate_many_settings(const nlohmann::json &values,
                            std::map<std::string, std::string> &ok,
                            std::map<std::string, std::string> &errors,
                            std::vector<std::string> &ignored) {
    ok.clear();
    errors.clear();
    ignored.clear();
    if (!values.is_object()) return;
    for (auto it = values.begin(); it != values.end(); ++it) {
        const settings::SettingDef *def = settings::find_def(it.key());
        if (!def) {
            ignored.push_back(it.key());
            continue;
        }
        auto [norm, err] = normalize_setting(*def, it.value());
        if (!err.empty()) errors[it.key()] = err;
        else ok[it.key()] = *norm;
    }
}

nlohmann::json adv_snapshot(db::Db &db) {
    std::map<std::string, db::Row> rows;
    for (const auto &r : db.query(
             "SELECT id, \"key\", value, description, updated_at FROM system_settings",
             {})) {
        auto k = sql::cell_str(r, 1);
        if (k) rows[*k] = r;
    }
    nlohmann::json items = nlohmann::json::array();
    for (const auto &def : settings::registry()) {
        auto it = rows.find(def.key);
        std::optional<std::string> stored;
        std::optional<std::string> updated_at;
        if (it != rows.end()) {
            stored = sql::cell_str(it->second, 2);
            updated_at = sql::cell_str(it->second, 4);
        }
        auto [eff, invalid] = effective_setting(def, stored);
        nlohmann::json item;
        item["key"] = def.key;
        item["group"] = def.group;
        item["label"] = def.label;
        item["label_en"] = def.label_en;
        // Python SettingDef.type is "str" for mirror_mode (choices are a
        // str-type whitelist); "choice" is C++-internal validation only.
        item["type"] = def.type == "choice" ? "str" : def.type;
        item["default"] = def.def;
        item["min"] = def.min_v ? nlohmann::json(*def.min_v) : nlohmann::json(nullptr);
        item["max"] = def.max_v ? nlohmann::json(*def.max_v) : nlohmann::json(nullptr);
        item["unit"] = def.unit;
        item["help"] = def.help;
        item["consumer"] = def.consumer;
        item["restart_required"] = def.restart_required;
        item["stored"] = stored ? nlohmann::json(*stored) : nlohmann::json(nullptr);
        item["effective"] = eff;
        item["is_default"] = it == rows.end() || !stored || stored->empty();
        item["stored_invalid"] = invalid;
        item["updated_at"] = updated_at ? j_iso(updated_at) : nlohmann::json(nullptr);
        items.push_back(item);
    }
    nlohmann::json groups = nlohmann::json::array();
    for (const auto &g : settings::groups()) {
        nlohmann::json gi;
        gi["id"] = g.key;
        gi["label"] = g.label;
        gi["label_en"] = g.label_en;
        groups.push_back(gi);
    }
    nlohmann::json out;
    out["groups"] = groups;
    out["items"] = items;
    return out;
}

// adv_apply mirror; returns {status, json} — status 422 on errors.
std::pair<int, nlohmann::json> adv_apply(db::Db &db,
                                         const nlohmann::json &values,
                                         int64_t actor_id, const std::string &ip,
                                         const std::string &action) {
    std::map<std::string, std::string> ok, errors;
    std::vector<std::string> ignored;
    validate_many_settings(values, ok, errors, ignored);
    if (!errors.empty()) {
        nlohmann::json detail;
        detail["message"] = "存在不合法的设置值，整批未保存";
        detail["errors"] = errors;
        return {422, nlohmann::json{{"detail", detail}}};
    }
    std::map<std::string, db::Row> existing;
    for (const auto &r : db.query(
             "SELECT id, \"key\", value, description, updated_at FROM system_settings",
             {})) {
        auto k = sql::cell_str(r, 1);
        if (k) existing[*k] = r;
    }
    std::map<std::string, nlohmann::json> changes;
    auto now = util::format_db(util::now_utc());
    for (const auto &[k, v] : ok) {
        auto it = existing.find(k);
        std::optional<std::string> old;
        if (it != existing.end()) old = sql::cell_str(it->second, 2);
        if (old && *old == v) continue;
        if (it == existing.end()) {
            const settings::SettingDef *def = settings::find_def(k);
            db.exec_params(
                "INSERT INTO system_settings (\"key\", value, description, updated_at) "
                "VALUES (?,?,?,?)",
                {k, v, def ? def->label : "", now});
        } else {
            db.exec_params(
                "UPDATE system_settings SET value = ?, updated_at = ? WHERE \"key\" = ?",
                {v, now, k});
        }
        nlohmann::json ch;
        ch["old"] = old ? nlohmann::json(*old) : nlohmann::json(nullptr);
        ch["new"] = v;
        changes[k] = ch;
    }
    if (!changes.empty()) {
        std::string ids;
        for (const auto &[k, _] : changes) {
            if (!ids.empty()) ids += ",";
            ids += k;
        }
        if (ids.size() > 50) ids = ids.substr(0, 50);
        nlohmann::json detail;
        detail["changes"] = changes;
        audit::record(db, actor_id, action, "system_settings", ids, detail.dump(), ip);
    }
    db.commit();
    nlohmann::json out;
    std::vector<std::string> changed, unchanged;
    for (const auto &[k, _] : ok) {
        if (changes.count(k)) changed.push_back(k);
        else unchanged.push_back(k);
    }
    std::sort(changed.begin(), changed.end());
    std::sort(unchanged.begin(), unchanged.end());
    std::sort(ignored.begin(), ignored.end());
    out["changed"] = changed;
    out["unchanged"] = unchanged;
    out["ignored"] = ignored;
    auto snap = adv_snapshot(db);
    out["groups"] = snap["groups"];
    out["items"] = snap["items"];
    return {200, out};
}

}  // namespace

void SystemController::readModules(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_user(req, err)) return callback(err);
    // DISABLED_MODULES from process env or aims.env (mirrors modules.disabled()).
    std::string raw;
    const char *env = std::getenv("DISABLED_MODULES");
    if (env) raw = env;
    if (raw.empty()) {
        const char *ef = std::getenv("AIMS_ENV_FILE");
        if (ef && *ef) {
            auto file = parse_env_file(ef);
            auto it = file.find("DISABLED_MODULES");
            if (it != file.end()) raw = it->second;
        }
    }
    static const std::map<std::string, std::vector<std::string>> kModules = {
        {"ai", {"ai", "know"}},
        {"templates", {"tpl"}},
        {"lab", {"lab"}},
        {"external", {"ext"}},
    };
    std::set<std::string> disabled;
    std::set<std::string> hidden;
    std::string cur;
    for (char c : raw + ",") {
        if (c == ',') {
            std::string n = sql::trim_ascii(cur);
            for (char &ch : n) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (!n.empty() && kModules.count(n)) {
                disabled.insert(n);
                for (const auto &p : kModules.at(n)) hidden.insert(p);
            }
            cur.clear();
        } else {
            cur += c;
        }
    }
    nlohmann::json out;
    out["disabled"] = std::vector<std::string>(disabled.begin(), disabled.end());
    out["hidden_pages"] = std::vector<std::string>(hidden.begin(), hidden.end());
    callback(json_response(200, out));
}

void SystemController::listUsers(const drogon::HttpRequestPtr &req,
                                 std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_superuser(req, err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    nlohmann::json out = nlohmann::json::array();
    for (const auto &u : ctx.db->query(
             std::string("SELECT ") + kUserCols +
                 " FROM users ORDER BY id LIMIT ? OFFSET ?",
             {std::to_string(limit), std::to_string(skip)}))
        out.push_back(user_json(*ctx.db, u));
    callback(json_response(200, out));
}

void SystemController::createUser(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::string username, password;
        std::optional<std::string> full_name, email;
        bool is_superuser = false;
        std::vector<std::string> roles;
        bool ok = require_string(*body, "username", 3, 50, username, problems);
        if (ok) ok = pattern_problem(*body, "username", "^[A-Za-z0-9_.@-]+$", username, problems);
        ok = require_string(*body, "password", 1, 256, password, problems) && ok;
        ok = val::opt_string(*body, "full_name", 100, full_name, problems) && ok;
        ok = val::opt_string(*body, "email", 150, email, problems) && ok;
        ok = val::def_bool(*body, "is_superuser", false, is_superuser, problems) && ok;
        ok = req_string_list(*body, "roles", roles, problems, false) && ok;
        if (body->contains("password"))
            check_password_strength(*body, "password", username, problems, ok);
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        if (count_where(*ctx.db, "SELECT COUNT(*) FROM users WHERE username = ?",
                        {username}) > 0)
            return error_response(409, "username already exists");
        std::vector<db::Row> role_rows;
        std::string missing_err;
        if (!roles_by_code(*ctx.db, roles, role_rows, missing_err))
            return error_response(422, missing_err);
        std::string hashed = crypto::bcrypt_hashpw(password, crypto::bcrypt_gensalt(12));
        auto now = util::format_db(util::now_utc());
        ctx.db->exec_params(
            "INSERT INTO users (username, hashed_password, full_name, email, is_active, "
            "is_superuser, must_change_password, created_at) VALUES (?,?,?,?,1,?,1,?)",
            {username, hashed, full_name, email, is_superuser ? "1" : "0", now});
        int64_t new_id = ctx.db->last_insert_rowid();
        replace_user_roles(*ctx.db, new_id, role_rows);
        std::vector<std::string> codes;
        for (const auto &r : role_rows) codes.push_back(sql::cell_str(r, 1).value_or(""));
        nlohmann::json detail;
        detail["username"] = username;
        detail["is_superuser"] = is_superuser;
        detail["roles"] = codes;
        audit::record(*ctx.db, actor->user.id, "USER_CREATE", "users",
                      std::to_string(new_id), detail.dump(), client_ip(req));
        ctx.db->commit();
        auto row = load_user(*ctx.db, new_id);
        if (!row) return error_response(500, "Failed to create user");
        return json_response(201, user_json(*ctx.db, *row, codes));
    });
}

void SystemController::updateUser(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                  const std::string &user_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(user_id, id, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::optional<std::optional<std::string>> full_name, email, password;
        std::optional<std::optional<bool>> is_active;
        bool ok = patch_opt_string(*body, "full_name", full_name, problems);
        ok = patch_opt_string(*body, "email", email, problems) && ok;
        ok = patch_opt_bool(*body, "is_active", is_active, problems) && ok;
        ok = patch_opt_string(*body, "password", password, problems) && ok;
        // max lengths on the PATCH fields
        auto check_len = [&](const std::optional<std::optional<std::string>> &v,
                             const std::string &field, size_t max) {
            if (v && *v && sql::char_count(**v) > max) {
                val::add_problem(problems, "string_too_long", val::loc("body", field),
                                 "String should have at most " + std::to_string(max) +
                                     " characters",
                                 body->at(field), nlohmann::json{{"max_length", max}});
                ok = false;
            }
        };
        check_len(full_name, "full_name", 100);
        check_len(email, "email", 150);
        check_len(password, "password", 256);
        if (password && *password && !(*password)->empty())
            check_password_strength(*body, "password", std::nullopt, problems, ok);
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto user = load_user(*ctx.db, id);
        if (!user) return error_response(404, "User not found");
        bool password_reset = password && *password && !(*password)->empty();
        std::vector<std::string> fields;
        std::vector<std::pair<std::string, std::optional<std::string>>> sets;
        if (full_name) {
            sets.emplace_back("full_name", *full_name);
            fields.push_back("full_name");
        }
        if (email) {
            sets.emplace_back("email", *email);
            fields.push_back("email");
        }
        if (is_active) {
            sets.emplace_back("is_active", **is_active ? "1" : "0");
            fields.push_back("is_active");
        }
        if (password_reset) {
            sets.emplace_back("hashed_password",
                              crypto::bcrypt_hashpw(**password, crypto::bcrypt_gensalt(12)));
            // NOTE: Python's audit fields = sorted(data keys minus hashed_password);
            // "password" itself is popped from data, so it never appears here.
            if (actor->user.id != id) {
                sets.emplace_back("must_change_password", "1");
            }
        }
        if (!sets.empty()) {
            std::string sql = "UPDATE users SET ";
            db::Params params;
            for (size_t i = 0; i < sets.size(); ++i) {
                if (i) sql += ", ";
                sql += sets[i].first + " = ?";
                params.push_back(sets[i].second);
            }
            sql += " WHERE id = ?";
            params.push_back(std::to_string(id));
            ctx.db->exec_params(sql, params);
        }
        int sessions_revoked = 0;
        if (password_reset || (is_active && *is_active && !**is_active)) {
            sessions_revoked = auth::revoke_all_for_user(*ctx.db, id, util::now_utc());
        }
        std::sort(fields.begin(), fields.end());
        fields.erase(std::remove(fields.begin(), fields.end(), "hashed_password"),
                     fields.end());
        nlohmann::json detail;
        detail["fields"] = fields;
        detail["password_reset"] = password_reset;
        detail["sessions_revoked"] = sessions_revoked;
        audit::record(*ctx.db, actor->user.id, "USER_UPDATE", "users", std::to_string(id),
                      detail.dump(), client_ip(req));
        ctx.db->commit();
        user = load_user(*ctx.db, id);
        // NOTE: update_user returns the bare user — roles stay [] (Python).
        return json_response(200, user_json(*ctx.db, *user, std::vector<std::string>{}));
    });
}

void SystemController::setUserRoles(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &user_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(user_id, id, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::vector<std::string> roles;
        bool ok = req_string_list(*body, "roles", roles, problems, false, 20);
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto user = load_user(*ctx.db, id);
        if (!user) return error_response(404, "User not found");
        std::vector<db::Row> role_rows;
        std::string missing_err;
        if (!roles_by_code(*ctx.db, roles, role_rows, missing_err))
            return error_response(422, missing_err);
        replace_user_roles(*ctx.db, id, role_rows);
        std::vector<std::string> codes;
        for (const auto &r : role_rows) codes.push_back(sql::cell_str(r, 1).value_or(""));
        nlohmann::json detail;
        detail["roles"] = codes;
        audit::record(*ctx.db, actor->user.id, "USER_ROLES_SET", "users",
                      std::to_string(id), detail.dump(), client_ip(req));
        ctx.db->commit();
        user = load_user(*ctx.db, id);
        return json_response(200, user_json(*ctx.db, *user, codes));
    });
}

void SystemController::deleteUser(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                  const std::string &user_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(user_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        auto user = load_user(*ctx.db, id);
        if (!user) return error_response(404, "User not found");
        if (id == actor->user.id) return error_response(400, "Cannot delete your own account");
        if (sql::cell_bool(*user, 6)) {
            int64_t supers = count_where(*ctx.db,
                                         "SELECT COUNT(*) FROM users WHERE is_superuser = 1", {});
            if (supers <= 1) return error_response(400, "Cannot delete the last superuser");
        }
        auth::revoke_all_for_user(*ctx.db, id, util::now_utc());
        ctx.db->exec_params("DELETE FROM user_roles WHERE user_id = ?",
                            {std::to_string(id)});
        nlohmann::json detail;
        detail["username"] = sql::cell_str(*user, 1).value_or("");
        audit::record(*ctx.db, actor->user.id, "USER_DELETE", "users", std::to_string(id),
                      detail.dump(), client_ip(req));
        ctx.db->exec_params("DELETE FROM users WHERE id = ?", {std::to_string(id)});
        ctx.db->commit();
        return no_content_response();
    });
}

void SystemController::listRoles(const drogon::HttpRequestPtr &req,
                                 std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_user(req, err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(
             "SELECT id, code, name, description FROM roles ORDER BY id", {}))
        out.push_back(role_json(r));
    callback(json_response(200, out));
}

void SystemController::listPermissions(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_superuser(req, err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(
             "SELECT code, name, module FROM permissions ORDER BY module, code", {})) {
        nlohmann::json item;
        item["code"] = sql::cell_str(r, 0).value_or("");
        item["name"] = sql::cell_str(r, 1).value_or("");
        item["module"] = j_str(sql::cell_str(r, 2));
        out.push_back(item);
    }
    callback(json_response(200, out));
}

void SystemController::listRolePermissions(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_superuser(req, err)) return callback(err);
    AppContext &ctx = app_context();
    std::map<int64_t, std::vector<std::string>> by_role;
    for (const auto &r : ctx.db->query(
             "SELECT rp.role_id, p.code FROM role_permissions rp JOIN permissions p "
             "ON p.id = rp.permission_id",
             {})) {
        by_role[sql::cell_int(r, 0).value_or(0)].push_back(sql::cell_str(r, 1).value_or(""));
    }
    nlohmann::json out = nlohmann::json::array();
    for (const auto &role : ctx.db->query(
             "SELECT id, code, name, description FROM roles ORDER BY id", {})) {
        int64_t rid = sql::cell_int(role, 0).value_or(0);
        auto perms = by_role[rid];
        std::sort(perms.begin(), perms.end());
        nlohmann::json item;
        item["id"] = rid;
        item["code"] = sql::cell_str(role, 1).value_or("");
        item["name"] = sql::cell_str(role, 2).value_or("");
        item["description"] = j_str(sql::cell_str(role, 3));
        item["permissions"] = perms;
        out.push_back(item);
    }
    callback(json_response(200, out));
}

void SystemController::setRolePermissions(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &role_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(role_id, id, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::vector<std::string> perms;
        bool ok = req_string_list(*body, "permissions", perms, problems, false, 500);
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto role = ctx.db->query_one(
            "SELECT id, code, name, description FROM roles WHERE id = ?",
            {std::to_string(id)});
        if (!role) return error_response(404, "Role not found");
        if (sql::cell_str(*role, 1).value_or("") == "admin")
            return error_response(400, "The admin role always has every permission");
        std::vector<std::string> codes;
        for (const auto &c : perms)
            if (std::find(codes.begin(), codes.end(), c) == codes.end()) codes.push_back(c);
        std::vector<db::Row> perm_rows;
        std::vector<std::string> missing;
        for (const auto &c : codes) {
            auto row = ctx.db->query_one("SELECT id FROM permissions WHERE code = ?", {c});
            if (row) perm_rows.push_back(*row);
            else missing.push_back(c);
        }
        if (!missing.empty()) {
            std::sort(missing.begin(), missing.end());
            std::string s;
            for (size_t i = 0; i < missing.size(); ++i) {
                if (i) s += ", ";
                s += missing[i];
            }
            return error_response(422, "Unknown permission: " + s);
        }
        ctx.db->exec_params("DELETE FROM role_permissions WHERE role_id = ?",
                            {std::to_string(id)});
        for (const auto &p : perm_rows)
            ctx.db->exec_params(
                "INSERT INTO role_permissions (role_id, permission_id) VALUES (?,?)",
                {std::to_string(id), std::to_string(sql::cell_int(p, 0).value_or(0))});
        std::vector<std::string> sorted_codes = codes;
        std::sort(sorted_codes.begin(), sorted_codes.end());
        nlohmann::json detail;
        detail["role"] = sql::cell_str(*role, 1).value_or("");
        detail["permissions"] = sorted_codes;
        audit::record(*ctx.db, actor->user.id, "ROLE_PERMISSIONS_SET", "roles",
                      std::to_string(id), detail.dump(), client_ip(req));
        ctx.db->commit();
        nlohmann::json out;
        out["id"] = id;
        out["code"] = sql::cell_str(*role, 1).value_or("");
        out["name"] = sql::cell_str(*role, 2).value_or("");
        out["description"] = j_str(sql::cell_str(*role, 3));
        out["permissions"] = sorted_codes;
        return json_response(200, out);
    });
}

void SystemController::createRole(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::string code, name;
        std::optional<std::string> description;
        bool ok = require_string(*body, "code", 2, 50, code, problems);
        if (ok) ok = pattern_problem(*body, "code", "^[a-z0-9_]+$", code, problems);
        ok = require_string(*body, "name", 1, 100, name, problems) && ok;
        ok = val::opt_string(*body, "description", 500, description, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        if (count_where(*ctx.db, "SELECT COUNT(*) FROM roles WHERE code = ?", {code}) > 0)
            return error_response(409, "role already exists");
        ctx.db->exec_params("INSERT INTO roles (code, name, description) VALUES (?,?,?)",
                            {code, name, description});
        int64_t new_id = ctx.db->last_insert_rowid();
        nlohmann::json detail;
        detail["code"] = code;
        detail["name"] = name;
        audit::record(*ctx.db, actor->user.id, "ROLE_CREATE", "roles",
                      std::to_string(new_id), detail.dump(), client_ip(req));
        ctx.db->commit();
        auto row = ctx.db->query_one(
            "SELECT id, code, name, description FROM roles WHERE id = ?",
            {std::to_string(new_id)});
        return json_response(201, role_json(*row));
    });
}

void SystemController::deleteRole(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                  const std::string &role_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(role_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        auto role = ctx.db->query_one(
            "SELECT id, code, name, description FROM roles WHERE id = ?",
            {std::to_string(id)});
        if (!role) return error_response(404, "Role not found");
        if (sql::cell_str(*role, 1).value_or("") == "admin")
            return error_response(400, "The admin role cannot be deleted");
        int64_t assigned = count_where(
            *ctx.db, "SELECT COUNT(*) FROM user_roles WHERE role_id = ?",
            {std::to_string(id)});
        if (assigned > 0)
            return error_response(400, "Role is assigned to " + std::to_string(assigned) +
                                            " user(s); reassign them first");
        ctx.db->exec_params("DELETE FROM role_permissions WHERE role_id = ?",
                            {std::to_string(id)});
        nlohmann::json detail;
        detail["code"] = sql::cell_str(*role, 1).value_or("");
        audit::record(*ctx.db, actor->user.id, "ROLE_DELETE", "roles", std::to_string(id),
                      detail.dump(), client_ip(req));
        ctx.db->exec_params("DELETE FROM roles WHERE id = ?", {std::to_string(id)});
        ctx.db->commit();
        return no_content_response();
    });
}

void SystemController::listSettings(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_user(req, err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(
             "SELECT id, \"key\", value, description, updated_at FROM system_settings "
             "ORDER BY id",
             {}))
        out.push_back(setting_json(r));
    callback(json_response(200, out));
}

void SystemController::getSetting(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                  const std::string &key) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_user(req, err)) return callback(err);
    AppContext &ctx = app_context();
    auto row = ctx.db->query_one(
        "SELECT id, \"key\", value, description, updated_at FROM system_settings "
        "WHERE \"key\" = ?",
        {key});
    if (!row) return callback(error_response(404, "Setting not found"));
    callback(json_response(200, setting_json(*row)));
}

void SystemController::upsertSetting(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &key) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<std::optional<std::string>> value, description;
        bool ok = patch_opt_string(*body, "value", value, problems);
        ok = patch_opt_string(*body, "description", description, problems) && ok;
        if (!ok) return problems_response(problems);
        std::optional<std::string> new_value;
        if (value && *value) {
            const settings::SettingDef *def = settings::find_def(key);
            if (def) {
                auto [norm, nerr] = normalize_setting(*def, nlohmann::json(**value));
                if (!nerr.empty())
                    return error_response(422, "设置值不合法：" + nerr);
                new_value = norm;
            } else {
                new_value = *value;
            }
        }
        AppContext &ctx = app_context();
        auto row = ctx.db->query_one(
            "SELECT id, \"key\", value, description, updated_at FROM system_settings "
            "WHERE \"key\" = ?",
            {key});
        auto now = util::format_db(util::now_utc());
        if (!row) {
            ctx.db->exec_params(
                "INSERT INTO system_settings (\"key\", value, description, updated_at) "
                "VALUES (?,?,?,?)",
                {key, new_value, description ? *description : std::optional<std::string>{},
                 now});
        } else {
            std::vector<std::pair<std::string, std::optional<std::string>>> sets;
            if (new_value) sets.emplace_back("value", new_value);
            if (description) sets.emplace_back("description", *description);
            sets.emplace_back("updated_at", now);
            std::string sql = "UPDATE system_settings SET ";
            db::Params params;
            for (size_t i = 0; i < sets.size(); ++i) {
                if (i) sql += ", ";
                sql += sets[i].first + " = ?";
                params.push_back(sets[i].second);
            }
            sql += " WHERE \"key\" = ?";
            params.push_back(key);
            ctx.db->exec_params(sql, params);
        }
        nlohmann::json detail;
        detail["key"] = key;
        audit::record(*ctx.db, actor->user.id, "SETTING_UPSERT", "system_settings", key,
                      detail.dump(), client_ip(req));
        ctx.db->commit();
        row = ctx.db->query_one(
            "SELECT id, \"key\", value, description, updated_at FROM system_settings "
            "WHERE \"key\" = ?",
            {key});
        return json_response(200, setting_json(*row));
    });
}

void SystemController::getAdvanced(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_user(req, err)) return callback(err);
    AppContext &ctx = app_context();
    callback(json_response(200, adv_snapshot(*ctx.db)));
}

void SystemController::putAdvanced(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json values = *body;
        if (body->contains("values") && body->at("values").is_object())
            values = body->at("values");
        if (!values.is_object() || values.size() > 200)
            return error_response(422, "请求体应为 {key: value} 或 {values: {key: value}}");
        AppContext &ctx = app_context();
        auto [status, out] = adv_apply(*ctx.db, values, actor->user.id, client_ip(req),
                                       "SETTINGS_ADVANCED_UPDATE");
        return json_response(status, out);
    });
}

void SystemController::resetAdvanced(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        std::vector<std::string> keys;
        if (body->contains("keys") && body->at("keys").is_array()) {
            for (const auto &k : body->at("keys"))
                if (k.is_string()) keys.push_back(k.get<std::string>());
        }
        if (keys.empty()) {
            for (const auto &d : settings::registry()) keys.push_back(d.key);
        }
        std::vector<std::string> unknown;
        for (const auto &k : keys)
            if (!settings::find_def(k)) unknown.push_back(k);
        if (!unknown.empty()) {
            std::string list = "[";
            for (size_t i = 0; i < unknown.size(); ++i) {
                if (i) list += ", ";
                list += "'" + unknown[i] + "'";
            }
            list += "]";
            return error_response(422, "未登记的设置项：" + list);
        }
        AppContext &ctx = app_context();
        std::map<std::string, std::string> removed;
        for (const auto &k : keys) {
            auto row = ctx.db->query_one(
                "SELECT value FROM system_settings WHERE \"key\" = ?", {k});
            if (row) {
                removed[k] = sql::cell_str(*row, 0).value_or("");
                ctx.db->exec_params("DELETE FROM system_settings WHERE \"key\" = ?", {k});
            }
        }
        if (!removed.empty()) {
            std::string ids;
            for (const auto &[k, _] : removed) {
                if (!ids.empty()) ids += ",";
                ids += k;
            }
            if (ids.size() > 50) ids = ids.substr(0, 50);
            nlohmann::json detail;
            detail["removed"] = removed;
            audit::record(*ctx.db, actor->user.id, "SETTINGS_ADVANCED_RESET",
                          "system_settings", ids, detail.dump(), client_ip(req));
        }
        ctx.db->commit();
        auto snap = adv_snapshot(*ctx.db);
        std::vector<std::string> reset;
        for (const auto &[k, _] : removed) reset.push_back(k);
        std::sort(reset.begin(), reset.end());
        nlohmann::json out;
        out["reset"] = reset;
        out["groups"] = snap["groups"];
        out["items"] = snap["items"];
        return json_response(200, out);
    });
}

void SystemController::exportAdvanced(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_superuser(req, err)) return callback(err);
    AppContext &ctx = app_context();
    auto snap = adv_snapshot(*ctx.db);
    nlohmann::json values = nlohmann::json::object();
    for (const auto &item : snap["items"]) values[item["key"].get<std::string>()] = item["effective"];
    nlohmann::json body;
    body["format"] = "aims-settings";
    body["version"] = 1;
    body["app_version"] = "1.0.14";
    body["exported_at"] = sql::iso_plus00(util::now_utc());
    body["values"] = values;
    auto resp = drogon::HttpResponse::newHttpResponse();
    resp->setStatusCode(drogon::k200OK);
    resp->setContentTypeCode(drogon::CT_APPLICATION_JSON);
    resp->setBody(dump_json(body));
    resp->addHeader("Content-Disposition", "attachment; filename=\"aims-settings.json\"");
    callback(resp);
}

void SystemController::importAdvanced(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        if (body->value("format", "") != "aims-settings" ||
            !body->contains("values") || !body->at("values").is_object())
            return error_response(422, "不是 AIMS 设置导出文件（format 应为 aims-settings）");
        bool dry_run = false;
        nlohmann::json dry_problems = nlohmann::json::array();
        if (!query_bool_param(req, "dry_run", false, dry_run, dry_problems))
            return problems_response(dry_problems);
        AppContext &ctx = app_context();
        if (dry_run) {
            std::map<std::string, std::string> ok, errors;
            std::vector<std::string> ignored;
            validate_many_settings(body->at("values"), ok, errors, ignored);
            auto snap = adv_snapshot(*ctx.db);
            std::map<std::string, std::string> cur;
            for (const auto &item : snap["items"]) {
                auto stored = item["stored"];
                cur[item["key"].get<std::string>()] =
                    stored.is_null() ? "" : stored.get<std::string>();
            }
            std::vector<std::string> would_change;
            for (const auto &[k, v] : ok) {
                auto it = cur.find(k);
                if (it == cur.end() || it->second != v) would_change.push_back(k);
            }
            std::sort(would_change.begin(), would_change.end());
            std::sort(ignored.begin(), ignored.end());
            nlohmann::json out;
            out["dry_run"] = true;
            out["errors"] = errors;
            out["ignored"] = ignored;
            out["would_change"] = would_change;
            return json_response(200, out);
        }
        auto [status, out] = adv_apply(*ctx.db, body->at("values"), actor->user.id,
                                       client_ip(req), "SETTINGS_ADVANCED_IMPORT");
        return json_response(status, out);
    });
}

// --- retention (mirrors app/services/retention.py) -------------------------
const std::vector<std::tuple<std::string, std::string, std::string, int>> kRetentionTargets = {
    {"data_retention_days", "measurements", "time", 365},
    {"acquisition_event_retention_days", "acquisition_events", "event_time", 365},
    {"audit_log_retention_days", "audit_logs", "created_at", 730},
    {"snapshot_retention_days", "dashboard_snapshots", "snapshot_at", 180},
    {"sync_log_retention_days", "external_sync_logs", "started_at", 180},
    {"login_failure_retention_days", "login_failures", "created_at", 30},
    {"ingest_log_retention_days", "gateway_ingest_log", "received_at", 30},
    {"maintenance_window_retention_days", "maintenance_windows", "ends_at", 730},
};

const std::map<std::string, std::string> kRetentionDesc = {
    {"data_retention_days", "测量读数保留天数"},
    {"acquisition_event_retention_days", "采集事件保留天数"},
    {"audit_log_retention_days", "审计日志保留天数"},
    {"snapshot_retention_days", "看板快照保留天数"},
    {"sync_log_retention_days", "外部同步日志保留天数"},
    {"login_failure_retention_days", "登录失败记录保留天数"},
    {"ingest_log_retention_days", "网关入库记录保留天数"},
    {"maintenance_window_retention_days", "维护窗口记录保留天数"},
};

int retention_days(db::Db &db, const std::string &key, int dflt,
                   const std::map<std::string, int> &overrides = {}) {
    auto it = overrides.find(key);
    if (it != overrides.end()) return it->second;
    auto row = db.query_one("SELECT value FROM system_settings WHERE \"key\" = ?", {key});
    if (!row) return dflt;
    auto v = sql::cell_str(*row, 0);
    if (!v || v->empty()) return dflt;
    try {
        int days = std::stoi(*v);
        return days > 0 ? days : dflt;
    } catch (...) {
        return dflt;
    }
}

nlohmann::json retention_preview(db::Db &db,
                                const std::map<std::string, int> &overrides = {}) {
    auto now = util::now_utc();
    nlohmann::json items = nlohmann::json::array();
    for (const auto &[key, table, col, dflt] : kRetentionTargets) {
        int days = retention_days(db, key, dflt, overrides);
        std::string cutoff = util::format_db(util::add_minutes(
            now, -static_cast<int64_t>(days) * 24 * 60));
        int64_t count = count_where(db, "SELECT COUNT(*) FROM " + table + " WHERE " + col + " < ?",
                                    {cutoff});
        nlohmann::json item;
        item["key"] = key;
        item["description"] = kRetentionDesc.at(key);
        item["table"] = table;
        item["retention_days"] = days;
        item["rows_to_delete"] = count;
        items.push_back(item);
    }
    return items;
}

void SystemController::retentionPreview(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
    drogon::HttpResponsePtr err;
    auto actor = require_superuser(req, err);
    if (!actor) return err;
    uid = actor->user.id;
    nlohmann::json body = nlohmann::json::object();
    if (!req->getBody().empty()) {
        try {
            body = nlohmann::json::parse(req->getBody());
        } catch (...) {
            body = nlohmann::json::object();
        }
    }
    std::map<std::string, int> overrides;
    if (body.is_object() && !body.empty()) {
        nlohmann::json sub = nlohmann::json::object();
        for (auto it = body.begin(); it != body.end(); ++it)
            if (it.key().size() >= 15 &&
                it.key().compare(it.key().size() - 15, 15, "_retention_days") == 0)
                sub[it.key()] = it.value();
        std::map<std::string, std::string> ok, errors;
        std::vector<std::string> ignored;
        validate_many_settings(sub, ok, errors, ignored);
        if (!errors.empty()) {
            nlohmann::json detail;
            detail["errors"] = errors;
            return json_response(422, nlohmann::json{{"detail", detail}});
        }
        for (const auto &[k, v] : ok) overrides[k] = std::stoi(v);
    }
    AppContext &ctx = app_context();
    nlohmann::json out;
    out["items"] = retention_preview(*ctx.db, overrides);
    return json_response(200, out);
    });
}

void SystemController::retentionRun(const drogon::HttpRequestPtr &req,
                                    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        nlohmann::json problems = nlohmann::json::array();
        bool confirm = false;
        if (!query_bool_param(req, "confirm", false, confirm, problems))
            return problems_response(problems);
        if (!confirm)
            return error_response(400, "立即清理会永久删除数据：请带 ?confirm=true 重新请求");
        AppContext &ctx = app_context();
        auto now = util::now_utc();
        nlohmann::json deleted = nlohmann::json::object();
        int64_t total = 0;
        for (const auto &[key, table, col, dflt] : kRetentionTargets) {
            int days = retention_days(*ctx.db, key, dflt);
            std::string cutoff = util::format_db(util::add_minutes(
                now, -static_cast<int64_t>(days) * 24 * 60));
            // Chunked delete in batches of 5000 (mirrors _chunked_delete).
            int64_t removed = 0;
            for (int round = 0; round < 100000; ++round) {
                auto ids = ctx.db->query(
                    "SELECT rowid FROM " + table + " WHERE " + col + " < ? LIMIT 5000",
                    {cutoff});
                if (ids.empty()) break;
                std::string sql = "DELETE FROM " + table + " WHERE rowid IN (";
                for (size_t i = 0; i < ids.size(); ++i) {
                    if (i) sql += ",";
                    sql += std::to_string(sql::cell_int(ids[i], 0).value_or(0));
                }
                sql += ")";
                ctx.db->exec(sql);
                removed += static_cast<int64_t>(ids.size());
                ctx.db->commit();
            }
            deleted[key] = removed;
            total += removed;
        }
        nlohmann::json detail;
        detail["deleted"] = deleted;
        audit::record(*ctx.db, actor->user.id, "RETENTION_RUN_MANUAL", "system_settings",
                      "", detail.dump(), client_ip(req));
        ctx.db->commit();
        nlohmann::json out;
        out["deleted"] = deleted;
        out["total"] = total;
        return json_response(200, out);
    });
}

// --- security check (mirrors app/services/security_check.py) ----------------
std::string env_value(const std::string &key, const std::string &dflt = "") {
    const char *e = std::getenv(key.c_str());
    if (e && *e) return e;
    return dflt;
}

std::string env_file_path() {
    const char *e = std::getenv("AIMS_ENV_FILE");
    if (e && *e) return e;
    for (const char *c : {"aims.env", "config/aims.env", "Config/aims.env", ".env"})
        if (std::filesystem::exists(c)) return c;
    return "";
}

std::map<std::string, std::string> env_file_values() {
    std::string p = env_file_path();
    if (p.empty()) return {};
    return parse_env_file(p);
}

std::string env_or_file(const std::string &key) {
    const char *e = std::getenv(key.c_str());
    if (e) return e;
    auto file = env_file_values();
    auto it = file.find(key);
    return it != file.end() ? it->second : "";
}

std::vector<std::string> split_csv(const std::string &s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s + ",") {
        if (c == ',') {
            std::string t = sql::trim_ascii(cur);
            if (!t.empty()) out.push_back(t);
            cur.clear();
        } else {
            cur += c;
        }
    }
    return out;
}

nlohmann::json sec_item(const std::string &name, const std::string &category,
                        const std::string &status, const std::string &detail,
                        const std::string &risk = "", const std::string &fix = "") {
    nlohmann::json out;
    out["name"] = name;
    out["category"] = category;
    out["status"] = status;
    out["detail"] = detail;
    out["risk"] = risk;
    out["fix"] = fix;
    return out;
}

void SystemController::securityCheck(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        AppContext &ctx = app_context();
        const Settings &s = ctx.settings;
        std::vector<nlohmann::json> items;

        static const std::set<std::string> kWeakSecrets = {
            "secret", "secretkey", "secret-key", "changeme", "change-me", "default",
            "aims", "aims-secret", "dev", "development", "test", "password",
            "12345678901234567890123456789012",
        };
        std::string key = sql::trim_ascii(s.secret_key);
        std::string key_low = sql::lower_ascii(key);
        if (key.size() >= 32 && !kWeakSecrets.count(key_low)) {
            items.push_back(sec_item("SECRET_KEY 强度", "配置", "ok",
                                     "已配置 " + std::to_string(key.size()) + " 位随机密钥"));
        } else {
            items.push_back(sec_item("SECRET_KEY 强度", "配置", "fail",
                                     "SECRET_KEY 缺失、过短或为弱口令",
                                     "令牌可被伪造，任意账号可被冒充登录",
                                     "在 aims.env 注入 ≥32 位随机 SECRET_KEY 后重启"));
        }
        if (s.is_production()) {
            items.push_back(sec_item("运行环境", "配置", "ok", "production 模式"));
        } else {
            items.push_back(sec_item("运行环境", "配置", "warn",
                                     "当前为 " + s.app_env +
                                         " 模式（桌面单机安装的默认形态）",
                                     "开发模式不强制 HTTPS 与强密钥校验",
                                     "对外提供服务时改 APP_ENV=production 并置于反向代理之后"));
        }
        if (s.test_admin_default) {
            items.push_back(sec_item("测试管理员口令", "配置", "fail",
                                     "TEST_ADMIN_DEFAULT 已开启（默认口令账号可用）",
                                     "已知默认口令可直接登录",
                                     "关闭 TEST_ADMIN_DEFAULT 并重启"));
        } else {
            items.push_back(sec_item("测试管理员口令", "配置", "ok", "未开启"));
        }
        if (!sql::trim_ascii(s.previous_secret_key).empty()) {
            items.push_back(sec_item("密钥轮换窗口", "配置", "warn",
                                     "PREVIOUS_SECRET_KEY 仍保留，旧密钥签发的令牌仍有效",
                                     "旧密钥泄露后仍可伪造令牌",
                                     "轮换窗口结束后清空 PREVIOUS_SECRET_KEY 并重启"));
        } else {
            items.push_back(sec_item("密钥轮换窗口", "配置", "ok", "无旧密钥残留"));
        }
        auto must_change = ctx.db->query(
            "SELECT username FROM users WHERE must_change_password = 1", {});
        if (!must_change.empty()) {
            std::string names;
            for (size_t i = 0; i < must_change.size() && i < 10; ++i) {
                if (i) names += ", ";
                names += sql::cell_str(must_change[i], 0).value_or("");
            }
            items.push_back(sec_item("默认口令账号", "账号", "fail",
                                     std::to_string(must_change.size()) +
                                         " 个账号仍在使用初始口令：" + names,
                                     "初始口令泄露或被猜测即可接管账号",
                                     "让这些账号立即登录改密，或由管理员重置"));
        } else {
            items.push_back(sec_item("默认口令账号", "账号", "ok", "无账号使用初始口令"));
        }
        int64_t super_count = count_where(
            *ctx.db, "SELECT COUNT(*) FROM users WHERE is_superuser = 1", {});
        if (super_count == 0) {
            items.push_back(sec_item("超级管理员", "账号", "fail", "系统中没有超级管理员账号",
                                     "系统级设置无人可维护",
                                     "用 CLI 提升一个账号为超级管理员"));
        } else if (super_count > 3) {
            items.push_back(sec_item("超级管理员", "账号", "warn",
                                     "超级管理员共 " + std::to_string(super_count) + " 个，偏多",
                                     "任一超管账号被盗即全系统失守",
                                     "收敛到 1–2 个超管，其余降为普通角色"));
        } else {
            items.push_back(sec_item("超级管理员", "账号", "ok",
                                     "超级管理员 " + std::to_string(super_count) + " 个"));
        }
        int64_t inactive = count_where(
            *ctx.db, "SELECT COUNT(*) FROM users WHERE is_active = 0", {});
        items.push_back(sec_item("停用账号", "账号", "ok",
                                 "已停用账号 " + std::to_string(inactive) + " 个"));
        if (s.login_max_failures <= 10 && s.login_lockout_minutes >= 5) {
            items.push_back(sec_item("登录失败锁定", "登录防护", "ok",
                                     "同账号失败 " + std::to_string(s.login_max_failures) +
                                         " 次锁定 " +
                                         std::to_string(s.login_lockout_minutes) +
                                         " 分钟（单 IP 上限 " +
                                         std::to_string(s.login_max_failures_per_ip) + " 次）"));
        } else {
            items.push_back(sec_item("登录失败锁定", "登录防护", "warn",
                                     "阈值偏松：失败 " + std::to_string(s.login_max_failures) +
                                         " 次 / 锁定 " +
                                         std::to_string(s.login_lockout_minutes) + " 分钟",
                                     "口令爆破成本降低",
                                     "LOGIN_MAX_FAILURES ≤10、LOGIN_LOCKOUT_MINUTES ≥5"));
        }
        if (s.rate_limit_enabled) {
            items.push_back(sec_item("接口限流", "登录防护", "ok",
                                     "已开启（普通 API " +
                                         std::to_string(s.rate_limit_api_per_window) +
                                         "/分钟，登录 " +
                                         std::to_string(s.rate_limit_auth_per_window) + "/分钟）"));
        } else {
            items.push_back(sec_item("接口限流", "登录防护", "warn", "RATE_LIMIT_ENABLED 未开启",
                                     "接口可被高频刷取与撞库",
                                     "开启 RATE_LIMIT_ENABLED 后重启"));
        }
        if (s.refresh_token_expire_days > 30) {
            items.push_back(sec_item("令牌有效期", "登录防护", "warn",
                                     "访问令牌 " +
                                         std::to_string(s.access_token_expire_minutes) +
                                         " 分钟、刷新令牌 " +
                                         std::to_string(s.refresh_token_expire_days) +
                                         " 天（偏长）",
                                     "刷新令牌泄露后可用窗口长",
                                     "REFRESH_TOKEN_EXPIRE_DAYS 降到 30 天以内"));
        } else {
            items.push_back(sec_item("令牌有效期", "登录防护", "ok",
                                     "访问令牌 " +
                                         std::to_string(s.access_token_expire_minutes) +
                                         " 分钟、刷新令牌 " +
                                         std::to_string(s.refresh_token_expire_days) + " 天"));
        }
        std::string host = env_value("HOST", s.host);
        if (host == "0.0.0.0") {
            items.push_back(sec_item("监听地址", "网络", "warn", "监听 0.0.0.0，局域网内设备可访问",
                                     "同网段未授权设备可尝试登录与攻击",
                                     "不需要局域网访问时在网络配置改回 127.0.0.1"));
        } else {
            items.push_back(sec_item("监听地址", "网络", "ok", "监听 " + host + "（仅本机）"));
        }
        auto cors = split_csv(env_or_file("CORS_ORIGINS"));
        if (std::find(cors.begin(), cors.end(), "*") != cors.end()) {
            items.push_back(sec_item("跨域来源", "网络", "fail", "CORS_ORIGINS 含通配 *",
                                     "任意站点可跨域调用接口", "改为明确的来源白名单"));
        } else if (!cors.empty()) {
            items.push_back(sec_item("跨域来源", "网络", "ok",
                                     "白名单 " + std::to_string(cors.size()) + " 个来源"));
        } else {
            items.push_back(sec_item("跨域来源", "网络", "ok", "未开放跨域"));
        }
        auto allowed_hosts = split_csv(env_or_file("ALLOWED_HOSTS"));
        if (host == "0.0.0.0" && allowed_hosts.empty()) {
            items.push_back(sec_item("Host 白名单", "网络", "warn",
                                     "局域网监听但 ALLOWED_HOSTS 未设置",
                                     "Host 头伪造类攻击面变大",
                                     "在网络配置填写本机 IP/主机名白名单"));
        } else {
            items.push_back(sec_item("Host 白名单", "网络", "ok",
                                     allowed_hosts.empty()
                                         ? "本机监听，无需白名单"
                                         : "白名单 " + std::to_string(allowed_hosts.size()) + " 项"));
        }
        auto trusted = split_csv(env_or_file("TRUSTED_PROXY_IPS"));
        bool any_open = false;
        for (const auto &t : trusted)
            if (t == "0.0.0.0/0" || t == "::/0") any_open = true;
        if (any_open) {
            items.push_back(sec_item("可信代理", "网络", "fail",
                                     "TRUSTED_PROXY_IPS 含全网段，任意来源可伪造转发头",
                                     "可伪造客户端 IP 绕过登录锁定与审计",
                                     "只填真实反向代理的 IP/CIDR"));
        } else {
            items.push_back(sec_item("可信代理", "网络", "ok",
                                     trusted.empty()
                                         ? "未配置（不信任转发头）"
                                         : "可信代理 " + std::to_string(trusted.size()) + " 项"));
        }
        std::string ef = env_file_path();
        std::filesystem::path config_dir =
            ef.empty() ? std::filesystem::current_path()
                       : std::filesystem::path(ef).parent_path();
        if (config_dir.empty()) config_dir = std::filesystem::current_path();
        std::filesystem::path first_login = config_dir / "first-login.txt";
        if (std::filesystem::is_regular_file(first_login)) {
            items.push_back(sec_item("首次登录口令文件", "文件", "warn",
                                     first_login.string() + " 仍存在",
                                     "文件含初始管理员口令，本机其他用户可读",
                                     "首次登录改密后删除该文件"));
        } else {
            items.push_back(sec_item("首次登录口令文件", "文件", "ok", "不存在"));
        }
        std::vector<std::string> loose;
        for (const auto &[label, path] :
             {std::pair<std::string, std::filesystem::path>{"aims.env",
                                                            ef.empty() ? std::filesystem::path{}
                                                                       : std::filesystem::path(ef)},
              std::pair<std::string, std::filesystem::path>{"secrets.json",
                                                            config_dir / "secrets.json"}}) {
            if (path.empty()) continue;
#ifdef _WIN32
            struct _stat st;
            if (_wstat(path.c_str(), &st) != 0) continue;
#else
            struct stat st;
            if (stat(path.c_str(), &st) != 0) continue;
#endif
            // mode_t is not defined by the MSVC CRT headers; st_mode is an
            // unsigned integer type on both platforms.
            unsigned mode = static_cast<unsigned>(st.st_mode) & 0777;
            if (mode & 0077) {
                char buf[16];
                std::snprintf(buf, sizeof(buf), "0o%o", mode);
                loose.push_back(label + "（" + buf + "）");
            }
        }
        if (!loose.empty()) {
            std::string joined;
            for (size_t i = 0; i < loose.size(); ++i) {
                if (i) joined += "、";
                joined += loose[i];
            }
            items.push_back(sec_item("配置文件权限", "文件", "warn",
                                     "以下文件对组/其他用户可读：" + joined,
                                     "口令与密钥可被本机其他账号读取", "chmod 640 收紧权限"));
        } else {
            items.push_back(sec_item("配置文件权限", "文件", "ok", "权限已收紧（640）或文件不存在"));
        }
        std::filesystem::path data_dir;
        {
            std::string sp = s.sqlite_path();
            if (!sp.empty())
                data_dir = std::filesystem::path(sp).parent_path();
            else
                data_dir = std::filesystem::current_path();
        }
        std::error_code ec;
#ifdef _WIN32
        bool data_ok = std::filesystem::is_directory(data_dir, ec) &&
                       _access(data_dir.string().c_str(), 02) == 0;
#else
        bool data_ok = std::filesystem::is_directory(data_dir, ec) &&
                       ::access(data_dir.c_str(), W_OK) == 0;
#endif
        if (data_ok) {
            items.push_back(sec_item("数据目录", "文件", "ok", data_dir.string() + " 可写"));
        } else {
            items.push_back(sec_item("数据目录", "文件", "fail",
                                     data_dir.string() + " 不存在或不可写",
                                     "日志、备份、缓冲队列无法落盘", "检查目录权限或 AIMS_DATA_DIR 配置"));
        }
        int64_t gw_total = count_where(*ctx.db, "SELECT COUNT(*) FROM gateways", {});
        int64_t gw_no_key = count_where(
            *ctx.db,
            "SELECT COUNT(*) FROM gateways WHERE ingest_secret_hash IS NULL", {});
        if (gw_total > 0 && gw_no_key > 0) {
            items.push_back(sec_item("网关采集密钥", "外部接口", "warn",
                                     std::to_string(gw_no_key) + "/" +
                                         std::to_string(gw_total) + " 个网关未设置采集密钥",
                                     "未设密钥的网关上报会被拒绝，或旧固件无鉴权上报",
                                     "在通讯页为网关发放/轮换采集密钥并更新边缘端配置"));
        } else {
            items.push_back(sec_item("网关采集密钥", "外部接口", "ok",
                                     gw_total > 0
                                         ? "网关 " + std::to_string(gw_total) + " 个，均已设密钥"
                                         : "暂无网关"));
        }
        if (!sql::trim_ascii(s.ai_api_key).empty()) {
            items.push_back(sec_item("云端 AI 接口", "外部接口", "warn",
                                     "已配置 AI_API_KEY，AI 请求会出网到云端服务商",
                                     "设备与报警数据可能随提示词外发",
                                     "不需要云端 AI 时清空 AI_API_KEY，走本地模型"));
        } else {
            items.push_back(sec_item("云端 AI 接口", "外部接口", "ok",
                                     "未配置（本地模型，无数据出网）"));
        }
        int fail = 0, warn = 0, ok = 0;
        std::vector<std::string> fail_names;
        for (const auto &it : items) {
            std::string st = it["status"].get<std::string>();
            if (st == "fail") {
                ++fail;
                fail_names.push_back(it["name"].get<std::string>());
            } else if (st == "warn") {
                ++warn;
            } else {
                ++ok;
            }
        }
        int score = std::max(0, 100 - 15 * fail - 5 * warn);
        nlohmann::json detail;
        detail["score"] = score;
        detail["fail"] = fail_names;
        audit::record(*ctx.db, actor->user.id, "SECURITY_CHECK", "system", "",
                      detail.dump(), client_ip(req));
        ctx.db->commit();
        nlohmann::json out;
        out["score"] = score;
        out["fail"] = fail;
        out["warn"] = warn;
        out["ok"] = ok;
        out["items"] = items;
        return json_response(200, out);
    });
}

// --- network (mirrors app/services/network_config.py) -----------------------
const std::vector<std::string> kNetKeys = {"HOST", "PORT", "ALLOWED_HOSTS", "CORS_ORIGINS",
                                           "TRUSTED_PROXY_IPS", "HTTP_PROXY", "HTTPS_PROXY",
                                           "NO_PROXY"};
const std::map<std::string, std::string> kNetDefaults = {
    {"HOST", "127.0.0.1"}, {"PORT", "8000"}, {"ALLOWED_HOSTS", ""}, {"CORS_ORIGINS", ""},
    {"TRUSTED_PROXY_IPS", ""}, {"HTTP_PROXY", ""}, {"HTTPS_PROXY", ""}, {"NO_PROXY", ""},
};

std::map<std::string, std::string> net_running() {
    AppContext &ctx = app_context();
    std::map<std::string, std::string> out;
    out["HOST"] = env_value("HOST", ctx.settings.host);
    out["PORT"] = env_value("PORT", std::to_string(ctx.settings.port));
    out["ALLOWED_HOSTS"] = env_or_file("ALLOWED_HOSTS");
    out["CORS_ORIGINS"] = env_or_file("CORS_ORIGINS");
    out["TRUSTED_PROXY_IPS"] = env_or_file("TRUSTED_PROXY_IPS");
    auto proxy = [&](const std::string &upper, const std::string &lower) {
        const char *e = std::getenv(upper.c_str());
        if (e && *e) return std::string(e);
        e = std::getenv(lower.c_str());
        return e ? std::string(e) : std::string("");
    };
    out["HTTP_PROXY"] = proxy("HTTP_PROXY", "http_proxy");
    out["HTTPS_PROXY"] = proxy("HTTPS_PROXY", "https_proxy");
    out["NO_PROXY"] = proxy("NO_PROXY", "no_proxy");
    return out;
}

std::map<std::string, std::string> read_file_values() {
    auto file = env_file_values();
    std::map<std::string, std::string> out;
    for (const auto &k : kNetKeys) {
        auto it = file.find(k);
        if (it != file.end()) out[k] = it->second;
    }
    return out;
}

bool write_env_values(const std::map<std::string, std::string> &values) {
    std::string path = env_file_path();
    if (path.empty()) return false;
    std::filesystem::path p(path);
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::vector<std::string> lines;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    std::map<std::string, std::string> remaining = values;
    for (auto &l : lines) {
        std::string s = sql::trim_ascii(l);
        if (s.empty() || s[0] == '#' || s.find('=') == std::string::npos) continue;
        std::string key = sql::trim_ascii(s.substr(0, s.find('=')));
        auto it = remaining.find(key);
        if (it != remaining.end()) {
            l = key + "=" + it->second;
            remaining.erase(it);
        }
    }
    for (const auto &[k, v] : remaining) lines.push_back(k + "=" + v);
    std::string out;
    for (const auto &l : lines) out += l + "\n";
    while (!out.empty() && (out.back() == '\n')) out.pop_back();
    out += "\n";
    std::ofstream o(path, std::ios::binary | std::ios::trunc);
    if (!o) return false;
    o << out;
    o.close();
#ifdef _WIN32
    // MSVC _chmod only supports owner read/write; directory ACLs restrict other users on Windows.
    _chmod(path.c_str(), _S_IREAD | _S_IWRITE);
#else
    ::chmod(path.c_str(), 0640);
#endif
    return true;
}

// Returns {clean, errors}; errors empty = ok.
std::pair<std::map<std::string, std::string>, std::map<std::string, std::string>>
normalize_network(const nlohmann::json &values,
                  const std::map<std::string, std::string> &current, bool test_admin,
                  bool confirm_lan) {
    std::map<std::string, std::string> clean, errors;
    static const std::regex hostname_re(R"(^[A-Za-z0-9._-]+$)");
    for (auto it = values.begin(); it != values.end(); ++it) {
        std::string key = it.key();
        if (std::find(kNetKeys.begin(), kNetKeys.end(), key) == kNetKeys.end()) {
            errors[key] = "未知配置项";
            continue;
        }
        std::string value = it.value().is_null()
                                ? ""
                                : (it.value().is_string() ? it.value().get<std::string>()
                                                          : it.value().dump());
        value = sql::trim_ascii(value);
        if (key == "HOST") {
            if (value != "127.0.0.1" && value != "0.0.0.0") {
                errors[key] = "监听地址只能是 127.0.0.1（仅本机）或 0.0.0.0（局域网）";
            } else if (value == "0.0.0.0" &&
                       current.count("HOST") && current.at("HOST") != "0.0.0.0" &&
                       !confirm_lan) {
                errors[key] = "改为局域网监听（0.0.0.0）需要确认";
            } else if (test_admin && value != "127.0.0.1" && value != "localhost" &&
                       value != "::1") {
                errors[key] = "测试管理员模式下只能监听本机地址";
            } else {
                clean[key] = value;
            }
        } else if (key == "PORT") {
            bool digits = !value.empty() &&
                          std::all_of(value.begin(), value.end(), ::isdigit);
            int port = digits ? std::stoi(value) : 0;
            if (!digits || port < 1024 || port > 65535) {
                errors[key] = "端口须为 1024–65535 的整数";
            } else {
                clean[key] = std::to_string(port);
            }
        } else if (key == "ALLOWED_HOSTS") {
            std::vector<std::string> bad;
            for (const auto &h : split_csv(value))
                if (h == "*" || !std::regex_match(h, hostname_re)) bad.push_back(h);
            if (!bad.empty()) {
                std::string joined;
                for (size_t i = 0; i < bad.size(); ++i) {
                    if (i) joined += ", ";
                    joined += bad[i];
                }
                errors[key] = "主机名不合法：" + joined + "（逗号分隔，不带协议与端口，不允许 *）";
            } else {
                clean[key] = [&] {
                    std::string s;
                    for (const auto &h : split_csv(value)) {
                        if (!s.empty()) s += ",";
                        s += h;
                    }
                    return s;
                }();
            }
        } else if (key == "CORS_ORIGINS") {
            std::vector<std::string> bad;
            for (const auto &origin : split_csv(value)) {
                // scheme://host (no wildcard)
                auto pos = origin.find("://");
                std::string scheme = pos == std::string::npos ? "" : origin.substr(0, pos);
                std::string rest = pos == std::string::npos ? "" : origin.substr(pos + 3);
                std::string hostpart = rest.substr(0, rest.find('/'));
                if (origin == "*" || (scheme != "http" && scheme != "https") ||
                    hostpart.empty())
                    bad.push_back(origin);
            }
            if (!bad.empty()) {
                std::string joined;
                for (size_t i = 0; i < bad.size(); ++i) {
                    if (i) joined += ", ";
                    joined += bad[i];
                }
                errors[key] = "跨域来源不合法：" + joined +
                              "（形如 https://ui.example.com，不允许 *）";
            } else {
                clean[key] = [&] {
                    std::string s;
                    for (const auto &h : split_csv(value)) {
                        if (!s.empty()) s += ",";
                        s += h;
                    }
                    return s;
                }();
            }
        } else if (key == "TRUSTED_PROXY_IPS") {
            std::vector<std::string> bad;
            for (const auto &entry : split_csv(value)) {
                // CIDR or plain IP — validate with inet_pton + optional /prefix.
                std::string ip = entry;
                std::string prefix;
                auto slash = entry.find('/');
                if (slash != std::string::npos) {
                    ip = entry.substr(0, slash);
                    prefix = entry.substr(slash + 1);
                }
                struct in_addr a4;
                struct in6_addr a6;
                bool ok = inet_pton(AF_INET, ip.c_str(), &a4) == 1 ||
                          inet_pton(AF_INET6, ip.c_str(), &a6) == 1;
                if (ok && !prefix.empty()) {
                    bool digits = std::all_of(prefix.begin(), prefix.end(), ::isdigit);
                    if (!digits) ok = false;
                }
                if (!ok) bad.push_back(entry);
            }
            if (!bad.empty()) {
                std::string joined;
                for (size_t i = 0; i < bad.size(); ++i) {
                    if (i) joined += ", ";
                    joined += bad[i];
                }
                errors[key] = "IP/CIDR 不合法：" + joined;
            } else {
                clean[key] = [&] {
                    std::string s;
                    for (const auto &h : split_csv(value)) {
                        if (!s.empty()) s += ",";
                        s += h;
                    }
                    return s;
                }();
            }
        } else if (key == "HTTP_PROXY" || key == "HTTPS_PROXY") {
            if (value.empty()) {
                clean[key] = "";
            } else {
                auto pos = value.find("://");
                std::string scheme = pos == std::string::npos ? "" : value.substr(0, pos);
                std::string rest = pos == std::string::npos ? "" : value.substr(pos + 3);
                std::string hostport = rest.substr(0, rest.find('/'));
                std::string hostpart = hostport.substr(0, hostport.rfind(':'));
                std::string portpart = hostport.find(':') == std::string::npos
                                           ? ""
                                           : hostport.substr(hostport.rfind(':') + 1);
                bool port_ok = true;
                if (!portpart.empty()) {
                    bool digits = std::all_of(portpart.begin(), portpart.end(), ::isdigit);
                    port_ok = digits && !portpart.empty() &&
                              std::stoi(portpart) >= 0 && std::stoi(portpart) <= 65535;
                }
                if ((scheme != "http" && scheme != "https" && scheme != "socks5" &&
                     scheme != "socks5h") ||
                    hostpart.empty()) {
                    errors[key] = "代理须为完整 URL，形如 http://10.0.0.1:8080";
                } else if (!port_ok) {
                    errors[key] = "代理端口不合法";
                } else {
                    clean[key] = value;
                }
            }
        } else if (key == "NO_PROXY") {
            clean[key] = [&] {
                std::string s;
                for (const auto &h : split_csv(value)) {
                    if (!s.empty()) s += ",";
                    s += h;
                }
                return s;
            }();
        }
    }
    return {clean, errors};
}

#ifdef _WIN32
// SOCKET is UINT_PTR on Windows (not int) and closes with closesocket;
// comm_test.cpp uses the same shim.
using socket_t = SOCKET;
#define CLOSE_SOCKET closesocket
#else
using socket_t = int;
#define CLOSE_SOCKET close
#endif

#ifdef _WIN32
// getaddrinfo/gethostname require Winsock to be initialised (WSAStartup).
void ensure_winsock() {
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    });
}
#endif

std::vector<std::string> local_ipv4_addresses() {
#ifdef _WIN32
    ensure_winsock();
#endif
    std::vector<std::string> addrs;
    char hostname[256] = {0};
    if (gethostname(hostname, sizeof(hostname)) == 0) {
        struct addrinfo hints {};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        struct addrinfo *res = nullptr;
        if (getaddrinfo(hostname, nullptr, &hints, &res) == 0) {
            for (auto *p = res; p; p = p->ai_next) {
                char buf[INET_ADDRSTRLEN] = {0};
                auto *sa = reinterpret_cast<struct sockaddr_in *>(p->ai_addr);
                if (inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf))) {
                    std::string ip(buf);
                    if (ip.rfind("127.", 0) != 0 &&
                        std::find(addrs.begin(), addrs.end(), ip) == addrs.end())
                        addrs.push_back(ip);
                }
            }
            freeaddrinfo(res);
        }
    }
    if (addrs.empty()) {
        socket_t fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd != static_cast<socket_t>(-1)) {
            struct sockaddr_in dest {};
            dest.sin_family = AF_INET;
            dest.sin_port = htons(80);
            inet_pton(AF_INET, "8.8.8.8", &dest.sin_addr);
            if (connect(fd, reinterpret_cast<struct sockaddr *>(&dest), sizeof(dest)) == 0) {
                struct sockaddr_in local {};
                socklen_t len = sizeof(local);
                if (getsockname(fd, reinterpret_cast<struct sockaddr *>(&local), &len) == 0) {
                    char buf[INET_ADDRSTRLEN] = {0};
                    if (inet_ntop(AF_INET, &local.sin_addr, buf, sizeof(buf))) {
                        std::string ip(buf);
                        if (ip.rfind("127.", 0) != 0) addrs.push_back(ip);
                    }
                }
            }
            CLOSE_SOCKET(fd);
        }
    }
    return addrs;
}

nlohmann::json network_snapshot() {
    auto running = net_running();
    std::map<std::string, std::string> file_values;
    try {
        file_values = read_file_values();
    } catch (...) {
        file_values = {};
    }
    nlohmann::json values = nlohmann::json::object();
    for (const auto &k : kNetKeys) {
        auto it = file_values.find(k);
        if (it != file_values.end()) values[k] = it->second;
        else if (running.count(k)) values[k] = running[k];
        else values[k] = kNetDefaults.at(k);
    }
    std::vector<std::string> pending;
    for (const auto &k : kNetKeys) {
        auto it = file_values.find(k);
        std::string run = running.count(k) ? running[k] : kNetDefaults.at(k);
        if (it != file_values.end() && it->second != run) pending.push_back(k);
    }
    std::string port = running.count("PORT") ? running["PORT"] : values["PORT"].get<std::string>();
    std::string host = running.count("HOST") ? running["HOST"] : values["HOST"].get<std::string>();
    std::vector<std::string> urls = {"http://127.0.0.1:" + port + "/ui"};
    if (host == "0.0.0.0")
        for (const auto &ip : local_ipv4_addresses()) urls.push_back("http://" + ip + ":" + port + "/ui");
    nlohmann::json out;
    out["values"] = values;
    out["pending_restart"] = pending;
    out["access_urls"] = urls;
    out["env_file"] = env_file_path();
    return out;
}

// TCP connect with timeout; returns {ok, detail}.
std::pair<bool, std::string> tcp_connect(const std::string &host, int port, double timeout_s) {
#ifdef _WIN32
    ensure_winsock();
#endif
    auto t0 = std::chrono::steady_clock::now();
    struct addrinfo hints {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = nullptr;
    int gai_rc = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res);
    if (gai_rc != 0) {
#ifdef _WIN32
        std::string err_str(gai_strerrorA(gai_rc));
#else
        std::string err_str(gai_strerror(gai_rc));
#endif
        std::string msg = "gaierror: [Errno " + std::to_string(gai_rc) + "] " + err_str;
        return {false, msg};
    }
    bool ok = false;
    std::string detail;
    for (auto *p = res; p; p = p->ai_next) {
        socket_t fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd == static_cast<socket_t>(-1)) continue;
#ifdef _WIN32
        // SO_RCVTIMEO/SO_SNDTIMEO take a DWORD (milliseconds) on Windows,
        // not struct timeval; suseconds_t does not exist on MSVC.
        DWORD timeout_ms = static_cast<DWORD>(timeout_s * 1000.0);
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<const char *>(&timeout_ms), sizeof(timeout_ms));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO,
                   reinterpret_cast<const char *>(&timeout_ms), sizeof(timeout_ms));
#else
        struct timeval tv;
        tv.tv_sec = static_cast<time_t>(timeout_s);
        tv.tv_usec = static_cast<suseconds_t>((timeout_s - tv.tv_sec) * 1000000);
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) {
            ok = true;
            auto ms = static_cast<int>(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count());
            detail = "TCP 握手成功（" + std::to_string(ms) + " ms）";
            CLOSE_SOCKET(fd);
            break;
        }
        // Python reports socket errors as "{TypeName}: {exc}", e.g.
        // "ConnectionRefusedError: [Errno 111] Connection refused".
#ifdef _WIN32
        // Winsock reports errors via WSAGetLastError, not errno; translate
        // to the POSIX codes the mapping below expects.
        int e = WSAGetLastError();
        if (e == WSAECONNREFUSED) e = ECONNREFUSED;
        else if (e == WSAETIMEDOUT) e = ETIMEDOUT;
        else if (e == WSAECONNRESET) e = ECONNRESET;
        else if (e == WSAECONNABORTED) e = ECONNABORTED;
        else if (e == WSAEHOSTUNREACH) e = EHOSTUNREACH;
        else if (e == WSAENETUNREACH) e = ENETUNREACH;
#else
        int e = errno;
#endif
        std::string ename = "OSError";
        std::string emsg = std::string("[Errno ") + std::to_string(e) + "] " + std::strerror(e);
        if (e == ECONNREFUSED) ename = "ConnectionRefusedError";
        else if (e == ETIMEDOUT) { ename = "TimeoutError"; emsg = "timed out"; }
        else if (e == ECONNRESET) ename = "ConnectionResetError";
        else if (e == ECONNABORTED) ename = "ConnectionAbortedError";
        detail = ename + ": " + emsg;
        CLOSE_SOCKET(fd);
    }
    freeaddrinfo(res);
    if (!ok && detail.empty()) detail = "Connection failed";
    return {ok, detail};
}

nlohmann::json dns_lookup(const std::string &name) {
    auto t0 = std::chrono::steady_clock::now();
    auto ms = [&] {
        return static_cast<int>(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                .count());
    };
    struct addrinfo hints {};
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = nullptr;
    int rc = getaddrinfo(name.c_str(), nullptr, &hints, &res);
    nlohmann::json out;
    out["name"] = name;
    if (rc != 0) {
        out["ok"] = false;
        out["addresses"] = nlohmann::json::array();
        out["kinds"] = nlohmann::json::array();
        out["ms"] = ms();
        out["error"] = gai_strerror(rc);
        return out;
    }
    std::vector<std::string> addresses, kinds;
    for (auto *p = res; p; p = p->ai_next) {
        char buf[INET6_ADDRSTRLEN] = {0};
        std::string addr;
        if (p->ai_family == AF_INET) {
            auto *sa = reinterpret_cast<struct sockaddr_in *>(p->ai_addr);
            if (inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf))) addr = buf;
        } else if (p->ai_family == AF_INET6) {
            auto *sa = reinterpret_cast<struct sockaddr_in6 *>(p->ai_addr);
            if (inet_ntop(AF_INET6, &sa->sin6_addr, buf, sizeof(buf))) addr = buf;
        }
        if (addr.empty() ||
            std::find(addresses.begin(), addresses.end(), addr) != addresses.end())
            continue;
        addresses.push_back(addr);
        kinds.push_back(p->ai_family == AF_INET6 ? "IPv6" : "IPv4");
    }
    freeaddrinfo(res);
    out["ok"] = !addresses.empty();
    out["addresses"] = addresses;
    out["kinds"] = kinds;
    out["ms"] = ms();
    out["error"] = "";
    return out;
}

std::vector<nlohmann::json> diagnose_network(const std::map<std::string, std::string> &vals,
                                             const std::optional<std::string> &target,
                                             db::Db &db) {
    std::vector<nlohmann::json> checks;
    auto add = [&](const std::string &name, const std::string &status,
                   const std::string &detail) {
        nlohmann::json c;
        c["name"] = name;
        c["status"] = status;
        c["detail"] = detail;
        checks.push_back(c);
    };
    std::string port_raw = vals.count("PORT") ? vals.at("PORT") : kNetDefaults.at("PORT");
    int port = 8000;
    bool digits = !port_raw.empty() &&
                  std::all_of(port_raw.begin(), port_raw.end(), ::isdigit);
    if (digits) port = std::stoi(port_raw);
    auto [ok, detail] = tcp_connect("127.0.0.1", port, 2.0);
    add("本机服务端口 " + std::to_string(port), ok ? "ok" : "fail",
        ok ? detail : "本机 " + std::to_string(port) + " 端口无响应（" + detail + "）");
    auto ips = local_ipv4_addresses();
    std::string host = vals.count("HOST") ? vals.at("HOST") : kNetDefaults.at("HOST");
    if (host == "0.0.0.0") {
        std::string joined;
        for (size_t i = 0; i < ips.size(); ++i) {
            if (i) joined += ", ";
            joined += ips[i];
        }
        add("网卡与局域网 IP", ips.empty() ? "warn" : "ok",
            ips.empty() ? "监听 0.0.0.0 但未发现非回环 IPv4 地址" : "局域网地址：" + joined);
    } else {
        std::string joined;
        for (size_t i = 0; i < ips.size(); ++i) {
            if (i) joined += ", ";
            joined += ips[i];
        }
        add("网卡与局域网 IP", "ok",
            "仅本机监听（127.0.0.1）" + (ips.empty() ? "" : "；本机局域网地址：" + joined));
    }
    auto dns = dns_lookup("github.com");
    bool dns_ok = dns["ok"].get<bool>();
    std::string dns_detail;
    if (dns_ok) {
        std::string joined;
        for (const auto &a : dns["addresses"]) {
            if (!joined.empty()) joined += ", ";
            joined += a.get<std::string>();
        }
        dns_detail = joined + "（" + std::to_string(dns["ms"].get<int>()) + " ms）";
    } else {
        dns_detail = "解析失败：" + dns["error"].get<std::string>();
    }
    add("DNS 解析（github.com）", dns_ok ? "ok" : "fail", dns_detail);
    std::map<std::string, std::string> proxies;
    for (const char *k : {"HTTP_PROXY", "HTTPS_PROXY"}) {
        auto it = vals.find(k);
        if (it != vals.end() && !it->second.empty()) proxies[k] = it->second;
    }
    if (proxies.empty()) {
        add("代理", "ok", "未配置代理（直连）");
    } else {
        for (const auto &[key, url] : proxies) {
            auto pos = url.find("://");
            std::string scheme = pos == std::string::npos ? "" : url.substr(0, pos);
            std::string rest = pos == std::string::npos ? "" : url.substr(pos + 3);
            std::string hostport = rest.substr(0, rest.find('/'));
            auto colon = hostport.rfind(':');
            std::string phost = colon == std::string::npos ? hostport : hostport.substr(0, colon);
            int pport = 80;
            if (colon != std::string::npos) {
                try {
                    pport = std::stoi(hostport.substr(colon + 1));
                } catch (...) {
                    pport = scheme == "https" ? 443 : 80;
                }
            } else {
                pport = scheme == "https" ? 443 : 80;
            }
            auto [pok, pdetail] = tcp_connect(phost, pport, 3.0);
            add("代理可达（" + key + "）", pok ? "ok" : "fail",
                phost + ":" + std::to_string(pport) + " " + pdetail);
        }
    }
    if (target) {
        std::string t = *target;
        std::string name = "目标连通性（" + t + "）";
        auto sep = t.rfind(':');
        std::string thost = sep == std::string::npos ? "" : t.substr(0, sep);
        std::string port_raw2 = sep == std::string::npos ? "" : t.substr(sep + 1);
        bool port_digits = !port_raw2.empty() &&
                           std::all_of(port_raw2.begin(), port_raw2.end(), ::isdigit);
        if (sep == std::string::npos || !port_digits) {
            add(name, "fail", "目标格式应为 主机:端口");
        } else {
            int tport = std::stoi(port_raw2);
            // SSRF guard: registered gateway/TAG or loopback/public only.
            std::string err;
            std::string probe = thost + ":" + std::to_string(tport);
            // Proxies are allowed without the probe check (mirrors Python).
            std::set<std::string> proxy_hosts;
            for (const auto &[k, url] : proxies) {
                (void)k;
                auto pos = url.find("://");
                std::string rest = pos == std::string::npos ? "" : url.substr(pos + 3);
                std::string hp = rest.substr(0, rest.find('/'));
                auto c2 = hp.rfind(':');
                proxy_hosts.insert(c2 == std::string::npos ? hp : hp.substr(0, c2));
            }
            if (proxy_hosts.count(thost)) {
                auto [tok, tdetail] = tcp_connect(thost, tport, 3.0);
                add(name, tok ? "ok" : "fail", tdetail);
            } else if (!ssrf::check_probe_target(db, probe, err)) {
                add(name, "fail", "目标未通过校验：" + err);
            } else {
                auto [tok, tdetail] = tcp_connect(thost, tport, 3.0);
                add(name, tok ? "ok" : "fail", tdetail);
            }
        }
    }
    return checks;
}

void SystemController::getNetwork(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_superuser(req, err)) return callback(err);
    callback(json_response(200, network_snapshot()));
}

void SystemController::putNetwork(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json values;
        if (body->contains("values") && body->at("values").is_object())
            values = body->at("values");
        if (values.is_null() || !values.is_object() || values.empty())
            return error_response(422, "请求体应为 {values: {...}, confirm_lan: bool}");
        std::map<std::string, std::string> current;
        try {
            current = read_file_values();
        } catch (...) {
            current = {};
        }
        std::map<std::string, std::string> merged = kNetDefaults;
        for (const auto &[k, v] : current) merged[k] = v;
        bool confirm_lan = body->value("confirm_lan", false);
        auto [clean, errors] = normalize_network(values, merged,
                                                 app_context().settings.test_admin_default,
                                                 confirm_lan);
        if (!errors.empty()) {
            nlohmann::json detail;
            detail["message"] = "网络配置不合法，未保存";
            detail["errors"] = errors;
            return json_response(422, nlohmann::json{{"detail", detail}});
        }
        std::map<std::string, std::string> changes;
        for (const auto &[k, v] : clean) {
            std::string old = current.count(k) ? current[k] : kNetDefaults.at(k);
            if (old != v) changes[k] = v;
        }
        if (!changes.empty()) {
            if (!write_env_values(changes)) {
                return error_response(500,
                                      "没有权限写配置文件 aims.env：请以管理员身份运行 "
                                      "tools\\Edit-AimsConfig.ps1，或让后端以执行安装的同一账号运行");
            }
            nlohmann::json detail;
            nlohmann::json ch = nlohmann::json::object();
            for (const auto &[k, v] : changes) {
                nlohmann::json item;
                item["old"] = current.count(k) ? current[k] : kNetDefaults.at(k);
                item["new"] = v;
                ch[k] = item;
            }
            detail["changes"] = ch;
            std::string ids;
            for (const auto &[k, _] : changes) {
                if (!ids.empty()) ids += ",";
                ids += k;
            }
            if (ids.size() > 50) ids = ids.substr(0, 50);
            AppContext &ctx = app_context();
            audit::record(*ctx.db, actor->user.id, "NETWORK_CONFIG_UPDATE", "aims.env", ids,
                          detail.dump(), client_ip(req));
            ctx.db->commit();
        }
        auto snap = network_snapshot();
        std::vector<std::string> changed;
        for (const auto &[k, _] : changes) changed.push_back(k);
        std::sort(changed.begin(), changed.end());
        nlohmann::json out;
        out["changed"] = changed;
        out["restart_required"] = !snap["pending_restart"].empty();
        for (auto it = snap.begin(); it != snap.end(); ++it) out[it.key()] = it.value();
        return json_response(200, out);
    });
}

void SystemController::testNetwork(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        nlohmann::json payload = nlohmann::json::object();
        if (!req->getBody().empty()) {
            try {
                payload = nlohmann::json::parse(req->getBody());
            } catch (...) {
                payload = nlohmann::json::object();
            }
        }
        std::map<std::string, std::string> vals = kNetDefaults;
        try {
            for (const auto &[k, v] : read_file_values()) vals[k] = v;
        } catch (...) {
        }
        if (payload.contains("values") && payload["values"].is_object()) {
            for (auto it = payload["values"].begin(); it != payload["values"].end(); ++it) {
                if (std::find(kNetKeys.begin(), kNetKeys.end(), it.key()) != kNetKeys.end() &&
                    it.value().is_string())
                    vals[it.key()] = it.value().get<std::string>();
            }
        }
        std::optional<std::string> target;
        if (payload.contains("target") && payload["target"].is_string())
            target = payload["target"].get<std::string>();
        AppContext &ctx = app_context();
        auto checks = diagnose_network(vals, target, *ctx.db);
        nlohmann::json detail;
        detail["target"] = target ? nlohmann::json(*target) : nlohmann::json(nullptr);
        audit::record(*ctx.db, actor->user.id, "NETWORK_TEST", "network", "",
                      detail.dump(), client_ip(req));
        ctx.db->commit();
        bool ok = true;
        for (const auto &c : checks)
            if (c["status"].get<std::string>() == "fail") ok = false;
        nlohmann::json out;
        out["checks"] = checks;
        out["ok"] = ok;
        return json_response(200, out);
    });
}

void SystemController::networkDns(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
    drogon::HttpResponsePtr err;
    auto actor = require_superuser(req, err);
    if (!actor) return err;
    uid = actor->user.id;
    auto body = parse_body(req, err);
    if (!body) return err;
    std::vector<std::string> names;
    if (body->contains("names") && body->at("names").is_array()) {
        for (const auto &n : body->at("names"))
            if (n.is_string() && !n.get<std::string>().empty())
                names.push_back(n.get<std::string>());
    } else if (body->contains("name") && body->at("name").is_string() &&
               !body->at("name").get<std::string>().empty()) {
        names.push_back(body->at("name").get<std::string>());
    }
    if (names.size() > 10) names.resize(10);
    if (names.empty())
        return error_response(422, "请提供 name 或 names（最多 10 个）");
    nlohmann::json results = nlohmann::json::array();
    for (const auto &n : names) results.push_back(dns_lookup(n));
    nlohmann::json out;
    out["results"] = results;
    return json_response(200, out);
    });
}

void SystemController::networkGateways(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto actor = require_superuser(req, err);
        if (!actor) return err;
        uid = actor->user.id;
        AppContext &ctx = app_context();
        auto rows = ctx.db->query(
            "SELECT id, gateway_code, name, ip_address, port, protocol, status FROM "
            "gateways ORDER BY id LIMIT 200",
            {});
        nlohmann::json results = nlohmann::json::array();
        int64_t reachable = 0;
        std::vector<std::string> unreachable;
        for (const auto &g : rows) {
            std::string host = sql::cell_str(g, 3).value_or("");
            auto port = sql::cell_int(g, 4);
            nlohmann::json item;
            item["id"] = sql::cell_int(g, 0).value_or(0);
            item["code"] = sql::cell_str(g, 1).value_or("");
            item["name"] = sql::cell_str(g, 2).value_or("");
            item["host"] = host;
            item["ip_address"] = host;
            item["port"] = sql::cell_json_int(g, 4);
            item["protocol"] = sql::cell_str(g, 5).value_or("");
            item["status"] = sql::cell_str(g, 6).value_or("");
            bool ok = false;
            std::string detail;
            if (host.empty()) {
                detail = "未登记 IP 地址";
            } else if (!port || *port <= 0 || *port >= 65536) {
                detail = "端口不合法：" + (port ? std::to_string(*port) : std::string("null"));
            } else {
                auto [cok, cdetail] = tcp_connect(host, static_cast<int>(*port), 2.0);
                ok = cok;
                detail = cdetail;
            }
            item["ok"] = ok;
            item["detail"] = detail;
            if (ok) ++reachable;
            else if (unreachable.size() < 50)
                unreachable.push_back(sql::cell_str(g, 1).value_or(""));
            results.push_back(item);
        }
        nlohmann::json detail;
        detail["count"] = static_cast<int64_t>(results.size());
        detail["unreachable"] = unreachable;
        audit::record(*ctx.db, actor->user.id, "NETWORK_GATEWAY_CHECK", "gateways", "",
                      detail.dump(), client_ip(req));
        ctx.db->commit();
        nlohmann::json out;
        out["results"] = results;
        out["total"] = static_cast<int64_t>(results.size());
        out["reachable"] = reachable;
        return json_response(200, out);
    });
}

// --- audit logs -------------------------------------------------------------
void SystemController::listAuditLogs(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_superuser(req, err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 50;
    if (!query_page(req, 50, skip, limit, problems))
        return callback(problems_response(problems));
    std::string action = req->getParameter("action");
    if (action.size() > 100) {
        val::add_problem(problems, "string_too_long", val::loc("query", "action"),
                         "String should have at most 100 characters",
                         nlohmann::json(action), nlohmann::json{{"max_length", 100}});
        return callback(problems_response(problems));
    }
    std::string user_id = req->getParameter("user_id");
    AppContext &ctx = app_context();
    std::string sql = "SELECT id, user_id, action, entity, entity_id, detail, ip_address, "
                      "created_at FROM audit_logs";
    db::Params params;
    std::vector<std::string> conds;
    if (!action.empty()) {
        conds.push_back("action = ?");
        params.push_back(action);
    }
    if (!user_id.empty()) {
        conds.push_back("user_id = ?");
        params.push_back(user_id);
    }
    if (!conds.empty()) {
        sql += " WHERE ";
        for (size_t i = 0; i < conds.size(); ++i) {
            if (i) sql += " AND ";
            sql += conds[i];
        }
    }
    sql += " ORDER BY id DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(skip));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(sql, params)) out.push_back(audit_json(r));
    callback(json_response(200, out));
}

void SystemController::exportAudit(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_permission(req, "audit.export", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    std::string format = req->getParameter("format");
    if (format.empty()) format = "json";
    if (format != "json" && format != "csv") {
        val::add_problem(problems, "string_pattern_mismatch", val::loc("query", "format"),
                         "String should match pattern '^(json|csv)$'",
                         nlohmann::json(format));
        return callback(problems_response(problems));
    }
    int64_t limit = 1000;
    bool ok = val::query_int(req, "limit", 1000, 1, 10000, limit, problems);
    std::string action = req->getParameter("action");
    if (action.size() > 100) {
        val::add_problem(problems, "string_too_long", val::loc("query", "action"),
                         "String should have at most 100 characters",
                         nlohmann::json(action), nlohmann::json{{"max_length", 100}});
        ok = false;
    }
    std::string user_id = req->getParameter("user_id");
    std::string start_s = req->getParameter("start");
    std::string end_s = req->getParameter("end");
    std::optional<std::string> start_db, end_db;
    if (!start_s.empty()) {
        auto tp = util::parse_datetime(start_s);
        if (!tp) {
            val::add_problem(problems, "datetime_parsing", val::loc("query", "start"),
                             "Input should be a valid date or datetime, invalid character in "
                             "year",
                             nlohmann::json(start_s));
            ok = false;
        } else {
            start_db = util::format_db(*tp);
        }
    }
    if (!end_s.empty()) {
        auto tp = util::parse_datetime(end_s);
        if (!tp) {
            val::add_problem(problems, "datetime_parsing", val::loc("query", "end"),
                             "Input should be a valid date or datetime, invalid character in "
                             "year",
                             nlohmann::json(end_s));
            ok = false;
        } else {
            end_db = util::format_db(*tp);
        }
    }
    if (!ok) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    std::string sql = "SELECT id, user_id, action, entity, entity_id, detail, ip_address, "
                      "created_at FROM audit_logs";
    db::Params params;
    std::vector<std::string> conds;
    if (!action.empty()) {
        conds.push_back("action = ?");
        params.push_back(action);
    }
    if (!user_id.empty()) {
        conds.push_back("user_id = ?");
        params.push_back(user_id);
    }
    if (start_db) {
        conds.push_back("created_at >= ?");
        params.push_back(*start_db);
    }
    if (end_db) {
        conds.push_back("created_at <= ?");
        params.push_back(*end_db);
    }
    if (!conds.empty()) {
        sql += " WHERE ";
        for (size_t i = 0; i < conds.size(); ++i) {
            if (i) sql += " AND ";
            sql += conds[i];
        }
    }
    sql += " ORDER BY id DESC LIMIT ?";
    params.push_back(std::to_string(limit));
    auto rows = ctx.db->query(sql, params);
    int retention = retention_days(*ctx.db, "audit_log_retention_days", 730);
    auto exported_at = util::now_utc();
    nlohmann::json items = nlohmann::json::array();
    for (const auto &r : rows) items.push_back(audit_json(r));
    if (format == "csv") {
        std::string csv = "id,created_at,user_id,action,entity,entity_id,ip_address,detail\n";
        auto esc = [](const std::string &s) {
            if (s.find_first_of(",\"\n\r") == std::string::npos) return s;
            std::string out = "\"";
            for (char c : s) {
                if (c == '"') out += "\"\"";
                else out += c;
            }
            return out + "\"";
        };
        for (const auto &it : items) {
            std::string detail;
            if (!it["detail"].is_null()) detail = it["detail"].dump();
            auto created = it["created_at"].is_null()
                               ? std::string("")
                               : it["created_at"].get<std::string>();
            csv += std::to_string(it["id"].get<int64_t>()) + "," + esc(created) + "," +
                   (it["user_id"].is_null() ? std::string("")
                                            : std::to_string(it["user_id"].get<int64_t>())) +
                   "," + esc(it["action"].get<std::string>()) + "," +
                   esc(it["entity"].is_null() ? std::string("")
                                              : it["entity"].get<std::string>()) +
                   "," +
                   esc(it["entity_id"].is_null() ? std::string("")
                                                 : it["entity_id"].get<std::string>()) +
                   "," +
                   esc(it["ip_address"].is_null() ? std::string("")
                                                   : it["ip_address"].get<std::string>()) +
                   "," + esc(detail) + "\n";
        }
        std::string db_ts = util::format_db(exported_at);
        std::string fname = "aims-audit-export-" + db_ts.substr(0, 4) + db_ts.substr(5, 2) +
                            db_ts.substr(8, 2) + "-" + db_ts.substr(11, 2) +
                            db_ts.substr(14, 2) + db_ts.substr(17, 2) + ".csv";
        auto resp = drogon::HttpResponse::newHttpResponse();
        resp->setStatusCode(drogon::k200OK);
        resp->setContentTypeCode(drogon::CT_TEXT_CSV);
        resp->setBody(csv);
        resp->addHeader("Content-Disposition", "attachment; filename=\"" + fname + "\"");
        return callback(resp);
    }
    nlohmann::json out;
    out["retention_days"] = retention;
    out["exported_at"] = sql::iso_plus00(exported_at);
    out["count"] = static_cast<int64_t>(items.size());
    nlohmann::json filters;
    filters["action"] = action.empty() ? nlohmann::json(nullptr) : nlohmann::json(action);
    filters["user_id"] =
        user_id.empty() ? nlohmann::json(nullptr) : nlohmann::json(std::stoll(user_id));
    filters["start"] = start_s.empty() ? nlohmann::json(nullptr) : nlohmann::json(start_s);
    filters["end"] = end_s.empty() ? nlohmann::json(nullptr) : nlohmann::json(end_s);
    out["filters"] = filters;
    out["rows"] = items;
    callback(json_response(200, out));
}

// --- components / metrics ---------------------------------------------------
double dir_size_mb(const std::filesystem::path &p) {
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) return -1;
    double total = 0;
    for (auto it = std::filesystem::recursive_directory_iterator(p, ec);
         it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (it->is_regular_file(ec)) total += static_cast<double>(it->file_size(ec));
    }
    return std::round(total / (1024.0 * 1024.0) * 10.0) / 10.0;
}

void SystemController::listComponents(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_user(req, err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json components = nlohmann::json::array();
#ifdef _WIN32
    // Windows has no uname(2): report the processor architecture instead.
    std::string machine = "unknown";
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    switch (si.wProcessorArchitecture) {
        case PROCESSOR_ARCHITECTURE_AMD64: machine = "x86_64"; break;
        case PROCESSOR_ARCHITECTURE_ARM64: machine = "ARM64"; break;
        case PROCESSOR_ARCHITECTURE_INTEL: machine = "x86"; break;
        default: break;
    }
#else
    struct utsname un {};
    uname(&un);
    std::string machine = un.machine;
#endif
    std::string cwd = std::filesystem::current_path().string();
    auto comp = [&](const std::string &name, const std::string &category,
                    const nlohmann::json &version, const nlohmann::json &arch,
                    const nlohmann::json &path, const std::string &status,
                    const std::string &license) {
        nlohmann::json c;
        c["name"] = name;
        c["category"] = category;
        c["version"] = version;
        c["arch"] = arch;
        c["path"] = path;
        c["status"] = status;
        c["license"] = license;
        return c;
    };
    nlohmann::json backend = comp("Backend (FastAPI)", "service", "1.0.14", machine, cwd,
                                  "running", "proprietary");
    backend["python"] = nullptr;
    components.push_back(backend);
    nlohmann::json pg = comp("PostgreSQL", "database", nullptr, nullptr, nullptr,
                             "not-applicable", "PostgreSQL Licence");
    pg["database_size"] = nullptr;
    components.push_back(pg);
    components.push_back(comp("pgvector", "extension", nullptr, nullptr, nullptr,
                              "not-installed", "PostgreSQL Licence"));
    // The C++ binary embeds the local llama.cpp engine (stage 3), so it is
    // installed here even though there is no Python llama_cpp package.
    components.push_back(comp("AI Engine (llama.cpp)", "service", nullptr, nullptr, nullptr,
                              "installed", "MIT"));
    // Python checks app/frontend.html (status_service.py parents[2] is app/),
    // NOT the repo-root frontend.html — mirror that path exactly, even
    // though the single-file frontend actually lives at the repo root.
    std::filesystem::path frontend = std::filesystem::current_path() / "app" / "frontend.html";
    bool fe_exists = std::filesystem::exists(frontend);
    components.push_back(comp("Frontend (单文件应用)", "resource", nullptr, nullptr,
                              fe_exists ? nlohmann::json(frontend.string()) : nlohmann::json(nullptr),
                              fe_exists ? "installed" : "missing", "proprietary"));
    std::filesystem::path root;
    {
        std::string sp = ctx.settings.sqlite_path();
        root = sp.empty() ? std::filesystem::current_path()
                          : std::filesystem::path(sp).parent_path();
    }
    nlohmann::json usage;
    for (const char *sub : {"Models", "Logs", "Backup", "Database"}) {
        double mb = dir_size_mb(root / sub);
        std::string key = std::string(sql::lower_ascii(sub)) + "_mb";
        usage[key] = mb < 0 ? nlohmann::json(nullptr) : nlohmann::json(mb);
    }
    nlohmann::json out;
    out["app_version"] = "1.0.14";
    out["python_version"] = nullptr;
#ifdef _WIN32
    out["platform"] = "Windows " + machine;
#else
    out["platform"] = std::string(un.sysname) + " " + un.release;
#endif
    out["components"] = components;
    out["disk_usage"] = usage;
    callback(json_response(200, out));
}

void SystemController::runtimeMetrics(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_superuser(req, err)) return callback(err);
    std::string format = req->getParameter("format");
    if (format.empty()) format = "json";
    if (format != "json" && format != "prometheus") {
        nlohmann::json problems = nlohmann::json::array();
        val::add_problem(problems, "string_pattern_mismatch", val::loc("query", "format"),
                         "String should match pattern '^(json|prometheus)$'",
                         nlohmann::json(format));
        return callback(problems_response(problems));
    }
    AppContext &ctx = app_context();
    if (format == "prometheus") {
        auto resp = drogon::HttpResponse::newHttpResponse();
        resp->setStatusCode(drogon::k200OK);
        resp->setContentTypeCode(drogon::CT_TEXT_PLAIN);
        resp->addHeader("Cache-Control", "no-store");
        resp->setBody(metrics::prometheus_text());
        return callback(resp);
    }
    nlohmann::json snap = metrics::snapshot_json();
    nlohmann::json database;
    database["dialect"] = ctx.db->is_sqlite() ? "sqlite" : "postgresql";
    database["pool"] = nullptr;
    snap["database"] = database;
    callback(json_response(200, snap));
}

}  // namespace aims::http
