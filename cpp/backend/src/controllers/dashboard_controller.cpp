// DashboardController — see dashboard_controller.h.
#include "controllers/dashboard_controller.h"

#include "controllers/stage4_common.h"

namespace aims::http {

void DashboardController::getStats(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "dash", err)) return callback(err);
    AppContext &ctx = app_context();
    auto now = util::now_utc();
    std::string today_start = util::format_db(now).substr(0, 10) + " 00:00:00";
    int64_t total = count_where(*ctx.db, "SELECT COUNT(*) FROM devices");
    int64_t online = count_where(*ctx.db, "SELECT COUNT(*) FROM devices WHERE status='online'");
    int64_t warning =
        count_where(*ctx.db, "SELECT COUNT(*) FROM devices WHERE status='warning'");
    int64_t fault =
        count_where(*ctx.db, "SELECT COUNT(*) FROM devices WHERE status='fault'");
    int64_t alarms_today = count_where(
        *ctx.db, "SELECT COUNT(*) FROM alarms WHERE triggered_at >= ?", {today_start});
    int64_t open_wo = count_where(
        *ctx.db,
        "SELECT COUNT(*) FROM work_orders WHERE status IN ('open','in_progress')");
    nlohmann::json out;
    out["total_devices"] = total;
    out["online_devices"] = online;
    out["warning_devices"] = warning;
    out["fault_devices"] = fault;
    out["alarms_today"] = alarms_today;
    out["open_work_orders"] = open_wo;
    callback(json_response(200, out));
}

void DashboardController::getHealthOverview(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "dash", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json items = nlohmann::json::array();
    for (const auto &d : ctx.db->query(
             "SELECT device_code, health_score, status FROM devices ORDER BY id")) {
        nlohmann::json item;
        item["device_code"] = sql::cell_str(d, 0).value_or("");
        item["health_score"] = sql::cell_double(d, 1).value_or(0);
        item["status"] = sql::cell_str(d, 2).value_or("");
        items.push_back(item);
    }
    callback(json_response(200, items));
}

}  // namespace aims::http
