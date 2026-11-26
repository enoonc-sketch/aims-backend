// Controller helpers — see controller_common.h.
#include "controllers/controller_common.h"

#include <mutex>
#include <unordered_map>
#include <vector>

#include "util_time.h"

namespace aims::http {
namespace {

struct RateBucket {
    std::vector<double> stamps;  // monotonic seconds
};

std::mutex g_rate_mutex;
std::unordered_map<std::string, RateBucket> g_rate_buckets;
double g_rate_last_cleanup = 0;

double monotonic_now() {
    return std::chrono::duration<double>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

}  // namespace

AppContext &app_context() {
    static AppContext ctx;
    return ctx;
}

std::string dump_json(const nlohmann::json &j) {
    return j.dump(-1, ' ', true);  // ensure_ascii=true
}

drogon::HttpResponsePtr json_response(int status, const nlohmann::json &body) {
    return json_response(status, dump_json(body));
}

drogon::HttpResponsePtr json_response(int status, const std::string &body_json) {
    auto resp = drogon::HttpResponse::newHttpResponse();
    resp->setStatusCode(static_cast<drogon::HttpStatusCode>(status));
    resp->setContentTypeCode(drogon::CT_APPLICATION_JSON);
    resp->setBody(body_json);
    return resp;
}

drogon::HttpResponsePtr error_response(int status, const std::string &detail) {
    return json_response(status, nlohmann::json{{"detail", detail}});
}

drogon::HttpResponsePtr no_content_response() {
    auto resp = drogon::HttpResponse::newHttpResponse();
    resp->setStatusCode(drogon::k204NoContent);
    return resp;
}

nlohmann::json validation_error(const std::string &type, const nlohmann::json &loc,
                                const std::string &msg, const nlohmann::json &input,
                                const std::optional<nlohmann::json> &ctx) {
    nlohmann::json out{{"type", type}, {"loc", loc}, {"msg", msg}, {"input", input}};
    if (ctx) out["ctx"] = *ctx;
    return out;
}

std::optional<nlohmann::json> parse_body(const drogon::HttpRequestPtr &req,
                                         drogon::HttpResponsePtr &err_out) {
    std::string raw(req->getBody());
    if (raw.empty()) {
        // FastAPI: empty body for a required model -> 422 "Field required" per
        // field; the controller validates fields instead, so return {} here.
        return nlohmann::json::object();
    }
    try {
        auto j = nlohmann::json::parse(raw);
        if (!j.is_object()) {
            err_out = json_response(
                422, nlohmann::json{{"detail",
                                     nlohmann::json::array({validation_error(
                                         "model_type", nlohmann::json::array({"body"}),
                                         "Input should be a valid dictionary", j)})}});
            return std::nullopt;
        }
        return j;
    } catch (const std::exception &) {
        err_out = json_response(
            422, nlohmann::json{{"detail",
                                 nlohmann::json::array({validation_error(
                                     "json_invalid", nlohmann::json::array({"body"}),
                                     "JSON decode error", raw)})}});
        return std::nullopt;
    }
}

bool require_string(const nlohmann::json &body, const std::string &field, size_t min_len,
                    size_t max_len, std::string &value_out, nlohmann::json &problems) {
    nlohmann::json loc = nlohmann::json::array({"body", field});
    if (!body.contains(field) || body[field].is_null()) {
        problems.push_back(
            validation_error("missing", loc, "Field required", body));
        return false;
    }
    if (!body[field].is_string()) {
        problems.push_back(validation_error("string_type", loc,
                                            "Input should be a valid string", body[field]));
        return false;
    }
    std::string v = body[field].get<std::string>();
    if (v.size() < min_len) {
        problems.push_back(validation_error(
            "string_too_short", loc,
            "String should have at least " + std::to_string(min_len) + " characters", v));
        return false;
    }
    if (v.size() > max_len) {
        problems.push_back(validation_error(
            "string_too_long", loc,
            "String should have at most " + std::to_string(max_len) + " characters", v));
        return false;
    }
    value_out = v;
    return true;
}

bool optional_string(const nlohmann::json &body, const std::string &field, size_t max_len,
                     std::optional<std::string> &value_out, nlohmann::json &problems) {
    if (!body.contains(field) || body[field].is_null()) {
        value_out = std::nullopt;
        return true;
    }
    nlohmann::json loc = nlohmann::json::array({"body", field});
    if (!body[field].is_string()) {
        problems.push_back(validation_error("string_type", loc,
                                            "Input should be a valid string", body[field]));
        return false;
    }
    std::string v = body[field].get<std::string>();
    if (v.size() > max_len) {
        problems.push_back(validation_error(
            "string_too_long", loc,
            "String should have at most " + std::to_string(max_len) + " characters", v));
        return false;
    }
    value_out = v;
    return true;
}

std::string bearer_token(const drogon::HttpRequestPtr &req) {
    std::string h = req->getHeader("Authorization");
    if (h.rfind("Bearer ", 0) == 0) return h.substr(7);
    return "";
}

std::string client_ip(const drogon::HttpRequestPtr &req) {
    return req->getPeerAddr().toIp();
}

std::string user_agent(const drogon::HttpRequestPtr &req) {
    return req->getHeader("User-Agent");
}

std::optional<auth::Authenticated> authenticate_optional(const drogon::HttpRequestPtr &req) {
    AppContext &ctx = app_context();
    std::string token = bearer_token(req);
    if (token.empty() || ctx.db == nullptr) return std::nullopt;
    return auth::authenticate(*ctx.db, ctx.settings, token, util::now_utc());
}

std::optional<auth::Authenticated> require_user(const drogon::HttpRequestPtr &req,
                                                drogon::HttpResponsePtr &err_out) {
    auto authed = authenticate_optional(req);
    if (!authed) {
        err_out = error_response(401, "Not authenticated");
        err_out->addHeader("WWW-Authenticate", "Bearer");
        return std::nullopt;
    }
    AppContext &ctx = app_context();
    if (auth::password_change_required(ctx.settings, authed->user, authed->pwd_default,
                                       req->getPath())) {
        err_out = error_response(403, "password_change_required");
        return std::nullopt;
    }
    return authed;
}

std::optional<auth::Authenticated> require_permission(const drogon::HttpRequestPtr &req,
                                                      const std::string &code,
                                                      drogon::HttpResponsePtr &err_out) {
    auto authed = require_user(req, err_out);
    if (!authed) return std::nullopt;
    AppContext &ctx = app_context();
    if (!auth::has_permission(*ctx.db, authed->user, code)) {
        err_out = error_response(403, "Permission required: " + code);
        return std::nullopt;
    }
    return authed;
}

std::optional<auth::Authenticated> require_page(const drogon::HttpRequestPtr &req,
                                                const std::string &page_id,
                                                drogon::HttpResponsePtr &err_out) {
    auto authed = require_user(req, err_out);
    if (!authed) return std::nullopt;
    AppContext &ctx = app_context();
    if (!auth::has_permission(*ctx.db, authed->user, "page." + page_id)) {
        err_out = error_response(403, "Permission required: page." + page_id);
        return std::nullopt;
    }
    return authed;
}

drogon::HttpResponsePtr rate_limit_check(const drogon::HttpRequestPtr &req) {
    AppContext &ctx = app_context();
    if (!ctx.settings.rate_limit_enabled) return nullptr;
    std::string path = req->getPath();
    if (path.rfind("/api/v1", 0) != 0) return nullptr;
    bool is_auth = (path == "/api/v1/auth/login" || path == "/api/v1/auth/refresh" ||
                    path == "/api/v1/auth/change-password");
    int limit = is_auth ? ctx.settings.rate_limit_auth_per_window
                        : ctx.settings.rate_limit_api_per_window;
    double window = static_cast<double>(ctx.settings.rate_limit_window_seconds);
    double now = monotonic_now();
    std::string ip = client_ip(req);
    std::string key = ip + "|" + (is_auth ? "auth" : "api");

    std::lock_guard<std::mutex> lock(g_rate_mutex);
    if (now - g_rate_last_cleanup > window * 2) {
        g_rate_last_cleanup = now;
        for (auto it = g_rate_buckets.begin(); it != g_rate_buckets.end();) {
            if (it->second.stamps.empty() || now - it->second.stamps.back() > window) {
                it = g_rate_buckets.erase(it);
            } else {
                ++it;
            }
        }
    }
    auto &bucket = g_rate_buckets[key];
    std::vector<double> fresh;
    for (double t : bucket.stamps) {
        if (now - t < window) fresh.push_back(t);
    }
    bucket.stamps = fresh;
    if (static_cast<int>(bucket.stamps.size()) >= limit) {
        int retry = std::max(1, static_cast<int>(window - (now - bucket.stamps.front())));
        auto resp = error_response(429, is_auth ? "请求过于频繁，请稍后重试"
                                                : "请求频率超出限制，请稍后重试");
        resp->addHeader("Retry-After", std::to_string(retry));
        resp->addHeader("X-RateLimit-Limit", std::to_string(limit));
        resp->addHeader("X-RateLimit-Remaining", "0");
        return resp;
    }
    bucket.stamps.push_back(now);
    return nullptr;
}

}  // namespace aims::http
