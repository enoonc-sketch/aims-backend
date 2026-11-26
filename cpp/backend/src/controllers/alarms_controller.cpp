// AlarmsController — see alarms_controller.h.
#include "controllers/alarms_controller.h"

#include <chrono>
#include <map>

#include "alarms_hooks.h"
#include "audit_api.h"
#include "chain_trace.h"
#include "controllers/controller_common.h"
#include "controllers/validate.h"
#include "data_chain.h"
#include "diagnosis.h"
#include "sql_util.h"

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

// AlarmOut (app/schemas/alarm.py). Columns:
// id, device_id, rule_id, component_name, alarm_type, severity, message,
// value, status, acknowledged_by, acknowledged_at, resolved_at, resolved_by,
// resolution, triggered_at.
constexpr const char *kAlarmCols =
    "id, device_id, rule_id, component_name, alarm_type, severity, message, value, status, "
    "acknowledged_by, acknowledged_at, resolved_at, resolved_by, resolution, triggered_at";

nlohmann::json alarm_json(const db::Row &r) {
    auto iso_or_null = [](const std::optional<std::string> &s) {
        if (!s) return nlohmann::json(nullptr);
        return nlohmann::json(sql::iso_from_db(*s));
    };
    return {{"id", sql::cell_int(r, 0).value_or(0)},
            {"device_id", sql::cell_int(r, 1).value_or(0)},
            {"rule_id", sql::cell_json_int(r, 2)},
            {"component_name", sql::cell_str(r, 3) ? nlohmann::json(*sql::cell_str(r, 3))
                                                   : nlohmann::json(nullptr)},
            {"alarm_type", sql::cell_str(r, 4).value_or("process")},
            {"severity", sql::cell_str(r, 5).value_or("")},
            {"message", sql::cell_str(r, 6).value_or("")},
            {"value", sql::cell_json_number(r, 7)},
            {"status", sql::cell_str(r, 8).value_or("")},
            {"acknowledged_by", sql::cell_json_int(r, 9)},
            {"acknowledged_at", iso_or_null(sql::cell_str(r, 10))},
            {"resolved_at", iso_or_null(sql::cell_str(r, 11))},
            {"resolved_by", sql::cell_json_int(r, 12)},
            {"resolution", sql::cell_str(r, 13) ? nlohmann::json(*sql::cell_str(r, 13))
                                                : nlohmann::json(nullptr)},
            {"triggered_at", sql::iso_from_db(sql::cell_str(r, 14).value_or(""))}};
}

std::optional<db::Row> load_alarm_row(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kAlarmCols + " FROM alarms WHERE id = ?",
                        {std::to_string(id)});
}

// DiagnosisOut (app/schemas/ai.py).
nlohmann::json diagnosis_json(const diag::DiagnosisRow &d) {
    auto str_or_null = [](const std::optional<std::string> &s) {
        return s ? nlohmann::json(*s) : nlohmann::json(nullptr);
    };
    return {{"id", d.id},
            {"device_id", d.device_id},
            {"alarm_id", d.alarm_id ? nlohmann::json(*d.alarm_id) : nlohmann::json(nullptr)},
            {"component_name", str_or_null(d.component_name)},
            {"symptom", str_or_null(d.symptom)},
            {"diagnosis", str_or_null(d.diagnosis)},
            {"confidence", d.confidence ? nlohmann::json(*d.confidence) : nlohmann::json(nullptr)},
            {"recommendation", str_or_null(d.recommendation)},
            {"source", str_or_null(d.source)},
            {"evidence", d.evidence},
            {"model_version", str_or_null(d.model_version)},
            {"rule_pack_version", str_or_null(d.rule_pack_version)},
            {"confirm_status", str_or_null(d.confirm_status)},
            {"confirmed_by", str_or_null(d.confirmed_by)},
            {"confirmed_cause", str_or_null(d.confirmed_cause)},
            {"repair_verification_result", str_or_null(d.repair_verification_result)},
            {"created_at", d.created_at ? nlohmann::json(sql::iso_from_db(*d.created_at))
                                        : nlohmann::json(nullptr)}};
}

}  // namespace

void AlarmsController::listAlarms(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "alarm", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    std::optional<int64_t> device_id;
    bool ok = val::query_int(req, "skip", 0, 0, std::nullopt, skip, problems);
    ok = val::query_int(req, "limit", 100, 1, 500, limit, problems) && ok;
    {
        int64_t v = 0;
        if (val::query_int(req, "device_id", std::nullopt, std::nullopt, std::nullopt, v,
                           problems))
            device_id = v;
        else if (!req->getParameter("device_id").empty()) ok = false;
    }
    if (!ok) return callback(problems_response(problems));
    std::string status = req->getParameter("status");
    std::string severity = req->getParameter("severity");
    AppContext &ctx = app_context();
    db::Params params;
    std::string sql = std::string("SELECT ") + kAlarmCols + " FROM alarms";
    std::string where;
    auto add_cond = [&](const std::string &c, const std::string &v) {
        where += where.empty() ? " WHERE " + c : " AND " + c;
        params.push_back(v);
    };
    if (device_id) add_cond("device_id = ?", std::to_string(*device_id));
    if (!status.empty()) add_cond("status = ?", status);
    if (!severity.empty()) add_cond("severity = ?", severity);
    sql += where + " ORDER BY triggered_at DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(skip));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(sql, params)) out.push_back(alarm_json(r));
    callback(json_response(200, out));
}

void AlarmsController::createAlarm(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr auth_err;
        auto authed = require_permission(req, "alarm.write", auth_err);
        if (!authed) return auth_err;
        uid = authed->user.id;
        drogon::HttpResponsePtr err;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        std::optional<std::string> component_name;
        std::string severity = "warning", message;
        std::optional<double> value;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        ok = val::optional_string(*body, "component_name", std::string::npos, component_name,
                                  problems) && ok;
        ok = val::def_string(*body, "severity", "warning", severity, problems) && ok;
        ok = val::req_string(*body, "message", message, problems) && ok;
        ok = val::opt_double(*body, "value", value, problems) && ok;
        if (!ok) return problems_response(problems);

        db::Transaction tx(*ctx.db);
        if (!ctx.db->exec_params(
                "INSERT INTO alarms (device_id, component_name, alarm_type, severity, message, "
                "value, status) VALUES (?, ?, 'process', ?, ?, ?, 'active')",
                {std::to_string(device_id), component_name, severity, message,
                 value ? sql::fmt_double(*value) : std::optional<std::string>{}}))
            return error_response(500, "Internal Server Error");
        int64_t id = ctx.db->last_insert_rowid();
        auto alarm = diag::load_alarm(*ctx.db, id);
        if (!alarm) return error_response(500, "Internal Server Error");
        // Manual alarms run the same chain as threshold alarms.
        try {
            auto [diagnosis, wo] = chain::on_alarm_created(*ctx.db, *alarm);
            (void)diagnosis;
            (void)wo;
        } catch (const std::exception &) {
            return error_response(500, "Internal Server Error");
        }
        auto row = load_alarm_row(*ctx.db, id);
        if (!row || !tx.commit()) return error_response(500, "Internal Server Error");
        return json_response(201, alarm_json(*row));
    });
}

void AlarmsController::acknowledge(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &alarm_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr auth_err;
        auto authed = require_permission(req, "alarm.ack", auth_err);
        if (!authed) return auth_err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!val::path_int(alarm_id, "alarm_id", id, problems))
            return problems_response(problems);
        drogon::HttpResponsePtr err;
        auto body = parse_body(req, err);
        if (!body) return err;
        // AlarmAck: user_id is accepted but ignored (confirmer = current user).
        std::optional<int64_t> ignored_user;
        if (!val::opt_int(*body, "user_id", ignored_user, problems))
            return problems_response(problems);
        if (!load_alarm_row(*ctx.db, id)) return error_response(404, "Alarm not found");
        db::Transaction tx(*ctx.db);
        ctx.db->exec_params(
            "UPDATE alarms SET status='acknowledged', acknowledged_by=?, acknowledged_at=? "
            "WHERE id=?",
            {std::to_string(authed->user.id), util::format_db(util::now_utc()),
             std::to_string(id)});
        auto row = load_alarm_row(*ctx.db, id);
        if (!row || !tx.commit()) return error_response(500, "Internal Server Error");
        return json_response(200, alarm_json(*row));
    });
}

void AlarmsController::resolve(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &alarm_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr auth_err;
        auto authed = require_permission(req, "alarm.close", auth_err);
        if (!authed) return auth_err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!val::path_int(alarm_id, "alarm_id", id, problems))
            return problems_response(problems);
        drogon::HttpResponsePtr err;
        auto body = parse_body(req, err);
        if (!body) return err;
        std::optional<std::string> resolution;
        if (!val::optional_string(*body, "resolution", std::string::npos, resolution, problems))
            return problems_response(problems);
        if (!load_alarm_row(*ctx.db, id)) return error_response(404, "Alarm not found");
        db::Transaction tx(*ctx.db);
        if (resolution) {
            ctx.db->exec_params(
                "UPDATE alarms SET status='resolved', resolved_at=?, resolved_by=?, "
                "resolution=? WHERE id=?",
                {util::format_db(util::now_utc()), std::to_string(authed->user.id), *resolution,
                 std::to_string(id)});
        } else {
            ctx.db->exec_params(
                "UPDATE alarms SET status='resolved', resolved_at=?, resolved_by=? WHERE id=?",
                {util::format_db(util::now_utc()), std::to_string(authed->user.id),
                 std::to_string(id)});
        }
        auto row = load_alarm_row(*ctx.db, id);
        if (!row || !tx.commit()) return error_response(500, "Internal Server Error");
        return json_response(200, alarm_json(*row));
    });
}

void AlarmsController::listRules(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "alarm", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    std::optional<int64_t> device_id;
    {
        int64_t v = 0;
        if (val::query_int(req, "device_id", std::nullopt, std::nullopt, std::nullopt, v,
                           problems))
            device_id = v;
        else if (!req->getParameter("device_id").empty())
            return callback(problems_response(problems));
    }
    AppContext &ctx = app_context();
    db::Params params;
    std::string sql =
        "SELECT id, device_id, component_name, rule_type, low_limit, high_limit, severity, "
        "is_enabled, deadband, delay_seconds, chatter_window_seconds, chatter_limit "
        "FROM alarm_rules";
    if (device_id) {
        sql += " WHERE device_id = ?";
        params.push_back(std::to_string(*device_id));
    }
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(sql, params)) {
        out.push_back({{"id", sql::cell_int(r, 0).value_or(0)},
                       {"device_id", sql::cell_json_int(r, 1)},
                       {"component_name", sql::cell_str(r, 2) ? nlohmann::json(*sql::cell_str(r, 2)) : nlohmann::json(nullptr)},
                       {"rule_type", sql::cell_str(r, 3).value_or("")},
                       {"low_limit", sql::cell_json_number(r, 4)},
                       {"high_limit", sql::cell_json_number(r, 5)},
                       {"severity", sql::cell_str(r, 6).value_or("")},
                       {"is_enabled", sql::cell_bool(r, 7)},
                       {"deadband", sql::cell_double(r, 8).value_or(0)},
                       {"delay_seconds", sql::cell_int(r, 9).value_or(0)},
                       {"chatter_window_seconds", sql::cell_int(r, 10).value_or(60)},
                       {"chatter_limit", sql::cell_int(r, 11).value_or(0)}});
    }
    callback(json_response(200, out));
}

void AlarmsController::createRule(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr auth_err;
        auto authed = require_permission(req, "alarm.rule.write", auth_err);
        if (!authed) return auth_err;
        uid = authed->user.id;
        drogon::HttpResponsePtr err;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        std::string component_name, rule_type = "threshold", severity = "warning";
        std::optional<double> low_limit, high_limit;
        double deadband = 0;
        int64_t delay_seconds = 0, chatter_window_seconds = 60, chatter_limit = 0;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        ok = val::req_string(*body, "component_name", component_name, problems) && ok;
        ok = val::def_string(*body, "rule_type", "threshold", rule_type, problems) && ok;
        ok = val::opt_double(*body, "low_limit", low_limit, problems) && ok;
        ok = val::opt_double(*body, "high_limit", high_limit, problems) && ok;
        ok = val::def_string(*body, "severity", "warning", severity, problems) && ok;
        ok = val::def_double(*body, "deadband", 0, deadband, problems) && ok;
        ok = val::def_int(*body, "delay_seconds", 0, delay_seconds, problems) && ok;
        ok = val::def_int(*body, "chatter_window_seconds", 60, chatter_window_seconds,
                          problems) &&
             ok;
        ok = val::def_int(*body, "chatter_limit", 0, chatter_limit, problems) && ok;
        if (!ok) return problems_response(problems);

        db::Transaction tx(*ctx.db);
        // is_enabled is NOT NULL in the DDL (its True default lives in the
        // Python model); new rules are always enabled.
        if (!ctx.db->exec_params(
                "INSERT INTO alarm_rules (device_id, component_name, rule_type, low_limit, "
                "high_limit, severity, is_enabled, deadband, delay_seconds, "
                "chatter_window_seconds, chatter_limit) VALUES (?,?,?,?,?,?,1,?,?,?,?)",
                {std::to_string(device_id), component_name, rule_type,
                 low_limit ? sql::fmt_double(*low_limit) : std::optional<std::string>{},
                 high_limit ? sql::fmt_double(*high_limit) : std::optional<std::string>{},
                 severity, sql::fmt_double(deadband), std::to_string(delay_seconds),
                 std::to_string(chatter_window_seconds), std::to_string(chatter_limit)}))
            return error_response(500, "Internal Server Error");
        int64_t id = ctx.db->last_insert_rowid();
        auto row = ctx.db->query_one(
            "SELECT id, device_id, component_name, rule_type, low_limit, high_limit, severity, "
            "is_enabled, deadband, delay_seconds, chatter_window_seconds, chatter_limit "
            "FROM alarm_rules WHERE id = ?",
            {std::to_string(id)});
        if (!row || !tx.commit()) return error_response(500, "Internal Server Error");
        nlohmann::json out = {{"id", sql::cell_int(*row, 0).value_or(0)},
                              {"device_id", sql::cell_json_int(*row, 1)},
                              {"component_name", sql::cell_str(*row, 2) ? nlohmann::json(*sql::cell_str(*row, 2)) : nlohmann::json(nullptr)},
                              {"rule_type", sql::cell_str(*row, 3).value_or("")},
                              {"low_limit", sql::cell_json_number(*row, 4)},
                              {"high_limit", sql::cell_json_number(*row, 5)},
                              {"severity", sql::cell_str(*row, 6).value_or("")},
                              {"is_enabled", sql::cell_bool(*row, 7)},
                              {"deadband", sql::cell_double(*row, 8).value_or(0)},
                              {"delay_seconds", sql::cell_int(*row, 9).value_or(0)},
                              {"chatter_window_seconds", sql::cell_int(*row, 10).value_or(60)},
                              {"chatter_limit", sql::cell_int(*row, 11).value_or(0)}};
        return json_response(201, out);
    });
}

void AlarmsController::alarmStats(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "alarm", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t limit = 10;
    if (!val::query_int(req, "limit", 10, 1, 100, limit, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    util::TimePoint now = util::now_utc();
    // Truncate to the hour (UTC).
    int64_t epoch = util::to_epoch_seconds(now);
    util::TimePoint end = util::from_epoch_seconds(epoch - epoch % 3600);
    util::TimePoint start = util::add_seconds(end, -23 * 3600);
    std::map<int64_t, int> hour_counts;
    for (const auto &r : ctx.db->query(
             "SELECT triggered_at FROM alarms WHERE triggered_at >= ? AND status != 'suppressed'",
             {util::format_db(start)})) {
        auto t = sql::cell_str(r, 0);
        if (!t) continue;
        auto tp = util::parse_datetime(*t);
        if (!tp) continue;
        int64_t e = util::to_epoch_seconds(*tp);
        int64_t bucket = e - e % 3600;
        hour_counts[bucket]++;
    }
    nlohmann::json hourly = nlohmann::json::array();
    for (int i = 0; i < 24; ++i) {
        util::TimePoint h = util::add_seconds(start, i * 3600);
        int64_t bucket = util::to_epoch_seconds(h);
        hourly.push_back({{"hour", sql::iso_plus00(h)},
                          {"count", hour_counts.count(bucket) ? hour_counts[bucket] : 0}});
    }
    nlohmann::json top = nlohmann::json::array();
    for (const auto &r : ctx.db->query(
             "SELECT device_id, component_name, COUNT(*) FROM alarms "
             "WHERE status != 'suppressed' GROUP BY device_id, component_name "
             "ORDER BY COUNT(*) DESC LIMIT ?",
             {std::to_string(limit)})) {
        top.push_back({{"device_id", sql::cell_json_int(r, 0)},
                       {"component_name", sql::cell_str(r, 1) ? nlohmann::json(*sql::cell_str(r, 1)) : nlohmann::json(nullptr)},
                       {"count", sql::cell_int(r, 2).value_or(0)}});
    }
    callback(json_response(200, {{"hourly", hourly}, {"top_components", top}}));
}

void AlarmsController::listShelves(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "alarm", auth_err)) return callback(auth_err);
    AppContext &ctx = app_context();
    util::TimePoint now = util::now_utc();
    nlohmann::json out = nlohmann::json::array();
    auto iso_or_null = [](const std::optional<std::string> &s) {
        if (!s) return nlohmann::json(nullptr);
        return nlohmann::json(sql::iso_from_db(*s));
    };
    for (const auto &r : ctx.db->query(
             "SELECT id, rule_id, component_name, reason, expires_at, created_by, created_at "
             "FROM alarm_shelves ORDER BY created_at DESC")) {
        auto exp = sql::cell_str(r, 4);
        if (exp) {
            auto tp = util::parse_datetime(*exp);
            if (tp && *tp <= now) continue;  // expired shelves read as auto-restored
        }
        out.push_back({{"id", sql::cell_int(r, 0).value_or(0)},
                       {"rule_id", sql::cell_json_int(r, 1)},
                       {"component_name", sql::cell_str(r, 2) ? nlohmann::json(*sql::cell_str(r, 2)) : nlohmann::json(nullptr)},
                       {"reason", sql::cell_str(r, 3) ? nlohmann::json(*sql::cell_str(r, 3)) : nlohmann::json(nullptr)},
                       {"expires_at", iso_or_null(exp)},
                       {"created_by", sql::cell_json_int(r, 5)},
                       {"created_at", iso_or_null(sql::cell_str(r, 6))}});
    }
    callback(json_response(200, out));
}

void AlarmsController::createShelf(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr auth_err;
        auto authed = require_permission(req, "alarm.ack", auth_err);
        if (!authed) return auth_err;
        uid = authed->user.id;
        drogon::HttpResponsePtr err;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<int64_t> rule_id;
        std::optional<std::string> component_name, reason;
        std::optional<util::TimePoint> expires_at;
        bool ok = val::opt_int(*body, "rule_id", rule_id, problems);
        ok = val::optional_string(*body, "component_name", std::string::npos, component_name,
                                  problems) && ok;
        ok = val::optional_string(*body, "reason", std::string::npos, reason, problems) && ok;
        ok = val::opt_datetime(*body, "expires_at", expires_at, problems) && ok;
        if (!ok) return problems_response(problems);
        if (!rule_id && (!component_name || component_name->empty()))
            return error_response(422, "rule_id and component_name cannot both be empty");

        if (rule_id &&
            !ctx.db->query_scalar("SELECT id FROM alarm_rules WHERE id = ?",
                                  {std::to_string(*rule_id)}))
            return error_response(404, "Alarm rule not found");
        db::Transaction tx(*ctx.db);
        if (!ctx.db->exec_params(
                "INSERT INTO alarm_shelves (rule_id, component_name, reason, expires_at, "
                "created_by) VALUES (?,?,?,?,?)",
                {rule_id ? std::to_string(*rule_id) : std::optional<std::string>{},
                 component_name, reason,
                 expires_at ? util::format_db(*expires_at) : std::optional<std::string>{},
                 std::to_string(authed->user.id)}))
            return error_response(500, "Internal Server Error");
        int64_t id = ctx.db->last_insert_rowid();
        auto row = ctx.db->query_one(
            "SELECT id, rule_id, component_name, reason, expires_at, created_by, created_at "
            "FROM alarm_shelves WHERE id = ?",
            {std::to_string(id)});
        if (!row || !tx.commit()) return error_response(500, "Internal Server Error");
        auto iso_or_null = [](const std::optional<std::string> &s) {
            if (!s) return nlohmann::json(nullptr);
            return nlohmann::json(sql::iso_from_db(*s));
        };
        nlohmann::json out = {{"id", sql::cell_int(*row, 0).value_or(0)},
                              {"rule_id", sql::cell_json_int(*row, 1)},
                              {"component_name", sql::cell_str(*row, 2) ? nlohmann::json(*sql::cell_str(*row, 2)) : nlohmann::json(nullptr)},
                              {"reason", sql::cell_str(*row, 3) ? nlohmann::json(*sql::cell_str(*row, 3)) : nlohmann::json(nullptr)},
                              {"expires_at", iso_or_null(sql::cell_str(*row, 4))},
                              {"created_by", sql::cell_json_int(*row, 5)},
                              {"created_at", iso_or_null(sql::cell_str(*row, 6))}};
        return json_response(201, out);
    });
}

void AlarmsController::deleteShelf(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &shelf_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr auth_err;
        auto authed = require_permission(req, "alarm.ack", auth_err);
        if (!authed) return auth_err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!val::path_int(shelf_id, "shelf_id", id, problems))
            return problems_response(problems);
        if (!ctx.db->query_scalar("SELECT id FROM alarm_shelves WHERE id = ?",
                                  {std::to_string(id)}))
            return error_response(404, "Alarm shelf not found");
        db::Transaction tx(*ctx.db);
        ctx.db->exec_params("DELETE FROM alarm_shelves WHERE id = ?", {std::to_string(id)});
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        return no_content_response();
    });
}

void AlarmsController::listWindows(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "alarm", auth_err)) return callback(auth_err);
    AppContext &ctx = app_context();
    nlohmann::json out = nlohmann::json::array();
    auto iso_or_null = [](const std::optional<std::string> &s) {
        if (!s) return nlohmann::json(nullptr);
        return nlohmann::json(sql::iso_from_db(*s));
    };
    for (const auto &r : ctx.db->query(
             "SELECT id, device_id, component_name, starts_at, ends_at, reason, kind, "
             "ended_at, suppressed_breaches, work_order_id, created_by, created_at "
             "FROM maintenance_windows ORDER BY starts_at DESC")) {
        out.push_back({{"id", sql::cell_int(r, 0).value_or(0)},
                       {"device_id", sql::cell_json_int(r, 1)},
                       {"component_name", sql::cell_str(r, 2) ? nlohmann::json(*sql::cell_str(r, 2)) : nlohmann::json(nullptr)},
                       {"starts_at", sql::iso_from_db(sql::cell_str(r, 3).value_or(""))},
                       {"ends_at", sql::iso_from_db(sql::cell_str(r, 4).value_or(""))},
                       {"reason", sql::cell_str(r, 5) ? nlohmann::json(*sql::cell_str(r, 5)) : nlohmann::json(nullptr)},
                       {"kind", sql::cell_str(r, 6).value_or("maintenance")},
                       {"ended_at", iso_or_null(sql::cell_str(r, 7))},
                       {"suppressed_breaches", sql::cell_int(r, 8).value_or(0)},
                       {"work_order_id", sql::cell_json_int(r, 9)},
                       {"created_by", sql::cell_json_int(r, 10)},
                       {"created_at", iso_or_null(sql::cell_str(r, 11))}});
    }
    callback(json_response(200, out));
}

void AlarmsController::createWindow(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr auth_err;
        auto authed = require_permission(req, "maintenance.write", auth_err);
        if (!authed) return auth_err;
        uid = authed->user.id;
        drogon::HttpResponsePtr err;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<int64_t> device_id;
        std::optional<std::string> component_name, reason;
        util::TimePoint starts_at{}, ends_at{};
        bool ok = val::opt_int(*body, "device_id", device_id, problems);
        ok = val::optional_string(*body, "component_name", std::string::npos, component_name,
                                  problems) && ok;
        ok = val::req_datetime(*body, "starts_at", starts_at, problems) && ok;
        ok = val::req_datetime(*body, "ends_at", ends_at, problems) && ok;
        ok = val::optional_string(*body, "reason", std::string::npos, reason, problems) && ok;
        if (!ok) return problems_response(problems);
        if (!device_id && (!component_name || component_name->empty()))
            return error_response(422, "device_id and component_name cannot both be empty");

        if (device_id && !chain::load_device(*ctx.db, *device_id))
            return error_response(404, "Device not found");
        if (ends_at <= starts_at)
            return error_response(422, "ends_at must be after starts_at");
        db::Transaction tx(*ctx.db);
        // kind / suppressed_breaches are NOT NULL in the DDL (their defaults
        // live in the Python model).
        if (!ctx.db->exec_params(
                "INSERT INTO maintenance_windows (device_id, component_name, starts_at, "
                "ends_at, reason, kind, suppressed_breaches, created_by) "
                "VALUES (?,?,?,?,?,'maintenance',0,?)",
                {device_id ? std::to_string(*device_id) : std::optional<std::string>{},
                 component_name, util::format_db(starts_at), util::format_db(ends_at), reason,
                 std::to_string(authed->user.id)}))
            return error_response(500, "Internal Server Error");
        int64_t id = ctx.db->last_insert_rowid();
        auto row = ctx.db->query_one(
            "SELECT id, device_id, component_name, starts_at, ends_at, reason, kind, "
            "ended_at, suppressed_breaches, work_order_id, created_by, created_at "
            "FROM maintenance_windows WHERE id = ?",
            {std::to_string(id)});
        if (!row || !tx.commit()) return error_response(500, "Internal Server Error");
        auto iso_or_null = [](const std::optional<std::string> &s) {
            if (!s) return nlohmann::json(nullptr);
            return nlohmann::json(sql::iso_from_db(*s));
        };
        nlohmann::json out = {{"id", sql::cell_int(*row, 0).value_or(0)},
                              {"device_id", sql::cell_json_int(*row, 1)},
                              {"component_name", sql::cell_str(*row, 2) ? nlohmann::json(*sql::cell_str(*row, 2)) : nlohmann::json(nullptr)},
                              {"starts_at", sql::iso_from_db(sql::cell_str(*row, 3).value_or(""))},
                              {"ends_at", sql::iso_from_db(sql::cell_str(*row, 4).value_or(""))},
                              {"reason", sql::cell_str(*row, 5) ? nlohmann::json(*sql::cell_str(*row, 5)) : nlohmann::json(nullptr)},
                              {"kind", sql::cell_str(*row, 6).value_or("maintenance")},
                              {"ended_at", iso_or_null(sql::cell_str(*row, 7))},
                              {"suppressed_breaches", sql::cell_int(*row, 8).value_or(0)},
                              {"work_order_id", sql::cell_json_int(*row, 9)},
                              {"created_by", sql::cell_json_int(*row, 10)},
                              {"created_at", iso_or_null(sql::cell_str(*row, 11))}};
        return json_response(201, out);
    });
}

void AlarmsController::deleteWindow(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &window_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr auth_err;
        auto authed = require_permission(req, "maintenance.write", auth_err);
        if (!authed) return auth_err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!val::path_int(window_id, "window_id", id, problems))
            return problems_response(problems);
        if (!ctx.db->query_scalar("SELECT id FROM maintenance_windows WHERE id = ?",
                                  {std::to_string(id)}))
            return error_response(404, "Maintenance window not found");
        db::Transaction tx(*ctx.db);
        ctx.db->exec_params("DELETE FROM maintenance_windows WHERE id = ?",
                            {std::to_string(id)});
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        return no_content_response();
    });
}

void AlarmsController::diagnose(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &alarm_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr auth_err;
        auto authed = require_permission(req, "ai.run", auth_err);
        if (!authed) return auth_err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!val::path_int(alarm_id, "alarm_id", id, problems))
            return problems_response(problems);
        auto alarm = diag::load_alarm(*ctx.db, id);
        if (!alarm) return error_response(404, "Alarm not found");
        if (!alarm->component_name)
            return error_response(422, "Alarm has no component_name; nothing to diagnose");
        db::Transaction tx(*ctx.db);
        std::optional<diag::DiagnosisRow> diagnosis;
        try {
            diagnosis = diag::diagnose_alarm(*ctx.db, *alarm, "alarm_manual", authed->user.id);
            if (diagnosis) hooks::refresh_open_work_order(*ctx.db, *alarm, *diagnosis);
        } catch (const std::exception &) {
            return error_response(500, "Internal Server Error");
        }
        if (!diagnosis) return error_response(500, "Internal Server Error");
        auto row = diag::load_diagnosis(*ctx.db, diagnosis->id);
        if (!row || !tx.commit()) return error_response(500, "Internal Server Error");
        return json_response(200, diagnosis_json(*row));
    });
}

void AlarmsController::chain(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &alarm_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "alarm", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!val::path_int(alarm_id, "alarm_id", id, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto alarm = diag::load_alarm(*ctx.db, id);
    if (!alarm) return callback(error_response(404, "Alarm not found"));
    callback(json_response(200, trace::build_chain(*ctx.db, *alarm)));
}

}  // namespace aims::http
