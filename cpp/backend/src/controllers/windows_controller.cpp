// WindowsController — see windows_controller.h.
#include "controllers/windows_controller.h"

#include "audit.h"
#include "controllers/stage4_common.h"

namespace aims::http {
namespace {

constexpr const char *kWinCols =
    "id, device_id, component_name, starts_at, ends_at, reason, kind, ended_at, "
    "suppressed_breaches, work_order_id, created_by, created_at";

std::string window_status(const db::Row &w, util::TimePoint now) {
    auto starts = util::parse_datetime(sql::cell_str(w, 3).value_or(""));
    auto ends = util::parse_datetime(sql::cell_str(w, 4).value_or(""));
    auto ended = sql::cell_str(w, 7);
    std::optional<util::TimePoint> ended_tp;
    if (ended) ended_tp = util::parse_datetime(*ended);
    if (!starts || !ends) return "expired";
    util::TimePoint eff_end = *ends;
    if (ended_tp && *ended_tp < eff_end) eff_end = *ended_tp;
    if (now < *starts) return ended_tp ? "ended" : "scheduled";
    if (now >= eff_end)
        return (ended_tp && *ended_tp < *ends) ? "ended" : "expired";
    return "active";
}

nlohmann::json window_json(db::Db &db, const db::Row &w, util::TimePoint now) {
    int64_t dev_id = sql::cell_int(w, 1).value_or(0);
    auto device = db.query_one("SELECT device_code FROM devices WHERE id = ?",
                               {std::to_string(dev_id)});
    auto starts = sql::cell_str(w, 3).value_or("");
    auto ends = sql::cell_str(w, 4).value_or("");
    auto ended = sql::cell_str(w, 7);
    std::string eff_end = ends;
    if (ended && *ended < ends) eff_end = *ended;
    std::string sql = "SELECT COUNT(*) FROM measurements WHERE device_id = ? AND "
                      "quality = 'maintenance' AND time >= ? AND time < ?";
    db::Params params{std::to_string(dev_id), starts, eff_end};
    auto comp = sql::cell_str(w, 2);
    if (comp && !comp->empty()) {
        sql += " AND component_name = ?";
        params.push_back(*comp);
    }
    int64_t flagged = count_where(db, sql, params);
    nlohmann::json out;
    out["id"] = sql::cell_int(w, 0).value_or(0);
    out["device_id"] = dev_id;
    out["device_code"] = device ? nlohmann::json(sql::cell_str(*device, 0).value_or(""))
                                : nlohmann::json(nullptr);
    out["component_name"] = comp ? nlohmann::json(*comp) : nlohmann::json(nullptr);
    out["kind"] = sql::cell_str(w, 6).value_or("maintenance");
    out["reason"] = sql::cell_str(w, 5).value_or("");
    out["start_time"] = j_iso_utc(sql::cell_str(w, 3));
    out["end_time"] = j_iso_utc(sql::cell_str(w, 4));
    out["ended_at"] = j_iso_utc(sql::cell_str(w, 7));
    out["status"] = window_status(w, now);
    out["suppressed_breaches"] = sql::cell_int(w, 8).value_or(0);
    out["readings_flagged"] = flagged;
    out["work_order_id"] = sql::cell_json_int(w, 9);
    out["created_by"] = sql::cell_json_int(w, 10);
    out["created_at"] = j_iso_utc(sql::cell_str(w, 11));
    return out;
}

std::optional<db::Row> load_window(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kWinCols +
                            " FROM maintenance_windows WHERE id = ?",
                        {std::to_string(id)});
}

}  // namespace

void WindowsController::createWindow(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        std::optional<std::string> component_name;
        std::string kind = "maintenance", reason;
        std::optional<util::TimePoint> start_time, end_time;
        std::optional<int64_t> duration_minutes, work_order_id;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        ok = val::opt_string(*body, "component_name", 100, component_name, problems) && ok;
        if (body->contains("kind") && !body->at("kind").is_null()) {
            if (!body->at("kind").is_string()) {
                val::add_problem(problems, "string_type", val::loc("body", "kind"),
                                 "Input should be a valid string", body->at("kind"));
                ok = false;
            } else {
                std::string k = body->at("kind").get<std::string>();
                if (k != "maintenance" && k != "calibration" && k != "other") {
                    val::add_problem(problems, "literal_error", val::loc("body", "kind"),
                                     "Input should be 'maintenance', 'calibration' or 'other'",
                                     body->at("kind"));
                    ok = false;
                } else {
                    kind = k;
                }
            }
        }
        // reason: strip whitespace, min 2, max 500
        if (!body->contains("reason")) {
            val::missing(problems, "body", "reason", *body);
            ok = false;
        } else if (!body->at("reason").is_string()) {
            val::add_problem(problems, "string_type", val::loc("body", "reason"),
                             "Input should be a valid string", body->at("reason"));
            ok = false;
        } else {
            reason = sql::trim_ascii(body->at("reason").get<std::string>());
            if (sql::char_count(reason) < 2) {
                val::add_problem(problems, "string_too_short", val::loc("body", "reason"),
                                 "String should have at least 2 characters",
                                 body->at("reason"), nlohmann::json{{"min_length", 2}});
                ok = false;
            } else if (sql::char_count(reason) > 500) {
                val::add_problem(problems, "string_too_long", val::loc("body", "reason"),
                                 "String should have at most 500 characters",
                                 body->at("reason"), nlohmann::json{{"max_length", 500}});
                ok = false;
            }
        }
        ok = val::opt_datetime(*body, "start_time", start_time, problems) && ok;
        ok = val::opt_datetime(*body, "end_time", end_time, problems) && ok;
        ok = val::opt_int(*body, "duration_minutes", duration_minutes, problems, 1,
                          7 * 24 * 60) &&
             ok;
        ok = val::opt_int(*body, "work_order_id", work_order_id, problems) && ok;
        if (!ok) return problems_response(problems);
        // model_validator: exactly one of end_time / duration_minutes
        if ((end_time.has_value()) == (duration_minutes.has_value())) {
            val::add_problem(problems, "value_error", nlohmann::json::array({"body"}),
                             "Value error, end_time 与 duration_minutes 必须且只能给一个"
                             "（维护窗口必须有到期时间）",
                             *body,
                             // Pydantic model_validator errors carry ctx {"error": {}}.
                             nlohmann::json{{"error", nlohmann::json::object()}});
            return problems_response(problems);
        }
        auto now = util::now_utc();
        AppContext &ctx = app_context();
        auto device = load_device_row(*ctx.db, device_id);
        if (!device) return error_response(404, "Device not found");
        if (component_name) {
            auto tag = ctx.db->query_one(
                "SELECT id FROM device_components WHERE device_id = ? AND "
                "component_name = ?",
                {std::to_string(device_id), *component_name});
            if (!tag)
                return error_response(422, "设备 " + sql::cell_str(*device, 1).value_or("") +
                                                " 没有组分 " + *component_name);
        }
        if (work_order_id) {
            auto wo = ctx.db->query_one("SELECT id FROM work_orders WHERE id = ?",
                                        {std::to_string(*work_order_id)});
            if (!wo) return error_response(422, "Work order not found");
        }
        util::TimePoint start = start_time.value_or(now);
        if (start < util::add_minutes(now, -5))
            return error_response(422, "开始时间不能早于现在：维护窗口不回溯已入库的数据");
        util::TimePoint end = end_time.value_or(
            util::add_minutes(start, static_cast<int64_t>(*duration_minutes)));
        if (end <= start) return error_response(422, "到期时间必须晚于开始时间");
        if (util::to_epoch_seconds(end) - util::to_epoch_seconds(start) >
            7 * 24 * 60 * 60)
            return error_response(422, "维护窗口最长 7 天；更长的检修请分段登记");
        ctx.db->exec_params(
            "INSERT INTO maintenance_windows (device_id, component_name, starts_at, "
            "ends_at, reason, kind, ended_at, suppressed_breaches, work_order_id, "
            "created_by, created_at) VALUES (?,?,?,?,?,?,NULL,0,?,?,?)",
            {std::to_string(device_id), component_name, util::format_db(start),
             util::format_db(end), reason, kind,
             work_order_id ? std::optional<std::string>(std::to_string(*work_order_id))
                           : std::nullopt,
             std::to_string(authed->user.id), util::format_db(now)});
        int64_t wid = ctx.db->last_insert_rowid();
        nlohmann::json detail;
        detail["device"] = sql::cell_str(*device, 1).value_or("");
        detail["component"] = component_name ? nlohmann::json(*component_name)
                                             : nlohmann::json(nullptr);
        detail["kind"] = kind;
        detail["reason"] = reason;
        detail["start"] = sql::iso_plus00(start);
        detail["end"] = sql::iso_plus00(end);
        audit::record(*ctx.db, authed->user.id, "maintenance_window.create",
                      "maintenance_window", std::to_string(wid), detail.dump(), client_ip(req));
        ctx.db->commit();
        auto w = load_window(*ctx.db, wid);
        if (!w) return error_response(500, "Failed to create window");
        return json_response(201, window_json(*ctx.db, *w, now));
    });
}

void WindowsController::listWindows(const drogon::HttpRequestPtr &req,
                                    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t limit = 100;
    bool include_ended = false;
    bool ok = val::query_int(req, "limit", 100, 1, 500, limit, problems);
    ok = query_bool_param(req, "include_ended", false, include_ended, problems) && ok;
    if (!ok) return callback(problems_response(problems));
    std::string device_id = req->getParameter("device_id");
    AppContext &ctx = app_context();
    auto now = util::now_utc();
    std::string sql = std::string("SELECT ") + kWinCols + " FROM maintenance_windows";
    db::Params params;
    std::vector<std::string> conds;
    if (!device_id.empty()) {
        conds.push_back("device_id = ?");
        params.push_back(device_id);
    }
    if (!include_ended) {
        conds.push_back("coalesce(ended_at, ends_at) > ?");
        params.push_back(util::format_db(now));
    }
    if (!conds.empty()) {
        sql += " WHERE ";
        for (size_t i = 0; i < conds.size(); ++i) {
            if (i) sql += " AND ";
            sql += conds[i];
        }
    }
    sql += " ORDER BY starts_at DESC LIMIT ?";
    params.push_back(std::to_string(limit));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &w : ctx.db->query(sql, params))
        out.push_back(window_json(*ctx.db, w, now));
    callback(json_response(200, out));
}

void WindowsController::endWindow(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                  const std::string &window_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(window_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        auto w = load_window(*ctx.db, id);
        if (!w) return error_response(404, "Maintenance window not found");
        auto now = util::now_utc();
        std::string st = window_status(*w, now);
        if (st == "expired" || st == "ended")
            return error_response(409, "该窗口已经结束");
        std::string ended_at;
        if (st == "scheduled") {
            ended_at = sql::cell_str(*w, 3).value_or(util::format_db(now));
        } else {
            ended_at = util::format_db(now);
        }
        ctx.db->exec_params("UPDATE maintenance_windows SET ended_at = ? WHERE id = ?",
                            {ended_at, std::to_string(id)});
        nlohmann::json detail;
        detail["was"] = st;
        detail["suppressed_breaches"] = sql::cell_int(*w, 8).value_or(0);
        audit::record(*ctx.db, authed->user.id, "maintenance_window.end",
                      "maintenance_window", std::to_string(id), detail.dump(), client_ip(req));
        ctx.db->commit();
        w = load_window(*ctx.db, id);
        return json_response(200, window_json(*ctx.db, *w, now));
    });
}

}  // namespace aims::http
