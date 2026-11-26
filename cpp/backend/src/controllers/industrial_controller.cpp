// IndustrialController — mirrors app/api/v1/industrial.py.
#include "controllers/industrial_controller.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "audit.h"
#include "controllers/audit_api.h"
#include "controllers/stage4_common.h"
#include "data_chain.h"
#include "data_quality.h"
#include "db.h"
#include "repair_feedback.h"
#include "sql_util.h"
#include "util_time.h"

namespace aims::http {
namespace {

using json = nlohmann::json;

// --- generic _dump helpers (Python _dump: every column, datetimes ISO) -----

json json_col(const db::Row &r, size_t i) {
    auto s = sql::cell_str(r, i);
    if (!s) return json(nullptr);
    try {
        return json::parse(*s);
    } catch (...) {
        return json(*s);
    }
}

json dt_col(const db::Row &r, size_t i) {
    auto s = sql::cell_str(r, i);
    if (!s) return json(nullptr);
    return json(sql::iso_from_db(*s));
}

// --- payload field extraction (dict payloads: SQLAlchemy coerces, missing
// NOT NULL -> 500, like Python's unhandled IntegrityError) ------------------

std::optional<int64_t> j_int(const json &body, const std::string &key) {
    if (!body.contains(key) || body[key].is_null()) return std::nullopt;
    const auto &v = body[key];
    if (v.is_number_integer() || v.is_number_unsigned()) return v.get<int64_t>();
    if (v.is_number_float()) {
        double d = v.get<double>();
        if (d == static_cast<double>(static_cast<int64_t>(d)))
            return static_cast<int64_t>(d);
        return std::nullopt;
    }
    if (v.is_string()) {
        try {
            size_t used = 0;
            long long n = std::stoll(v.get<std::string>(), &used);
            if (used == v.get<std::string>().size()) return n;
        } catch (...) {
        }
    }
    return std::nullopt;
}

std::optional<std::string> j_str_field(const json &body, const std::string &key) {
    if (!body.contains(key) || body[key].is_null()) return std::nullopt;
    const auto &v = body[key];
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number()) return v.dump();
    if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
    return std::nullopt;
}

std::optional<double> j_num(const json &body, const std::string &key) {
    if (!body.contains(key) || body[key].is_null()) return std::nullopt;
    const auto &v = body[key];
    if (v.is_number()) return v.get<double>();
    if (v.is_string()) {
        try {
            return std::stod(v.get<std::string>());
        } catch (...) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

std::optional<bool> j_bool_field(const json &body, const std::string &key) {
    if (!body.contains(key) || body[key].is_null()) return std::nullopt;
    const auto &v = body[key];
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number_integer()) return v.get<int64_t>() != 0;
    return std::nullopt;
}

std::optional<std::string> j_json_field(const json &body, const std::string &key) {
    if (!body.contains(key) || body[key].is_null()) return std::nullopt;
    return body[key].dump();
}

// ISO datetime string -> DB wall time; nullopt on missing/null/invalid.
std::optional<std::string> j_time_field(const json &body, const std::string &key) {
    if (!body.contains(key) || body[key].is_null()) return std::nullopt;
    const auto &v = body[key];
    if (!v.is_string()) return std::nullopt;
    auto tp = sql::parse_iso_wall(v.get<std::string>());
    if (!tp) return std::nullopt;
    return util::format_db(*tp);
}

bool has_key(const json &body, const std::string &key) {
    return body.contains(key) && !body[key].is_null();
}

drogon::HttpResponsePtr server_error() {
    return error_response(500, "Internal Server Error");
}

void ind_audit(db::Db &db, int64_t user_id, const std::string &action,
               const std::string &entity, int64_t entity_id, const json &detail) {
    try {
        audit::record(db, user_id, action, entity, std::to_string(entity_id),
                      detail.dump(), "");
    } catch (...) {
    }
}

// --- row dumpers (column order per DDL) -------------------------------------

json dump_connection(const db::Row &r) {
    json j;
    j["id"] = sql::cell_int(r, 0).value_or(0);
    j["gateway_id"] = sql::cell_int(r, 1).value_or(0);
    j["name"] = sql::cell_str(r, 2).value_or("");
    j["protocol"] = sql::cell_str(r, 3).value_or("");
    j["endpoint"] = j_str(sql::cell_str(r, 4));
    j["port"] = sql::cell_int(r, 5) ? json(*sql::cell_int(r, 5)) : json(nullptr);
    j["enabled"] = sql::cell_bool(r, 6);
    j["status"] = sql::cell_str(r, 7).value_or("");
    j["config"] = json_col(r, 8);
    j["last_error"] = j_str(sql::cell_str(r, 9));
    j["last_connected_at"] = dt_col(r, 10);
    j["created_at"] = dt_col(r, 11);
    return j;
}

json dump_tag(const db::Row &r) {
    json j;
    j["id"] = sql::cell_int(r, 0).value_or(0);
    j["device_id"] = sql::cell_int(r, 1).value_or(0);
    j["tag_code"] = sql::cell_str(r, 2).value_or("");
    j["name"] = sql::cell_str(r, 3).value_or("");
    j["data_type"] = sql::cell_str(r, 4).value_or("");
    j["unit"] = j_str(sql::cell_str(r, 5));
    j["description"] = j_str(sql::cell_str(r, 6));
    j["min_value"] = sql::cell_json_number(r, 7);
    j["max_value"] = sql::cell_json_number(r, 8);
    j["enabled"] = sql::cell_bool(r, 9);
    j["metadata_json"] = json_col(r, 10);
    j["created_at"] = dt_col(r, 11);
    return j;
}

json dump_mapping(const db::Row &r) {
    json j;
    j["id"] = sql::cell_int(r, 0).value_or(0);
    j["tag_id"] = sql::cell_int(r, 1).value_or(0);
    j["connection_id"] = sql::cell_int(r, 2) ? json(*sql::cell_int(r, 2)) : json(nullptr);
    j["address"] = sql::cell_str(r, 3).value_or("");
    j["register_type"] = j_str(sql::cell_str(r, 4));
    j["scale"] = sql::cell_json_number(r, 5);
    j["offset"] = sql::cell_json_number(r, 6);
    j["byte_order"] = j_str(sql::cell_str(r, 7));
    j["poll_interval_ms"] = sql::cell_int(r, 8).value_or(0);
    j["enabled"] = sql::cell_bool(r, 9);
    j["last_value"] = sql::cell_json_number(r, 10);
    j["last_timestamp"] = dt_col(r, 11);
    return j;
}

json dump_event(const db::Row &r) {
    json j;
    j["id"] = sql::cell_int(r, 0).value_or(0);
    j["tag_id"] = sql::cell_int(r, 1) ? json(*sql::cell_int(r, 1)) : json(nullptr);
    j["connection_id"] = sql::cell_int(r, 2) ? json(*sql::cell_int(r, 2)) : json(nullptr);
    j["event_time"] = dt_col(r, 3);
    j["received_at"] = dt_col(r, 4);
    j["raw_value"] = j_str(sql::cell_str(r, 5));
    j["engineering_value"] = sql::cell_json_number(r, 6);
    j["quality_code"] = sql::cell_str(r, 7).value_or("");
    j["source_timestamp"] = dt_col(r, 8);
    j["sequence_number"] = sql::cell_int(r, 9) ? json(*sql::cell_int(r, 9)) : json(nullptr);
    j["payload"] = json_col(r, 10);
    j["error"] = j_str(sql::cell_str(r, 11));
    return j;
}

json dump_quality_event(const db::Row &r) {
    json j;
    j["id"] = sql::cell_int(r, 0).value_or(0);
    j["measurement_time"] = dt_col(r, 1);
    j["device_id"] = sql::cell_int(r, 2).value_or(0);
    j["component_name"] = sql::cell_str(r, 3).value_or("");
    j["quality_code"] = sql::cell_str(r, 4).value_or("");
    j["rule_code"] = sql::cell_str(r, 5).value_or("");
    j["severity"] = sql::cell_str(r, 6).value_or("");
    j["details"] = json_col(r, 7);
    j["created_at"] = dt_col(r, 8);
    return j;
}

json dump_model(const db::Row &r) {
    json j;
    j["id"] = sql::cell_int(r, 0).value_or(0);
    j["model_key"] = sql::cell_str(r, 1).value_or("");
    j["version"] = sql::cell_str(r, 2).value_or("");
    j["task"] = sql::cell_str(r, 3).value_or("");
    j["artifact_path"] = j_str(sql::cell_str(r, 4));
    j["sha256"] = j_str(sql::cell_str(r, 5));
    j["metrics"] = json_col(r, 6);
    j["status"] = sql::cell_str(r, 7).value_or("");
    j["deployed"] = sql::cell_bool(r, 8);
    j["created_at"] = dt_col(r, 9);
    return j;
}

json dump_ai_feedback(const db::Row &r) {
    json j;
    j["id"] = sql::cell_int(r, 0).value_or(0);
    j["diagnosis_id"] = sql::cell_int(r, 1) ? json(*sql::cell_int(r, 1)) : json(nullptr);
    j["work_order_id"] = sql::cell_int(r, 2) ? json(*sql::cell_int(r, 2)) : json(nullptr);
    j["outcome"] = sql::cell_str(r, 3).value_or("");
    j["root_cause"] = j_str(sql::cell_str(r, 4));
    j["corrective_action"] = j_str(sql::cell_str(r, 5));
    j["evidence"] = json_col(r, 6);
    j["verified_by"] = sql::cell_int(r, 7) ? json(*sql::cell_int(r, 7)) : json(nullptr);
    j["verified_at"] = dt_col(r, 8);
    j["created_at"] = dt_col(r, 9);
    return j;
}

// Pagination: limit (default, clamped to max) + offset (min 0). Python uses
// plain int params with no validation, so non-numeric values 422 (FastAPI)
// and out-of-range values are clamped here rather than 422.
bool list_page(const drogon::HttpRequestPtr &req, int64_t dflt, int64_t max_limit,
               int64_t &limit, int64_t &offset, json &problems) {
    if (!val::query_int(req, "limit", dflt, std::nullopt, std::nullopt, limit, problems))
        return false;
    if (!val::query_int(req, "offset", 0, std::nullopt, std::nullopt, offset, problems))
        return false;
    if (limit > max_limit) limit = max_limit;
    if (limit < 0) limit = 0;
    if (offset < 0) offset = 0;
    return true;
}

}  // namespace

// ---- POST handlers ----

void IndustrialController::createConnection(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        auto gateway_id = j_int(*body, "gateway_id");
        auto name = j_str_field(*body, "name");
        auto protocol = j_str_field(*body, "protocol");
        if (!gateway_id || !name || !protocol) return server_error();
        auto endpoint = j_str_field(*body, "endpoint");
        auto port = j_int(*body, "port");
        bool enabled = j_bool_field(*body, "enabled").value_or(true);
        std::string status = j_str_field(*body, "status").value_or("unknown");
        auto config = j_json_field(*body, "config");
        auto last_error = j_str_field(*body, "last_error");
        std::optional<std::string> last_connected_at;
        if (has_key(*body, "last_connected_at")) {
            last_connected_at = j_time_field(*body, "last_connected_at");
            if (!last_connected_at) return server_error();
        }
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        if (!db.exec_params(
                "INSERT INTO communication_connections (gateway_id, name, protocol, "
                "endpoint, port, enabled, status, config, last_error, "
                "last_connected_at) VALUES (?,?,?,?,?,?,?,?,?,?)",
                {std::to_string(*gateway_id), *name, *protocol, endpoint,
                 port ? std::optional<std::string>(std::to_string(*port)) : std::nullopt,
                 enabled ? "1" : "0", status, config, last_error, last_connected_at}))
            return server_error();
        int64_t id = db.last_insert_rowid();
        ind_audit(db, authed->user.id, "COMMUNICATION_CONNECTION_CREATE",
                  "communication_connections", id, json::object());
        db.commit();
        auto row = db.query_one("SELECT * FROM communication_connections WHERE id = ?",
                                {std::to_string(id)});
        return json_response(200, row ? dump_connection(*row) : json::object());
    });
}

void IndustrialController::createTag(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "tag.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        auto device_id = j_int(*body, "device_id");
        auto tag_code = j_str_field(*body, "tag_code");
        auto name = j_str_field(*body, "name");
        if (!device_id || !tag_code || !name) return server_error();
        std::string data_type = j_str_field(*body, "data_type").value_or("float");
        auto unit = j_str_field(*body, "unit");
        auto description = j_str_field(*body, "description");
        auto min_value = j_num(*body, "min_value");
        auto max_value = j_num(*body, "max_value");
        bool enabled = j_bool_field(*body, "enabled").value_or(true);
        auto metadata = j_json_field(*body, "metadata_json");
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        if (!db.exec_params(
                "INSERT INTO device_tags (device_id, tag_code, name, data_type, unit, "
                "description, min_value, max_value, enabled, metadata_json) "
                "VALUES (?,?,?,?,?,?,?,?,?,?)",
                {std::to_string(*device_id), *tag_code, *name, data_type, unit,
                 description,
                 min_value ? std::optional<std::string>(sql::fmt_double(*min_value))
                           : std::nullopt,
                 max_value ? std::optional<std::string>(sql::fmt_double(*max_value))
                           : std::nullopt,
                 enabled ? "1" : "0", metadata}))
            return server_error();
        int64_t id = db.last_insert_rowid();
        ind_audit(db, authed->user.id, "DEVICE_TAG_CREATE", "device_tags", id,
                  json::object());
        db.commit();
        auto row = db.query_one("SELECT * FROM device_tags WHERE id = ?",
                                {std::to_string(id)});
        return json_response(200, row ? dump_tag(*row) : json::object());
    });
}

void IndustrialController::createMapping(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "tag.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        auto tag_id = j_int(*body, "tag_id");
        auto address = j_str_field(*body, "address");
        if (!tag_id || !address) return server_error();
        auto connection_id = j_int(*body, "connection_id");
        auto register_type = j_str_field(*body, "register_type");
        double scale = j_num(*body, "scale").value_or(1.0);
        double offset = j_num(*body, "offset").value_or(0.0);
        auto byte_order = j_str_field(*body, "byte_order");
        int64_t poll = j_int(*body, "poll_interval_ms").value_or(1000);
        bool enabled = j_bool_field(*body, "enabled").value_or(true);
        auto last_value = j_num(*body, "last_value");
        std::optional<std::string> last_timestamp;
        if (has_key(*body, "last_timestamp")) {
            last_timestamp = j_time_field(*body, "last_timestamp");
            if (!last_timestamp) return server_error();
        }
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        if (!db.exec_params(
                "INSERT INTO tag_mappings (tag_id, connection_id, address, "
                "register_type, scale, \"offset\", byte_order, poll_interval_ms, "
                "enabled, last_value, last_timestamp) VALUES (?,?,?,?,?,?,?,?,?,?,?)",
                {std::to_string(*tag_id),
                 connection_id ? std::optional<std::string>(std::to_string(*connection_id))
                               : std::nullopt,
                 *address, register_type, sql::fmt_double(scale), sql::fmt_double(offset),
                 byte_order, std::to_string(poll), enabled ? "1" : "0",
                 last_value ? std::optional<std::string>(sql::fmt_double(*last_value))
                            : std::nullopt,
                 last_timestamp}))
            return server_error();
        int64_t id = db.last_insert_rowid();
        ind_audit(db, authed->user.id, "TAG_MAPPING_CREATE", "tag_mappings", id,
                  json::object());
        db.commit();
        auto row = db.query_one("SELECT * FROM tag_mappings WHERE id = ?",
                                {std::to_string(id)});
        return json_response(200, row ? dump_mapping(*row) : json::object());
    });
}

void IndustrialController::ingestEvent(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "measurement.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        auto now = util::now_utc();
        std::string now_db = util::format_db(now);
        // event_time: default now; explicit null -> 500 (NOT NULL column).
        std::string event_time_db;
        if (!body->contains("event_time")) {
            event_time_db = now_db;
        } else if ((*body)["event_time"].is_null()) {
            return server_error();
        } else {
            auto parsed = j_time_field(*body, "event_time");
            if (!parsed) return server_error();
            event_time_db = *parsed;
        }
        std::optional<std::string> source_ts_db;
        if (has_key(*body, "source_timestamp")) {
            source_ts_db = j_time_field(*body, "source_timestamp");
            if (!source_ts_db) return server_error();
        }
        auto tag_id = j_int(*body, "tag_id");
        auto connection_id = j_int(*body, "connection_id");
        auto raw_value = j_str_field(*body, "raw_value");
        std::optional<double> eng_value;
        bool eng_non_numeric = false;
        std::string eng_raw_str;
        if (body->contains("engineering_value") && !(*body)["engineering_value"].is_null()) {
            const auto &v = (*body)["engineering_value"];
            if (v.is_number()) {
                eng_value = v.get<double>();
            } else if (v.is_string()) {
                eng_raw_str = v.get<std::string>();
                try {
                    eng_value = std::stod(eng_raw_str);
                } catch (...) {
                    eng_non_numeric = true;
                }
            } else {
                eng_non_numeric = true;
                eng_raw_str = v.dump();
            }
        }
        std::string quality_code = j_str_field(*body, "quality_code").value_or("good");
        auto sequence_number = j_int(*body, "sequence_number");
        auto payload = j_json_field(*body, "payload");
        auto error_text = j_str_field(*body, "error");
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        if (!db.exec_params(
                "INSERT INTO acquisition_events (tag_id, connection_id, event_time, "
                "raw_value, engineering_value, quality_code, source_timestamp, "
                "sequence_number, payload, error) VALUES (?,?,?,?,?,?,?,?,?,?)",
                {tag_id ? std::optional<std::string>(std::to_string(*tag_id))
                        : std::nullopt,
                 connection_id ? std::optional<std::string>(std::to_string(*connection_id))
                               : std::nullopt,
                 event_time_db, raw_value,
                 eng_non_numeric ? std::optional<std::string>(eng_raw_str)
                                 : (eng_value ? std::optional<std::string>(
                                                    sql::fmt_double(*eng_value))
                                              : std::nullopt),
                 quality_code, source_ts_db,
                 sequence_number ? std::optional<std::string>(std::to_string(*sequence_number))
                                 : std::nullopt,
                 payload, error_text}))
            return server_error();
        int64_t event_id = db.last_insert_rowid();
        // Tag + DQ validation.
        std::optional<int64_t> tag_device_id;
        std::string tag_name;
        std::optional<double> tag_low, tag_high;
        if (tag_id) {
            auto tagrow = db.query_one(
                "SELECT id, device_id, tag_code, name, data_type, unit, description, "
                "min_value, max_value, enabled, metadata_json, created_at FROM "
                "device_tags WHERE id = ?",
                {std::to_string(*tag_id)});
            if (tagrow) {
                tag_device_id = sql::cell_int(*tagrow, 1);
                tag_name = sql::cell_str(*tagrow, 3).value_or("");
                tag_low = sql::cell_double(*tagrow, 7);
                tag_high = sql::cell_double(*tagrow, 8);
            }
        }
        json chain = json(nullptr);
        if (tag_device_id && (eng_value || eng_non_numeric)) {
            std::optional<util::TimePoint> src_tp;
            if (source_ts_db) src_tp = sql::parse_iso_wall(*source_ts_db);
            auto issues = dq::validate_measurement(
                eng_value, quality_code, tag_low, tag_high, src_tp, now);
            for (const auto &issue : issues) {
                std::string rule = issue.count("rule_code") ? issue.at("rule_code") : "";
                std::string sev = issue.count("severity") ? issue.at("severity") : "warning";
                json details = json::object();
                if (rule == "OUT_OF_RANGE_LOW" && eng_value && tag_low) {
                    details["value"] = *eng_value;
                    details["low"] = *tag_low;
                } else if (rule == "OUT_OF_RANGE_HIGH" && eng_value && tag_high) {
                    details["value"] = *eng_value;
                    details["high"] = *tag_high;
                } else if (rule == "VALUE_NOT_NUMERIC") {
                    details["value"] = eng_non_numeric ? eng_raw_str
                                                       : (eng_value ? std::to_string(*eng_value)
                                                                    : "");
                } else if (rule == "STALE_SOURCE" && src_tp) {
                    double delay =
                        std::chrono::duration<double>(now - *src_tp).count();
                    details["delay_seconds"] = delay;
                } else if (rule == "QUALITY_CODE_INVALID") {
                    details["quality"] = quality_code;
                }
                db.exec_params(
                    "INSERT INTO data_quality_events (measurement_time, device_id, "
                    "component_name, quality_code, rule_code, severity, details) "
                    "VALUES (?,?,?,?,?,?,?)",
                    {event_time_db, std::to_string(*tag_device_id), tag_name, quality_code,
                     rule, sev, details.dump()});
            }
            if (eng_non_numeric) {
                // Python: float(x.engineering_value) raises here -> 500.
                db.rollback();
                return server_error();
            }
            auto device = chain::load_device(db, *tag_device_id);
            if (device) {
                util::TimePoint ts = src_tp ? *src_tp : sql::parse_iso_wall(event_time_db)
                                                          .value_or(now);
                auto exists = db.query_one(
                    "SELECT device_id FROM measurements WHERE device_id = ? AND "
                    "component_name = ? AND time = ?",
                    {std::to_string(device->id), tag_name, util::format_db(ts)});
                if (!exists) {
                    std::string q = sql::lower_ascii(quality_code);
                    std::string mq = q == "bad" ? "bad"
                                                : (q == "good" || q == "manual" ? "good"
                                                                                : "uncertain");
                    std::vector<chain::Reading> rows;
                    rows.push_back(chain::Reading{ts, tag_name, *eng_value, mq,
                                                  std::nullopt});
                    auto out = chain::process_readings(db, *device, rows, true);
                    json alarms = json::array();
                    for (const auto &a : out.alarms) alarms.push_back(a.id);
                    for (const auto &a : out.dq_alarms) alarms.push_back(a.id);
                    json diags = json::array();
                    for (const auto &d : out.diagnoses) diags.push_back(d.id);
                    json wos = json::array();
                    for (const auto &w : out.work_orders) wos.push_back(w.id);
                    chain = json{{"quality", out.quality},
                                 {"alarms", alarms},
                                 {"diagnoses", diags},
                                 {"work_orders", wos}};
                }
            }
        }
        ind_audit(db, authed->user.id, "ACQUISITION_EVENT_INGEST", "acquisition_events",
                  event_id,
                  json{{"tag_id", tag_id ? json(*tag_id) : json(nullptr)},
                       {"quality_code", quality_code},
                       {"chain", chain}});
        db.commit();
        auto row = db.query_one("SELECT * FROM acquisition_events WHERE id = ?",
                                {std::to_string(event_id)});
        json out = row ? dump_event(*row) : json::object();
        out["chain"] = chain;
        return json_response(200, out);
    });
}

void IndustrialController::listTags(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "comm", err)) return callback(err);
    json problems = json::array();
    int64_t did = 0;
    if (!path_id(device_id, did, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto rows = ctx.db->query("SELECT * FROM device_tags WHERE device_id = ? ORDER BY id",
                              {std::to_string(did)});
    json out = json::array();
    for (const auto &r : rows) out.push_back(dump_tag(r));
    callback(json_response(200, out));
}

void IndustrialController::registerModel(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.admin", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        auto model_key = j_str_field(*body, "model_key");
        auto version = j_str_field(*body, "version");
        auto task = j_str_field(*body, "task");
        if (!model_key || !version || !task) return server_error();
        auto artifact_path = j_str_field(*body, "artifact_path");
        auto sha256 = j_str_field(*body, "sha256");
        auto metrics = j_json_field(*body, "metrics");
        std::string status = j_str_field(*body, "status").value_or("registered");
        bool deployed = j_bool_field(*body, "deployed").value_or(false);
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        if (!db.exec_params(
                "INSERT INTO ai_model_versions (model_key, version, task, artifact_path, "
                "sha256, metrics, status, deployed) VALUES (?,?,?,?,?,?,?,?)",
                {*model_key, *version, *task, artifact_path, sha256, metrics, status,
                 deployed ? "1" : "0"}))
            return server_error();
        int64_t id = db.last_insert_rowid();
        ind_audit(db, authed->user.id, "AI_MODEL_REGISTER", "ai_model_versions", id,
                  json{{"model_key", *model_key}, {"version", *version}});
        db.commit();
        auto row = db.query_one("SELECT * FROM ai_model_versions WHERE id = ?",
                                {std::to_string(id)});
        return json_response(200, row ? dump_model(*row) : json::object());
    });
}

void IndustrialController::createAiFeedback(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.feedback", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        auto outcome = j_str_field(*body, "outcome");
        if (!outcome) return server_error();
        auto diagnosis_id = j_int(*body, "diagnosis_id");
        auto work_order_id = j_int(*body, "work_order_id");
        auto root_cause = j_str_field(*body, "root_cause");
        auto corrective_action = j_str_field(*body, "corrective_action");
        auto evidence = j_json_field(*body, "evidence");
        std::optional<int64_t> verified_by;
        if (body->contains("verified_by") && !(*body)["verified_by"].is_null())
            verified_by = j_int(*body, "verified_by");
        else if (!body->contains("verified_by"))
            verified_by = authed->user.id;
        std::optional<std::string> verified_at;
        if (body->contains("verified_at") && !(*body)["verified_at"].is_null()) {
            verified_at = j_time_field(*body, "verified_at");
            if (!verified_at) return server_error();
        } else if (!body->contains("verified_at")) {
            verified_at = util::format_db(util::now_utc());
        }
        std::optional<std::string> verdict;
        if (body->contains("diagnosis_verdict") &&
            (*body)["diagnosis_verdict"].is_string()) {
            std::string v = (*body)["diagnosis_verdict"].get<std::string>();
            for (const char *k : feedback::kVerdicts) {
                if (v == k) {
                    verdict = v;
                    break;
                }
            }
        }
        std::optional<std::string> outcome_for_loop;
        for (const char *k : feedback::kOutcomes) {
            if (*outcome == k) {
                outcome_for_loop = *outcome;
                break;
            }
        }
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        if (!db.exec_params(
                "INSERT INTO ai_feedback (diagnosis_id, work_order_id, outcome, "
                "root_cause, corrective_action, evidence, verified_by, verified_at) "
                "VALUES (?,?,?,?,?,?,?,?)",
                {diagnosis_id ? std::optional<std::string>(std::to_string(*diagnosis_id))
                              : std::nullopt,
                 work_order_id ? std::optional<std::string>(std::to_string(*work_order_id))
                               : std::nullopt,
                 *outcome, root_cause, corrective_action, evidence,
                 verified_by ? std::optional<std::string>(std::to_string(*verified_by))
                             : std::nullopt,
                 verified_at}))
            return server_error();
        int64_t id = db.last_insert_rowid();
        std::optional<int64_t> loop_id;
        if (diagnosis_id) {
            std::optional<int64_t> wo;
            if (work_order_id) {
                auto wr = db.query_one("SELECT id FROM work_orders WHERE id = ?",
                                       {std::to_string(*work_order_id)});
                if (wr) wo = work_order_id;
            }
            int64_t fid = feedback::record_feedback(db, *diagnosis_id, wo, std::nullopt,
                                                    verdict, outcome_for_loop, root_cause,
                                                    corrective_action);
            loop_id = fid;
        }
        ind_audit(db, authed->user.id, "AI_FEEDBACK_CREATE", "ai_feedback", id,
                  json{{"diagnosis_id", diagnosis_id ? json(*diagnosis_id) : json(nullptr)},
                       {"work_order_id",
                        work_order_id ? json(*work_order_id) : json(nullptr)},
                       {"loop_feedback_id", loop_id ? json(*loop_id) : json(nullptr)}});
        db.commit();
        auto row = db.query_one("SELECT * FROM ai_feedback WHERE id = ?",
                                {std::to_string(id)});
        json out = row ? dump_ai_feedback(*row) : json::object();
        out["loop_feedback_id"] = loop_id ? json(*loop_id) : json(nullptr);
        return json_response(200, out);
    });
}

// ---- GET lists ----

void IndustrialController::listConnections(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "comm", err)) return callback(err);
    int64_t limit = 200, offset = 0;
    json problems = json::array();
    if (!list_page(req, 200, 1000, limit, offset, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    int64_t total = count_where(*ctx.db, "SELECT COUNT(*) FROM communication_connections");
    auto rows = ctx.db->query(
        "SELECT * FROM communication_connections ORDER BY id DESC LIMIT ? OFFSET ?",
        {std::to_string(limit), std::to_string(offset)});
    json items = json::array();
    for (const auto &r : rows) items.push_back(dump_connection(r));
    json out;
    out["total"] = total;
    out["items"] = items;
    callback(json_response(200, out));
}

void IndustrialController::listMappings(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "comm", err)) return callback(err);
    int64_t limit = 200, offset = 0;
    json problems = json::array();
    if (!list_page(req, 200, 1000, limit, offset, problems))
        return callback(problems_response(problems));
    // NOTE: Python filters on TagMapping.device_id, which is not a column
    // of tag_mappings -> AttributeError -> 500 when device_id is passed.
    if (!req->getParameter("device_id").empty())
        return callback(error_response(500, "Internal Server Error"));
    AppContext &ctx = app_context();
    std::string sql = "SELECT * FROM tag_mappings";
    db::Params params;
    sql += " ORDER BY id DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(offset));
    auto rows = ctx.db->query(sql, params);
    json items = json::array();
    for (const auto &r : rows) items.push_back(dump_mapping(r));
    json out;
    out["total"] = (int64_t)items.size();
    out["items"] = items;
    callback(json_response(200, out));
}

void IndustrialController::listAcquisitionEvents(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "comm", err)) return callback(err);
    int64_t limit = 200, offset = 0;
    json problems = json::array();
    if (!list_page(req, 200, 1000, limit, offset, problems))
        return callback(problems_response(problems));
    std::string did = req->getParameter("device_id");
    std::string tid = req->getParameter("tag_id");
    AppContext &ctx = app_context();
    std::string sql = "SELECT * FROM acquisition_events";
    db::Params params;
    std::vector<std::string> conds;
    if (!did.empty()) {
        conds.push_back(
            "tag_id IN (SELECT id FROM device_tags WHERE device_id = ?)");
        params.push_back(did);
    }
    if (!tid.empty()) {
        conds.push_back("tag_id = ?");
        params.push_back(tid);
    }
    if (!conds.empty()) {
        sql += " WHERE ";
        for (size_t i = 0; i < conds.size(); ++i) {
            if (i) sql += " AND ";
            sql += conds[i];
        }
    }
    sql += " ORDER BY event_time DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(offset));
    auto rows = ctx.db->query(sql, params);
    json items = json::array();
    for (const auto &r : rows) items.push_back(dump_event(r));
    json out;
    out["total"] = (int64_t)items.size();
    out["items"] = items;
    callback(json_response(200, out));
}

void IndustrialController::listQualityEvents(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "comm", err)) return callback(err);
    int64_t limit = 200, offset = 0;
    json problems = json::array();
    if (!list_page(req, 200, 1000, limit, offset, problems))
        return callback(problems_response(problems));
    std::string did = req->getParameter("device_id");
    AppContext &ctx = app_context();
    std::string sql = "SELECT * FROM data_quality_events";
    db::Params params;
    if (!did.empty()) {
        sql += " WHERE device_id = ?";
        params.push_back(did);
    }
    sql += " ORDER BY id DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(offset));
    auto rows = ctx.db->query(sql, params);
    json items = json::array();
    for (const auto &r : rows) items.push_back(dump_quality_event(r));
    json out;
    out["total"] = (int64_t)items.size();
    out["items"] = items;
    callback(json_response(200, out));
}

void IndustrialController::listModels(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "comm", err)) return callback(err);
    int64_t limit = 100, offset = 0;
    json problems = json::array();
    if (!list_page(req, 100, 500, limit, offset, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto rows = ctx.db->query(
        "SELECT * FROM ai_model_versions ORDER BY id DESC LIMIT ?",
        {std::to_string(limit)});
    json items = json::array();
    for (const auto &r : rows) items.push_back(dump_model(r));
    json out;
    out["total"] = (int64_t)items.size();
    out["items"] = items;
    callback(json_response(200, out));
}

void IndustrialController::listAiFeedback(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "comm", err)) return callback(err);
    int64_t limit = 100, offset = 0;
    json problems = json::array();
    if (!list_page(req, 100, 500, limit, offset, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto rows = ctx.db->query(
        "SELECT * FROM ai_feedback ORDER BY id DESC LIMIT ?",
        {std::to_string(limit)});
    json items = json::array();
    for (const auto &r : rows) items.push_back(dump_ai_feedback(r));
    json out;
    out["total"] = (int64_t)items.size();
    out["items"] = items;
    callback(json_response(200, out));
}

}  // namespace aims::http
