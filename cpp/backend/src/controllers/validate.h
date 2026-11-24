// Pydantic v2-shaped field validation for request bodies and query params.
// Mirrors FastAPI's 422 responses:
//   {"detail":[{"type":...,"loc":["body"|"query", field],"msg":...,"input":...}]}
// "missing" uses the whole body (or query dict) as input; type errors use
// the offending value. Lax coercion matches Pydantic: numeric strings parse
// as int/float, integral floats are valid ints, explicit null fails a
// required field with a type error (it is not "missing").
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "controllers/controller_common.h"
#include "sql_util.h"
#include "util_time.h"

namespace aims::http::val {

inline nlohmann::json loc(const std::string &where, const std::string &field) {
    return nlohmann::json::array({where, field});
}

inline void add_problem(nlohmann::json &problems, const std::string &type,
                        const nlohmann::json &loc, const std::string &msg,
                        const nlohmann::json &input,
                        const std::optional<nlohmann::json> &ctx = std::nullopt) {
    problems.push_back(validation_error(type, loc, msg, input, ctx));
}

inline void missing(nlohmann::json &problems, const std::string &where,
                    const std::string &field, const nlohmann::json &input) {
    add_problem(problems, "missing", loc(where, field), "Field required", input);
}

// --- strings (required): missing key -> missing; null/non-string -> type error
inline bool req_string(const nlohmann::json &body, const std::string &field, std::string &out,
                       nlohmann::json &problems) {
    auto l = loc("body", field);
    if (!body.contains(field)) {
        missing(problems, "body", field, body);
        return false;
    }
    const auto &v = body[field];
    if (!v.is_string()) {
        add_problem(problems, "string_type", l, "Input should be a valid string", v);
        return false;
    }
    out = v.get<std::string>();
    return true;
}

// --- strings (optional): absent or null -> nullopt; non-string -> type error.
// max_len is in characters (code points); std::string::npos means no limit.
inline bool optional_string(const nlohmann::json &body, const std::string &field,
                            size_t max_len, std::optional<std::string> &out,
                            nlohmann::json &problems) {
    if (!body.contains(field) || body[field].is_null()) {
        out = std::nullopt;
        return true;
    }
    const auto &v = body[field];
    auto l = loc("body", field);
    if (!v.is_string()) {
        add_problem(problems, "string_type", l, "Input should be a valid string", v);
        return false;
    }
    std::string s = v.get<std::string>();
    if (max_len != std::string::npos && sql::char_count(s) > max_len) {
        add_problem(problems, "string_too_long", l,
                    "String should have at most " + std::to_string(max_len) + " characters", v);
        return false;
    }
    out = s;
    return true;
}

// Short alias used by several controllers.
inline bool opt_string(const nlohmann::json &body, const std::string &field, size_t max_len,
                       std::optional<std::string> &out, nlohmann::json &problems) {
    return optional_string(body, field, max_len, out, problems);
}

// --- integers (lax: "5" ok, 5.0 ok, 5.5 -> int_from_float, true -> int_type)
inline bool parse_int_value(const nlohmann::json &v, int64_t &out, std::string &err_type,
                            std::string &err_msg) {
    if (v.is_number_integer() || v.is_number_unsigned()) {
        out = v.get<int64_t>();
        return true;
    }
    if (v.is_number_float()) {
        double d = v.get<double>();
        if (d == static_cast<double>(static_cast<int64_t>(d))) {
            out = static_cast<int64_t>(d);
            return true;
        }
        err_type = "int_from_float";
        err_msg = "Input should be a valid integer, got a number with a fractional part";
        return false;
    }
    if (v.is_string()) {
        const std::string &s = v.get_ref<const std::string &>();
        try {
            size_t used = 0;
            long long n = std::stoll(s, &used);
            if (used == s.size()) {
                out = n;
                return true;
            }
        } catch (...) {
        }
        err_type = "int_parsing";
        err_msg = "Input should be a valid integer, unable to parse string as an integer";
        return false;
    }
    err_type = "int_type";
    err_msg = "Input should be a valid integer";
    return false;
}

inline bool req_int(const nlohmann::json &body, const std::string &field, int64_t &out,
                    nlohmann::json &problems,
                    std::optional<int64_t> ge = std::nullopt,
                    std::optional<int64_t> le = std::nullopt) {
    auto l = loc("body", field);
    if (!body.contains(field)) {
        missing(problems, "body", field, body);
        return false;
    }
    const auto &v = body[field];
    if (v.is_null()) {
        add_problem(problems, "int_type", l, "Input should be a valid integer", v);
        return false;
    }
    std::string et, em;
    if (!parse_int_value(v, out, et, em)) {
        add_problem(problems, et, l, em, v);
        return false;
    }
    if (ge && out < *ge) {
        add_problem(problems, "greater_than_equal", l,
                    "Input should be greater than or equal to " + std::to_string(*ge), v,
                    nlohmann::json{{"ge", *ge}});
        return false;
    }
    if (le && out > *le) {
        add_problem(problems, "less_than_equal", l,
                    "Input should be less than or equal to " + std::to_string(*le), v,
                    nlohmann::json{{"le", *le}});
        return false;
    }
    return true;
}

inline bool opt_int(const nlohmann::json &body, const std::string &field,
                    std::optional<int64_t> &out, nlohmann::json &problems,
                    std::optional<int64_t> ge = std::nullopt,
                    std::optional<int64_t> le = std::nullopt) {
    if (!body.contains(field) || body[field].is_null()) {
        out = std::nullopt;
        return true;
    }
    int64_t v = 0;
    if (!req_int(body, field, v, problems, ge, le)) return false;
    out = v;
    return true;
}

// --- floats (lax: ints and numeric strings coerce; true -> float_type)
inline bool parse_float_value(const nlohmann::json &v, double &out, std::string &err_type,
                              std::string &err_msg) {
    if (v.is_number()) {
        out = v.get<double>();
        return true;
    }
    if (v.is_string()) {
        const std::string &s = v.get_ref<const std::string &>();
        try {
            size_t used = 0;
            double d = std::stod(s, &used);
            if (used == s.size()) {
                out = d;
                return true;
            }
        } catch (...) {
        }
        err_type = "float_parsing";
        err_msg = "Input should be a valid number, unable to parse string as a number";
        return false;
    }
    err_type = "float_type";
    err_msg = "Input should be a valid number";
    return false;
}

inline bool req_double(const nlohmann::json &body, const std::string &field, double &out,
                       nlohmann::json &problems) {
    auto l = loc("body", field);
    if (!body.contains(field)) {
        missing(problems, "body", field, body);
        return false;
    }
    const auto &v = body[field];
    if (v.is_null()) {
        add_problem(problems, "float_type", l, "Input should be a valid number", v);
        return false;
    }
    std::string et, em;
    if (!parse_float_value(v, out, et, em)) {
        add_problem(problems, et, l, em, v);
        return false;
    }
    return true;
}

inline bool opt_double(const nlohmann::json &body, const std::string &field,
                       std::optional<double> &out, nlohmann::json &problems) {
    if (!body.contains(field) || body[field].is_null()) {
        out = std::nullopt;
        return true;
    }
    double v = 0;
    if (!req_double(body, field, v, problems)) return false;
    out = v;
    return true;
}

// --- booleans (lax: 0/1 and true/false/yes/no/on/off strings coerce)
inline bool parse_bool_value(const nlohmann::json &v, bool &out) {
    if (v.is_boolean()) {
        out = v.get<bool>();
        return true;
    }
    if (v.is_number_integer()) {
        int64_t n = v.get<int64_t>();
        if (n == 0 || n == 1) {
            out = n == 1;
            return true;
        }
        return false;
    }
    if (v.is_string()) {
        std::string s = sql::lower_ascii(sql::trim_ascii(v.get<std::string>()));
        if (s == "true" || s == "yes" || s == "on" || s == "y" || s == "1") {
            out = true;
            return true;
        }
        if (s == "false" || s == "no" || s == "off" || s == "n" || s == "0") {
            out = false;
            return true;
        }
        return false;
    }
    return false;
}

inline bool req_bool(const nlohmann::json &body, const std::string &field, bool &out,
                     nlohmann::json &problems) {
    auto l = loc("body", field);
    if (!body.contains(field)) {
        missing(problems, "body", field, body);
        return false;
    }
    const auto &v = body[field];
    if (v.is_null() || !parse_bool_value(v, out)) {
        add_problem(problems, "bool_type", l, "Input should be a valid boolean", v);
        return false;
    }
    return true;
}

inline bool opt_bool(const nlohmann::json &body, const std::string &field,
                     std::optional<bool> &out, nlohmann::json &problems, bool dflt = false) {
    if (!body.contains(field) || body[field].is_null()) {
        out = dflt;
        return true;
    }
    bool v = false;
    if (!req_bool(body, field, v, problems)) return false;
    out = v;
    return true;
}

// --- datetimes (ISO-8601; wall time kept, offset dropped like SQLite)
inline bool req_datetime(const nlohmann::json &body, const std::string &field,
                         util::TimePoint &out, nlohmann::json &problems) {
    auto l = loc("body", field);
    if (!body.contains(field)) {
        missing(problems, "body", field, body);
        return false;
    }
    const auto &v = body[field];
    if (!v.is_string()) {
        add_problem(problems, "datetime_type", l, "Input should be a valid datetime", v);
        return false;
    }
    auto tp = sql::parse_iso_wall(v.get<std::string>());
    if (!tp) {
        add_problem(problems, "datetime_parsing", l,
                    "Input should be a valid datetime or date, invalid character in year", v);
        return false;
    }
    out = *tp;
    return true;
}

inline bool opt_datetime(const nlohmann::json &body, const std::string &field,
                         std::optional<util::TimePoint> &out, nlohmann::json &problems) {
    if (!body.contains(field) || body[field].is_null()) {
        out = std::nullopt;
        return true;
    }
    util::TimePoint v{};
    if (!req_datetime(body, field, v, problems)) return false;
    out = v;
    return true;
}

// --- dates ("YYYY-MM-DD")
inline bool valid_date_parts(int y, int m, int d) {
    if (m < 1 || m > 12 || d < 1 || d > 31) return false;
    static const int dim[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int maxd = dim[m - 1];
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) maxd = 29;
    return d <= maxd;
}

inline bool req_date(const nlohmann::json &body, const std::string &field, std::string &out,
                     nlohmann::json &problems) {
    auto l = loc("body", field);
    if (!body.contains(field)) {
        missing(problems, "body", field, body);
        return false;
    }
    const auto &v = body[field];
    if (!v.is_string()) {
        add_problem(problems, "date_type", l, "Input should be a valid date", v);
        return false;
    }
    std::string s = v.get<std::string>();
    auto tp = sql::parse_date_only(s);
    if (!tp) {
        add_problem(problems, "date_parsing", l,
                    "Input should be a valid date or datetime, invalid character in year", v);
        return false;
    }
    out = s;
    return true;
}

inline bool opt_date(const nlohmann::json &body, const std::string &field,
                     std::optional<std::string> &out, nlohmann::json &problems) {
    if (!body.contains(field) || body[field].is_null()) {
        out = std::nullopt;
        return true;
    }
    std::string v;
    if (!req_date(body, field, v, problems)) return false;
    out = v;
    return true;
}

// --- defaulted fields: absent -> default, explicit null -> type error ----
inline bool def_string(const nlohmann::json &body, const std::string &field,
                       const std::string &dflt, std::string &out, nlohmann::json &problems) {
    if (!body.contains(field)) {
        out = dflt;
        return true;
    }
    if (body[field].is_null()) {
        add_problem(problems, "string_type", loc("body", field),
                    "Input should be a valid string", body[field]);
        return false;
    }
    return require_string(body, field, 0, std::string::npos, out, problems);
}

inline bool def_double(const nlohmann::json &body, const std::string &field, double dflt,
                       double &out, nlohmann::json &problems) {
    if (!body.contains(field)) {
        out = dflt;
        return true;
    }
    return req_double(body, field, out, problems);
}

inline bool def_int(const nlohmann::json &body, const std::string &field, int64_t dflt,
                    int64_t &out, nlohmann::json &problems) {
    if (!body.contains(field)) {
        out = dflt;
        return true;
    }
    return req_int(body, field, out, problems);
}

inline bool def_bool(const nlohmann::json &body, const std::string &field, bool dflt,
                     bool &out, nlohmann::json &problems) {
    if (!body.contains(field)) {
        out = dflt;
        return true;
    }
    return req_bool(body, field, out, problems);
}

// --- query params (always strings from the URL) ---
// Returns false + problems on failure. A missing required param reports
// input null (FastAPI behaviour); a present-but-invalid one reports the
// raw string as input.
inline bool query_int(const drogon::HttpRequestPtr &req, const std::string &name,
                      std::optional<int64_t> dflt, std::optional<int64_t> ge,
                      std::optional<int64_t> le, int64_t &out, nlohmann::json &problems,
                      bool required = false) {
    std::string raw = req->getParameter(name);
    auto l = loc("query", name);
    if (raw.empty()) {
        if (required) {
            // Live FastAPI: a missing required query param reports input null.
            missing(problems, "query", name, nlohmann::json(nullptr));
            return false;
        }
        if (!dflt) return false;  // absent and no default: caller treats as unset
        out = *dflt;
        return true;
    }
    int64_t v = 0;
    std::string et, em;
    nlohmann::json jv = raw;
    if (!parse_int_value(jv, v, et, em)) {
        add_problem(problems, et, l, em, raw);
        return false;
    }
    if (ge && v < *ge) {
        add_problem(problems, "greater_than_equal", l,
                    "Input should be greater than or equal to " + std::to_string(*ge), raw,
                    nlohmann::json{{"ge", *ge}});
        return false;
    }
    if (le && v > *le) {
        add_problem(problems, "less_than_equal", l,
                    "Input should be less than or equal to " + std::to_string(*le), raw,
                    nlohmann::json{{"le", *le}});
        return false;
    }
    out = v;
    return true;
}

inline bool query_double(const drogon::HttpRequestPtr &req, const std::string &name,
                         std::optional<double> dflt, std::optional<double> ge,
                         std::optional<double> le, double &out, nlohmann::json &problems) {
    std::string raw = req->getParameter(name);
    auto l = loc("query", name);
    if (raw.empty()) {
        if (!dflt) return false;
        out = *dflt;
        return true;
    }
    double v = 0;
    std::string et, em;
    nlohmann::json jv = raw;
    if (!parse_float_value(jv, v, et, em)) {
        add_problem(problems, et, l, em, raw);
        return false;
    }
    if (ge && v < *ge) {
        add_problem(problems, "greater_than_equal", l,
                    "Input should be greater than or equal to " + sql::fmt_double(*ge), raw,
                    nlohmann::json{{"ge", *ge}});
        return false;
    }
    if (le && v > *le) {
        add_problem(problems, "less_than_equal", l,
                    "Input should be less than or equal to " + sql::fmt_double(*le), raw,
                    nlohmann::json{{"le", *le}});
        return false;
    }
    out = v;
    return true;
}

inline bool query_datetime(const drogon::HttpRequestPtr &req, const std::string &name,
                           std::optional<util::TimePoint> &out, nlohmann::json &problems) {
    std::string raw = req->getParameter(name);
    auto l = loc("query", name);
    if (raw.empty()) {
        out = std::nullopt;
        return true;
    }
    auto tp = sql::parse_iso_wall(raw);
    if (!tp) {
        add_problem(problems, "datetime_parsing", l,
                    "Input should be a valid datetime or date, invalid character in year", raw);
        return false;
    }
    out = *tp;
    return true;
}

// Pattern-checked optional string query param (e.g. source=local|cloud).
inline bool query_pattern(const drogon::HttpRequestPtr &req, const std::string &name,
                          const std::string &pattern_desc, bool (*match)(const std::string &),
                          std::optional<std::string> &out, nlohmann::json &problems) {
    std::string raw = req->getParameter(name);
    if (raw.empty()) {
        out = std::nullopt;
        return true;
    }
    if (!match(raw)) {
        add_problem(problems, "string_pattern_mismatch", loc("query", name),
                    "String should match pattern '" + pattern_desc + "'", raw,
                    nlohmann::json{{"pattern", pattern_desc}});
        return false;
    }
    out = raw;
    return true;
}

// Path integer (e.g. /devices/{id}): 422 int_parsing on a bad segment.
inline bool path_int(const std::string &raw, const std::string &name, int64_t &out,
                     nlohmann::json &problems) {
    auto l = loc("path", name);
    int64_t v = 0;
    std::string et, em;
    nlohmann::json jv = raw;
    if (!parse_int_value(jv, v, et, em)) {
        add_problem(problems, et, l, em, raw);
        return false;
    }
    out = v;
    return true;
}

}  // namespace aims::http::val
