// ImportValidationController — mirrors app/api/v1/import_validation.py.
#include "controllers/import_validation_controller.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "controllers/audit_api.h"
#include "controllers/stage4_common.h"
#include "db.h"
#include "sql_util.h"
#include "table_import.h"

namespace aims::http {
namespace {

using json = nlohmann::json;

// pandas str(NaN) is "nan": an empty cell still counts as a (unknown)
// device code in Python's preview loop, so empty cells map to "nan" here.
std::string pandas_str(const std::string &cell) {
    if (cell.empty()) return "nan";
    return sql::trim_ascii(cell);
}

// pandas column-dtype semantics for DataFrame.to_dict(fillna("")): a column
// is numeric only when EVERY non-empty cell parses as a number; a single
// non-numeric cell (e.g. "abc") makes the whole column object dtype and
// every cell comes out as a string. Empty cells are "" either way.
bool cell_is_number(const std::string &cell, bool &integral) {
    try {
        size_t used = 0;
        double d = std::stod(cell, &used);
        if (used != cell.size()) return false;
        integral = (d == static_cast<double>(static_cast<int64_t>(d)) &&
                    std::abs(d) < 9.0e15);
        return true;
    } catch (...) {
        return false;
    }
}

json sample_value(const std::string &cell, bool col_numeric, bool col_integral) {
    if (cell.empty()) return json("");
    if (!col_numeric) return json(cell);
    bool integral = false;
    cell_is_number(cell, integral);
    if (col_integral && integral) return json(static_cast<int64_t>(std::stod(cell)));
    return json(std::stod(cell));
}

}  // namespace

void ImportValidationController::preview(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "measurement.import", err);
        if (!authed) return err;
        uid = authed->user.id;
        tbl::UploadedFile upload;
        if (!tbl::get_upload_file(req, "file", upload, err)) return err;
        tbl::TableData table;
        std::string terr;
        if (!tbl::read_table(upload.raw, upload.filename, table, terr))
            return error_response(400, terr);
        tbl::ImportSpec spec = {
            {"device_code",
             {"device_code", "device code", "设备编号", "设备编码", "tag_device"}},
            {"component_name",
             {"component_name", "component", "tag", "测量组分", "组分", "TAG"}},
            {"time", {"time", "timestamp", "datetime", "时间", "时间戳"}},
            {"value", {"value", "measurement", "数值", "测量值", "值"}},
            {"quality", {"quality", "quality_code", "质量", "数据质量"}},
            {"unit", {"unit", "units", "单位"}},
        };
        auto detected = tbl::detect_columns(table.headers, spec);
        std::map<std::string, size_t> col_idx;
        for (size_t i = 0; i < table.headers.size(); ++i) col_idx[table.headers[i]] = i;
        json issues = json::array();
        std::vector<std::string> required;
        for (const char *k : {"device_code", "component_name", "time", "value"}) {
            if (!detected.count(k)) required.push_back(k);
        }
        std::sort(required.begin(), required.end());
        if (!required.empty()) {
            json fields = json::array();
            for (const auto &f : required) fields.push_back(f);
            issues.push_back(json{{"rule_code", "REQUIRED_COLUMN_MISSING"},
                                 {"severity", "error"},
                                 {"details", json{{"fields", fields}}}});
        }
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        int64_t unknown_devices = 0, unknown_tags = 0, bad_values = 0, bad_times = 0;
        size_t n = std::min<size_t>(table.rows.size(), 5000);
        for (size_t i = 0; i < n; ++i) {
            const auto &row = table.rows[i];
            auto cell = [&](const std::string &field) -> std::optional<std::string> {
                return tbl::row_value(row, col_idx, detected, field);
            };
            std::string dc = cell("device_code") ? pandas_str(*cell("device_code")) : "";
            std::string cn =
                cell("component_name") ? pandas_str(*cell("component_name")) : "";
            if (!dc.empty()) {
                auto found = db.query_one("SELECT id FROM devices WHERE device_code = ?",
                                          {dc});
                if (!found) ++unknown_devices;
            }
            if (!dc.empty() && !cn.empty()) {
                auto dev = db.query_one(
                    "SELECT id FROM devices WHERE device_code = ?", {dc});
                if (dev) {
                    auto comp = db.query_one(
                        "SELECT id FROM device_components WHERE device_id = ? AND "
                        "component_name = ?",
                        {sql::cell_str(*dev, 0).value_or(""), cn});
                    if (!comp) ++unknown_tags;
                }
            }
            if (detected.count("value")) {
                auto v = cell("value");
                if (!v || !tbl::clean_number(v)) ++bad_values;
            }
            if (detected.count("time")) {
                auto v = cell("time");
                if (!v || !tbl::clean_datetime(v)) ++bad_times;
            }
        }
        if (unknown_devices)
            issues.push_back(json{{"rule_code", "UNKNOWN_DEVICE"},
                                 {"severity", "error"},
                                 {"count", unknown_devices}});
        if (unknown_tags)
            issues.push_back(json{{"rule_code", "UNKNOWN_TAG"},
                                 {"severity", "warning"},
                                 {"count", unknown_tags}});
        if (bad_values)
            issues.push_back(json{{"rule_code", "VALUE_NOT_NUMERIC"},
                                 {"severity", "error"},
                                 {"count", bad_values}});
        if (bad_times)
            issues.push_back(json{{"rule_code", "INVALID_TIMESTAMP"},
                                 {"severity", "error"},
                                 {"count", bad_times}});
        std::string status = "passed";
        for (const auto &iss : issues) {
            if (iss.value("severity", "") == "error") {
                status = "rejected";
                break;
            }
        }
        if (status == "passed" && !issues.empty()) status = "warning";
        db.exec_params(
            "INSERT INTO measurement_imports (file_name, row_count, column_count, "
            "status, source) VALUES (?,?,?,'validating','local')",
            {upload.filename, std::to_string((int64_t)table.rows.size()),
             std::to_string((int64_t)table.headers.size())});
        int64_t import_id = db.last_insert_rowid();
        json summary;
        summary["rows"] = (int64_t)table.rows.size();
        summary["columns"] = (int64_t)table.headers.size();
        json mapping = json::object();
        for (const auto &[k, v] : detected) mapping[k] = v;
        db.exec_params(
            "INSERT INTO import_validations (import_id, status, summary, mapping, "
            "issues) VALUES (?,?,?,?,?)",
            {std::to_string(import_id), status, summary.dump(), mapping.dump(),
             issues.dump()});
        db.commit();
        json sample = json::array();
        // Column dtypes are decided over the whole table, not the first 10 rows.
        std::vector<bool> col_numeric(table.headers.size(), true);
        std::vector<bool> col_integral(table.headers.size(), true);
        for (size_t c = 0; c < table.headers.size(); ++c) {
            for (const auto &row : table.rows) {
                std::string cell = c < row.size() ? row[c] : "";
                if (cell.empty()) continue;
                bool integral = false;
                if (!cell_is_number(cell, integral)) {
                    col_numeric[c] = false;
                    col_integral[c] = false;
                    break;
                }
                if (!integral) col_integral[c] = false;
            }
        }
        for (size_t i = 0; i < std::min<size_t>(table.rows.size(), 10); ++i) {
            json rec = json::object();
            for (size_t c = 0; c < table.headers.size(); ++c) {
                std::string cell = c < table.rows[i].size() ? table.rows[i][c] : "";
                rec[table.headers[c]] =
                    sample_value(cell, col_numeric[c], col_integral[c]);
            }
            sample.push_back(rec);
        }
        json out;
        out["status"] = status;
        out["rows"] = (int64_t)table.rows.size();
        out["columns"] = (int64_t)table.headers.size();
        out["detected_columns"] = mapping;
        out["issues"] = issues;
        out["import_id"] = import_id;
        out["sample"] = sample;
        return json_response(200, out);
    });
}

}  // namespace aims::http
