// AiDevicesController — see ai_devices_controller.h.
#include "controllers/ai_devices_controller.h"

#include <chrono>

#include "audit_api.h"
#include "controller_common.h"
#include "controllers/validate.h"
#include "device_search.h"

namespace aims::http {
namespace {

drogon::HttpResponsePtr problems_response(const nlohmann::json &problems) {
    return json_response(422, nlohmann::json{{"detail", problems}});
}

template <typename F>
void mutating(const drogon::HttpRequestPtr &req,
              std::function<void(const drogon::HttpResponsePtr &)> &&callback, F &&impl) {
    auto t0 = std::chrono::steady_clock::now();
    std::optional<int64_t> uid;
    auto resp = impl(uid);
    audit_api_request(req, uid, static_cast<int>(resp->getStatusCode()), t0);
    callback(resp);
}

std::optional<std::string> query_str(const drogon::HttpRequestPtr &req,
                                     const std::string &name) {
    std::string raw = req->getParameter(name);
    if (raw.empty()) return std::nullopt;
    return raw;
}

}  // namespace

void AiDevicesController::searchDevices(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    int64_t limit = 20;
    if (!val::query_int(req, "limit", 20, 1, 100, limit, problems))
        return callback(problems_response(problems));
    auto q = query_str(req, "q");
    auto out = devsearch::search_devices(*ctx.db, q, query_str(req, "status"),
                                         query_str(req, "analyzer_type"),
                                         query_str(req, "component"),
                                         query_str(req, "protocol"), (int)limit);
    return callback(json_response(200, out));
}

void AiDevicesController::selectDevices(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.run", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<std::string> query, analyzer_type, protocol, location;
        nlohmann::json components = nlohmann::json::array();
        std::optional<bool> online_only;
        std::optional<double> min_health;
        std::optional<int64_t> limit;
        bool ok = val::optional_string(*body, "query", std::string::npos, query, problems);
        if (body->contains("components") && !(*body)["components"].is_null()) {
            if (!(*body)["components"].is_array()) {
                val::add_problem(problems, "list_type", val::loc("body", "components"),
                                 "Input should be a valid list", (*body)["components"]);
                ok = false;
            } else {
                components = (*body)["components"];
                for (const auto &c : components) {
                    if (!c.is_string()) {
                        val::add_problem(problems, "string_type",
                                         val::loc("body", "components"),
                                         "Input should be a valid string", c);
                        ok = false;
                    }
                }
            }
        }
        ok = val::optional_string(*body, "analyzer_type", std::string::npos, analyzer_type,
                                  problems) &&
             ok;
        ok = val::optional_string(*body, "protocol", std::string::npos, protocol, problems) &&
             ok;
        ok = val::opt_bool(*body, "online_only", online_only, problems, false) && ok;
        if (body->contains("min_health") && !(*body)["min_health"].is_null()) {
            double v = 0;
            if (!val::req_double(*body, "min_health", v, problems)) {
                ok = false;
            } else if (v < 0 || v > 100) {
                val::add_problem(problems,
                                 v < 0 ? "greater_than_equal" : "less_than_equal",
                                 val::loc("body", "min_health"),
                                 v < 0 ? "Input should be greater than or equal to 0"
                                       : "Input should be less than or equal to 100",
                                 (*body)["min_health"]);
                ok = false;
            } else {
                min_health = v;
            }
        }
        ok = val::optional_string(*body, "location", std::string::npos, location, problems) &&
             ok;
        if (body->contains("limit") && !(*body)["limit"].is_null()) {
            int64_t v = 0;
            if (!val::req_int(*body, "limit", v, problems)) {
                ok = false;
            } else if (v < 1 || v > 20) {
                val::add_problem(problems, v < 1 ? "greater_than_equal" : "less_than_equal",
                                 val::loc("body", "limit"),
                                 v < 1 ? "Input should be greater than or equal to 1"
                                       : "Input should be less than or equal to 20",
                                 (*body)["limit"]);
                ok = false;
            } else {
                limit = v;
            }
        }
        if (!ok) return problems_response(problems);
        auto out = devsearch::select_devices(*ctx.db, query, components, analyzer_type,
                                             protocol, online_only.value_or(false),
                                             min_health.value_or(0.0), location,
                                             (int)limit.value_or(5));
        return json_response(200, out);
    });
}

void AiDevicesController::deviceFacets(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    return callback(json_response(200, devsearch::device_facets(*ctx.db)));
}

void AiDevicesController::deviceContext(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!val::path_int(device_id, "device_id", id, problems))
        return callback(problems_response(problems));
    auto out = devsearch::device_context(*ctx.db, id);
    if (!out) return callback(error_response(404, "Device not found"));
    return callback(json_response(200, *out));
}

}  // namespace aims::http
