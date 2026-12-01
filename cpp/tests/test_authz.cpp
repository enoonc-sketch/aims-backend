// Authorization regression tests for the sec3 permission fixes.
//
// Calls the Drogon controller handlers directly (no HTTP server): every
// handler under test runs rate_limit_check -> require_permission before any
// body/path validation, so the status code proves the guard.
//
//   viewer  (no op permissions)         -> 403 on every fixed write route
//   no token                            -> 401
//   operator (read-only + alarm.ack)    -> 403
//   engineer (communication.write, template.write) -> passes the guard
//   superuser                           -> passes the guard
//   gateway ingest: wrong / missing key -> 401, right key -> not 401
#include <gtest/gtest.h>

#include <drogon/drogon.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "auth_service.h"
#include "config.h"
#include "controllers/communication_controller.h"
#include "controllers/devices_controller.h"
#include "controllers/controller_common.h"
#include "controllers/external_controller.h"
#include "controllers/stage4_common.h"
#include "controllers/templates_controller.h"
#include "crypto_bcrypt.h"
#include "crypto_jwt.h"
#include "db.h"
#include "migrate.h"
#include "seeds.h"
#include "util_time.h"

using namespace aims;
using namespace aims::http;
namespace fs = std::filesystem;

namespace {

using Cb = std::function<void(const drogon::HttpResponsePtr &)>;

Settings test_settings(const std::string &db_path) {
    Settings s;
    s.secret_key = "TESTSECRETKEY0123456789abcdefghijklmnopqrstuvwxyz0123456789ABCD";
    s.host = "127.0.0.1";
    s.test_admin_default = false;
    s.allow_dev_admin_set = true;
    s.allow_dev_admin = false;
    s.rate_limit_enabled = false;
    s.audit_enabled = true;
    s.database_url = "sqlite:///" + db_path;
    return s;
}

class AuthzTest : public ::testing::Test {
protected:
    static inline std::string db_path;
    static inline std::unique_ptr<db::Db> db;
    static inline std::string tok_viewer, tok_operator, tok_engineer, tok_admin;
    static inline int64_t gateway_id = 0;
    static inline const std::string kGatewayKey = "gw-test-key-0123456789abcdef";

    static int64_t make_user(const std::string &name, const char *role, bool superuser) {
        // Strong random-ish password; must_change_password=0 so the forced
        // change gate does not mask the permission result.
        const std::string hash =
            crypto::bcrypt_hashpw("Str0ng!Passw0rd-" + name, crypto::bcrypt_gensalt(4));
        db->exec_params(
            "INSERT INTO users (username, hashed_password, full_name, email, is_active, "
            "is_superuser, must_change_password) VALUES (?, ?, ?, ?, 1, ?, 0)",
            {name, hash, name, name + "@test.local", superuser ? "1" : "0"});
        int64_t id = std::stoll(
            db->query_scalar("SELECT id FROM users WHERE username=?", {name}).value());
        if (role) {
            db->exec_params(
                "INSERT INTO user_roles (user_id, role_id) "
                "SELECT ?, id FROM roles WHERE code=?",
                {std::to_string(id), role});
        }
        return id;
    }

    static std::string token_for(int64_t uid, const std::string &name) {
        AppContext &ctx = app_context();
        return crypto::create_access_token(ctx.settings.secret_key, uid,
                                           ctx.settings.access_token_expire_minutes,
                                           ctx.settings.jwt_issuer, ctx.settings.jwt_audience,
                                           name, false, util::now_utc());
    }

    static void SetUpTestSuite() {
        db_path = (fs::temp_directory_path() / "aims_authz_test.db").string();
        std::error_code ec;
        fs::remove(db_path, ec);
        AppContext &ctx = app_context();
        ctx.settings = test_settings(db_path);
        db = db::Db::open(ctx.settings.database_url);
        ASSERT_TRUE(db != nullptr);
        ASSERT_TRUE(migrate::ensure_schema(*db));
        seeds::init_all(*db, ctx.settings);
        ctx.db = db.get();

        // A role with no operational permissions at all.
        db->exec_params(
            "INSERT OR IGNORE INTO roles (code, name, description) VALUES "
            "('authz_none', 'No perms', 'test')",
            {});
        tok_viewer = token_for(make_user("t_viewer", "authz_none", false), "t_viewer");
        tok_operator = token_for(make_user("t_operator", "operator", false), "t_operator");
        tok_engineer = token_for(make_user("t_engineer", "engineer", false), "t_engineer");
        tok_admin = token_for(make_user("t_admin", nullptr, true), "t_admin");

        db->exec_params(
            "INSERT INTO gateways (gateway_code, name, ingest_secret_hash, status) "
            "VALUES ('GW-AUTHZ', 'authz gw', ?, 'online')",
            {sha256_hex(kGatewayKey)});
        gateway_id = std::stoll(
            db->query_scalar("SELECT id FROM gateways WHERE gateway_code='GW-AUTHZ'").value());
        db->commit();
    }

    static void TearDownTestSuite() {
        app_context().db = nullptr;
        db.reset();
        std::error_code ec;
        fs::remove(db_path, ec);
    }

    static drogon::HttpRequestPtr request(drogon::HttpMethod m, const std::string &path,
                                          const std::string &token,
                                          const std::string &body = "{}") {
        auto req = drogon::HttpRequest::newHttpRequest();
        req->setMethod(m);
        req->setPath(path);
        req->setBody(body);
        req->setContentTypeCode(drogon::CT_APPLICATION_JSON);
        if (!token.empty()) req->addHeader("Authorization", "Bearer " + token);
        return req;
    }

    // Runs `call` and returns the HTTP status it produced.
    static int status_of(const std::function<void(Cb &&)> &call) {
        int status = -1;
        call([&](const drogon::HttpResponsePtr &r) {
            status = r ? static_cast<int>(r->getStatusCode()) : -2;
        });
        return status;
    }
};

// Every write route fixed in sec3, as (label, method, path, invoker).
struct Route {
    std::string label;
    drogon::HttpMethod method;
    std::string path;
    std::function<void(const drogon::HttpRequestPtr &, Cb &&)> invoke;
};

std::vector<Route> fixed_routes() {
    // Non-existent ids (999999): a caller who passes the guard gets 404/422,
    // never 401/403; the data under test is never touched.
    static ExternalController ext;
    static TemplatesController tpl;
    const std::string id = "999999";
    return {
        {"createSource", drogon::Post, "/api/v1/external/sources",
         [](auto &r, Cb &&cb) { ext.createSource(r, std::move(cb)); }},
        {"updateSource", drogon::Put, "/api/v1/external/sources/" + id,
         [id](auto &r, Cb &&cb) { ext.updateSource(r, std::move(cb), id); }},
        {"deleteSource", drogon::Delete, "/api/v1/external/sources/" + id,
         [id](auto &r, Cb &&cb) { ext.deleteSource(r, std::move(cb), id); }},
        {"testLogin", drogon::Post, "/api/v1/external/sources/" + id + "/test-login",
         [id](auto &r, Cb &&cb) { ext.testLogin(r, std::move(cb), id); }},
        {"createDatabase", drogon::Post, "/api/v1/external/databases",
         [](auto &r, Cb &&cb) { ext.createDatabase(r, std::move(cb)); }},
        {"updateDatabase", drogon::Put, "/api/v1/external/databases/" + id,
         [id](auto &r, Cb &&cb) { ext.updateDatabase(r, std::move(cb), id); }},
        {"deleteDatabase", drogon::Delete, "/api/v1/external/databases/" + id,
         [id](auto &r, Cb &&cb) { ext.deleteDatabase(r, std::move(cb), id); }},
        {"refreshDatabase", drogon::Post, "/api/v1/external/databases/" + id + "/refresh",
         [id](auto &r, Cb &&cb) { ext.refreshDatabase(r, std::move(cb), id); }},
        {"resolveGap", drogon::Post, "/api/v1/external/gaps/" + id + "/resolve",
         [id](auto &r, Cb &&cb) { ext.resolveGap(r, std::move(cb), id); }},
        {"defaultTemplate", drogon::Post, "/api/v1/templates/" + id + "/default",
         [id](auto &r, Cb &&cb) { tpl.defaultTemplate(r, std::move(cb), id); }},
        {"favoriteTemplate", drogon::Post, "/api/v1/templates/" + id + "/favorite",
         [id](auto &r, Cb &&cb) { tpl.favoriteTemplate(r, std::move(cb), id); }},
    };
}

}  // namespace

TEST_F(AuthzTest, NoTokenIs401) {
    for (const auto &rt : fixed_routes()) {
        auto req = request(rt.method, rt.path, "");
        EXPECT_EQ(status_of([&](Cb &&cb) { rt.invoke(req, std::move(cb)); }), 401) << rt.label;
    }
}

TEST_F(AuthzTest, GarbageTokenIs401) {
    for (const auto &rt : fixed_routes()) {
        auto req = request(rt.method, rt.path, "not.a.jwt");
        EXPECT_EQ(status_of([&](Cb &&cb) { rt.invoke(req, std::move(cb)); }), 401) << rt.label;
    }
}

TEST_F(AuthzTest, ViewerWithoutPermissionsIs403) {
    for (const auto &rt : fixed_routes()) {
        auto req = request(rt.method, rt.path, tok_viewer);
        EXPECT_EQ(status_of([&](Cb &&cb) { rt.invoke(req, std::move(cb)); }), 403) << rt.label;
    }
}

TEST_F(AuthzTest, OperatorIs403) {
    // operator = read-only + alarm.ack: must not manage external sources or templates.
    for (const auto &rt : fixed_routes()) {
        auto req = request(rt.method, rt.path, tok_operator);
        EXPECT_EQ(status_of([&](Cb &&cb) { rt.invoke(req, std::move(cb)); }), 403) << rt.label;
    }
}

TEST_F(AuthzTest, EngineerPassesGuard) {
    for (const auto &rt : fixed_routes()) {
        auto req = request(rt.method, rt.path, tok_engineer);
        int st = status_of([&](Cb &&cb) { rt.invoke(req, std::move(cb)); });
        EXPECT_NE(st, 401) << rt.label;
        EXPECT_NE(st, 403) << rt.label;
    }
}

TEST_F(AuthzTest, SuperuserPassesGuard) {
    for (const auto &rt : fixed_routes()) {
        auto req = request(rt.method, rt.path, tok_admin);
        int st = status_of([&](Cb &&cb) { rt.invoke(req, std::move(cb)); });
        EXPECT_NE(st, 401) << rt.label;
        EXPECT_NE(st, 403) << rt.label;
    }
}

TEST_F(AuthzTest, DeniedViewerDoesNotModifyData) {
    // A real source row; the viewer's DELETE must leave it in place.
    db->exec_params(
        "INSERT INTO external_sources (name, base_url, login_url, username, "
        "password_encrypted, username_selector, password_selector, submit_selector, "
        "is_enabled, status) VALUES ('keep-me', 'https://example.com', "
        "'https://example.com/login', 'u', 'x', 'a', 'b', 'c', 1, 'untested')",
        {});
    db->commit();
    std::string sid =
        db->query_scalar("SELECT id FROM external_sources WHERE name='keep-me'").value();
    ExternalController ext;
    auto req = request(drogon::Delete, "/api/v1/external/sources/" + sid, tok_viewer);
    EXPECT_EQ(status_of([&](Cb &&cb) { ext.deleteSource(req, std::move(cb), sid); }), 403);
    EXPECT_TRUE(
        db->query_scalar("SELECT 1 FROM external_sources WHERE id=?", {sid}).has_value());
}

TEST_F(AuthzTest, DeniedRequestsAreAuditedAsDenied) {
    ExternalController ext;
    auto before = std::stoll(db->query_scalar(
        "SELECT COUNT(*) FROM audit_logs WHERE detail LIKE '%\"outcome\":\"denied\"%'")
                                 .value_or("0"));
    auto req = request(drogon::Post, "/api/v1/external/sources", tok_viewer);
    EXPECT_EQ(status_of([&](Cb &&cb) { ext.createSource(req, std::move(cb)); }), 403);
    db->commit();
    auto after = std::stoll(db->query_scalar(
        "SELECT COUNT(*) FROM audit_logs WHERE detail LIKE '%\"outcome\":\"denied\"%'")
                                .value_or("0"));
    EXPECT_EQ(after, before + 1);
}

// ---------------- gateway ingest (X-Gateway-Key) ----------------

namespace {
std::string ingest_body() {
    return R"({"gateway_code":"GW-AUTHZ","points":[{"tag_address":"T1","value":1.5}]})";
}
}  // namespace

TEST_F(AuthzTest, GatewayIngestMissingKeyIs401) {
    CommunicationController comm;
    auto req = request(drogon::Post, "/api/v1/communication/ingest", "", ingest_body());
    EXPECT_EQ(status_of([&](Cb &&cb) { comm.gatewayIngest(req, std::move(cb)); }), 401);
}

TEST_F(AuthzTest, GatewayIngestWrongKeyIs401) {
    CommunicationController comm;
    for (const std::string key : {std::string("wrong"), kGatewayKey + "x", kGatewayKey.substr(1),
                                  std::string(kGatewayKey.size(), 'a')}) {
        auto req = request(drogon::Post, "/api/v1/communication/ingest", "", ingest_body());
        req->addHeader("X-Gateway-Key", key);
        EXPECT_EQ(status_of([&](Cb &&cb) { comm.gatewayIngest(req, std::move(cb)); }), 401)
            << key;
    }
}

TEST_F(AuthzTest, GatewayIngestUnknownGatewayIs401) {
    CommunicationController comm;
    auto req = request(drogon::Post, "/api/v1/communication/ingest", "",
                       R"({"gateway_code":"NOPE","points":[{"tag_address":"T1","value":1}]})");
    req->addHeader("X-Gateway-Key", kGatewayKey);
    EXPECT_EQ(status_of([&](Cb &&cb) { comm.gatewayIngest(req, std::move(cb)); }), 401);
}

TEST_F(AuthzTest, GatewayIngestCorrectKeyIsAccepted) {
    CommunicationController comm;
    auto req = request(drogon::Post, "/api/v1/communication/ingest", "", ingest_body());
    req->addHeader("X-Gateway-Key", kGatewayKey);
    int st = status_of([&](Cb &&cb) { comm.gatewayIngest(req, std::move(cb)); });
    // Unknown tag may be rejected per point, but authentication must succeed.
    EXPECT_NE(st, 401);
    EXPECT_NE(st, 403);
}

TEST_F(AuthzTest, UserTokenIsNotAGatewayKey) {
    // A valid user JWT must not substitute for the gateway key.
    CommunicationController comm;
    auto req = request(drogon::Post, "/api/v1/communication/ingest", tok_admin, ingest_body());
    EXPECT_EQ(status_of([&](Cb &&cb) { comm.gatewayIngest(req, std::move(cb)); }), 401);
}

// ---------------- page-level read guard (require_page) ----------------

TEST_F(AuthzTest, ReadRouteNeedsPagePermission) {
    DevicesController dev;
    // Role without page.dev -> 403; grant it -> 200.
    db->exec_params(
        "INSERT OR IGNORE INTO roles (code, name, description) VALUES "
        "('authz_pages', 'Pages', 'test')",
        {});
    db->exec_params(
        "DELETE FROM role_permissions WHERE role_id=(SELECT id FROM roles WHERE code='authz_pages')",
        {});
    int64_t uid = make_user("t_pages", "authz_pages", false);
    std::string tok = token_for(uid, "t_pages");
    db->commit();

    auto req = request(drogon::Get, "/api/v1/devices", tok);
    EXPECT_EQ(status_of([&](Cb &&cb) { dev.listDevices(req, std::move(cb)); }), 403);

    db->exec_params(
        "INSERT INTO role_permissions (role_id, permission_id) SELECT r.id, p.id FROM roles r, "
        "permissions p WHERE r.code='authz_pages' AND p.code='page.dev'",
        {});
    db->commit();
    auto req2 = request(drogon::Get, "/api/v1/devices", tok);
    EXPECT_EQ(status_of([&](Cb &&cb) { dev.listDevices(req2, std::move(cb)); }), 200);
}

TEST_F(AuthzTest, ReadRouteNoTokenIs401) {
    DevicesController dev;
    auto req = request(drogon::Get, "/api/v1/devices", "");
    EXPECT_EQ(status_of([&](Cb &&cb) { dev.listDevices(req, std::move(cb)); }), 401);
}

TEST_F(AuthzTest, SeededRolesKeepAllPages) {
    // Upgrade safety: every seeded role still sees every page, so existing
    // users lose nothing until an admin removes a page from their role.
    for (const char *role : {"operator", "maintainer", "engineer", "viewer"}) {
        auto n = db->query_scalar(
            "SELECT COUNT(*) FROM role_permissions rp JOIN roles r ON r.id=rp.role_id "
            "JOIN permissions p ON p.id=rp.permission_id "
            "WHERE r.code=? AND p.code LIKE 'page.%'",
            {role});
        EXPECT_EQ(n.value_or("0"), "13") << role;
    }
}
