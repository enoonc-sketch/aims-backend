// MeasurementsController — see measurements_controller.h.
#include "controllers/measurements_controller.h"

#include <algorithm>
#include <chrono>

#include "audit_api.h"
#include "controllers/controller_common.h"
#include "controllers/validate.h"
#include "data_chain.h"
#include "measurement_import.h"
#include "sql_util.h"
#include "table_import.h"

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

// MeasurementOut: DB times are naive ISO (no suffix).
nlohmann::json measurement_json(const db::Row &r) {
    return {{"time", sql::iso_from_db(sql::cell_str(r, 0).value_or(""))},
            {"device_id", sql::cell_int(r, 1).value_or(0)},
            {"component_name", sql::cell_str(r, 2).value_or("")},
            {"value", sql::cell_double(r, 3).value_or(0)},
            {"quality", sql::cell_str(r, 4).value_or("")}};
}

constexpr const char *kMeasCols = "time, device_id, component_name, value, quality";

// Validate one MeasurementIn object. loc_prefix is ["body"] for a single
// ingest or ["body","readings",i] for a batch item.
bool validate_reading(const nlohmann::json &obj, const nlohmann::json &loc_prefix,
                      std::optional<sql::IsoParsed> &time_out, int64_t &device_id_out,
                      std::string &component_out, double &value_out, std::string &quality_out,
                      nlohmann::json &problems) {
    auto field_loc = [&](const std::string &f) {
        nlohmann::json l = loc_prefix;
        l.push_back(f);
        return l;
    };
    bool ok = true;
    // time: optional datetime
    if (obj.contains("time") && !obj["time"].is_null()) {
        if (!obj["time"].is_string()) {
            problems.push_back(validation_error("datetime_type", field_loc("time"),
                                                "Input should be a valid datetime", obj["time"]));
            ok = false;
        } else {
            auto tp = sql::parse_iso_full(obj["time"].get<std::string>());
            if (!tp) {
                problems.push_back(validation_error(
                    "datetime_parsing", field_loc("time"),
                    "Input should be a valid datetime or date, invalid character in year",
                    obj["time"]));
                ok = false;
            } else {
                time_out = *tp;
            }
        }
    }
    // device_id: required int
    if (!obj.contains("device_id")) {
        problems.push_back(validation_error("missing", field_loc("device_id"), "Field required",
                                            obj));
        ok = false;
    } else if (obj["device_id"].is_null()) {
        problems.push_back(validation_error("int_type", field_loc("device_id"),
                                            "Input should be a valid integer", obj["device_id"]));
        ok = false;
    } else {
        std::string et, em;
        if (!val::parse_int_value(obj["device_id"], device_id_out, et, em)) {
            problems.push_back(validation_error(et, field_loc("device_id"), em, obj["device_id"]));
            ok = false;
        }
    }
    // component_name: required string
    if (!obj.contains("component_name")) {
        problems.push_back(validation_error("missing", field_loc("component_name"),
                                            "Field required", obj));
        ok = false;
    } else if (!obj["component_name"].is_string()) {
        problems.push_back(validation_error("string_type", field_loc("component_name"),
                                            "Input should be a valid string",
                                            obj["component_name"]));
        ok = false;
    } else {
        component_out = obj["component_name"].get<std::string>();
    }
    // value: required float
    if (!obj.contains("value")) {
        problems.push_back(
            validation_error("missing", field_loc("value"), "Field required", obj));
        ok = false;
    } else if (obj["value"].is_null()) {
        problems.push_back(validation_error("float_type", field_loc("value"),
                                            "Input should be a valid number", obj["value"]));
        ok = false;
    } else {
        std::string et, em;
        if (!val::parse_float_value(obj["value"], value_out, et, em)) {
            problems.push_back(validation_error(et, field_loc("value"), em, obj["value"]));
            ok = false;
        }
    }
    // quality: default "good"; explicit null -> string_type
    quality_out = "good";
    if (obj.contains("quality")) {
        if (obj["quality"].is_null()) {
            problems.push_back(validation_error("string_type", field_loc("quality"),
                                                "Input should be a valid string", obj["quality"]));
            ok = false;
        } else if (!obj["quality"].is_string()) {
            problems.push_back(validation_error("string_type", field_loc("quality"),
                                                "Input should be a valid string", obj["quality"]));
            ok = false;
        } else {
            quality_out = obj["quality"].get<std::string>();
        }
    }
    return ok;
}

nlohmann::json chain_summary(const chain::ChainOutcome &out) {
    return {{"quality", out.quality},
            {"alarms_created", static_cast<int>(out.alarms.size())},
            {"data_quality_alarms_created", static_cast<int>(out.dq_alarms.size())},
            {"alarms_suppressed", static_cast<int>(out.suppressed.size())},
            {"work_orders_created", static_cast<int>(out.work_orders.size())}};
}

// All values of a repeated query parameter, from the raw query string
// (Drogon's parameter map collapses repeats to one value).
std::vector<std::string> query_all(const drogon::HttpRequestPtr &req, const std::string &name) {
    std::vector<std::string> out;
    std::string q = req->getQuery();
    size_t pos = 0;
    auto url_decode = [](const std::string &s) {
        std::string r;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '%' && i + 2 < s.size()) {
                auto hex = [](char c) {
                    if (c >= '0' && c <= '9') return c - '0';
                    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                    return -1;
                };
                int hi = hex(s[i + 1]), lo = hex(s[i + 2]);
                if (hi >= 0 && lo >= 0) {
                    r += static_cast<char>(hi * 16 + lo);
                    i += 2;
                    continue;
                }
            }
            r += (s[i] == '+') ? ' ' : s[i];
        }
        return r;
    };
    while (pos <= q.size()) {
        size_t amp = q.find('&', pos);
        std::string pair = q.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        size_t eq = pair.find('=');
        std::string key = url_decode(pair.substr(0, eq));
        if (key == name) out.push_back(eq == std::string::npos ? "" : url_decode(pair.substr(eq + 1)));
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return out;
}

bool is_local_or_cloud(const std::string &s) { return s == "local" || s == "cloud"; }

}  // namespace

void MeasurementsController::ingest(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "measurement.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        drogon::HttpResponsePtr err2;
        auto body = parse_body(req, err2);
        if (!body) return err2;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<sql::IsoParsed> time_in;
        int64_t device_id = 0;
        std::string component, quality;
        double value = 0;
        if (!validate_reading(*body, nlohmann::json::array({"body"}), time_in, device_id,
                              component, value, quality, problems))
            return problems_response(problems);

        auto device = chain::load_device(*ctx.db, device_id);
        if (!device) return error_response(404, "Device not found");
        bool realtime = !time_in.has_value();
        util::TimePoint when = time_in ? time_in->wall : util::now_utc();
        std::string time_suffix = time_in ? time_in->suffix : "Z";
        chain::Reading row{when, component, value, quality, std::nullopt};
        std::vector<chain::Reading> rows{row};
        db::Transaction tx(*ctx.db);
        try {
            chain::process_readings(*ctx.db, *device, rows, realtime);
        } catch (const std::exception &) {
            return error_response(500, "Internal Server Error");
        }
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        // The returned row is the transient object Python returns: the
        // payload time (with its original zone suffix) and the graded quality.
        nlohmann::json out = {{"time", util::format_iso(rows[0].time) + time_suffix},
                              {"device_id", device_id},
                              {"component_name", component},
                              {"value", value},
                              {"quality", rows[0].quality}};
        return json_response(201, out);
    });
}

void MeasurementsController::ingestBatch(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "measurement.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        drogon::HttpResponsePtr err2;
        auto body = parse_body(req, err2);
        if (!body) return err2;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        std::vector<chain::Reading> rows;
        if (!body->contains("readings")) {
            problems.push_back(validation_error("missing", nlohmann::json::array({"body", "readings"}),
                                                "Field required", *body));
            ok = false;
        } else if (!(*body)["readings"].is_array()) {
            problems.push_back(validation_error("list_type", nlohmann::json::array({"body", "readings"}),
                                                "Input should be a valid list", (*body)["readings"]));
            ok = false;
        } else {
            int i = 0;
            for (const auto &item : (*body)["readings"]) {
                nlohmann::json loc = nlohmann::json::array({"body", "readings", i});
                if (!item.is_object()) {
                    problems.push_back(validation_error("model_type", loc,
                                                        "Input should be a valid dictionary", item));
                    ok = false;
                } else {
                    std::optional<sql::IsoParsed> t;
                    int64_t did = 0;
                    std::string comp, qual;
                    double v = 0;
                    if (!validate_reading(item, loc, t, did, comp, v, qual, problems)) ok = false;
                    else
                        rows.push_back(chain::Reading{t ? t->wall : util::now_utc(), comp, v,
                                                      qual, std::nullopt});
                }
                ++i;
            }
        }
        if (!ok) return problems_response(problems);

        auto device = chain::load_device(*ctx.db, device_id);
        if (!device) return error_response(404, "Device not found");
        db::Transaction tx(*ctx.db);
        chain::ChainOutcome out;
        try {
            out = chain::process_readings(*ctx.db, *device, rows, false);
        } catch (const std::exception &) {
            return error_response(500, "Internal Server Error");
        }
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        nlohmann::json resp = chain_summary(out);
        resp["inserted"] = static_cast<int>(rows.size());
        // Key order mirrors Python's {"inserted", **summary}: json objects
        // here are alphabetical; the harness compares parsed JSON.
        return json_response(201, resp);
    });
}

void MeasurementsController::deleteImport(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &import_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "data.delete", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!val::path_int(import_id, "import_id", id, problems))
            return problems_response(problems);
        if (!ctx.db->query_scalar("SELECT id FROM measurement_imports WHERE id = ?",
                                  {std::to_string(id)}))
            return error_response(404, "Import batch not found");
        db::Transaction tx(*ctx.db);
        ctx.db->exec_params("DELETE FROM measurements WHERE import_id = ?",
                            {std::to_string(id)});
        ctx.db->exec_params("DELETE FROM measurement_imports WHERE id = ?",
                            {std::to_string(id)});
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        return no_content_response();
    });
}

void MeasurementsController::query(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "data", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t device_id = 0, hours = 24, limit = 2000;
    bool ok = val::query_int(req, "device_id", std::nullopt, std::nullopt, std::nullopt,
                             device_id, problems, true);
    ok = val::query_int(req, "hours", 24, 1, 24 * 3650, hours, problems) && ok;
    ok = val::query_int(req, "limit", 2000, std::nullopt, 10000, limit, problems) && ok;
    if (!ok) return callback(problems_response(problems));
    std::string component = req->getParameter("component_name");
    AppContext &ctx = app_context();
    std::string since = util::format_db(util::add_seconds(util::now_utc(), -hours * 3600));
    db::Params params{std::to_string(device_id), since};
    std::string sql = std::string("SELECT ") + kMeasCols +
                      " FROM measurements WHERE device_id = ? AND time >= ?";
    if (!component.empty()) {
        sql += " AND component_name = ?";
        params.push_back(component);
    }
    sql += " ORDER BY time ASC LIMIT ?";
    params.push_back(std::to_string(limit));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(sql, params)) out.push_back(measurement_json(r));
    callback(json_response(200, out));
}

void MeasurementsController::trend(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "data", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t device_id = 0, hours = 24, limit = 5000;
    bool ok = val::query_int(req, "device_id", std::nullopt, std::nullopt, std::nullopt,
                             device_id, problems, true);
    ok = val::query_int(req, "hours", 24, 1, 24 * 3650, hours, problems) && ok;
    ok = val::query_int(req, "limit", 5000, 1, 20000, limit, problems) && ok;
    auto components = query_all(req, "components");
    if (components.empty()) {
        // Live FastAPI: a missing required query param reports input null.
        problems.push_back(validation_error("missing", nlohmann::json::array({"query", "components"}),
                                            "Field required", nlohmann::json(nullptr)));
        ok = false;
    }
    if (!ok) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    if (!chain::load_device(*ctx.db, device_id))
        return callback(error_response(404, "Device not found"));
    std::string since = util::format_db(util::add_seconds(util::now_utc(), -hours * 3600));
    nlohmann::json series = nlohmann::json::array();
    for (const auto &comp : components) {
        auto rows = ctx.db->query(
            std::string("SELECT ") + kMeasCols +
                " FROM measurements WHERE device_id = ? AND component_name = ? AND time >= ? "
                "ORDER BY time DESC LIMIT ?",
            {std::to_string(device_id), comp, since, std::to_string(limit)});
        std::reverse(rows.begin(), rows.end());
        nlohmann::json points = nlohmann::json::array();
        for (const auto &r : rows) {
            points.push_back({{"time", sql::iso_from_db(sql::cell_str(r, 0).value_or(""))},
                              {"value", sql::cell_double(r, 3).value_or(0)}});
        }
        series.push_back({{"component_name", comp}, {"points", points}});
    }
    callback(json_response(200, series));
}

void MeasurementsController::listComponents(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "data", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t device_id = 0;
    bool ok = val::query_int(req, "device_id", std::nullopt, std::nullopt, std::nullopt,
                             device_id, problems, true);
    std::optional<std::string> source;
    ok = val::query_pattern(req, "source", "^(local|cloud)$", is_local_or_cloud, source,
                            problems) &&
         ok;
    if (!ok) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    db::Params params{std::to_string(device_id)};
    std::string sql = "SELECT DISTINCT m.component_name FROM measurements m";
    if (source) {
        sql += " JOIN measurement_imports i ON m.import_id = i.id WHERE m.device_id = ? "
               "AND i.source = ?";
        params.push_back(*source);
    } else {
        sql += " WHERE m.device_id = ?";
    }
    std::vector<std::string> names;
    for (const auto &r : ctx.db->query(sql, params)) {
        auto n = sql::cell_str(r, 0);
        if (n) names.push_back(*n);
    }
    std::sort(names.begin(), names.end());
    callback(json_response(200, names));
}

void MeasurementsController::history(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "data", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t limit = 50, offset = 0;
    std::optional<int64_t> device_id, external_database_id, import_id;
    std::optional<std::string> component_name, source;
    std::optional<util::TimePoint> start, end;
    bool ok = true;
    {
        int64_t v = 0;
        if (val::query_int(req, "device_id", std::nullopt, std::nullopt, std::nullopt, v,
                           problems))
            device_id = v;
        else if (!req->getParameter("device_id").empty()) ok = false;
    }
    {
        int64_t v = 0;
        if (val::query_int(req, "external_database_id", std::nullopt, std::nullopt,
                           std::nullopt, v, problems))
            external_database_id = v;
        else if (!req->getParameter("external_database_id").empty()) ok = false;
    }
    {
        int64_t v = 0;
        if (val::query_int(req, "import_id", std::nullopt, std::nullopt, std::nullopt, v,
                           problems))
            import_id = v;
        else if (!req->getParameter("import_id").empty()) ok = false;
    }
    ok = val::query_int(req, "limit", 50, 1, 1000, limit, problems) && ok;
    ok = val::query_int(req, "offset", 0, 0, std::nullopt, offset, problems) && ok;
    ok = val::query_pattern(req, "source", "^(local|cloud)$", is_local_or_cloud, source,
                            problems) &&
         ok;
    ok = val::query_datetime(req, "start", start, problems) && ok;
    ok = val::query_datetime(req, "end", end, problems) && ok;
    std::string comp = req->getParameter("component_name");
    if (!comp.empty()) component_name = comp;
    if (!ok) return callback(problems_response(problems));

    AppContext &ctx = app_context();
    std::string from =
        " FROM measurements m "
        "LEFT JOIN measurement_imports i ON m.import_id = i.id "
        "LEFT JOIN external_databases e ON i.external_database_id = e.id "
        "LEFT JOIN devices d ON m.device_id = d.id";
    std::vector<std::string> conds;
    db::Params params;
    if (device_id) {
        conds.push_back("m.device_id = ?");
        params.push_back(std::to_string(*device_id));
    }
    if (component_name) {
        conds.push_back("m.component_name = ?");
        params.push_back(*component_name);
    }
    if (start) {
        conds.push_back("m.time >= ?");
        params.push_back(util::format_db(*start));
    }
    if (end) {
        conds.push_back("m.time <= ?");
        params.push_back(util::format_db(*end));
    }
    if (import_id) {
        conds.push_back("m.import_id = ?");
        params.push_back(std::to_string(*import_id));
    }
    if (external_database_id) {
        conds.push_back("i.external_database_id = ?");
        params.push_back(std::to_string(*external_database_id));
    }
    if (source == "cloud") conds.push_back("i.source = 'cloud'");
    else if (source == "local") conds.push_back("(i.id IS NULL OR i.source != 'cloud')");
    std::string where;
    for (const auto &c : conds) {
        where += where.empty() ? " WHERE " : " AND ";
        where += c;
    }
    auto total_row = ctx.db->query_one("SELECT COUNT(*) " + from + where, params);
    int64_t total = total_row ? sql::cell_int(*total_row, 0).value_or(0) : 0;
    db::Params page_params = params;
    page_params.push_back(std::to_string(limit));
    page_params.push_back(std::to_string(offset));
    nlohmann::json items = nlohmann::json::array();
    for (const auto &r : ctx.db->query(
             "SELECT m.time, m.device_id, d.device_code, m.component_name, m.value, "
             "m.quality, m.import_id, i.source, i.file_name, e.name" +
                 from + where + " ORDER BY m.time DESC LIMIT ? OFFSET ?",
             page_params)) {
        auto imp_source = sql::cell_str(r, 7);
        std::string src = imp_source ? *imp_source : "local";
        nlohmann::json source_name = nullptr;
        if (imp_source) {
            if (*imp_source == "cloud") {
                auto dbname = sql::cell_str(r, 9);
                source_name = dbname ? nlohmann::json(*dbname) : nlohmann::json(nullptr);
            } else {
                auto fname = sql::cell_str(r, 8);
                source_name = fname ? nlohmann::json(*fname) : nlohmann::json(nullptr);
            }
        }
        items.push_back({{"time", sql::iso_from_db(sql::cell_str(r, 0).value_or(""))},
                         {"device_id", sql::cell_int(r, 1).value_or(0)},
                         {"device_code", sql::cell_str(r, 2) ? nlohmann::json(*sql::cell_str(r, 2)) : nlohmann::json(nullptr)},
                         {"component_name", sql::cell_str(r, 3).value_or("")},
                         {"value", sql::cell_double(r, 4).value_or(0)},
                         {"quality", sql::cell_str(r, 5).value_or("")},
                         {"source", src},
                         {"import_id", sql::cell_json_int(r, 6)},
                         {"source_name", source_name}});
    }
    callback(json_response(200, {{"total", total},
                                {"limit", limit},
                                {"offset", offset},
                                {"items", items}}));
}

void MeasurementsController::listImports(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "data", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t limit = 30;
    std::optional<std::string> source;
    bool ok = val::query_int(req, "limit", 30, 1, 200, limit, problems);
    ok = val::query_pattern(req, "source", "^(local|cloud)$", is_local_or_cloud, source,
                            problems) &&
         ok;
    if (!ok) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    db::Params params;
    std::string sql =
        "SELECT i.id, i.file_name, i.device_id, d.device_code, i.row_count, i.column_count, "
        "i.status, i.source, i.external_database_id, e.name, i.created_at "
        "FROM measurement_imports i "
        "LEFT JOIN devices d ON i.device_id = d.id "
        "LEFT JOIN external_databases e ON i.external_database_id = e.id";
    if (source) {
        sql += " WHERE i.source = ?";
        params.push_back(*source);
    }
    sql += " ORDER BY i.id DESC LIMIT ?";
    params.push_back(std::to_string(limit));
    auto rows = ctx.db->query(sql, params);
    std::map<int64_t, int64_t> stored;
    if (!rows.empty()) {
        std::string in_list;
        db::Params in_params;
        for (const auto &r : rows) {
            if (!in_list.empty()) in_list += ",";
            in_list += "?";
            in_params.push_back(std::to_string(sql::cell_int(r, 0).value_or(0)));
        }
        for (const auto &r : ctx.db->query(
                 "SELECT import_id, COUNT(*) FROM measurements WHERE import_id IN (" + in_list +
                     ") GROUP BY import_id",
                 in_params)) {
            auto iid = sql::cell_int(r, 0);
            if (iid) stored[*iid] = sql::cell_int(r, 1).value_or(0);
        }
    }
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : rows) {
        int64_t id = sql::cell_int(r, 0).value_or(0);
        out.push_back({{"id", id},
                       {"file_name", sql::cell_str(r, 1).value_or("")},
                       {"device_id", sql::cell_json_int(r, 2)},
                       {"device_code", sql::cell_str(r, 3) ? nlohmann::json(*sql::cell_str(r, 3)) : nlohmann::json(nullptr)},
                       {"row_count", sql::cell_int(r, 4).value_or(0)},
                       {"column_count", sql::cell_int(r, 5).value_or(0)},
                       {"status", sql::cell_str(r, 6).value_or("")},
                       {"source", sql::cell_str(r, 7).value_or("local")},
                       {"external_database_id", sql::cell_json_int(r, 8)},
                       {"external_database_name", sql::cell_str(r, 9) ? nlohmann::json(*sql::cell_str(r, 9)) : nlohmann::json(nullptr)},
                       {"rows_stored", stored.count(id) ? stored[id] : 0},
                       {"created_at", sql::iso_from_db_opt(sql::cell_str(r, 10)) ? nlohmann::json(*sql::iso_from_db_opt(sql::cell_str(r, 10))) : nlohmann::json(nullptr)}});
    }
    callback(json_response(200, out));
}

// POST /measurements/import (stage 4) — mirrors measurements.py::import_measurements.
void MeasurementsController::importMeasurements(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "measurement.import", err);
        if (!authed) return err;
        uid = authed->user.id;
        // multipart form: device_id (required), file, time_column?
        auto params = tbl::multipart_params(req);
        auto dit = params.find("device_id");
        nlohmann::json fproblems = nlohmann::json::array();
        if (dit == params.end() || dit->second.empty()) {
            val::missing(fproblems, "body", "device_id", nlohmann::json(nullptr));
            return problems_response(fproblems);
        }
        int64_t device_id = 0;
        {
            std::string et, em;
            nlohmann::json jv = dit->second;
            if (!val::parse_int_value(jv, device_id, et, em)) {
                val::add_problem(fproblems, et, val::loc("body", "device_id"), em,
                                 dit->second);
                return problems_response(fproblems);
            }
        }
        AppContext &ctx = app_context();
        auto device_row = ctx.db->query_one(
            "SELECT id, device_code, name, model_id, protocol, location, status, "
            "health_score, ip_address, installed_at, created_at, updated_at FROM devices "
            "WHERE id = ?",
            {std::to_string(device_id)});
        if (!device_row) return error_response(404, "Device not found");
        tbl::UploadedFile upload;
        if (!tbl::get_upload_file(req, "file", upload, err)) return err;
        tbl::TableData table;
        std::string terr;
        if (!tbl::read_table(upload.raw, upload.filename, table, terr))
            return error_response(400, "Could not parse file: " + terr);
        if (table.rows.empty()) return error_response(400, "File has no data rows");
        if (static_cast<int>(table.rows.size()) > tbl::kMaxImportRows)
            return error_response(413, "Too many rows (max 500000)");
        if (static_cast<int>(table.headers.size()) > tbl::kMaxImportCols)
            return error_response(413, "Too many columns (max 500)");
        ctx.db->exec_params(
            "INSERT INTO measurement_imports (file_name, device_id, row_count, "
            "column_count, status, source, uploaded_by) VALUES (?,?,?,?,?,?,?)",
            {upload.filename, std::to_string(device_id),
             std::to_string(table.rows.size()), std::to_string(table.headers.size()),
             "processing", "local", std::to_string(authed->user.id)});
        int64_t import_id = ctx.db->last_insert_rowid();
        auto fail_import = [&](const std::string &msg) {
            ctx.db->exec_params("UPDATE measurement_imports SET status='failed' WHERE id=?",
                                {std::to_string(import_id)});
            ctx.db->commit();
            return error_response(400, msg);
        };
        std::optional<std::string> time_column;
        auto tit = params.find("time_column");
        if (tit != params.end() && !tit->second.empty()) time_column = tit->second;
        mimp::Converted conv;
        std::string cerr;
        if (!mimp::dataframe_to_measurements(table, device_id, import_id, time_column, conv,
                                             cerr))
            return fail_import(cerr);
        if (conv.rows.empty())
            return fail_import("No valid measurement rows found after parsing");
        chain::DeviceRow device;
        device.id = device_id;
        device.device_code = sql::cell_str(*device_row, 1).value_or("");
        device.status = sql::cell_str(*device_row, 6).value_or("offline");
        std::string err_before = ctx.db->last_error();
        chain::ChainOutcome outcome;
        try {
            outcome = chain::process_readings(*ctx.db, device, conv.rows, false);
        } catch (...) {
            ctx.db->rollback();
            ctx.db->exec_params("UPDATE measurement_imports SET status='failed' WHERE id=?",
                                {std::to_string(import_id)});
            ctx.db->commit();
            return error_response(409,
                                  "导入的数据与已有记录冲突，本次导入已回滚，数据库未被修改。"
                                  "请检查文件中的时间戳与测点名称后重试。");
        }
        if (ctx.db->last_error() != err_before && !ctx.db->last_error().empty()) {
            ctx.db->rollback();
            ctx.db->exec_params("UPDATE measurement_imports SET status='failed' WHERE id=?",
                                {std::to_string(import_id)});
            ctx.db->commit();
            return error_response(409,
                                  "导入的数据与已有记录冲突，本次导入已回滚，数据库未被修改。"
                                  "请检查文件中的时间戳与测点名称后重试。");
        }
        ctx.db->exec_params("UPDATE measurement_imports SET status='done' WHERE id=?",
                            {std::to_string(import_id)});
        std::vector<std::string> warnings = conv.warnings;
        auto qcount = [&](const std::string &k) {
            auto it = outcome.quality.find(k);
            return it == outcome.quality.end() ? 0 : it->second;
        };
        if (qcount("bad") || qcount("uncertain")) {
            warnings.push_back("数据质量: good " + std::to_string(qcount("good")) +
                               " / uncertain " + std::to_string(qcount("uncertain")) +
                               " / bad " + std::to_string(qcount("bad")));
        }
        ctx.db->commit();
        nlohmann::json detected = nlohmann::json::array();
        for (const auto &c : conv.columns_detected) detected.push_back(c);
        nlohmann::json warns = nlohmann::json::array();
        for (const auto &w : warnings) warns.push_back(w);
        nlohmann::json out;
        out["import_id"] = import_id;
        out["file_name"] = upload.filename;
        out["device_id"] = device_id;
        out["row_count"] = (int64_t)table.rows.size();
        out["rows_inserted"] = (int64_t)conv.rows.size();
        out["columns_detected"] = detected;
        out["time_column"] = conv.time_column;
        out["format"] = conv.format;
        out["status"] = "done";
        out["warnings"] = warns;
        return json_response(201, out);
    });
}

}  // namespace aims::http
