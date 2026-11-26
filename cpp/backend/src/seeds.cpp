// Seeding — see seeds.h.
#include "seeds.h"

#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>

#include "crypto_bcrypt.h"
#include "secure_random.h"
#include "logger.h"
#include "password_policy.h"

namespace aims::seeds {
namespace {

const char *kPageIds[] = {"dash", "dev", "comm", "alarm", "data", "danal",
                          "ai",   "know", "tpl", "maint", "asset", "lab", "ext"};

struct RoleSeed {
    const char *code;
    const char *name;
    const char *desc;
};

const RoleSeed kRoles[] = {
    {"admin", "Administrator", "Full system access"},
    {"engineer", "Engineer", "Device & maintenance operations"},
    {"viewer", "Viewer", "Read-only access"},
    {"operator", "Operator", "Read-only, acknowledge alarms"},
    {"maintainer", "Maintainer", "Calibration and maintenance operations"},
};

struct PermSeed {
    const char *code;
    const char *name;
    const char *module;
};

const PermSeed kOpPerms[] = {
    {"device.read", "Device read", "device"},
    {"device.write", "Device write", "device"},
    {"tag.read", "TAG read", "tag"},
    {"tag.write", "TAG write", "tag"},
    {"communication.read", "Communication read", "communication"},
    {"communication.write", "Communication write", "communication"},
    {"measurement.read", "Measurement read", "measurement"},
    {"measurement.write", "Measurement write", "measurement"},
    {"measurement.import", "Measurement import", "measurement"},
    {"alarm.ack", "Acknowledge alarm", "alarm"},
    {"alarm.close", "Close alarm", "alarm"},
    {"alarm.rule.write", "Manage alarm rules", "alarm"},
    {"alarm.write", "Create alarm", "alarm"},
    {"asset.write", "Write asset", "asset"},
    {"lab.write", "Write lab sample", "lab"},
    {"template.write", "Write template", "template"},
    {"analysis.write", "Write analysis dataset", "analysis"},
    {"maintenance.write", "Write maintenance record", "maintenance"},
    {"calibration.write", "Write calibration parameters", "maintenance"},
    {"data.delete", "Delete measurement data", "measurement"},
    {"audit.export", "Export audit logs", "system"},
    {"maintenance.create", "Create work order", "maintenance"},
    {"maintenance.close", "Close work order", "maintenance"},
    {"knowledge.write", "Knowledge write", "knowledge"},
    {"ai.run", "Run AI", "ai"},
    {"ai.admin", "AI administration", "ai"},
    {"ai.feedback", "AI feedback", "ai"},
};

struct RolePerms {
    const char *role;
    const char *codes[25];
};

const RolePerms kRolePerms[] = {
    {"operator",
     {"device.read", "tag.read", "communication.read", "measurement.read", "alarm.ack", nullptr}},
    {"maintainer",
     {"device.read", "tag.read", "communication.read", "measurement.read", "alarm.ack",
      "alarm.close", "maintenance.create", "maintenance.close", "calibration.write",
      "maintenance.write", nullptr}},
    {"engineer",
     {"device.read", "device.write", "tag.read", "tag.write", "communication.read",
      "communication.write", "measurement.read", "measurement.write", "measurement.import",
      "alarm.ack", "alarm.close", "alarm.rule.write", "alarm.write", "calibration.write",
      "maintenance.create", "maintenance.close", "maintenance.write", "knowledge.write",
      "ai.run", "ai.feedback", "asset.write", "lab.write", "template.write",
      "analysis.write", nullptr}},
};

std::optional<int64_t> role_id(db::Db &db, const std::string &code) {
    auto v = db.query_scalar("SELECT id FROM roles WHERE code=?", {code});
    if (!v) return std::nullopt;
    return std::stoll(*v);
}

std::optional<int64_t> perm_id(db::Db &db, const std::string &code) {
    auto v = db.query_scalar("SELECT id FROM permissions WHERE code=?", {code});
    if (!v) return std::nullopt;
    return std::stoll(*v);
}

void grant(db::Db &db, int64_t role, int64_t perm) {
    auto exists = db.query_scalar(
        "SELECT 1 FROM role_permissions WHERE role_id=? AND permission_id=?",
        {std::to_string(role), std::to_string(perm)});
    if (!exists) {
        db.exec_params("INSERT INTO role_permissions (role_id, permission_id) VALUES (?, ?)",
                       {std::to_string(role), std::to_string(perm)});
    }
}

std::string new_bootstrap_password(int length = 16) {
    // Alphabet from app/deploy/conf.py new_bootstrap_password (no look-alikes).
    static const char kAlphabet[] =
        "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
    return secure::random_string(std::string_view(kAlphabet, sizeof(kAlphabet) - 1),
                                 static_cast<size_t>(length));
}

std::filesystem::path config_dir_for_db(const std::string &db_path) {
    std::filesystem::path p(db_path);
    std::filesystem::path dir = p.parent_path();
    // Installed layout (Python app/deploy/paths.py): the database lives in
    // <data root>/Database/aims.db and first-login.txt lives in
    // <data root>/Config/first-login.txt — NOT in Database/Config. The old
    // code always used <db dir>/Config, which put the file in
    // Database/Config where the installer shortcut never looks.
    if (dir.filename().string() == "Database") dir = dir.parent_path();
    return dir / "Config";
}

void write_first_login(const Settings &settings, const std::string &username,
                       const std::string &password) {
    std::string db_path = settings.sqlite_path();
    if (db_path.empty()) return;
    std::filesystem::path p(db_path);
    std::string suffix = p.extension().string();
    if (suffix != ".db" && suffix != ".sqlite" && suffix != ".sqlite3") return;
    std::error_code ec;
    std::filesystem::path config_dir = config_dir_for_db(db_path);
    std::filesystem::create_directories(config_dir, ec);
    std::filesystem::path file = config_dir / "first-login.txt";
    bool is_default = (password == settings.dev_admin_password);
    std::string text =
        "AIMS 首次登录凭据（安装时自动生成）\n"
        "====================================\n"
        "\n"
        // Stage 6: the C++ build has no browser frontend (no frontend.html
        // served); the login window is inside the AIMS desktop app itself.
        "登录入口：桌面快捷方式「AIMS」（桌面应用内登录窗口）\n"
        "\n"
        "用户名：" +
        username +
        "\n"
        "初始密码：" +
        password +
        "\n"
        "\n"
        "重要提示：\n";
    text += is_default
                ? "  1. 这是默认账号：首次登录时系统会要求先在「系统设置 → 修改密码」里改成自己的密码，改完才能使用其他功能。\n"
                : "  1. 首次登录后请立即在「系统设置 → 修改密码」中改成自己的密码。\n";
    text += "  2. 密码修改后本文件内容即失效，建议尽快删除本文件。\n";
    std::ofstream out(file, std::ios::trunc | std::ios::binary);
    if (out) {
        out << text;
        out.close();
        std::filesystem::permissions(file,
                                     std::filesystem::perms::owner_read |
                                         std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::replace, ec);
        log::warn("seeds", "First-login credentials written to " + file.string());
    } else {
        log::warn("seeds", "Could not write first-login.txt; reset the admin password with the CLI.");
    }
}

}  // namespace

std::string first_login_path(const Settings &settings) {
    std::string db_path = settings.sqlite_path();
    if (db_path.empty()) return "";
    std::filesystem::path p(db_path);
    std::string suffix = p.extension().string();
    if (suffix != ".db" && suffix != ".sqlite" && suffix != ".sqlite3") return "";
    return (config_dir_for_db(db_path) / "first-login.txt").string();
}

void seed_roles_permissions(db::Db &db) {
    for (const auto &r : kRoles) {
        if (!role_id(db, r.code)) {
            db.exec_params("INSERT INTO roles (code, name, description) VALUES (?, ?, ?)",
                           {r.code, r.name, r.desc});
        }
    }
    for (const auto &p : kOpPerms) {
        if (!perm_id(db, p.code)) {
            db.exec_params("INSERT INTO permissions (code, name, module) VALUES (?, ?, ?)",
                           {p.code, p.name, p.module});
        }
    }
    for (const auto &rp : kRolePerms) {
        auto rid = role_id(db, rp.role);
        if (!rid) continue;
        for (int i = 0; rp.codes[i] != nullptr; ++i) {
            auto pid = perm_id(db, rp.codes[i]);
            if (pid) grant(db, *rid, *pid);
        }
    }
    // Page permissions: grant to every existing role when first created.
    std::vector<int64_t> new_page_ids;
    for (const char *pid : kPageIds) {
        std::string code = std::string("page.") + pid;
        auto existing = perm_id(db, code);
        if (!existing) {
            db.exec_params("INSERT INTO permissions (code, name, module) VALUES (?, ?, ?)",
                           {code, std::string("Page: ") + pid, "page"});
            auto id = perm_id(db, code);
            if (id) new_page_ids.push_back(*id);
        }
    }
    if (!new_page_ids.empty()) {
        auto roles = db.query("SELECT id FROM roles");
        for (const auto &row : roles) {
            if (row.empty() || !row[0]) continue;
            int64_t rid = std::stoll(*row[0]);
            for (int64_t pid : new_page_ids) grant(db, rid, pid);
        }
    }
    // Admin role gets every permission.
    auto admin = role_id(db, "admin");
    if (admin) {
        auto perms = db.query("SELECT id FROM permissions");
        for (const auto &row : perms) {
            if (row.empty() || !row[0]) continue;
            grant(db, *admin, std::stoll(*row[0]));
        }
    }
}

int disable_legacy_demo_accounts(db::Db &db, const Settings &settings) {
    static const std::pair<const char *, const char *> kLegacy[] = {
        {"admin", "admin123"}, {"admin", "admin"}, {"system", "sys123"},
        {"operator", "op123"}, {"maintainer", "maint123"},
    };
    int disabled = 0;
    for (const auto &[username, password] : kLegacy) {
        std::string admin_name = settings.dev_admin_username.empty() ? "admin"
                                                                      : settings.dev_admin_username;
        if (settings.dev_admin_allowed() && username == admin_name &&
            (std::string(password) == settings.dev_admin_password ||
             std::string(password) == "admin" || std::string(password) == "admin123")) {
            continue;
        }
        auto row = db.query_one("SELECT id, hashed_password FROM users WHERE username=?", {username});
        if (!row || row->size() < 2 || !(*row)[0] || !(*row)[1]) continue;
        if (crypto::bcrypt_checkpw(password, *(*row)[1])) {
            db.exec_params("UPDATE users SET is_active=0 WHERE id=?", {*(*row)[0]});
            db.exec_params(
                "UPDATE refresh_tokens SET revoked_at=? WHERE user_id=? AND revoked_at IS NULL",
                {util::format_db(util::now_utc()), *(*row)[0]});
            log::error("seeds", std::string("Account '") + username +
                                  "' still used its default demo password: it has been DISABLED.");
            ++disabled;
        }
    }
    return disabled;
}

std::string bootstrap_admin(db::Db &db, const Settings &settings) {
    auto any = db.query_scalar("SELECT id FROM users LIMIT 1");
    if (any) return "";
    std::string username = settings.bootstrap_admin_username;
    std::string password = settings.bootstrap_admin_password;
    bool dev_admin = false;
    if (username.empty() || password.empty()) {
        if (settings.dev_admin_allowed()) {
            username = settings.dev_admin_username.empty() ? "admin" : settings.dev_admin_username;
            password = new_bootstrap_password();
            dev_admin = true;
        } else {
            log::warn("seeds", "No users exist and no BOOTSTRAP_ADMIN_* were provided. "
                                "Create the first administrator with the CLI.");
            return "";
        }
    }
    if (!dev_admin) {
        std::string err;
        if (!validate_password_strength(password, username, &err)) {
            throw std::runtime_error("BOOTSTRAP_ADMIN_PASSWORD rejected: " + err);
        }
    }
    std::string hash = crypto::bcrypt_hashpw(password, crypto::bcrypt_gensalt(12));
    db.exec_params(
        "INSERT INTO users (username, hashed_password, full_name, is_active, is_superuser, "
        "must_change_password) VALUES (?, ?, 'System Administrator', 1, 1, 1)",
        {username, hash});
    int64_t uid = db.last_insert_rowid();
    auto admin_role = role_id(db, "admin");
    if (admin_role) {
        db.exec_params("INSERT INTO user_roles (user_id, role_id) VALUES (?, ?)",
                       {std::to_string(uid), std::to_string(*admin_role)});
    }
    if (dev_admin) {
        log::warn("seeds", "First administrator '" + username +
                               "' created with a one-time random password "
                               "(see " +
                               first_login_path(settings) + ").");
        write_first_login(settings, username, password);
        return password;
    }
    log::info("seeds", "Bootstrap administrator '" + username + "' created from injected credentials.");
    return "";
}

void ensure_test_admin(db::Db &db, const Settings &settings) {
    if (!settings.test_admin_active()) return;
    std::string username = settings.dev_admin_username.empty() ? "admin" : settings.dev_admin_username;
    auto row = db.query_one("SELECT id, hashed_password FROM users WHERE username=?", {username});
    if (!row) {
        std::string hash = crypto::bcrypt_hashpw("admin", crypto::bcrypt_gensalt(12));
        db.exec_params(
            "INSERT INTO users (username, hashed_password, full_name, is_active, is_superuser, "
            "must_change_password) VALUES (?, ?, 'Test Administrator', 1, 1, 0)",
            {username, hash});
        int64_t uid = db.last_insert_rowid();
        auto admin_role = role_id(db, "admin");
        if (admin_role) {
            db.exec_params("INSERT INTO user_roles (user_id, role_id) VALUES (?, ?)",
                           {std::to_string(uid), std::to_string(*admin_role)});
        }
        log::warn("seeds", "Test admin '" + username + "' ensured (TEST_ADMIN_DEFAULT, loopback only)");
        return;
    }
    int64_t uid = std::stoll(*(*row)[0]);
    if (!crypto::bcrypt_checkpw("admin", *(*row)[1])) {
        std::string hash = crypto::bcrypt_hashpw("admin", crypto::bcrypt_gensalt(12));
        db.exec_params("UPDATE users SET hashed_password=? WHERE id=?", {hash, std::to_string(uid)});
    }
    db.exec_params(
        "UPDATE users SET is_superuser=1, is_active=1, must_change_password=0 WHERE id=?",
        {std::to_string(uid)});
}

void init_all(db::Db &db, const Settings &settings) {
    db::Transaction tx(db);
    if (!tx.active()) {
        log::error("seeds", "cannot begin transaction: " + db.last_error());
        return;
    }
    seed_roles_permissions(db);
    disable_legacy_demo_accounts(db, settings);
    bootstrap_admin(db, settings);
    ensure_test_admin(db, settings);
    if (!tx.commit()) {
        log::error("seeds", "cannot commit seeds: " + db.last_error());
    }
}

}  // namespace aims::seeds
