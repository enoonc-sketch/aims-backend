// Auth controller — see auth_controller.h.
#include "controllers/auth_controller.h"

#include <chrono>

#include "audit.h"
#include "audit_api.h"
#include "auth_service.h"
#include "controllers/controller_common.h"
#include "crypto_jwt.h"
#include "tray_summary.h"
#include "util_time.h"

namespace aims::http {
namespace {

// Mutating-handler wrapper: run impl, write the AuditMiddleware row, reply.
template <typename F>
void mutating(const drogon::HttpRequestPtr &req,
              std::function<void(const drogon::HttpResponsePtr &)> &&callback, F &&impl) {
    auto t0 = std::chrono::steady_clock::now();
    std::optional<int64_t> uid;
    auto resp = impl(uid);
    audit_api_request(req, uid, static_cast<int>(resp->getStatusCode()), t0);
    callback(resp);
}

// Map an auth::Outcome to an HTTP response (429 Retry-After, 401 refresh
// WWW-Authenticate, 204 empty body).
drogon::HttpResponsePtr outcome_to_response(const auth::Outcome &o) {
    if (o.status == 204) return no_content_response();
    auto resp = json_response(o.status, o.body);
    if (!o.retry_after.empty()) resp->addHeader("Retry-After", o.retry_after);
    if (o.www_authenticate) resp->addHeader("WWW-Authenticate", "Bearer");
    return resp;
}

// Shared 422 wrapper: collect `problems` (array) and return the response.
drogon::HttpResponsePtr problems_response(const nlohmann::json &problems) {
    return json_response(422, nlohmann::json{{"detail", problems}});
}

}  // namespace

void AuthController::login(const drogon::HttpRequestPtr &req,
                           std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    auto body = parse_body(req, err);
    if (!body) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    std::string username, password;
    bool ok = require_string(*body, "username", 1, 100, username, problems);
    ok = require_string(*body, "password", 1, 256, password, problems) && ok;
    if (!ok) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto out = auth::login(*ctx.db, ctx.settings, username, password, client_ip(req),
                           user_agent(req), util::now_utc());
    callback(outcome_to_response(out));
}

void AuthController::refresh(const drogon::HttpRequestPtr &req,
                             std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    auto body = parse_body(req, err);
    if (!body) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    std::string token;
    if (!require_string(*body, "refresh_token", 20, 512, token, problems)) {
        return callback(problems_response(problems));
    }
    AppContext &ctx = app_context();
    auto out = auth::refresh(*ctx.db, ctx.settings, token, client_ip(req), util::now_utc());
    callback(outcome_to_response(out));
}

void AuthController::logout(const drogon::HttpRequestPtr &req,
                            std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    auto body = parse_body(req, err);
    if (!body) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    std::optional<std::string> token;
    if (!optional_string(*body, "refresh_token", 512, token, problems)) {
        return callback(problems_response(problems));
    }
    AppContext &ctx = app_context();
    auto authed = authenticate_optional(req);
    std::optional<auth::UserRow> user;
    if (authed) user = authed->user;
    auto out = auth::logout(*ctx.db, ctx.settings, token, user, client_ip(req), util::now_utc());
    callback(outcome_to_response(out));
}

void AuthController::changePassword(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    auto authed = require_user(req, err);
    if (!authed) return callback(err);
    auto body = parse_body(req, err);
    if (!body) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    std::string current_password, new_password;
    bool ok = require_string(*body, "current_password", 1, 256, current_password, problems);
    ok = require_string(*body, "new_password", 1, 256, new_password, problems) && ok;
    if (!ok) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto out = auth::change_password(*ctx.db, ctx.settings, authed->user, current_password,
                                     new_password, client_ip(req), user_agent(req),
                                     util::now_utc());
    callback(outcome_to_response(out));
}

void AuthController::me(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    drogon::HttpResponsePtr err;
    auto authed = require_user(req, err);
    if (!authed) return callback(err);
    AppContext &ctx = app_context();
    auto j = auth::user_out(*ctx.db, ctx.settings, authed->user, authed->pwd_default);
    callback(json_response(200, j));
}

void AuthController::updateMe(const drogon::HttpRequestPtr &req,
                              std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    // Stage-4 fix (stage-1 §5 gap): PATCH /auth/me is a mutating API request,
    // so the AuditMiddleware row (API_PATCH) must exist alongside the
    // PROFILE_UPDATE row the endpoint writes itself.
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_user(req, err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<std::string> full_name, email;
        bool ok = optional_string(*body, "full_name", 100, full_name, problems);
        ok = optional_string(*body, "email", 150, email, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        std::vector<std::string> fields;
        if (full_name) {
            ctx.db->exec_params("UPDATE users SET full_name=? WHERE id=?",
                                {*full_name, std::to_string(authed->user.id)});
            fields.push_back("full_name");
        }
        if (email) {
            ctx.db->exec_params("UPDATE users SET email=? WHERE id=?",
                                {*email, std::to_string(authed->user.id)});
            fields.push_back("email");
        }
        std::sort(fields.begin(), fields.end());
        nlohmann::json detail = nlohmann::json::object();
        detail["fields"] = fields;
        audit::record(*ctx.db, authed->user.id, "PROFILE_UPDATE", "users",
                      std::to_string(authed->user.id), detail.dump(), client_ip(req));
        auto user = auth::find_user_by_id(*ctx.db, authed->user.id);
        auto j = auth::user_out(*ctx.db, ctx.settings, user.value_or(authed->user),
                                authed->pwd_default);
        return json_response(200, j);
    });
}

void AuthController::reportUiState(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    AppContext &ctx = app_context();
    auto authed = authenticate_optional(req);
    std::string token = bearer_token(req);
    {
        std::lock_guard<std::mutex> lock(ctx.ui_mutex);
        if (authed && !token.empty()) {
            auto claims = crypto::decode_access_token(token, ctx.settings.secret_key,
                                                      ctx.settings.jwt_issuer,
                                                      ctx.settings.jwt_audience, util::now_utc());
            if (claims) {
                ctx.ui_state.logged_in = true;
                ctx.ui_state.username = authed->user.username;
                ctx.ui_state.full_name = authed->user.full_name;
                ctx.ui_state.is_superuser = authed->user.is_superuser;
                ctx.ui_state.permission =
                    auth::permission_label(*ctx.db, authed->user);
                ctx.ui_state.expires_at = static_cast<double>(claims->exp);
            } else {
                ctx.ui_state = AppContext::UiState{};
            }
        } else {
            ctx.ui_state = AppContext::UiState{};
        }
    }
    callback(no_content_response());
}

void AuthController::readUiState(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    AppContext &ctx = app_context();
    std::string header = req->getHeader("X-AIMS-Launcher");
    if (ctx.settings.launcher_token.empty() || header.empty() ||
        header != ctx.settings.launcher_token) {
        return callback(error_response(404, "Not found"));
    }
    nlohmann::json snap;
    {
        std::lock_guard<std::mutex> lock(ctx.ui_mutex);
        double now = static_cast<double>(util::to_epoch_seconds(util::now_utc()));
        if (ctx.ui_state.logged_in && ctx.ui_state.expires_at > now) {
            snap = {{"logged_in", true},
                    {"username", ctx.ui_state.username},
                    {"full_name", ctx.ui_state.full_name},
                    {"is_superuser", ctx.ui_state.is_superuser},
                    {"permission", ctx.ui_state.permission}};
        } else {
            snap = {{"logged_in", false},
                    {"username", ""},
                    {"full_name", ""},
                    {"is_superuser", false},
                    {"permission", ""}};
        }
    }
    // ?alarms=1 attaches the tray alarm summary (app/services/tray_summary.py).
    if (req->getParameter("alarms") == "1" || req->getParameter("alarms") == "true") {
        try {
            snap["alarms"] = tray::alarm_summary(*ctx.db);
        } catch (const std::exception &) {
            // Python falls back to null when the summary cannot be computed.
            snap["alarms"] = nullptr;
        }
    }
    callback(json_response(200, snap));
}

}  // namespace aims::http
