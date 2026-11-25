// Shared helpers for the stage-4 controllers (communication, assets,
// calibration, lab, analysis, maintenance, gateways, external data, system,
// templates, industrial, import validation, dashboard). Follows the
// stage-1/2/3 controller idiom: rate_limit_check first, require_user /
// require_permission before validation, mutating() for the AuditMiddleware
// API_<METHOD> row, Pydantic v2-shaped 422 problems via validate.h.
#pragma once

#include <chrono>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "audit_api.h"
#include "controllers/controller_common.h"
#include "controllers/validate.h"
#include "sql_util.h"
#include "table_import.h"

namespace aims::http {

inline drogon::HttpResponsePtr problems_response(const nlohmann::json &problems) {
    return json_response(422, nlohmann::json{{"detail", problems}});
}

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

// PATCH helper: outer nullopt = field absent; inner nullopt = explicit null.
inline bool patch_opt_string(const nlohmann::json &body, const std::string &field,
                             std::optional<std::optional<std::string>> &slot,
                             nlohmann::json &problems) {
    if (!body.contains(field)) return true;
    if (body[field].is_null()) {
        slot = std::optional<std::string>{};
        return true;
    }
    std::string v;
    if (!val::req_string(body, field, v, problems)) return false;
    slot = v;
    return true;
}
inline bool patch_opt_int(const nlohmann::json &body, const std::string &field,
                          std::optional<std::optional<int64_t>> &slot,
                          nlohmann::json &problems) {
    if (!body.contains(field)) return true;
    if (body[field].is_null()) {
        slot = std::optional<int64_t>{};
        return true;
    }
    int64_t v = 0;
    if (!val::req_int(body, field, v, problems)) return false;
    slot = v;
    return true;
}
inline bool patch_opt_double(const nlohmann::json &body, const std::string &field,
                             std::optional<std::optional<double>> &slot,
                             nlohmann::json &problems) {
    if (!body.contains(field)) return true;
    if (body[field].is_null()) {
        slot = std::optional<double>{};
        return true;
    }
    double v = 0;
    if (!val::req_double(body, field, v, problems)) return false;
    slot = v;
    return true;
}
inline bool patch_opt_bool(const nlohmann::json &body, const std::string &field,
                           std::optional<std::optional<bool>> &slot,
                           nlohmann::json &problems) {
    if (!body.contains(field)) return true;
    if (body[field].is_null()) {
        slot = std::optional<bool>{};
        return true;
    }
    bool v = false;
    if (!val::req_bool(body, field, v, problems)) return false;
    slot = v;
    return true;
}

// Path id -> int64; FastAPI returns 422 int_parsing for a bad id.
inline bool path_id(const std::string &raw, int64_t &out, nlohmann::json &problems) {
    nlohmann::json v = raw;
    std::string et, em;
    if (!val::parse_int_value(v, out, et, em)) {
        val::add_problem(problems, et, nlohmann::json::array({"path", "id"}), em, v);
        return false;
    }
    return true;
}

// Query pagination: skip ge 0 / limit ge 1 le 500, defaults per endpoint.
inline bool query_page(const drogon::HttpRequestPtr &req, int64_t default_limit,
                       int64_t &skip, int64_t &limit, nlohmann::json &problems) {
    bool ok = val::query_int(req, "skip", 0, 0, std::nullopt, skip, problems);
    ok = val::query_int(req, "limit", default_limit, 1, 500, limit, problems) && ok;
    return ok;
}

// JSON helpers over positional db rows.
inline nlohmann::json j_str(const std::optional<std::string> &s) {
    return s ? nlohmann::json(*s) : nlohmann::json(nullptr);
}
inline nlohmann::json j_iso(const std::optional<std::string> &db_time) {
    if (!db_time) return nlohmann::json(nullptr);
    return nlohmann::json(sql::iso_from_db(*db_time));
}
inline nlohmann::json j_iso_utc(const std::optional<std::string> &db_time) {
    if (!db_time) return nlohmann::json(nullptr);
    return nlohmann::json(sql::iso_utc_from_db(*db_time));
}
// Parse an ISO date/datetime query/body value to DB wall time; empty on bad.
inline std::optional<std::string> to_db_time(const std::string &iso) {
    auto tp = sql::parse_iso_wall(iso);
    if (!tp) return std::nullopt;
    return util::format_db(*tp);
}

// Load one device row by id (full column set, like devices_controller).
inline std::optional<db::Row> load_device_row(db::Db &db, int64_t id) {
    return db.query_one(
        "SELECT id, device_code, name, model_id, protocol, location, status, "
        "health_score, ip_address, installed_at, next_due, created_at, updated_at "
        "FROM devices WHERE id = ?",
        {std::to_string(id)});
}
inline std::optional<db::Row> load_device_by_code(db::Db &db, const std::string &code) {
    return db.query_one(
        "SELECT id, device_code, name, model_id, protocol, location, status, "
        "health_score, ip_address, installed_at, next_due, created_at, updated_at "
        "FROM devices WHERE device_code = ?",
        {code});
}

// Count helper.
inline int64_t count_where(db::Db &db, const std::string &sql,
                           const db::Params &params = {}) {
    auto rows = db.query(sql, params);
    if (rows.empty()) return 0;
    return sql::cell_int(rows[0], 0).value_or(0);
}

// Bool query param (FastAPI semantics): absent -> default; invalid -> 422.
inline bool query_bool_param(const drogon::HttpRequestPtr &req, const std::string &name,
                             bool dflt, bool &out, nlohmann::json &problems) {
    std::string raw = req->getParameter(name);
    if (raw.empty()) {
        out = dflt;
        return true;
    }
    std::string s = sql::lower_ascii(sql::trim_ascii(raw));
    if (s == "true" || s == "1" || s == "yes" || s == "on" || s == "y") {
        out = true;
        return true;
    }
    if (s == "false" || s == "0" || s == "no" || s == "off" || s == "n") {
        out = false;
        return true;
    }
    val::add_problem(problems, "bool_parsing", val::loc("query", name),
                     "Input should be a valid boolean, unable to interpret input", raw);
    return false;
}

// SHA-256 hex (gateway ingest key storage).
std::string sha256_hex(const std::string &s);
// Random 32-byte hex token (gateway ingest key plaintext).
std::string random_hex_token();

}  // namespace aims::http
