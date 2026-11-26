// AssetsController — see assets_controller.h.
#include "controllers/assets_controller.h"

#include "controllers/stage4_common.h"

namespace aims::http {
namespace {

constexpr const char *kAssetCols =
    "id, asset_code, device_id, name, category, purchase_date, purchase_value, "
    "depreciation_years, current_value, status, created_at";

nlohmann::json asset_json(const db::Row &a) {
    nlohmann::json out;
    out["id"] = sql::cell_int(a, 0).value_or(0);
    out["asset_code"] = sql::cell_str(a, 1).value_or("");
    out["device_id"] = sql::cell_json_int(a, 2);
    out["name"] = sql::cell_str(a, 3).value_or("");
    out["category"] = j_str(sql::cell_str(a, 4));
    out["purchase_date"] = j_str(sql::cell_str(a, 5));
    out["purchase_value"] = sql::cell_json_number(a, 6);
    out["depreciation_years"] = sql::cell_int(a, 7).value_or(10);
    out["current_value"] = sql::cell_json_number(a, 8);
    out["status"] = sql::cell_str(a, 9).value_or("in_use");
    out["created_at"] = j_iso(sql::cell_str(a, 10));
    return out;
}

nlohmann::json roi_json(const db::Row &a, int64_t period_months) {
    double purchase = sql::cell_double(a, 6).value_or(0);
    int64_t years = sql::cell_int(a, 7).value_or(10);
    int64_t total_months = std::max<int64_t>(years * 12, 1);
    double monthly = purchase / total_months;
    double accumulated = std::min(monthly * period_months, purchase);
    double net = purchase - accumulated;
    double pct = purchase != 0 ? accumulated / purchase * 100.0 : 0.0;
    nlohmann::json out;
    out["asset_id"] = sql::cell_int(a, 0).value_or(0);
    out["period_months"] = period_months;
    out["purchase_value"] = purchase;
    out["current_value"] = net;
    out["straight_line_monthly_depreciation"] = monthly;
    out["accumulated_depreciation"] = accumulated;
    out["net_book_value"] = net;
    out["depreciation_pct"] = pct;
    return out;
}

std::optional<db::Row> load_asset(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kAssetCols + " FROM assets WHERE id = ?",
                        {std::to_string(id)});
}

}  // namespace

void AssetsController::listAssets(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "asset", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    std::string q = req->getParameter("q");
    std::string status = req->getParameter("status");
    std::string device_id = req->getParameter("device_id");
    AppContext &ctx = app_context();
    std::string sql = std::string("SELECT ") + kAssetCols + " FROM assets";
    db::Params params;
    std::vector<std::string> conds;
    if (!q.empty()) {
        conds.push_back("(asset_code LIKE ? OR name LIKE ?)");
        params.push_back("%" + q + "%");
        params.push_back("%" + q + "%");
    }
    if (!status.empty()) {
        conds.push_back("status = ?");
        params.push_back(status);
    }
    if (!device_id.empty()) {
        conds.push_back("device_id = ?");
        params.push_back(device_id);
    }
    if (!conds.empty()) {
        sql += " WHERE ";
        for (size_t i = 0; i < conds.size(); ++i) {
            if (i) sql += " AND ";
            sql += conds[i];
        }
    }
    sql += " ORDER BY id LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(skip));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &a : ctx.db->query(sql, params)) out.push_back(asset_json(a));
    callback(json_response(200, out));
}

void AssetsController::getAsset(const drogon::HttpRequestPtr &req,
                                std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                const std::string &asset_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "asset", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(asset_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto asset = load_asset(*ctx.db, id);
    if (!asset) return callback(error_response(404, "Asset not found"));
    callback(json_response(200, asset_json(*asset)));
}

void AssetsController::createAsset(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "asset.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::string asset_code, name;
        std::optional<int64_t> device_id;
        std::optional<std::string> category;
        std::optional<std::string> purchase_date;
        std::optional<double> purchase_value;
        int64_t depreciation_years = 10;
        std::string status = "in_use";
        bool ok = val::req_string(*body, "asset_code", asset_code, problems);
        ok = val::req_string(*body, "name", name, problems) && ok;
        ok = val::opt_int(*body, "device_id", device_id, problems) && ok;
        ok = val::opt_string(*body, "category", std::string::npos, category, problems) && ok;
        ok = val::opt_date(*body, "purchase_date", purchase_date, problems) && ok;
        ok = val::opt_double(*body, "purchase_value", purchase_value, problems) && ok;
        ok = val::def_int(*body, "depreciation_years", 10, depreciation_years, problems) && ok;
        ok = val::def_string(*body, "status", "in_use", status, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        if (count_where(*ctx.db, "SELECT COUNT(*) FROM assets WHERE asset_code = ?",
                        {asset_code}) > 0)
            return error_response(409, "asset_code already exists");
        if (device_id && !load_device_row(*ctx.db, *device_id))
            return error_response(404, "Device not found");
        ctx.db->exec_params(
            "INSERT INTO assets (asset_code, device_id, name, category, purchase_date, "
            "purchase_value, depreciation_years, current_value, status, created_at) "
            "VALUES (?,?,?,?,?,?,?,?,?,?)",
            {asset_code, device_id ? std::optional<std::string>(std::to_string(*device_id))
                                   : std::nullopt,
             name, category, purchase_date,
             purchase_value ? std::optional<std::string>(sql::fmt_double(*purchase_value))
                            : std::nullopt,
             std::to_string(depreciation_years),
             purchase_value ? std::optional<std::string>(sql::fmt_double(*purchase_value))
                            : std::nullopt,
             status, util::format_db(util::now_utc())});
        ctx.db->commit();
        auto asset = load_asset(*ctx.db, ctx.db->last_insert_rowid());
        if (!asset) return error_response(500, "Failed to create asset");
        return json_response(201, asset_json(*asset));
    });
}

void AssetsController::updateAsset(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                   const std::string &asset_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "asset.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(asset_id, id, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::optional<std::optional<std::string>> name, category, status;
        std::optional<std::optional<double>> current_value;
        bool ok = patch_opt_string(*body, "name", name, problems);
        ok = patch_opt_string(*body, "category", category, problems) && ok;
        ok = patch_opt_string(*body, "status", status, problems) && ok;
        ok = patch_opt_double(*body, "current_value", current_value, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto asset = load_asset(*ctx.db, id);
        if (!asset) return error_response(404, "Asset not found");
        std::vector<std::pair<std::string, std::optional<std::string>>> sets;
        if (name) sets.emplace_back("name", *name);
        if (category) sets.emplace_back("category", *category);
        if (status) sets.emplace_back("status", *status);
        if (current_value)
            sets.emplace_back("current_value", *current_value
                                                   ? std::optional<std::string>(
                                                         sql::fmt_double(**current_value))
                                                   : std::nullopt);
        if (!sets.empty()) {
            std::string sql = "UPDATE assets SET ";
            db::Params params;
            for (size_t i = 0; i < sets.size(); ++i) {
                if (i) sql += ", ";
                sql += sets[i].first + " = ?";
                params.push_back(sets[i].second);
            }
            sql += " WHERE id = ?";
            params.push_back(std::to_string(id));
            ctx.db->exec_params(sql, params);
            ctx.db->commit();
        }
        asset = load_asset(*ctx.db, id);
        return json_response(200, asset_json(*asset));
    });
}

void AssetsController::deleteAsset(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                   const std::string &asset_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "asset.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(asset_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        if (!load_asset(*ctx.db, id)) return error_response(404, "Asset not found");
        ctx.db->exec_params("DELETE FROM assets WHERE id = ?", {std::to_string(id)});
        ctx.db->commit();
        return no_content_response();
    });
}

void AssetsController::getAssetRoi(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                   const std::string &asset_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "asset", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(asset_id, id, problems)) return callback(problems_response(problems));
    int64_t period = 12;
    bool persist = true;
    bool ok = val::query_int(req, "period_months", 12, 1, 600, period, problems);
    ok = query_bool_param(req, "persist", true, persist, problems) && ok;
    if (!ok) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto asset = load_asset(*ctx.db, id);
    if (!asset) return callback(error_response(404, "Asset not found"));
    auto result = roi_json(*asset, period);
    if (persist) {
        ctx.db->exec_params("UPDATE assets SET current_value = ? WHERE id = ?",
                            {sql::fmt_double(result["net_book_value"].get<double>()),
                             std::to_string(id)});
        ctx.db->commit();
    }
    callback(json_response(200, result));
}

void AssetsController::getAssetRoiByDevice(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "asset", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(device_id, id, problems)) return callback(problems_response(problems));
    int64_t period = 12;
    if (!val::query_int(req, "period_months", 12, 1, 600, period, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto asset = ctx.db->query_one(std::string("SELECT ") + kAssetCols +
                                       " FROM assets WHERE device_id = ? ORDER BY id LIMIT 1",
                                   {std::to_string(id)});
    if (!asset) return callback(error_response(404, "No asset is linked to this device"));
    callback(json_response(200, roi_json(*asset, period)));
}

void AssetsController::listAssetDocuments(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &asset_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "asset", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(asset_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    if (!load_asset(*ctx.db, id)) return callback(error_response(404, "Asset not found"));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &d : ctx.db->query(
             "SELECT id, asset_id, doc_name, doc_type, file_path, uploaded_by, created_at "
             "FROM asset_documents WHERE asset_id = ? ORDER BY id",
             {std::to_string(id)})) {
        nlohmann::json item;
        item["id"] = sql::cell_int(d, 0).value_or(0);
        item["asset_id"] = sql::cell_int(d, 1).value_or(0);
        item["doc_name"] = sql::cell_str(d, 2).value_or("");
        item["doc_type"] = j_str(sql::cell_str(d, 3));
        item["file_path"] = j_str(sql::cell_str(d, 4));
        item["uploaded_by"] = sql::cell_json_int(d, 5);
        item["created_at"] = j_iso(sql::cell_str(d, 6));
        out.push_back(item);
    }
    callback(json_response(200, out));
}

void AssetsController::addAssetDocument(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &asset_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "asset.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(asset_id, id, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::string doc_name;
        std::optional<std::string> doc_type, file_path;
        std::optional<int64_t> uploaded_by;
        bool ok = val::req_string(*body, "doc_name", doc_name, problems);
        ok = val::opt_string(*body, "doc_type", std::string::npos, doc_type, problems) && ok;
        ok = val::opt_string(*body, "file_path", std::string::npos, file_path, problems) && ok;
        ok = val::opt_int(*body, "uploaded_by", uploaded_by, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        if (!load_asset(*ctx.db, id)) return error_response(404, "Asset not found");
        ctx.db->exec_params(
            "INSERT INTO asset_documents (asset_id, doc_name, doc_type, file_path, "
            "uploaded_by, created_at) VALUES (?,?,?,?,?,?)",
            {std::to_string(id), doc_name, doc_type, file_path,
             uploaded_by ? std::optional<std::string>(std::to_string(*uploaded_by))
                         : std::nullopt,
             util::format_db(util::now_utc())});
        ctx.db->commit();
        int64_t doc_id = ctx.db->last_insert_rowid();
        auto row = ctx.db->query_one(
            "SELECT id, asset_id, doc_name, doc_type, file_path, uploaded_by, created_at "
            "FROM asset_documents WHERE id = ?",
            {std::to_string(doc_id)});
        if (!row) return error_response(500, "Failed to create document");
        nlohmann::json item;
        item["id"] = sql::cell_int(*row, 0).value_or(0);
        item["asset_id"] = sql::cell_int(*row, 1).value_or(0);
        item["doc_name"] = sql::cell_str(*row, 2).value_or("");
        item["doc_type"] = j_str(sql::cell_str(*row, 3));
        item["file_path"] = j_str(sql::cell_str(*row, 4));
        item["uploaded_by"] = sql::cell_json_int(*row, 5);
        item["created_at"] = j_iso(sql::cell_str(*row, 6));
        return json_response(201, item);
    });
}

void AssetsController::downloadImportTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "asset", err)) return callback(err);
    std::string xlsx = tbl::build_xlsx_template(
        {"资产编号", "资产名称", "类别", "设备编号", "采购日期", "采购金额", "折旧年限", "状态"},
        {{"AST-001", "在线分析仪主机", "分析设备", "DEV-001", "2024-01-01", "150000", "10",
          "in_use"}});
    callback(binary_response(
        200, xlsx,
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        template_disposition("资产导入模板.xlsx")));
}

void AssetsController::importAssets(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "asset.write", err);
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
            {"asset_code", {"asset_code", "code", "资产编号", "编号", "资产代码"}},
            {"name", {"asset_name", "name", "资产名称", "名称"}},
            {"category", {"category", "类别", "分类"}},
            {"device_code", {"device_code", "关联设备", "设备编号"}},
            {"purchase_date", {"purchase_date", "采购日期", "购入日期"}},
            {"purchase_value", {"purchase_value", "采购金额", "原值", "购入价格"}},
            {"depreciation_years", {"depreciation_years", "折旧年限"}},
            {"status", {"status", "状态"}},
        };
        auto detected = tbl::detect_columns(table.headers, spec);
        if (!detected.count("asset_code") || !detected.count("name"))
            return error_response(
                400, "Could not detect required columns asset_code/name (资产编号/资产名称)");
        std::map<std::string, size_t> col_idx;
        for (size_t i = 0; i < table.headers.size(); ++i) col_idx[table.headers[i]] = i;
        AppContext &ctx = app_context();
        std::vector<std::string> warnings;
        int inserted = 0, updated = 0, skipped = 0;
        std::map<std::string, std::optional<int64_t>> device_cache;
        bool failed = false;
        std::string fail_msg;
        for (size_t i = 0; i < table.rows.size(); ++i) {
            const auto &row = table.rows[i];
            auto code = tbl::clean_str(tbl::row_value(row, col_idx, detected, "asset_code"));
            auto name = tbl::clean_str(tbl::row_value(row, col_idx, detected, "name"));
            if (!code || !name) {
                ++skipped;
                warnings.push_back("Row " + std::to_string(i + 2) +
                                   ": missing asset_code or name — skipped");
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
                                           *device_code + "' not found — asset left unlinked");
                    device_id = did;
                } else {
                    device_id = cit->second;
                }
            }
            auto purchase_value =
                tbl::clean_number(tbl::row_value(row, col_idx, detected, "purchase_value"));
            auto category =
                tbl::clean_str(tbl::row_value(row, col_idx, detected, "category"));
            auto purchase_date =
                tbl::clean_date(tbl::row_value(row, col_idx, detected, "purchase_date"));
            int64_t dep_years =
                tbl::clean_int(tbl::row_value(row, col_idx, detected, "depreciation_years"))
                    .value_or(10);
            auto status =
                tbl::clean_str(tbl::row_value(row, col_idx, detected, "status"));
            std::string status_v = status.value_or("in_use");
            auto existing = ctx.db->query_one(
                "SELECT id FROM assets WHERE asset_code = ?", {*code});
            bool ok_exec = false;
            if (existing) {
                int64_t eid = sql::cell_int(*existing, 0).value_or(0);
                ok_exec = ctx.db->exec_params(
                    "UPDATE assets SET name=?, category=?, device_id=?, purchase_date=?, "
                    "purchase_value=?, depreciation_years=?, status=? WHERE id=?",
                    {*name, category,
                     device_id ? std::optional<std::string>(std::to_string(*device_id))
                               : std::nullopt,
                     purchase_date,
                     purchase_value
                         ? std::optional<std::string>(sql::fmt_double(*purchase_value))
                         : std::nullopt,
                     std::to_string(dep_years), status_v, std::to_string(eid)});
                ++updated;
            } else {
                ok_exec = ctx.db->exec_params(
                    "INSERT INTO assets (asset_code, device_id, name, category, "
                    "purchase_date, purchase_value, depreciation_years, current_value, "
                    "status, created_at) VALUES (?,?,?,?,?,?,?,?,?,?)",
                    {*code,
                     device_id ? std::optional<std::string>(std::to_string(*device_id))
                               : std::nullopt,
                     *name, category, purchase_date,
                     purchase_value
                         ? std::optional<std::string>(sql::fmt_double(*purchase_value))
                         : std::nullopt,
                     std::to_string(dep_years),
                     purchase_value
                         ? std::optional<std::string>(sql::fmt_double(*purchase_value))
                         : std::nullopt,
                     status_v, util::format_db(util::now_utc())});
                ++inserted;
            }
            if (!ok_exec) {
                failed = true;
                fail_msg = "Import failed while processing row " + std::to_string(i + 2) +
                           ": " + ctx.db->last_error();
                break;
            }
        }
        if (failed) {
            ctx.db->rollback();
            return error_response(400, fail_msg);
        }
        ctx.db->commit();
        auto result = tbl::import_result(upload.filename, static_cast<int>(table.rows.size()),
                                         detected, inserted, updated, skipped, warnings);
        return json_response(201, result);
    });
}

}  // namespace aims::http
