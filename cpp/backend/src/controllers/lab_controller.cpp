// LabController — see lab_controller.h.
#include "controllers/lab_controller.h"

#include <cmath>

#include "controllers/stage4_common.h"
#include "data_chain.h"
#include "data_health.h"

namespace aims::http {
namespace {

constexpr const char *kSampleCols =
    "id, device_id, component_name, sample_no, lab_value, online_value, sampled_at, "
    "created_by";

nlohmann::json sample_json(const db::Row &s) {
    nlohmann::json out;
    out["id"] = sql::cell_int(s, 0).value_or(0);
    out["device_id"] = sql::cell_json_int(s, 1);
    out["component_name"] = j_str(sql::cell_str(s, 2));
    out["sample_no"] = j_str(sql::cell_str(s, 3));
    out["lab_value"] = sql::cell_json_number(s, 4);
    out["online_value"] = sql::cell_json_number(s, 5);
    out["sampled_at"] = j_iso(sql::cell_str(s, 6));
    out["created_by"] = sql::cell_json_int(s, 7);
    return out;
}

constexpr const char *kCorrCols =
    "id, device_id, component_name, sample_count, r_squared, slope, intercept, "
    "mean_deviation, computed_at";

nlohmann::json corr_json(const db::Row &c) {
    nlohmann::json out;
    out["id"] = sql::cell_int(c, 0).value_or(0);
    out["device_id"] = sql::cell_json_int(c, 1);
    out["component_name"] = j_str(sql::cell_str(c, 2));
    out["sample_count"] = sql::cell_int(c, 3).value_or(0);
    out["r_squared"] = sql::cell_json_number(c, 4);
    out["slope"] = sql::cell_json_number(c, 5);
    out["intercept"] = sql::cell_json_number(c, 6);
    out["mean_deviation"] = sql::cell_json_number(c, 7);
    out["computed_at"] = j_iso(sql::cell_str(c, 8));
    return out;
}

// Python round() — round-half-even, like std::nearbyint.
double round_half_even(double v, int digits) {
    double f = std::pow(10.0, digits);
    return std::nearbyint(v * f) / f;
}

}  // namespace

void LabController::listSamples(const drogon::HttpRequestPtr &req,
                                std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "lab", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    std::string device_id = req->getParameter("device_id");
    std::string component = req->getParameter("component_name");
    AppContext &ctx = app_context();
    std::string sql = std::string("SELECT ") + kSampleCols + " FROM lab_samples";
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
    if (!conds.empty()) {
        sql += " WHERE ";
        for (size_t i = 0; i < conds.size(); ++i) {
            if (i) sql += " AND ";
            sql += conds[i];
        }
    }
    sql += " ORDER BY id DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(skip));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &s : ctx.db->query(sql, params)) out.push_back(sample_json(s));
    callback(json_response(200, out));
}

void LabController::createSample(const drogon::HttpRequestPtr &req,
                                 std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "lab.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<int64_t> device_id, created_by;
        std::optional<std::string> component_name, sample_no;
        std::optional<double> lab_value, online_value;
        bool ok = val::opt_int(*body, "device_id", device_id, problems);
        ok = val::opt_string(*body, "component_name", std::string::npos, component_name,
                             problems) &&
             ok;
        ok = val::opt_string(*body, "sample_no", std::string::npos, sample_no, problems) && ok;
        ok = val::opt_double(*body, "lab_value", lab_value, problems) && ok;
        ok = val::opt_double(*body, "online_value", online_value, problems) && ok;
        ok = val::opt_int(*body, "created_by", created_by, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto num = [](const std::optional<double> &v) -> std::optional<std::string> {
            return v ? std::optional<std::string>(sql::fmt_double(*v)) : std::nullopt;
        };
        ctx.db->exec_params(
            "INSERT INTO lab_samples (device_id, component_name, sample_no, lab_value, "
            "online_value, sampled_at, created_by) VALUES (?,?,?,?,?,?,?)",
            {device_id ? std::optional<std::string>(std::to_string(*device_id)) : std::nullopt,
             component_name, sample_no, num(lab_value), num(online_value),
             util::format_db(util::now_utc()),
             created_by ? std::optional<std::string>(std::to_string(*created_by))
                        : std::nullopt});
        ctx.db->commit();
        auto row = ctx.db->query_one(std::string("SELECT ") + kSampleCols +
                                         " FROM lab_samples WHERE id = ?",
                                     {std::to_string(ctx.db->last_insert_rowid())});
        if (!row) return error_response(500, "Failed to create sample");
        return json_response(201, sample_json(*row));
    });
}

void LabController::deleteSample(const drogon::HttpRequestPtr &req,
                                 std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                 const std::string &sample_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "lab.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(sample_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        auto row = ctx.db->query_one("SELECT id FROM lab_samples WHERE id = ?",
                                     {std::to_string(id)});
        if (!row) return error_response(404, "Sample not found");
        ctx.db->exec_params("DELETE FROM lab_samples WHERE id = ?", {std::to_string(id)});
        ctx.db->commit();
        return no_content_response();
    });
}

void LabController::downloadImportTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "lab", err)) return callback(err);
    std::string xlsx = tbl::build_xlsx_template(
        {"设备编号", "组分", "样品编号", "化验值", "在线值", "采样时间"},
        {{"DEV-001", "Methane", "S-0001", "85.1", "85.4", "2026-09-19 08:00:00"}});
    callback(binary_response(
        200, xlsx,
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        template_disposition("实验室导入模板.xlsx")));
}

void LabController::importSamples(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "lab.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        tbl::UploadedFile upload;
        if (!tbl::get_upload_file(req, "file", upload, err)) return err;
        tbl::TableData table;
        std::string terr;
        if (!tbl::read_table(upload.raw, upload.filename, table, terr))
            return error_response(400, terr);
        if (table.rows.empty()) return error_response(400, "File has no data rows");
        tbl::ImportSpec spec = {
            {"device_code", {"device_code", "设备编号", "设备"}},
            {"component_name", {"component_name", "component", "组分", "参数"}},
            {"sample_no", {"sample_no", "样品编号", "编号"}},
            {"lab_value", {"lab_value", "化验值", "实验室值", "lab"}},
            {"online_value", {"online_value", "在线值", "online"}},
            {"sampled_at", {"sampled_at", "time", "采样时间", "日期"}},
        };
        auto detected = tbl::detect_columns(table.headers, spec);
        if (!detected.count("lab_value") && !detected.count("online_value"))
            return error_response(
                400, "Could not detect lab_value or online_value columns (化验值/在线值)");
        std::map<std::string, size_t> col_idx;
        for (size_t i = 0; i < table.headers.size(); ++i) col_idx[table.headers[i]] = i;
        AppContext &ctx = app_context();
        std::vector<std::string> warnings;
        int inserted = 0, skipped = 0;
        std::map<std::string, std::optional<int64_t>> device_cache;
        for (size_t i = 0; i < table.rows.size(); ++i) {
            const auto &row = table.rows[i];
            auto lab_value =
                tbl::clean_number(tbl::row_value(row, col_idx, detected, "lab_value"));
            auto online_value =
                tbl::clean_number(tbl::row_value(row, col_idx, detected, "online_value"));
            if (!lab_value && !online_value) {
                ++skipped;
                warnings.push_back("Row " + std::to_string(i + 2) +
                                   ": no lab_value or online_value — skipped");
                continue;
            }
            std::optional<int64_t> device_id;
            auto device_code =
                tbl::clean_str(tbl::row_value(row, col_idx, detected, "device_code"));
            if (device_code) {
                auto cit = device_cache.find(*device_code);
                if (cit == device_cache.end()) {
                    auto dev = ctx.db->query_one(
                        "SELECT id FROM devices WHERE device_code = ?", {*device_code});
                    std::optional<int64_t> did =
                        dev ? sql::cell_int(*dev, 0) : std::nullopt;
                    device_cache[*device_code] = did;
                    if (!did)
                        warnings.push_back("Row " + std::to_string(i + 2) + ": device_code '" +
                                           *device_code + "' not found — sample left unlinked");
                    device_id = did;
                } else {
                    device_id = cit->second;
                }
            }
            auto sampled_at =
                tbl::clean_datetime(tbl::row_value(row, col_idx, detected, "sampled_at"));
            auto component_name =
                tbl::clean_str(tbl::row_value(row, col_idx, detected, "component_name"));
            auto sample_no =
                tbl::clean_str(tbl::row_value(row, col_idx, detected, "sample_no"));
            auto num = [](const std::optional<double> &v) -> std::optional<std::string> {
                return v ? std::optional<std::string>(sql::fmt_double(*v)) : std::nullopt;
            };
            ctx.db->exec_params(
                "INSERT INTO lab_samples (device_id, component_name, sample_no, lab_value, "
                "online_value, sampled_at) VALUES (?,?,?,?,?,?)",
                {device_id ? std::optional<std::string>(std::to_string(*device_id))
                           : std::nullopt,
                 component_name, sample_no, num(lab_value), num(online_value),
                 sampled_at ? std::optional<std::string>(*sampled_at)
                            : std::optional<std::string>(util::format_db(util::now_utc()))});
            ++inserted;
            if (device_code && device_id && component_name) {
                auto dev_row = load_device_row(*ctx.db, *device_id);
                if (dev_row) {
                    chain::DeviceRow device;
                    device.id = *device_id;
                    device.device_code = sql::cell_str(*dev_row, 1).value_or("");
                    device.status = sql::cell_str(*dev_row, 6).value_or("offline");
                    chain::get_or_create_tag(*ctx.db, device, *component_name);
                }
            }
        }
        ctx.db->commit();
        auto result = tbl::import_result(upload.filename, static_cast<int>(table.rows.size()),
                                         detected, inserted, 0, skipped, warnings);
        return json_response(201, result);
    });
}

void LabController::listCorrelations(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "lab", err)) return callback(err);
    std::string device_id = req->getParameter("device_id");
    AppContext &ctx = app_context();
    std::string sql = std::string("SELECT ") + kCorrCols + " FROM lab_correlation_results";
    db::Params params;
    if (!device_id.empty()) {
        sql += " WHERE device_id = ?";
        params.push_back(device_id);
    }
    nlohmann::json out = nlohmann::json::array();
    for (const auto &c : ctx.db->query(sql, params)) out.push_back(corr_json(c));
    callback(json_response(200, out));
}

void LabController::computeCorrelation(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "lab.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        std::string component_name;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        ok = val::req_string(*body, "component_name", component_name, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto samples = ctx.db->query(
            "SELECT lab_value, online_value FROM lab_samples WHERE device_id = ? "
            "AND component_name = ? AND lab_value IS NOT NULL AND online_value IS NOT NULL",
            {std::to_string(device_id), component_name});
        if (samples.size() < 2)
            return error_response(400, "Need at least 2 paired samples");
        std::vector<double> xs, ys;
        for (const auto &s : samples) {
            xs.push_back(sql::cell_double(s, 0).value_or(0));
            ys.push_back(sql::cell_double(s, 1).value_or(0));
        }
        size_t n = xs.size();
        double mean_x = 0, mean_y = 0;
        for (size_t i = 0; i < n; ++i) {
            mean_x += xs[i];
            mean_y += ys[i];
        }
        mean_x /= n;
        mean_y /= n;
        double ss_xx = 0, ss_yy = 0, ss_xy = 0;
        for (size_t i = 0; i < n; ++i) {
            ss_xx += (xs[i] - mean_x) * (xs[i] - mean_x);
            ss_yy += (ys[i] - mean_y) * (ys[i] - mean_y);
            ss_xy += (xs[i] - mean_x) * (ys[i] - mean_y);
        }
        double slope = ss_xx != 0 ? ss_xy / ss_xx : 0.0;
        double intercept = mean_y - slope * mean_x;
        double r_sq = (ss_xx != 0 && ss_yy != 0) ? (ss_xy * ss_xy) / (ss_xx * ss_yy) : 0.0;
        double mean_dev = 0;
        for (size_t i = 0; i < n; ++i)
            mean_dev += std::fabs(ys[i] - (slope * xs[i] + intercept));
        mean_dev /= n;
        double r4 = round_half_even(r_sq, 4);
        double s6 = round_half_even(slope, 6);
        double i6 = round_half_even(intercept, 6);
        double m6 = round_half_even(mean_dev, 6);
        auto existing = ctx.db->query_one(
            "SELECT id FROM lab_correlation_results WHERE device_id = ? AND "
            "component_name = ?",
            {std::to_string(device_id), component_name});
        int64_t row_id = 0;
        if (existing) {
            row_id = sql::cell_int(*existing, 0).value_or(0);
            ctx.db->exec_params(
                "UPDATE lab_correlation_results SET sample_count=?, r_squared=?, slope=?, "
                "intercept=?, mean_deviation=?, computed_at=? WHERE id=?",
                {std::to_string(n), sql::fmt_double(r4), sql::fmt_double(s6),
                 sql::fmt_double(i6), sql::fmt_double(m6), util::format_db(util::now_utc()),
                 std::to_string(row_id)});
        } else {
            ctx.db->exec_params(
                "INSERT INTO lab_correlation_results (device_id, component_name, "
                "sample_count, r_squared, slope, intercept, mean_deviation, computed_at) "
                "VALUES (?,?,?,?,?,?,?,?)",
                {std::to_string(device_id), component_name, std::to_string(n),
                 sql::fmt_double(r4), sql::fmt_double(s6), sql::fmt_double(i6),
                 sql::fmt_double(m6), util::format_db(util::now_utc())});
            row_id = ctx.db->last_insert_rowid();
        }
        ctx.db->commit();
        auto row = ctx.db->query_one(std::string("SELECT ") + kCorrCols +
                                         " FROM lab_correlation_results WHERE id = ?",
                                     {std::to_string(row_id)});
        if (!row) return error_response(500, "Failed to compute correlation");
        return json_response(200, corr_json(*row));
    });
}

void LabController::dataCoverage(const drogon::HttpRequestPtr &req,
                                 std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "lab", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    std::string device_raw = req->getParameter("device_id");
    std::string comp_raw = req->getParameter("component_name");
    std::string window_raw = req->getParameter("window_minutes");
    if (device_raw.empty()) {
        val::missing(problems, "query", "device_id", nlohmann::json(nullptr));
        return callback(problems_response(problems));
    }
    if (comp_raw.empty()) {
        val::missing(problems, "query", "component_name", nlohmann::json(nullptr));
        return callback(problems_response(problems));
    }
    int64_t device_id = 0;
    {
        std::string et, em;
        nlohmann::json jv = device_raw;
        if (!val::parse_int_value(jv, device_id, et, em)) {
            val::add_problem(problems, et, val::loc("query", "device_id"), em, device_raw);
            return callback(problems_response(problems));
        }
    }
    double window = 30.0;
    if (!window_raw.empty()) {
        std::string et, em;
        nlohmann::json jv = window_raw;
        if (!val::parse_float_value(jv, window, et, em)) {
            val::add_problem(problems, et, val::loc("query", "window_minutes"), em, window_raw);
            return callback(problems_response(problems));
        }
        if (!(window > 0)) {
            val::add_problem(problems, "greater_than", val::loc("query", "window_minutes"),
                             "Input should be greater than 0", window_raw,
                             nlohmann::json{{"gt", 0}});
            return callback(problems_response(problems));
        }
        if (window > 1440) {
            val::add_problem(problems, "less_than_equal",
                             val::loc("query", "window_minutes"),
                             "Input should be less than or equal to 1440", window_raw,
                             nlohmann::json{{"le", 1440}});
            return callback(problems_response(problems));
        }
    }
    AppContext &ctx = app_context();
    auto result = health::lab_sample_coverage(*ctx.db, device_id, comp_raw, window);
    callback(json_response(200, result));
}

}  // namespace aims::http
