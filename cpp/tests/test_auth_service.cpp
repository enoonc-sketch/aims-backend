// Auth service + migration + seed tests against a throwaway SQLite file.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "auth_service.h"
#include "config.h"
#include "crypto_jwt.h"
#include "migrate.h"
#include "password_policy.h"
#include "seeds.h"

using namespace aims;

namespace {
std::string tmp_db_path(const std::string &name) {
    std::filesystem::path p = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove(p, ec);
    std::filesystem::remove(p.parent_path() / "Config" / "first-login.txt", ec);
    return p.string();
}

Settings test_settings(bool test_admin = true) {
    Settings s;
    s.secret_key = "TESTSECRETKEY0123456789abcdefghijklmnopqrstuvwxyz0123456789ABCD";
    s.host = "127.0.0.1";
    s.test_admin_default = test_admin;
    s.rate_limit_enabled = false;
    return s;
}

struct Fixture {
    std::string path;
    std::unique_ptr<db::Db> db;
    Settings settings;
    explicit Fixture(const std::string &name, bool test_admin = true)
        : path(tmp_db_path(name)), settings(test_settings(test_admin)) {
        settings.database_url = "sqlite:///" + path;
        db = db::Db::open(settings.database_url);
        EXPECT_TRUE(db != nullptr);
        EXPECT_TRUE(migrate::ensure_schema(*db));
        seeds::init_all(*db, settings);
    }
    ~Fixture() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

util::TimePoint T(const char *s) { return util::parse_datetime(s).value(); }
}  // namespace

TEST(Migration, FreshDbHasAllTablesAndVersion) {
    Fixture f("aims_stage1_mig.db", false);
    EXPECT_EQ(migrate::current_version(*f.db), "017_task_executions");
    for (const char *t : {"users", "roles", "permissions", "user_roles", "role_permissions",
                          "refresh_tokens", "login_failures", "audit_logs", "devices",
                          "measurements", "alarms", "alarm_rules"}) {
        auto row = f.db->query_one("SELECT name FROM sqlite_master WHERE type='table' AND name=?",
                                   {t});
        EXPECT_TRUE(row.has_value()) << t;
    }
    // Second run is a no-op (idempotent).
    EXPECT_TRUE(migrate::ensure_schema(*f.db));
    EXPECT_EQ(migrate::current_version(*f.db), "017_task_executions");
}

TEST(Seeds, RolesAndPermissions) {
    Fixture f("aims_stage1_seeds.db", false);
    auto roles = f.db->query("SELECT code FROM roles ORDER BY code");
    ASSERT_EQ(roles.size(), 5u);
    // Admin role has every permission (27 ops + 13 pages = 40).
    auto n = f.db->query_scalar(
        "SELECT COUNT(*) FROM role_permissions rp JOIN roles r ON r.id=rp.role_id "
        "WHERE r.code='admin'");
    ASSERT_TRUE(n.has_value());
    EXPECT_EQ(*n, "40");
    auto eng = f.db->query_scalar(
        "SELECT COUNT(*) FROM role_permissions rp JOIN roles r ON r.id=rp.role_id "
        "JOIN permissions p ON p.id=rp.permission_id "
        "WHERE r.code='engineer' AND p.code NOT LIKE 'page.%'");
    EXPECT_EQ(eng.value_or(""), "24");
    auto op = f.db->query_scalar(
        "SELECT COUNT(*) FROM role_permissions rp JOIN roles r ON r.id=rp.role_id "
        "JOIN permissions p ON p.id=rp.permission_id "
        "WHERE r.code='operator' AND p.code NOT LIKE 'page.%'");
    EXPECT_EQ(op.value_or(""), "5");
}

TEST(Seeds, BootstrapRandomAdminAndFirstLogin) {
    Fixture f("aims_stage1_boot.db", false);
    auto row = f.db->query_one("SELECT username, must_change_password FROM users WHERE username='admin'");
    ASSERT_TRUE(row.has_value());
    EXPECT_EQ(row->at(1).value_or(""), "1");
    std::filesystem::path first_login =
        std::filesystem::path(f.path).parent_path() / "Config" / "first-login.txt";
    ASSERT_TRUE(std::filesystem::exists(first_login));
    std::ifstream in(first_login);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(text.find("用户名：admin"), std::string::npos);
}

TEST(Auth, TestAdminLoginAndMe) {
    Fixture f("aims_stage1_auth1.db");
    auto now = T("2026-11-24 08:00:00");
    auto out = auth::login(*f.db, f.settings, "admin", "admin", "127.0.0.1", "test-agent", now);
    ASSERT_EQ(out.status, 200) << out.body.dump();
    EXPECT_EQ(out.body["token_type"], "bearer");
    EXPECT_EQ(out.body["expires_in"], 900);
    EXPECT_EQ(out.body["refresh_expires_in"], 604800);
    EXPECT_EQ(out.body["must_change_password"], false);
    std::string access = out.body["access_token"];
    auto claims = crypto::decode_access_token(access, f.settings.secret_key,
                                              f.settings.jwt_issuer, f.settings.jwt_audience, now);
    ASSERT_TRUE(claims.has_value());
    EXPECT_EQ(claims->username, "admin");
    auto user = auth::find_user_by_username(*f.db, "admin");
    ASSERT_TRUE(user.has_value());
    EXPECT_EQ(std::stoll(claims->sub), user->id);
    auto me = auth::user_out(*f.db, f.settings, *user, claims->pwd_default);
    EXPECT_EQ(me["username"], "admin");
    EXPECT_EQ(me["roles"], nlohmann::json::array({"admin"}));
    EXPECT_EQ(me["permissions"], nlohmann::json::array({"*"}));
    EXPECT_TRUE(me["pages"].is_null());
    EXPECT_EQ(me["must_change_password"], false);
    // last_login_at was set by login.
    EXPECT_FALSE(me["last_login_at"].is_null());
}

TEST(Auth, WrongPasswordAndLockout) {
    Fixture f("aims_stage1_auth2.db");
    auto now = T("2026-11-24 08:00:00");
    for (int i = 0; i < 5; ++i) {
        auto out = auth::login(*f.db, f.settings, "admin", "wrong", "127.0.0.1", "", now);
        EXPECT_EQ(out.status, 401) << i;
    }
    auto locked = auth::login(*f.db, f.settings, "admin", "admin", "127.0.0.1", "", now);
    EXPECT_EQ(locked.status, 429);
    EXPECT_FALSE(locked.retry_after.empty());
    // A different IP is not locked out of the same username.
    auto other_ip = auth::login(*f.db, f.settings, "admin", "admin", "127.0.0.2", "", now);
    EXPECT_EQ(other_ip.status, 200) << other_ip.body.dump();
    // Unknown username costs the same 401 (no enumeration).
    auto unknown = auth::login(*f.db, f.settings, "nobody", "whatever", "127.0.0.3", "", now);
    EXPECT_EQ(unknown.status, 401);
    EXPECT_EQ(unknown.body["detail"], "Incorrect username or password");
}

TEST(Auth, RefreshRotationAndReuse) {
    Fixture f("aims_stage1_auth3.db");
    auto now = T("2026-11-24 08:00:00");
    auto login = auth::login(*f.db, f.settings, "admin", "admin", "127.0.0.1", "", now);
    ASSERT_EQ(login.status, 200);
    std::string rt1 = login.body["refresh_token"];
    auto ref1 = auth::refresh(*f.db, f.settings, rt1, "127.0.0.1", now);
    ASSERT_EQ(ref1.status, 200) << ref1.body.dump();
    std::string rt2 = ref1.body["refresh_token"];
    EXPECT_NE(rt2, rt1);
    // Re-presenting the rotated token is a replay: whole family dies.
    auto replay = auth::refresh(*f.db, f.settings, rt1, "127.0.0.1", now);
    EXPECT_EQ(replay.status, 401);
    // The new token from the same family is dead too.
    auto ref2 = auth::refresh(*f.db, f.settings, rt2, "127.0.0.1", now);
    EXPECT_EQ(ref2.status, 401);
    // Unknown token.
    auto bad = auth::refresh(*f.db, f.settings, std::string(64, 'x'), "127.0.0.1", now);
    EXPECT_EQ(bad.status, 401);
}

TEST(Auth, LogoutRevokesFamily) {
    Fixture f("aims_stage1_auth4.db");
    auto now = T("2026-11-24 08:00:00");
    auto login = auth::login(*f.db, f.settings, "admin", "admin", "127.0.0.1", "", now);
    ASSERT_EQ(login.status, 200);
    std::string rt = login.body["refresh_token"];
    auto user = auth::find_user_by_username(*f.db, "admin");
    auto out = auth::logout(*f.db, f.settings, rt, user, "127.0.0.1", now);
    EXPECT_EQ(out.status, 204);
    auto ref = auth::refresh(*f.db, f.settings, rt, "127.0.0.1", now);
    EXPECT_EQ(ref.status, 401);
    // No token and no user -> 401.
    auto anon = auth::logout(*f.db, f.settings, std::nullopt, std::nullopt, "127.0.0.1", now);
    EXPECT_EQ(anon.status, 401);
}

TEST(Auth, ChangePassword) {
    Fixture f("aims_stage1_auth5.db");
    auto now = T("2026-11-24 08:00:00");
    auto user = auth::find_user_by_username(*f.db, "admin");
    ASSERT_TRUE(user.has_value());
    // Wrong current password.
    auto bad = auth::change_password(*f.db, f.settings, *user, "nope", "NewStrongPass!2026",
                                     "127.0.0.1", "", now);
    EXPECT_EQ(bad.status, 400);
    // Weak new password.
    auto weak = auth::change_password(*f.db, f.settings, *user, "admin", "short",
                                      "127.0.0.1", "", now);
    EXPECT_EQ(weak.status, 422);
    // Same as current.
    auto same = auth::change_password(*f.db, f.settings, *user, "admin", "admin",
                                      "127.0.0.1", "", now);
    EXPECT_EQ(same.status, 422);
    // Success: new tokens, old password dead, old refresh tokens dead.
    auto login = auth::login(*f.db, f.settings, "admin", "admin", "127.0.0.1", "", now);
    std::string old_rt = login.body["refresh_token"];
    auto ok = auth::change_password(*f.db, f.settings, *user, "admin", "NewStrongPass!2026",
                                    "127.0.0.1", "", now);
    ASSERT_EQ(ok.status, 200) << ok.body.dump();
    auto relogin_old = auth::login(*f.db, f.settings, "admin", "admin", "127.0.0.1", "", now);
    EXPECT_EQ(relogin_old.status, 401);
    auto relogin_new = auth::login(*f.db, f.settings, "admin", "NewStrongPass!2026",
                                   "127.0.0.1", "", now);
    EXPECT_EQ(relogin_new.status, 200);
    auto stale = auth::refresh(*f.db, f.settings, old_rt, "127.0.0.1", now);
    EXPECT_EQ(stale.status, 401);
}

TEST(Auth, PasswordPolicy) {
    std::string err;
    EXPECT_FALSE(validate_password_strength("short", "admin", &err));
    EXPECT_FALSE(validate_password_strength("password123456", "admin", &err));
    EXPECT_FALSE(validate_password_strength("AdminPassword!", "admin", &err));  // contains username
    EXPECT_TRUE(validate_password_strength("NewStrongPass!2026", "admin", &err));
    EXPECT_TRUE(validate_password_strength("X9#kL2$mN8pQ4", "someone", &err));
}
