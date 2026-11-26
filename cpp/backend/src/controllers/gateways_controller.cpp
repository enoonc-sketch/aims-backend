// GatewaysController — see gateways_controller.h.
#include "controllers/gateways_controller.h"

#include "audit.h"
#include "comm_test.h"
#include "controllers/stage4_common.h"

namespace aims::http {
namespace {

constexpr const char *kGwCols =
    "id, gateway_code, name, ip_address, port, protocol, ingest_secret_hash, status, "
    "last_heartbeat, created_at";

nlohmann::json gw_json(const db::Row &g, bool include_key = false,
                       const std::string &key = "") {
    nlohmann::json out;
    out["id"] = sql::cell_int(g, 0).value_or(0);
    out["gateway_code"] = sql::cell_str(g, 1).value_or("");
    out["name"] = sql::cell_str(g, 2).value_or("");
    out["ip_address"] = j_str(sql::cell_str(g, 3));
    out["port"] = sql::cell_json_int(g, 4);
    out["protocol"] = sql::cell_str(g, 5).value_or("MQTT");
    out["status"] = sql::cell_str(g, 7).value_or("offline");
    out["last_heartbeat"] = j_iso(sql::cell_str(g, 8));
    out["created_at"] = j_iso(sql::cell_str(g, 9));
    if (include_key) out["ingest_key"] = key;
    return out;
}

std::optional<db::Row> load_gw(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kGwCols + " FROM gateways WHERE id = ?",
                        {std::to_string(id)});
}

}  // namespace

void GatewaysController::listGateways(const drogon::HttpRequestPtr &req,
                                      std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "dev", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    std::string q = req->getParameter("q");
    std::string status = req->getParameter("status");
    AppContext &ctx = app_context();
    std::string sql = std::string("SELECT ") + kGwCols + " FROM gateways";
    db::Params params;
    std::vector<std::string> conds;
    if (!q.empty()) {
        conds.push_back("(gateway_code LIKE ? OR name LIKE ?)");
        params.push_back("%" + q + "%");
        params.push_back("%" + q + "%");
    }
    if (!status.empty()) {
        conds.push_back("status = ?");
        params.push_back(status);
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
    for (const auto &g : ctx.db->query(sql, params)) out.push_back(gw_json(g));
    callback(json_response(200, out));
}

void GatewaysController::getGateway(const drogon::HttpRequestPtr &req,
                                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                    const std::string &gateway_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "dev", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(gateway_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto gw = load_gw(*ctx.db, id);
    if (!gw) return callback(error_response(404, "Gateway not found"));
    callback(json_response(200, gw_json(*gw)));
}

void GatewaysController::createGateway(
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
        nlohmann::json problems = nlohmann::json::array();
        std::string gateway_code, name, protocol = "MQTT", status = "offline";
        std::optional<std::string> ip_address;
        std::optional<int64_t> port;
        bool ok = val::req_string(*body, "gateway_code", gateway_code, problems);
        ok = val::req_string(*body, "name", name, problems) && ok;
        ok = val::opt_string(*body, "ip_address", std::string::npos, ip_address, problems) &&
             ok;
        ok = val::opt_int(*body, "port", port, problems) && ok;
        ok = val::def_string(*body, "protocol", "MQTT", protocol, problems) && ok;
        ok = val::def_string(*body, "status", "offline", status, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        if (count_where(*ctx.db, "SELECT COUNT(*) FROM gateways WHERE gateway_code = ?",
                        {gateway_code}) > 0)
            return error_response(409, "gateway_code already exists");
        std::string key = random_hex_token();
        ctx.db->exec_params(
            "INSERT INTO gateways (gateway_code, name, ip_address, port, protocol, "
            "ingest_secret_hash, status, created_at) VALUES (?,?,?,?,?,?,?,?)",
            {gateway_code, name, ip_address,
             port ? std::optional<std::string>(std::to_string(*port)) : std::nullopt,
             protocol, sha256_hex(key), status, util::format_db(util::now_utc())});
        ctx.db->commit();
        auto gw = load_gw(*ctx.db, ctx.db->last_insert_rowid());
        if (!gw) return error_response(500, "Failed to create gateway");
        return json_response(201, gw_json(*gw, true, key));
    });
}

void GatewaysController::rotateIngestKey(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &gateway_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(gateway_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        auto gw = load_gw(*ctx.db, id);
        if (!gw) return error_response(404, "Gateway not found");
        std::string key = random_hex_token();
        ctx.db->exec_params("UPDATE gateways SET ingest_secret_hash = ? WHERE id = ?",
                            {sha256_hex(key), std::to_string(id)});
        nlohmann::json detail;
        detail["gateway_id"] = id;
        audit::record(*ctx.db, authed->user.id, "GATEWAY_KEY_ROTATED", "gateways",
                      sql::cell_str(*gw, 1).value_or(""), detail.dump(), client_ip(req));
        ctx.db->commit();
        nlohmann::json out;
        out["gateway_id"] = id;
        out["gateway_code"] = sql::cell_str(*gw, 1).value_or("");
        out["ingest_key"] = key;
        return json_response(200, out);
    });
}

void GatewaysController::updateGateway(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &gateway_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(gateway_id, id, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::optional<std::optional<std::string>> name, ip_address, protocol, status;
        std::optional<std::optional<int64_t>> port;
        bool ok = patch_opt_string(*body, "name", name, problems);
        ok = patch_opt_string(*body, "ip_address", ip_address, problems) && ok;
        ok = patch_opt_int(*body, "port", port, problems) && ok;
        ok = patch_opt_string(*body, "protocol", protocol, problems) && ok;
        ok = patch_opt_string(*body, "status", status, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto gw = load_gw(*ctx.db, id);
        if (!gw) return error_response(404, "Gateway not found");
        std::vector<std::pair<std::string, std::optional<std::string>>> sets;
        if (name) sets.emplace_back("name", *name);
        if (ip_address) sets.emplace_back("ip_address", *ip_address);
        if (port)
            sets.emplace_back("port", *port ? std::optional<std::string>(std::to_string(**port))
                                            : std::nullopt);
        if (protocol) sets.emplace_back("protocol", *protocol);
        if (status) sets.emplace_back("status", *status);
        if (!sets.empty()) {
            std::string sql = "UPDATE gateways SET ";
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
        gw = load_gw(*ctx.db, id);
        return json_response(200, gw_json(*gw));
    });
}

void GatewaysController::deleteGateway(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &gateway_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(gateway_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        if (!load_gw(*ctx.db, id)) return error_response(404, "Gateway not found");
        if (!ctx.db->exec_params("DELETE FROM gateways WHERE id = ?",
                                 {std::to_string(id)})) {
            ctx.db->rollback();
            return error_response(
                409,
                "该网关已被设备或测点引用，不能直接删除。请先在设备管理里把相关设备的"
                "通讯配置改到其它网关后再删除。");
        }
        ctx.db->commit();
        return no_content_response();
    });
}

void GatewaysController::testConnection(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &gateway_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(gateway_id, id, problems)) return problems_response(problems);
        double timeout = 3.0;
        bool ok = val::query_double(req, "timeout", 3.0, 0.5, 15.0, timeout, problems);
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto gw = load_gw(*ctx.db, id);
        if (!gw) return error_response(404, "Gateway not found");
        auto ip = sql::cell_str(*gw, 3);
        if (!ip || ip->empty())
            return error_response(400, "Gateway has no ip_address configured");
        auto port = sql::cell_int(*gw, 4);
        std::string protocol = sql::cell_str(*gw, 5).value_or("");
        auto outcome = comm::run_test(
            *ip, port ? std::optional<int>(static_cast<int>(*port)) : std::nullopt, protocol,
            timeout);
        std::string status = outcome.success ? "online" : "fault";
        if (outcome.success) {
            ctx.db->exec_params(
                "UPDATE gateways SET status=?, last_heartbeat=? WHERE id=?",
                {status, util::format_db(util::now_utc()), std::to_string(id)});
        } else {
            ctx.db->exec_params("UPDATE gateways SET status=? WHERE id=?",
                                {status, std::to_string(id)});
        }
        ctx.db->commit();
        nlohmann::json out;
        out["success"] = outcome.success;
        out["latency_ms"] =
            outcome.latency_ms ? nlohmann::json(*outcome.latency_ms) : nlohmann::json(nullptr);
        out["message"] = outcome.message;
        out["detail"] =
            outcome.detail ? nlohmann::json(*outcome.detail) : nlohmann::json(nullptr);
        return json_response(200, out);
    });
}

void GatewaysController::downloadImportTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "dev", err)) return callback(err);
    std::string xlsx = tbl::build_xlsx_template(
        {"网关编号", "网关名称", "IP地址", "端口", "协议", "状态"},
        {{"GW-001", "车间网关1", "192.168.1.1", "502", "MQTT", "online"}});
    callback(binary_response(
        200, xlsx,
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        template_disposition("网关导入模板.xlsx")));
}

void GatewaysController::importGateways(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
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
            {"gateway_code", {"gateway_code", "code", "网关编号", "编号", "网关代码"}},
            {"name", {"gateway_name", "name", "网关名称", "名称"}},
            {"ip_address", {"ip_address", "ip", "ip地址"}},
            {"port", {"port", "端口"}},
            {"protocol", {"protocol", "通讯协议", "协议"}},
            {"status", {"status", "状态"}},
        };
        auto detected = tbl::detect_columns(table.headers, spec);
        if (!detected.count("gateway_code") || !detected.count("name"))
            return error_response(
                400, "Could not detect required columns gateway_code/name (网关编号/网关名称)");
        std::map<std::string, size_t> col_idx;
        for (size_t i = 0; i < table.headers.size(); ++i) col_idx[table.headers[i]] = i;
        AppContext &ctx = app_context();
        std::vector<std::string> warnings;
        int inserted = 0, updated = 0, skipped = 0;
        for (size_t i = 0; i < table.rows.size(); ++i) {
            const auto &row = table.rows[i];
            auto code = tbl::clean_str(tbl::row_value(row, col_idx, detected, "gateway_code"));
            auto name = tbl::clean_str(tbl::row_value(row, col_idx, detected, "name"));
            if (!code || !name) {
                ++skipped;
                warnings.push_back("Row " + std::to_string(i + 2) +
                                   ": missing gateway_code or name — skipped");
                continue;
            }
            auto ip = tbl::clean_str(tbl::row_value(row, col_idx, detected, "ip_address"));
            auto port = tbl::clean_int(tbl::row_value(row, col_idx, detected, "port"));
            std::string protocol =
                tbl::clean_str(tbl::row_value(row, col_idx, detected, "protocol"))
                    .value_or("MQTT");
            std::string status =
                tbl::clean_str(tbl::row_value(row, col_idx, detected, "status"))
                    .value_or("offline");
            auto existing = ctx.db->query_one(
                "SELECT id FROM gateways WHERE gateway_code = ?", {*code});
            if (existing) {
                int64_t eid = sql::cell_int(*existing, 0).value_or(0);
                ctx.db->exec_params(
                    "UPDATE gateways SET name=?, ip_address=?, port=?, protocol=?, status=? "
                    "WHERE id=?",
                    {*name, ip,
                     port ? std::optional<std::string>(std::to_string(*port)) : std::nullopt,
                     protocol, status, std::to_string(eid)});
                ++updated;
            } else {
                ctx.db->exec_params(
                    "INSERT INTO gateways (gateway_code, name, ip_address, port, protocol, "
                    "status, created_at) VALUES (?,?,?,?,?,?,?)",
                    {*code, *name, ip,
                     port ? std::optional<std::string>(std::to_string(*port)) : std::nullopt,
                     protocol, status, util::format_db(util::now_utc())});
                ++inserted;
            }
        }
        ctx.db->commit();
        auto result = tbl::import_result(upload.filename, static_cast<int>(table.rows.size()),
                                         detected, inserted, updated, skipped, warnings);
        return json_response(201, result);
    });
}

}  // namespace aims::http
