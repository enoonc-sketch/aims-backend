// CalibrationController — see calibration_controller.h.
#include "controllers/calibration_controller.h"

#include <ctime>

#include "controllers/stage4_common.h"

namespace aims::http {
namespace {

constexpr const char *kCalCols =
    "id, device_id, component_name, calibrated_at, calibration_gas, result, "
    "deviation, operator, notes, gas_batch, gas_concentration, gas_expires_at, "
    "deviation_before, deviation_after";

nlohmann::json record_json(const db::Row &r) {
    nlohmann::json out;
    out["id"] = sql::cell_int(r, 0).value_or(0);
    out["device_id"] = sql::cell_int(r, 1).value_or(0);
    out["component_name"] = j_str(sql::cell_str(r, 2));
    out["calibrated_at"] = j_iso(sql::cell_str(r, 3));
    out["calibration_gas"] = j_str(sql::cell_str(r, 4));
    out["result"] = j_str(sql::cell_str(r, 5));
    out["deviation"] = sql::cell_json_number(r, 6);
    out["operator"] = j_str(sql::cell_str(r, 7));
    out["notes"] = j_str(sql::cell_str(r, 8));
    out["gas_batch"] = j_str(sql::cell_str(r, 9));
    out["gas_concentration"] = sql::cell_json_number(r, 10);
    out["gas_expires_at"] = j_str(sql::cell_str(r, 11));
    out["deviation_before"] = sql::cell_json_number(r, 12);
    out["deviation_after"] = sql::cell_json_number(r, 13);
    return out;
}

std::optional<db::Row> load_record(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kCalCols +
                            " FROM device_calibration_records WHERE id = ?",
                        {std::to_string(id)});
}

// Python date.today() — system LOCAL date (not UTC).
std::string local_today() {
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tmv);
    return buf;
}

int days_between(const std::string &from, const std::string &to) {
    // Both "YYYY-MM-DD". Uses the civil-date algorithm (Howard Hinnant).
    auto days_from_civil = [](int y, unsigned m, unsigned d) {
        y -= m <= 2;
        int era = (y >= 0 ? y : y - 399) / 400;
        unsigned yoe = static_cast<unsigned>(y - era * 400);
        unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
        unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097 + static_cast<int>(doe) - 719468;
    };
    auto parse = [&](const std::string &s) {
        return days_from_civil(std::stoi(s.substr(0, 4)), std::stoi(s.substr(5, 2)),
                               std::stoi(s.substr(8, 2)));
    };
    return parse(to) - parse(from);
}

drogon::HttpResponsePtr gas_expired_response(const std::optional<std::string> &gas_expires_at) {
    if (!gas_expires_at) return nullptr;
    if (*gas_expires_at < local_today())
        return error_response(400, "Standard gas expired on " + *gas_expires_at +
                                       "; use a valid gas batch");
    return nullptr;
}

}  // namespace

void CalibrationController::createRecord(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "calibration.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        std::optional<std::string> component_name, calibration_gas, result, operator_, notes,
            gas_batch;
        std::optional<util::TimePoint> calibrated_at;
        std::optional<double> deviation, gas_concentration, deviation_before, deviation_after;
        std::optional<std::string> gas_expires_at, next_due;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        ok = val::opt_string(*body, "component_name", std::string::npos, component_name,
                             problems) &&
             ok;
        ok = val::opt_datetime(*body, "calibrated_at", calibrated_at, problems) && ok;
        ok = val::opt_string(*body, "calibration_gas", std::string::npos, calibration_gas,
                             problems) &&
             ok;
        ok = val::opt_string(*body, "result", std::string::npos, result, problems) && ok;
        ok = val::opt_double(*body, "deviation", deviation, problems) && ok;
        ok = val::opt_string(*body, "operator", std::string::npos, operator_, problems) && ok;
        ok = val::opt_string(*body, "notes", std::string::npos, notes, problems) && ok;
        ok = val::opt_string(*body, "gas_batch", std::string::npos, gas_batch, problems) && ok;
        ok = val::opt_double(*body, "gas_concentration", gas_concentration, problems) && ok;
        ok = val::opt_date(*body, "gas_expires_at", gas_expires_at, problems) && ok;
        ok = val::opt_double(*body, "deviation_before", deviation_before, problems) && ok;
        ok = val::opt_double(*body, "deviation_after", deviation_after, problems) && ok;
        ok = val::opt_date(*body, "next_due", next_due, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        if (!load_device_row(*ctx.db, device_id))
            return error_response(404, "Device not found");
        if (auto r = gas_expired_response(gas_expires_at)) return r;
        std::string calibrated_db = calibrated_at ? util::format_db(*calibrated_at)
                                                  : util::format_db(util::now_utc());
        auto num = [](const std::optional<double> &v) -> std::optional<std::string> {
            return v ? std::optional<std::string>(sql::fmt_double(*v)) : std::nullopt;
        };
        ctx.db->exec_params(
            "INSERT INTO device_calibration_records (device_id, component_name, "
            "calibrated_at, calibration_gas, result, deviation, operator, notes, "
            "gas_batch, gas_concentration, gas_expires_at, deviation_before, "
            "deviation_after) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)",
            {std::to_string(device_id), component_name, calibrated_db, calibration_gas, result,
             num(deviation), operator_, notes, gas_batch, num(gas_concentration),
             gas_expires_at, num(deviation_before), num(deviation_after)});
        if (next_due)
            ctx.db->exec_params("UPDATE devices SET next_due = ? WHERE id = ?",
                                {*next_due, std::to_string(device_id)});
        ctx.db->commit();
        auto rec = load_record(*ctx.db, ctx.db->last_insert_rowid());
        if (!rec) return error_response(500, "Failed to create calibration record");
        return json_response(201, record_json(*rec));
    });
}

void CalibrationController::listDue(const drogon::HttpRequestPtr &req,
                                    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t days = 7;
    if (!val::query_int(req, "days", 7, 1, 90, days, problems))
        return callback(problems_response(problems));
    std::string today = local_today();
    std::string horizon;
    {
        auto tp = sql::parse_iso_wall(today);
        horizon = util::format_db(util::add_days(*tp, days)).substr(0, 10);
    }
    AppContext &ctx = app_context();
    nlohmann::json out = nlohmann::json::array();
    for (const auto &d : ctx.db->query(
             "SELECT id, device_code, name, next_due FROM devices WHERE next_due IS NOT NULL "
             "AND next_due <= ? ORDER BY next_due ASC, id ASC",
             {horizon})) {
        std::string due = sql::cell_str(d, 3).value_or("");
        int left = days_between(today, due);
        nlohmann::json item;
        item["device_id"] = sql::cell_int(d, 0).value_or(0);
        item["device_code"] = sql::cell_str(d, 1).value_or("");
        item["device_name"] = j_str(sql::cell_str(d, 2));
        item["next_due"] = due;
        item["days_left"] = left;
        item["overdue"] = left < 0;
        out.push_back(item);
    }
    callback(json_response(200, out));
}

void CalibrationController::getTrend(const drogon::HttpRequestPtr &req,
                                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                     const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(device_id, id, problems)) return callback(problems_response(problems));
    std::string component = req->getParameter("component_name");
    AppContext &ctx = app_context();
    auto device = load_device_row(*ctx.db, id);
    if (!device) return callback(error_response(404, "Device not found"));
    std::string sql = std::string("SELECT ") + kCalCols +
                      " FROM device_calibration_records WHERE device_id = ?";
    db::Params params{std::to_string(id)};
    if (!component.empty()) {
        sql += " AND component_name = ?";
        params.push_back(component);
    }
    sql += " ORDER BY calibrated_at ASC, id ASC";
    nlohmann::json points = nlohmann::json::array();
    std::vector<std::pair<util::TimePoint, double>> usable;
    for (const auto &r : ctx.db->query(sql, params)) {
        auto dev = sql::cell_double(r, 13).value_or(0.0);
        bool has_dev = sql::cell_double(r, 13).has_value();
        if (!has_dev) dev = sql::cell_double(r, 6).value_or(0.0);
        bool has_any = sql::cell_double(r, 13).has_value() || sql::cell_double(r, 6).has_value();
        nlohmann::json p;
        p["calibration_id"] = sql::cell_int(r, 0).value_or(0);
        p["calibrated_at"] = j_iso(sql::cell_str(r, 3));
        p["deviation"] = has_any ? nlohmann::json(dev) : nlohmann::json(nullptr);
        p["result"] = j_str(sql::cell_str(r, 5));
        points.push_back(p);
        auto cat = sql::cell_str(r, 3);
        if (cat && has_any) {
            auto tp = util::parse_datetime(*cat);
            if (tp) usable.emplace_back(*tp, dev);
        }
    }
    std::optional<double> slope;
    double first_last_diff = 0.0;
    if (usable.size() >= 2) {
        auto t0 = usable[0].first;
        std::vector<double> xs, ys;
        for (const auto &[t, d] : usable) {
            xs.push_back(static_cast<double>(util::to_epoch_seconds(t) -
                                             util::to_epoch_seconds(t0)) /
                         86400.0);
            ys.push_back(d);
        }
        double mx = 0, my = 0;
        for (size_t i = 0; i < xs.size(); ++i) {
            mx += xs[i];
            my += ys[i];
        }
        mx /= xs.size();
        my /= ys.size();
        double sxx = 0, sxy = 0;
        for (size_t i = 0; i < xs.size(); ++i) {
            sxx += (xs[i] - mx) * (xs[i] - mx);
            sxy += (xs[i] - mx) * (ys[i] - my);
        }
        slope = sxx != 0 ? sxy / sxx : 0.0;
        first_last_diff = ys.back() - ys.front();
    }
    std::string direction = "stable";
    if (slope) {
        if (*slope > 1e-9) direction = "increasing";
        else if (*slope < -1e-9) direction = "decreasing";
    }
    nlohmann::json out;
    out["device_id"] = id;
    out["device_code"] = sql::cell_str(*device, 1).value_or("");
    out["component_name"] = component.empty() ? nlohmann::json(nullptr) : nlohmann::json(component);
    out["n"] = static_cast<int>(points.size());
    out["points"] = points;
    out["slope_per_day"] = slope ? nlohmann::json(*slope) : nlohmann::json(nullptr);
    out["first_last_diff"] = first_last_diff;
    out["direction"] = direction;
    callback(json_response(200, out));
}

void CalibrationController::listRecords(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    std::string device_id = req->getParameter("device_id");
    std::string component = req->getParameter("component_name");
    std::string result = req->getParameter("result");
    AppContext &ctx = app_context();
    std::string sql = std::string("SELECT ") + kCalCols + " FROM device_calibration_records";
    db::Params params;
    std::vector<std::string> conds;
    if (!device_id.empty()) {
        conds.push_back("device_id = ?");
        params.push_back(device_id);
    }
    if (!component.empty()) {
        conds.push_back("component_name = ?");
        params.push_back(component);
    }
    if (!result.empty()) {
        conds.push_back("result = ?");
        params.push_back(result);
    }
    if (!conds.empty()) {
        sql += " WHERE ";
        for (size_t i = 0; i < conds.size(); ++i) {
            if (i) sql += " AND ";
            sql += conds[i];
        }
    }
    sql += " ORDER BY calibrated_at DESC, id DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(skip));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(sql, params)) out.push_back(record_json(r));
    callback(json_response(200, out));
}

void CalibrationController::getRecord(const drogon::HttpRequestPtr &req,
                                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                      const std::string &record_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(record_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto rec = load_record(*ctx.db, id);
    if (!rec) return callback(error_response(404, "Calibration record not found"));
    callback(json_response(200, record_json(*rec)));
}

void CalibrationController::updateRecord(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &record_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "calibration.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(record_id, id, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::optional<std::optional<std::string>> component_name, calibration_gas, result,
            operator_, notes, gas_batch, gas_expires_at, next_due;
        std::optional<std::optional<double>> deviation, gas_concentration, deviation_before,
            deviation_after;
        std::optional<std::optional<util::TimePoint>> calibrated_at;
        bool ok = patch_opt_string(*body, "component_name", component_name, problems);
        ok = patch_opt_string(*body, "calibration_gas", calibration_gas, problems) && ok;
        ok = patch_opt_string(*body, "result", result, problems) && ok;
        ok = patch_opt_string(*body, "operator", operator_, problems) && ok;
        ok = patch_opt_string(*body, "notes", notes, problems) && ok;
        ok = patch_opt_string(*body, "gas_batch", gas_batch, problems) && ok;
        ok = patch_opt_double(*body, "deviation", deviation, problems) && ok;
        ok = patch_opt_double(*body, "gas_concentration", gas_concentration, problems) && ok;
        ok = patch_opt_double(*body, "deviation_before", deviation_before, problems) && ok;
        ok = patch_opt_double(*body, "deviation_after", deviation_after, problems) && ok;
        ok = patch_opt_string(*body, "gas_expires_at", gas_expires_at, problems) && ok;
        ok = patch_opt_string(*body, "next_due", next_due, problems) && ok;
        // calibrated_at is a datetime, not a plain string
        if (body->contains("calibrated_at")) {
            if (body->at("calibrated_at").is_null()) {
                calibrated_at = std::optional<util::TimePoint>{};
            } else {
                util::TimePoint tp{};
                if (!val::req_datetime(*body, "calibrated_at", tp, problems)) ok = false;
                else calibrated_at = tp;
            }
        }
        if (!ok) return problems_response(problems);
        // gas_expires_at, when present (even null), is validated like Python
        std::optional<std::string> gas_exp;
        if (gas_expires_at && *gas_expires_at) gas_exp = *gas_expires_at;
        if (gas_expires_at && *gas_expires_at) {
            auto tp = sql::parse_date_only(**gas_expires_at);
            if (!tp) {
                val::add_problem(problems, "date_parsing", val::loc("body", "gas_expires_at"),
                                 "Input should be a valid date or datetime, invalid character "
                                 "in year",
                                 body->at("gas_expires_at"));
                return problems_response(problems);
            }
        }
        AppContext &ctx = app_context();
        auto rec = load_record(*ctx.db, id);
        if (!rec) return error_response(404, "Calibration record not found");
        if (gas_exp) {
            if (auto r = gas_expired_response(gas_exp)) return r;
        }
        std::vector<std::pair<std::string, std::optional<std::string>>> sets;
        auto set_str = [&](const char *col,
                           const std::optional<std::optional<std::string>> &v) {
            if (v) sets.emplace_back(col, *v);
        };
        auto set_num = [&](const char *col,
                           const std::optional<std::optional<double>> &v) {
            if (v)
                sets.emplace_back(col, *v ? std::optional<std::string>(sql::fmt_double(**v))
                                          : std::nullopt);
        };
        set_str("component_name", component_name);
        set_str("calibration_gas", calibration_gas);
        set_str("result", result);
        set_str("operator", operator_);
        set_str("notes", notes);
        set_str("gas_batch", gas_batch);
        set_num("deviation", deviation);
        set_num("gas_concentration", gas_concentration);
        set_num("deviation_before", deviation_before);
        set_num("deviation_after", deviation_after);
        set_str("gas_expires_at", gas_expires_at);
        if (calibrated_at)
            sets.emplace_back("calibrated_at",
                              *calibrated_at ? std::optional<std::string>(
                                                  util::format_db(**calibrated_at))
                                            : std::nullopt);
        if (!sets.empty()) {
            std::string sql = "UPDATE device_calibration_records SET ";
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
        if (next_due && *next_due) {
            int64_t dev_id = sql::cell_int(*rec, 1).value_or(0);
            ctx.db->exec_params("UPDATE devices SET next_due = ? WHERE id = ?",
                                {**next_due, std::to_string(dev_id)});
        }
        ctx.db->commit();
        rec = load_record(*ctx.db, id);
        return json_response(200, record_json(*rec));
    });
}

void CalibrationController::deleteRecord(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &record_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "calibration.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(record_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        auto rec = load_record(*ctx.db, id);
        if (!rec) return error_response(404, "Calibration record not found");
        auto out = record_json(*rec);
        ctx.db->exec_params("DELETE FROM device_calibration_records WHERE id = ?",
                            {std::to_string(id)});
        ctx.db->commit();
        return json_response(200, out);
    });
}

}  // namespace aims::http
