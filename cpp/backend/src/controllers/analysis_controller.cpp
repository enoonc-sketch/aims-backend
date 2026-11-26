// AnalysisController — see analysis_controller.h.
#include "controllers/analysis_controller.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

#include "controllers/stage4_common.h"
#include "data_chain.h"
#include "measurement_import.h"

namespace aims::http {
namespace {

double round6(double v) { return std::nearbyint(v * 1e6) / 1e6; }

nlohmann::json series_stats(const std::vector<double> &values, const std::string &name) {
    nlohmann::json out;
    out["component_name"] = name;
    out["count"] = static_cast<int>(values.size());
    if (values.empty()) {
        out["min"] = nullptr;
        out["max"] = nullptr;
        out["mean"] = nullptr;
        out["std"] = nullptr;
        out["sum"] = nullptr;
        out["last"] = nullptr;
        return out;
    }
    double mn = values[0], mx = values[0], sum = 0;
    for (double v : values) {
        mn = std::min(mn, v);
        mx = std::max(mx, v);
        sum += v;
    }
    double mean = sum / values.size();
    double var = 0;
    for (double v : values) var += (v - mean) * (v - mean);
    var /= values.size();
    out["min"] = mn;
    out["max"] = mx;
    out["mean"] = round6(mean);
    out["std"] = round6(std::sqrt(var));
    out["sum"] = round6(sum);
    out["last"] = values.back();
    return out;
}

constexpr const char *kDatasetCols =
    "id, name, source_import_id, x_field, y_fields, filters, created_by, created_at";

nlohmann::json dataset_json(const db::Row &d) {
    nlohmann::json out;
    out["id"] = sql::cell_int(d, 0).value_or(0);
    out["name"] = sql::cell_str(d, 1).value_or("");
    out["source_import_id"] = sql::cell_json_int(d, 2);
    out["x_field"] = j_str(sql::cell_str(d, 3));
    auto yf = sql::cell_str(d, 4);
    if (yf) {
        try {
            out["y_fields"] = nlohmann::json::parse(*yf);
        } catch (...) {
            out["y_fields"] = nullptr;
        }
    } else {
        out["y_fields"] = nullptr;
    }
    auto flt = sql::cell_str(d, 5);
    if (flt) {
        try {
            out["filters"] = nlohmann::json::parse(*flt);
        } catch (...) {
            out["filters"] = nullptr;
        }
    } else {
        out["filters"] = nullptr;
    }
    out["created_by"] = sql::cell_json_int(d, 6);
    out["created_at"] = j_iso(sql::cell_str(d, 7));
    return out;
}

std::optional<db::Row> load_dataset(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kDatasetCols +
                            " FROM data_analysis_datasets WHERE id = ?",
                        {std::to_string(id)});
}

// CORES_DIR: the bundled analysis cores directory (app/main.py CORES_DIR).
// Mirrors the Python lookup: <repo>/cores when present, else the packaged
// cores dir next to the executable; null when neither exists.
std::optional<std::string> cores_dir() {
    namespace fs = std::filesystem;
    const char *env = std::getenv("AIMS_CORES_DIR");
    if (env && fs::is_directory(env)) return env;
    // Workspace layout: cpp/../../cores/vendor (Python CORES_DIR is
    // <repo>/cores/vendor, where index.json lives).
    auto exe_dir = fs::current_path();
    std::vector<fs::path> candidates = {
        exe_dir / "cores" / "vendor",
        exe_dir / ".." / "cores" / "vendor",
        exe_dir / ".." / ".." / "cores" / "vendor",
        fs::path("/home/hatch/workspace/aims-merge-final/cores/vendor"),
    };
    for (const auto &c : candidates) {
        std::error_code ec;
        if (fs::is_directory(c, ec)) return c.string();
    }
    return std::nullopt;
}

}  // namespace

void AnalysisController::computeCores(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "analysis.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0, hours = 24;
        std::vector<std::string> components;
        bool include_sum = true;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        if (body->contains("components") && !body->at("components").is_null()) {
            if (!body->at("components").is_array()) {
                val::add_problem(problems, "list_type", val::loc("body", "components"),
                                 "Input should be a valid list", body->at("components"));
                ok = false;
            } else {
                for (const auto &c : body->at("components")) {
                    if (!c.is_string()) {
                        val::add_problem(problems, "string_type",
                                         val::loc("body", "components"),
                                         "Input should be a valid string", c);
                        ok = false;
                    } else {
                        components.push_back(c.get<std::string>());
                    }
                }
            }
        }
        ok = val::def_int(*body, "hours", 24, hours, problems) && ok;
        if (body->contains("hours") && !body->at("hours").is_null() &&
            (hours < 1 || hours > 24 * 90)) {
            // def_int doesn't know the bounds; add them like Pydantic Field(ge/le)
            if (hours < 1) {
                val::add_problem(problems, "greater_than_equal", val::loc("body", "hours"),
                                 "Input should be greater than or equal to 1",
                                 body->at("hours"), nlohmann::json{{"ge", 1}});
            } else {
                val::add_problem(problems, "less_than_equal", val::loc("body", "hours"),
                                 "Input should be less than or equal to 2160",
                                 body->at("hours"), nlohmann::json{{"le", 2160}});
            }
            ok = false;
        }
        ok = val::def_bool(*body, "include_sum", true, include_sum, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto device = load_device_row(*ctx.db, device_id);
        if (!device) return error_response(404, "Device not found");
        if (components.empty()) {
            for (const auto &c : ctx.db->query(
                     "SELECT component_name FROM device_components WHERE device_id = ?",
                     {std::to_string(device_id)}))
                components.push_back(sql::cell_str(c, 0).value_or(""));
        }
        nlohmann::json out;
        out["device_id"] = device_id;
        out["hours"] = hours;
        if (components.empty()) {
            out["series"] = nlohmann::json::array();
            out["component_sum"] = nullptr;
            out["sample_count"] = 0;
            return json_response(200, out);
        }
        auto since = util::add_seconds(util::now_utc(), -hours * 3600);
        nlohmann::json series = nlohmann::json::array();
        std::map<std::string, std::map<std::string, double>> by_time;
        int sample_count = 0;
        for (const auto &comp : components) {
            auto rows = ctx.db->query(
                "SELECT time, value FROM measurements WHERE device_id = ? AND "
                "component_name = ? AND time >= ? ORDER BY time ASC",
                {std::to_string(device_id), comp, util::format_db(since)});
            std::vector<double> values;
            for (const auto &r : rows) {
                double v = sql::cell_double(r, 1).value_or(0);
                values.push_back(v);
                by_time[sql::cell_str(r, 0).value_or("")][comp] = v;
            }
            series.push_back(series_stats(values, comp));
            sample_count = std::max(sample_count, static_cast<int>(values.size()));
        }
        nlohmann::json component_sum = nullptr;
        if (include_sum && !by_time.empty()) {
            std::vector<double> sums;
            for (const auto &[t, vals] : by_time) {
                (void)t;
                double s = 0;
                bool present = false;
                for (const auto &c : components) {
                    auto it = vals.find(c);
                    if (it != vals.end()) {
                        s += it->second;
                        present = true;
                    }
                }
                if (present) sums.push_back(s);
            }
            if (!sums.empty()) component_sum = series_stats(sums, "ComponentSum");
        }
        out["series"] = series;
        out["component_sum"] = component_sum;
        out["sample_count"] = sample_count;
        return json_response(200, out);
    });
}

void AnalysisController::multiTrend(const drogon::HttpRequestPtr &req,
                                    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "analysis.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0, hours = 24, max_points = 500;
        std::vector<std::string> components;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        if (!body->contains("components")) {
            val::missing(problems, "body", "components", *body);
            ok = false;
        } else if (!body->at("components").is_array()) {
            val::add_problem(problems, "list_type", val::loc("body", "components"),
                             "Input should be a valid list", body->at("components"));
            ok = false;
        } else {
            for (const auto &c : body->at("components")) {
                if (!c.is_string()) {
                    val::add_problem(problems, "string_type", val::loc("body", "components"),
                                     "Input should be a valid string", c);
                    ok = false;
                } else {
                    components.push_back(c.get<std::string>());
                }
            }
        }
        ok = val::def_int(*body, "hours", 24, hours, problems) && ok;
        ok = val::def_int(*body, "max_points", 500, max_points, problems) && ok;
        if (body->contains("max_points") && !body->at("max_points").is_null()) {
            if (max_points < 10) {
                val::add_problem(problems, "greater_than_equal",
                                 val::loc("body", "max_points"),
                                 "Input should be greater than or equal to 10",
                                 body->at("max_points"), nlohmann::json{{"ge", 10}});
                ok = false;
            } else if (max_points > 5000) {
                val::add_problem(problems, "less_than_equal",
                                 val::loc("body", "max_points"),
                                 "Input should be less than or equal to 5000",
                                 body->at("max_points"), nlohmann::json{{"le", 5000}});
                ok = false;
            }
        }
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        if (!load_device_row(*ctx.db, device_id))
            return error_response(404, "Device not found");
        if (components.empty()) return error_response(400, "components required");
        auto since = util::add_seconds(util::now_utc(), -hours * 3600);
        nlohmann::json series = nlohmann::json::array();
        for (const auto &comp : components) {
            auto rows = ctx.db->query(
                "SELECT time, value FROM measurements WHERE device_id = ? AND "
                "component_name = ? AND time >= ? ORDER BY time ASC",
                {std::to_string(device_id), comp, util::format_db(since)});
            int step = rows.empty() ? 1
                                    : std::max<int64_t>(
                                          1, static_cast<int64_t>(rows.size()) / max_points);
            nlohmann::json points = nlohmann::json::array();
            for (size_t i = 0; i < rows.size(); ++i) {
                if (i % static_cast<size_t>(step) != 0) continue;
                nlohmann::json p;
                p["time"] = sql::iso_from_db(sql::cell_str(rows[i], 0).value_or(""));
                p["value"] = sql::cell_double(rows[i], 1).value_or(0);
                points.push_back(p);
            }
            nlohmann::json s;
            s["component_name"] = comp;
            s["points"] = points;
            series.push_back(s);
        }
        nlohmann::json out;
        out["device_id"] = device_id;
        out["hours"] = hours;
        out["series"] = series;
        return json_response(200, out);
    });
}

void AnalysisController::listComponents(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "danal", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(device_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    if (!load_device_row(*ctx.db, id)) return callback(error_response(404, "Device not found"));
    auto names = ctx.db->query(
        "SELECT component_name FROM device_components WHERE device_id = ? ORDER BY "
        "component_name",
        {std::to_string(id)});
    nlohmann::json out = nlohmann::json::array();
    if (!names.empty()) {
        for (const auto &n : names) out.push_back(sql::cell_str(n, 0).value_or(""));
    } else {
        for (const auto &n : ctx.db->query(
                 "SELECT DISTINCT component_name FROM measurements WHERE device_id = ?",
                 {std::to_string(id)}))
            out.push_back(sql::cell_str(n, 0).value_or(""));
    }
    callback(json_response(200, out));
}

void AnalysisController::downloadImportTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "danal", err)) return callback(err);
    std::string xlsx = tbl::build_xlsx_template(
        {"时间", "组分1", "组分2"},
        {{"2026-09-19 00:00:00", "40.1", "85.2"}, {"2026-09-19 01:00:00", "40.5", "85.0"}});
    callback(binary_response(
        200, xlsx,
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        template_disposition("数据分析导入模板.xlsx")));
}

void AnalysisController::importFile(const drogon::HttpRequestPtr &req,
                                    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "analysis.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        // multipart form: device_id (required), file, name?, time_column?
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
        auto device_row = load_device_row(*ctx.db, device_id);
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
            "column_count, status, source, uploaded_by, created_at) VALUES (?,?,?,?,?,?,?,?)",
            {upload.filename, std::to_string(device_id),
             std::to_string(table.rows.size()), std::to_string(table.headers.size()),
             "processing", "local", std::to_string(authed->user.id),
             util::format_db(util::now_utc())});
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
        if (conv.rows.empty()) return fail_import("No valid measurement rows found after parsing");
        chain::DeviceRow device;
        device.id = device_id;
        device.device_code = sql::cell_str(*device_row, 1).value_or("");
        device.status = sql::cell_str(*device_row, 6).value_or("offline");
        try {
            // bulk insert via the data chain (realtime=false)
            chain::process_readings(*ctx.db, device, conv.rows, false);
        } catch (...) {
            ctx.db->rollback();
            ctx.db->exec_params("UPDATE measurement_imports SET status='failed' WHERE id=?",
                                {std::to_string(import_id)});
            ctx.db->commit();
            return error_response(409,
                                  "导入的数据与已有记录冲突，本次导入已回滚，数据库未被修改。"
                                  "请检查文件中的时间戳与测点名称后重试。");
        }
        std::set<std::string> seen;
        for (const auto &r : conv.rows) {
            if (seen.insert(r.component_name).second)
                chain::get_or_create_tag(*ctx.db, device, r.component_name);
        }
        ctx.db->exec_params("UPDATE measurement_imports SET status='done' WHERE id=?",
                            {std::to_string(import_id)});
        std::string name = upload.filename;
        auto nit = params.find("name");
        if (nit != params.end() && !nit->second.empty()) name = nit->second;
        nlohmann::json y_fields = nullptr;
        if (conv.format == "wide") {
            y_fields = nlohmann::json::array();
            for (const auto &c : conv.columns_detected) y_fields.push_back(c);
        }
        ctx.db->exec_params(
            "INSERT INTO data_analysis_datasets (name, source_import_id, x_field, "
            "y_fields, created_by, created_at) VALUES (?,?,?,?,?,?)",
            {name, std::to_string(import_id), conv.time_column,
             y_fields.is_null() ? std::nullopt
                                : std::optional<std::string>(y_fields.dump()),
             std::nullopt, util::format_db(util::now_utc())});  // Python import leaves created_by NULL
        ctx.db->commit();
        auto row = load_dataset(*ctx.db, ctx.db->last_insert_rowid());
        if (!row) return error_response(500, "Failed to create dataset");
        return json_response(201, dataset_json(*row));
    });
}

void AnalysisController::listDatasets(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "danal", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 50;
    if (!query_page(req, 50, skip, limit, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    nlohmann::json out = nlohmann::json::array();
    for (const auto &d : ctx.db->query(
             std::string("SELECT ") + kDatasetCols +
                 " FROM data_analysis_datasets ORDER BY id DESC LIMIT ? OFFSET ?",
             {std::to_string(limit), std::to_string(skip)}))
        out.push_back(dataset_json(d));
    callback(json_response(200, out));
}

void AnalysisController::createDataset(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "analysis.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::string name;
        std::optional<int64_t> source_import_id, created_by;
        std::optional<std::string> x_field;
        std::optional<nlohmann::json> y_fields, filters;
        bool ok = val::req_string(*body, "name", name, problems);
        ok = val::opt_int(*body, "source_import_id", source_import_id, problems) && ok;
        ok = val::opt_string(*body, "x_field", std::string::npos, x_field, problems) && ok;
        if (body->contains("y_fields") && !body->at("y_fields").is_null()) {
            if (!body->at("y_fields").is_array()) {
                val::add_problem(problems, "list_type", val::loc("body", "y_fields"),
                                 "Input should be a valid list", body->at("y_fields"));
                ok = false;
            } else {
                y_fields = body->at("y_fields");
            }
        }
        if (body->contains("filters") && !body->at("filters").is_null()) {
            if (!body->at("filters").is_object()) {
                val::add_problem(problems, "dict_type", val::loc("body", "filters"),
                                 "Input should be a valid dictionary", body->at("filters"));
                ok = false;
            } else {
                filters = body->at("filters");
            }
        }
        ok = val::opt_int(*body, "created_by", created_by, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        ctx.db->exec_params(
            "INSERT INTO data_analysis_datasets (name, source_import_id, x_field, "
            "y_fields, filters, created_by, created_at) VALUES (?,?,?,?,?,?,?)",
            {name,
             source_import_id ? std::optional<std::string>(std::to_string(*source_import_id))
                              : std::nullopt,
             x_field,
             y_fields ? std::optional<std::string>(y_fields->dump()) : std::nullopt,
             filters ? std::optional<std::string>(filters->dump()) : std::nullopt,
             created_by ? std::optional<std::string>(std::to_string(*created_by)) : std::nullopt,
             util::format_db(util::now_utc())});
        ctx.db->commit();
        auto row = load_dataset(*ctx.db, ctx.db->last_insert_rowid());
        if (!row) return error_response(500, "Failed to create dataset");
        return json_response(201, dataset_json(*row));
    });
}

void AnalysisController::getDataset(const drogon::HttpRequestPtr &req,
                                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                    const std::string &dataset_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "danal", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(dataset_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto row = load_dataset(*ctx.db, id);
    if (!row) return callback(error_response(404, "Dataset not found"));
    callback(json_response(200, dataset_json(*row)));
}

void AnalysisController::deleteDataset(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &dataset_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "analysis.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(dataset_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        if (!load_dataset(*ctx.db, id)) return error_response(404, "Dataset not found");
        ctx.db->exec_params("DELETE FROM data_analysis_datasets WHERE id = ?",
                            {std::to_string(id)});
        ctx.db->commit();
        return no_content_response();
    });
}

void AnalysisController::coresInfo(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "danal", err)) return callback(err);
    auto dir = cores_dir();
    nlohmann::json out;
    if (!dir) {
        out["available"] = false;
        out["cores"] = nlohmann::json::array();
        return callback(json_response(200, out));
    }
    namespace fs = std::filesystem;
    fs::path index_path = fs::path(*dir) / "index.json";
    std::error_code ec;
    if (fs::is_regular_file(index_path, ec)) {
        try {
            std::ifstream in(index_path);
            nlohmann::json data = nlohmann::json::parse(in);
            out["available"] = true;
            out["vendor"] = *dir;
            for (auto it = data.begin(); it != data.end(); ++it) out[it.key()] = it.value();
            return callback(json_response(200, out));
        } catch (...) {
            // fall through to the *.js listing
        }
    }
    nlohmann::json cores = nlohmann::json::array();
    for (const auto &entry : fs::directory_iterator(*dir, ec)) {
        if (entry.path().extension() == ".js") {
            nlohmann::json c;
            c["filename"] = entry.path().filename().string();
            c["local_path"] = "/cores/" + entry.path().filename().string();
            cores.push_back(c);
        }
    }
    out["available"] = true;
    out["vendor"] = *dir;
    out["cores"] = cores;
    callback(json_response(200, out));
}

}  // namespace aims::http
