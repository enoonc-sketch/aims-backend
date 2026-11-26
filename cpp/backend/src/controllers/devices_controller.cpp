// DevicesController — see devices_controller.h.
#include "controllers/devices_controller.h"

#include <chrono>

#include "audit_api.h"
#include "comm_test.h"
#include "controllers/controller_common.h"
#include "controllers/validate.h"
#include "data_chain.h"
#include "sql_util.h"
#include "table_import.h"

namespace aims::http {
namespace {

// DeviceOut serialisation (DeviceBase fields, then id/created_at/updated_at/
// components, per app/schemas/device.py).
nlohmann::json component_json(const db::Row &c) {
    return {{"id", sql::cell_int(c, 0).value_or(0)},
            {"component_name", sql::cell_str(c, 1).value_or("")},
            {"unit", sql::cell_str(c, 2).value_or("")},
            {"is_major", sql::cell_bool(c, 3)},
            {"low_limit", sql::cell_json_number(c, 4)},
            {"high_limit", sql::cell_json_number(c, 5)},
            {"gateway_id", sql::cell_json_int(c, 6)},
            {"tag_address", sql::cell_str(c, 7) ? nlohmann::json(*sql::cell_str(c, 7))
                                                : nlohmann::json(nullptr)}};
}

nlohmann::json device_json(db::Db &db, const db::Row &d) {
    int64_t id = sql::cell_int(d, 0).value_or(0);
    nlohmann::json comps = nlohmann::json::array();
    for (const auto &c : db.query(
             "SELECT id, component_name, unit, is_major, low_limit, high_limit, gateway_id, "
             "tag_address FROM device_components WHERE device_id = ? ORDER BY id",
             {std::to_string(id)})) {
        comps.push_back(component_json(c));
    }
    auto iso_or_null = [](const std::optional<std::string> &s) {
        if (!s) return nlohmann::json(nullptr);
        return nlohmann::json(sql::iso_from_db(*s));
    };
    return {{"device_code", sql::cell_str(d, 1).value_or("")},
            {"name", sql::cell_str(d, 2).value_or("")},
            {"model_id", sql::cell_json_int(d, 3)},
            {"protocol", sql::cell_str(d, 4).value_or("")},
            {"location", sql::cell_str(d, 5) ? nlohmann::json(*sql::cell_str(d, 5))
                                             : nlohmann::json(nullptr)},
            {"status", sql::cell_str(d, 6).value_or("")},
            {"health_score", sql::cell_double(d, 7).value_or(0)},
            {"ip_address", sql::cell_str(d, 8) ? nlohmann::json(*sql::cell_str(d, 8))
                                               : nlohmann::json(nullptr)},
            {"installed_at", sql::cell_str(d, 9) ? nlohmann::json(*sql::cell_str(d, 9))
                                                 : nlohmann::json(nullptr)},
            {"id", id},
            {"created_at", iso_or_null(sql::cell_str(d, 10))},
            {"updated_at", iso_or_null(sql::cell_str(d, 11))},
            {"components", comps}};
}

constexpr const char *kDeviceCols =
    "id, device_code, name, model_id, protocol, location, status, health_score, ip_address, "
    "installed_at, created_at, updated_at";

std::optional<db::Row> load_device_row(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kDeviceCols + " FROM devices WHERE id = ?",
                        {std::to_string(id)});
}

drogon::HttpResponsePtr problems_response(const nlohmann::json &problems) {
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

// PATCH helper: outer nullopt = field absent; inner nullopt = explicit null
// (set NULL); inner value = new value.
bool patch_opt_string(const nlohmann::json &body, const std::string &field,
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

}  // namespace

void DevicesController::listDevices(const drogon::HttpRequestPtr &req,
                                    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    // Router-level _auth (app/api/v1/router.py): every business endpoint
    // requires a logged-in user, before any validation.
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "dev", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    bool ok = val::query_int(req, "skip", 0, 0, std::nullopt, skip, problems);
    ok = val::query_int(req, "limit", 100, 1, 500, limit, problems) && ok;
    if (!ok) return callback(problems_response(problems));

    AppContext &ctx = app_context();
    std::string q = req->getParameter("q");
    std::string status = req->getParameter("status");
    db::Params params;
    std::string sql = std::string("SELECT ") + kDeviceCols + " FROM devices";
    std::string where;
    if (!q.empty()) {
        where += " WHERE (device_code LIKE ? OR name LIKE ?)";
        params.push_back("%" + q + "%");
        params.push_back("%" + q + "%");
    }
    if (!status.empty()) {
        where += where.empty() ? " WHERE status = ?" : " AND status = ?";
        params.push_back(status);
    }
    sql += where + " LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(skip));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &d : ctx.db->query(sql, params)) out.push_back(device_json(*ctx.db, d));
    callback(json_response(200, out));
}

void DevicesController::getDevice(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                  const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "dev", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!val::path_int(device_id, "device_id", id, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto row = load_device_row(*ctx.db, id);
    if (!row) return callback(error_response(404, "Device not found"));
    callback(json_response(200, device_json(*ctx.db, *row)));
}

void DevicesController::createDevice(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        // Order (FastAPI): router _auth -> endpoint require_permission ->
        // body validation -> business logic.
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "device.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        drogon::HttpResponsePtr err2;
        auto body = parse_body(req, err2);
        if (!body) return err2;
        nlohmann::json problems = nlohmann::json::array();
        std::string device_code, name, protocol, status;
        std::optional<int64_t> model_id;
        std::optional<std::string> location, ip_address, installed_at;
        double health_score = 100;
        bool ok = val::req_string(*body, "device_code", device_code, problems);
        ok = val::req_string(*body, "name", name, problems) && ok;
        ok = val::opt_int(*body, "model_id", model_id, problems) && ok;
        ok = val::def_string(*body, "protocol", "Modbus TCP", protocol, problems) && ok;
        ok = val::optional_string(*body, "location", std::string::npos, location, problems) && ok;
        ok = val::def_string(*body, "status", "offline", status, problems) && ok;
        ok = val::def_double(*body, "health_score", 100, health_score, problems) && ok;
        ok = val::optional_string(*body, "ip_address", std::string::npos, ip_address, problems) && ok;
        ok = val::opt_date(*body, "installed_at", installed_at, problems) && ok;
        if (!ok) return problems_response(problems);

        if (ctx.db->query_scalar("SELECT id FROM devices WHERE device_code = ?", {device_code}))
            return error_response(409, "device_code already exists");
        db::Transaction tx(*ctx.db);
        if (!ctx.db->exec_params(
                "INSERT INTO devices (device_code, name, model_id, protocol, location, status, "
                "health_score, ip_address, installed_at) VALUES (?,?,?,?,?,?,?,?,?)",
                {device_code, name,
                 model_id ? std::to_string(*model_id) : std::optional<std::string>{}, protocol,
                 location, status, sql::fmt_double(health_score), ip_address, installed_at})) {
            if (ctx.db->last_error().find("UNIQUE") != std::string::npos)
                return error_response(409, "device_code already exists");
            return error_response(500, "Internal Server Error");
        }
        int64_t id = ctx.db->last_insert_rowid();
        auto row = load_device_row(*ctx.db, id);
        if (!row || !tx.commit()) return error_response(500, "Internal Server Error");
        return json_response(201, device_json(*ctx.db, *row));
    });
}

void DevicesController::updateDevice(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "device.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!val::path_int(device_id, "device_id", id, problems))
            return problems_response(problems);
        drogon::HttpResponsePtr err2;
        auto body = parse_body(req, err2);
        if (!body) return err2;
        // DeviceUpdate: only known fields, only when present (exclude_unset).
        // Explicit null sets NULL (NOT NULL columns then fail at the DB).
        std::optional<std::optional<std::string>> name, protocol, location, status, ip_address;
        std::optional<std::optional<double>> health_score;
        bool ok = true;
        ok = patch_opt_string(*body, "name", name, problems) && ok;
        ok = patch_opt_string(*body, "protocol", protocol, problems) && ok;
        ok = patch_opt_string(*body, "location", location, problems) && ok;
        ok = patch_opt_string(*body, "status", status, problems) && ok;
        ok = patch_opt_string(*body, "ip_address", ip_address, problems) && ok;
        if (body->contains("health_score")) {
            if ((*body)["health_score"].is_null()) {
                health_score = std::optional<double>{};
            } else {
                double v = 0;
                if (!val::req_double(*body, "health_score", v, problems)) ok = false;
                else health_score = v;
            }
        }
        if (!ok) return problems_response(problems);

        auto row = load_device_row(*ctx.db, id);
        if (!row) return error_response(404, "Device not found");
        db::Transaction tx(*ctx.db);
        std::string set;
        db::Params params;
        auto add_set = [&](const std::string &col, const std::optional<std::string> &v) {
            if (!set.empty()) set += ", ";
            set += col + "=?";
            params.push_back(v);
        };
        if (name) add_set("name", *name);
        if (protocol) add_set("protocol", *protocol);
        if (location) add_set("location", *location);
        if (status) add_set("status", *status);
        if (health_score)
            add_set("health_score",
                    *health_score ? sql::fmt_double(**health_score) : std::optional<std::string>{});
        if (ip_address) add_set("ip_address", *ip_address);
        if (!set.empty()) {
            params.push_back(std::to_string(id));
            if (!ctx.db->exec_params("UPDATE devices SET " + set + " WHERE id = ?", params))
                return error_response(500, "Internal Server Error");
        }
        auto updated = load_device_row(*ctx.db, id);
        if (!updated || !tx.commit()) return error_response(500, "Internal Server Error");
        return json_response(200, device_json(*ctx.db, *updated));
    });
}

void DevicesController::deleteDevice(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "device.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!val::path_int(device_id, "device_id", id, problems))
            return problems_response(problems);
        auto row = load_device_row(*ctx.db, id);
        if (!row) return error_response(404, "Device not found");
        db::Transaction tx(*ctx.db);
        if (!ctx.db->exec_params("DELETE FROM devices WHERE id = ?", {std::to_string(id)})) {
            if (ctx.db->last_error().find("FOREIGN KEY") != std::string::npos)
                return error_response(
                    409, "该设备已被其它业务数据引用（资产台账、工单、测点或报警等），不能直接删除。"
                         "请先解除关联，或在资产管理里把资产改挂到其它设备后再删除。");
            return error_response(500, "Internal Server Error");
        }
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        return no_content_response();
    });
}

void DevicesController::listComponents(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr auth_err;
    if (!require_page(req, "dev", auth_err)) return callback(auth_err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!val::path_int(device_id, "device_id", id, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    if (!load_device_row(*ctx.db, id)) return callback(error_response(404, "Device not found"));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &c : ctx.db->query(
             "SELECT c.id, c.component_name, c.unit, c.is_major, c.low_limit, c.high_limit, "
             "c.gateway_id, c.tag_address, g.gateway_code FROM device_components c "
             "LEFT JOIN gateways g ON g.id = c.gateway_id WHERE c.device_id = ?",
             {std::to_string(id)})) {
        nlohmann::json item = component_json(c);
        item["gateway_code"] =
            sql::cell_str(c, 8) ? nlohmann::json(*sql::cell_str(c, 8)) : nlohmann::json(nullptr);
        out.push_back(item);
    }
    callback(json_response(200, out));
}

void DevicesController::configureComponent(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "device.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!val::path_int(device_id, "device_id", id, problems))
            return problems_response(problems);
        drogon::HttpResponsePtr err2;
        auto body = parse_body(req, err2);
        if (!body) return err2;
        std::string component_name;
        std::optional<std::string> unit, gateway_code, tag_address;
        std::optional<double> low_limit, high_limit;
        bool is_major = true;
        bool ok = val::req_string(*body, "component_name", component_name, problems);
        ok = val::optional_string(*body, "unit", std::string::npos, unit, problems) && ok;
        ok = val::opt_double(*body, "low_limit", low_limit, problems) && ok;
        ok = val::opt_double(*body, "high_limit", high_limit, problems) && ok;
        ok = val::optional_string(*body, "gateway_code", std::string::npos, gateway_code,
                                  problems) && ok;
        ok = val::optional_string(*body, "tag_address", std::string::npos, tag_address,
                                  problems) && ok;
        ok = val::def_bool(*body, "is_major", true, is_major, problems) && ok;
        if (!ok) return problems_response(problems);

        auto device = chain::load_device(*ctx.db, id);
        if (!device) return error_response(404, "Device not found");
        std::optional<int64_t> gateway_id;
        std::optional<std::string> gateway_code_out;
        if (gateway_code && !gateway_code->empty()) {
            auto gw = ctx.db->query_one(
                "SELECT id, gateway_code FROM gateways WHERE gateway_code = ?", {*gateway_code});
            if (!gw)
                return error_response(404, "Gateway " + *gateway_code + " not found");
            gateway_id = sql::cell_int(*gw, 0);
            gateway_code_out = sql::cell_str(*gw, 1);
        }
        std::optional<std::string> address;
        if (tag_address) {
            std::string t = sql::trim_ascii(*tag_address);
            if (!t.empty()) address = t;
        }
        if (address && gateway_id) {
            auto clash = ctx.db->query_one(
                "SELECT device_id, component_name FROM device_components "
                "WHERE gateway_id = ? AND tag_address = ? "
                "AND NOT (device_id = ? AND component_name = ?)",
                {std::to_string(*gateway_id), *address, std::to_string(id), component_name});
            if (clash) {
                return error_response(
                    409, "网关 " + gateway_code_out.value_or("") + " 下地址 " + *address +
                             " 已被 TAG " + sql::cell_str(*clash, 1).value_or("") + "(设备 " +
                             std::to_string(sql::cell_int(*clash, 0).value_or(0)) + ") 使用");
            }
        }
        db::Transaction tx(*ctx.db);
        chain::TagRow tag;
        try {
            tag = chain::get_or_create_tag(*ctx.db, *device, component_name, gateway_id);
        } catch (const std::exception &) {
            return error_response(500, "Internal Server Error");
        }
        // Explicit configuration overwrites the tag's values.
        if (unit) tag.unit = *unit;
        if (low_limit) tag.low_limit = low_limit;
        if (high_limit) tag.high_limit = high_limit;
        if (address) tag.tag_address = address;
        if (gateway_id) tag.gateway_id = gateway_id;
        tag.is_major = is_major;
        if (!ctx.db->exec_params(
                "UPDATE device_components SET unit=?, low_limit=?, high_limit=?, gateway_id=?, "
                "tag_address=?, is_major=? WHERE id=?",
                {tag.unit,
                 tag.low_limit ? sql::fmt_double(*tag.low_limit) : std::optional<std::string>{},
                 tag.high_limit ? sql::fmt_double(*tag.high_limit) : std::optional<std::string>{},
                 tag.gateway_id ? std::to_string(*tag.gateway_id) : std::optional<std::string>{},
                 tag.tag_address, tag.is_major ? "1" : "0", std::to_string(tag.id)}))
            return error_response(500, "Internal Server Error");
        if (gateway_id) chain::link_gateway(*ctx.db, id, *gateway_id);
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        if (tag.gateway_id && !gateway_code_out) {
            auto gw = ctx.db->query_one("SELECT gateway_code FROM gateways WHERE id = ?",
                                        {std::to_string(*tag.gateway_id)});
            if (gw) gateway_code_out = sql::cell_str(*gw, 0);
        }
        nlohmann::json out = {{"id", tag.id},
                              {"component_name", tag.component_name},
                              {"unit", tag.unit},
                              {"is_major", tag.is_major},
                              {"low_limit", tag.low_limit ? nlohmann::json(*tag.low_limit)
                                                         : nlohmann::json(nullptr)},
                              {"high_limit", tag.high_limit ? nlohmann::json(*tag.high_limit)
                                                           : nlohmann::json(nullptr)},
                              {"gateway_id", tag.gateway_id ? nlohmann::json(*tag.gateway_id)
                                                           : nlohmann::json(nullptr)},
                              {"gateway_code", gateway_code_out
                                                  ? nlohmann::json(*gateway_code_out)
                                                  : nlohmann::json(nullptr)},
                              {"tag_address", tag.tag_address
                                                 ? nlohmann::json(*tag.tag_address)
                                                 : nlohmann::json(nullptr)}};
        return json_response(201, out);
    });
}

void DevicesController::testConnection(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "device.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!val::path_int(device_id, "device_id", id, problems))
            return problems_response(problems);
        int64_t port_raw = 0;
        bool has_port = !req->getParameter("port").empty();
        if (has_port) {
            if (!val::query_int(req, "port", std::nullopt, std::nullopt, std::nullopt, port_raw,
                                problems))
                return problems_response(problems);
        }
        double timeout = 3.0;
        if (!val::query_double(req, "timeout", 3.0, 0.5, 15.0, timeout, problems))
            return problems_response(problems);

        auto device = chain::load_device(*ctx.db, id);
        if (!device) return error_response(404, "Device not found");
        auto row = ctx.db->query_one("SELECT ip_address, protocol FROM devices WHERE id = ?",
                                     {std::to_string(id)});
        std::string ip = row ? sql::cell_str(*row, 0).value_or("") : "";
        std::string protocol = row ? sql::cell_str(*row, 1).value_or("Modbus TCP") : "Modbus TCP";
        if (ip.empty())
            return error_response(400, "Device has no ip_address configured");
        // Blocking socket probe (Python runs it in a threadpool; Drogon's
        // multi-threaded loop absorbs the bounded 3s wait the same way).
        comm::Outcome outcome = comm::run_test(
            ip, has_port ? std::optional<int>(static_cast<int>(port_raw)) : std::nullopt,
            protocol, timeout);
        db::Transaction tx(*ctx.db);
        ctx.db->exec_params("UPDATE devices SET status=? WHERE id=?",
                            {outcome.success ? "online" : "fault", std::to_string(id)});
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        nlohmann::json out = {{"success", outcome.success},
                              {"latency_ms", outcome.latency_ms
                                                ? nlohmann::json(*outcome.latency_ms)
                                                : nlohmann::json(nullptr)},
                              {"message", outcome.message},
                              {"detail", outcome.detail ? nlohmann::json(*outcome.detail)
                                                       : nlohmann::json(nullptr)}};
        return json_response(200, out);
    });
}

// --- file imports (stage 4; mirrors devices.py _IMPORT_SPEC / _TAG_IMPORT_SPEC) ---

void DevicesController::downloadDevicesImportTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "dev", err)) return callback(err);
    std::string xlsx = tbl::build_xlsx_template(
        {"设备编号", "设备名称", "型号", "通讯协议", "位置", "IP地址", "状态", "安装日期",
         "网关编号"},
        {{"DEV-001", "色谱仪示例", "GC-2000", "Modbus TCP", "车间一", "192.168.1.10",
          "online", "2024-01-01", "GW-001"}});
    callback(binary_response(
        200, xlsx,
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        template_disposition("设备导入模板.xlsx")));
}

void DevicesController::importDevices(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "device.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        tbl::UploadedFile upload;
        if (!tbl::get_upload_file(req, "file", upload, err)) return err;
        tbl::TableData table;
        std::string terr;
        if (!tbl::read_table(upload.raw, upload.filename, table, terr))
            return error_response(400, terr);
        if (table.rows.empty())
            return error_response(400, "File has no data rows");
        tbl::ImportSpec spec = {
            {"device_code",
             {"device_code", "code", "设备编号", "编号", "设备代码"}},
            {"name", {"device_name", "name", "设备名称", "名称"}},
            {"model_name", {"model", "model_name", "型号", "设备型号"}},
            {"protocol", {"protocol", "通讯协议", "协议"}},
            {"location", {"location", "位置", "安装位置"}},
            {"ip_address", {"ip_address", "ip", "ip地址"}},
            {"status", {"status", "状态"}},
            {"installed_at",
             {"installed_at", "install_date", "安装日期", "投用日期"}},
            {"gateway_code", {"gateway_code", "网关编号", "网关"}},
        };
        auto detected = tbl::detect_columns(table.headers, spec);
        if (!detected.count("device_code") || !detected.count("name"))
            return error_response(
                400,
                "Could not detect required columns device_code/name (设备编号/设备名称)");
        std::map<std::string, size_t> col_idx;
        for (size_t i = 0; i < table.headers.size(); ++i) col_idx[table.headers[i]] = i;
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        std::vector<std::string> warnings;
        int64_t inserted = 0, updated = 0, skipped = 0;
        std::map<std::string, std::optional<int64_t>> model_cache;
        size_t current_row = 0;
        try {
            for (size_t i = 0; i < table.rows.size(); ++i) {
                current_row = i + 2;
                const auto &row = table.rows[i];
                auto cell = [&](const std::string &field) {
                    return tbl::row_value(row, col_idx, detected, field);
                };
                auto code = tbl::clean_str(cell("device_code"));
                auto name = tbl::clean_str(cell("name"));
                if (!code || !name) {
                    ++skipped;
                    warnings.push_back("Row " + std::to_string(i + 2) +
                                       ": missing device_code or name — skipped");
                    continue;
                }
                auto model_name = tbl::clean_str(cell("model_name"));
                std::optional<int64_t> model_id;
                if (model_name) {
                    std::string key = sql::lower_ascii(*model_name);
                    auto it = model_cache.find(key);
                    if (it != model_cache.end()) {
                        model_id = it->second;
                    } else {
                        auto mrow = db.query_one(
                            "SELECT id FROM device_models WHERE model_name = ?",
                            {*model_name});
                        if (mrow) {
                            model_id = sql::cell_int(*mrow, 0);
                        } else {
                            db.exec_params("INSERT INTO device_models (model_name) VALUES (?)",
                                           {*model_name});
                            model_id = db.last_insert_rowid();
                        }
                        model_cache[key] = model_id;
                    }
                }
                auto protocol = tbl::clean_str(cell("protocol")).value_or("Modbus TCP");
                auto location = tbl::clean_str(cell("location"));
                auto ip_address = tbl::clean_str(cell("ip_address"));
                auto status = tbl::clean_str(cell("status")).value_or("offline");
                auto installed_at = tbl::clean_date(cell("installed_at"));
                auto existing = db.query_one(
                    "SELECT id FROM devices WHERE device_code = ?", {*code});
                int64_t device_id = 0;
                if (existing) {
                    device_id = sql::cell_int(*existing, 0).value_or(0);
                    std::vector<std::pair<std::string, std::optional<std::string>>> sets;
                    sets.emplace_back("name", name);
                    if (model_id) sets.emplace_back("model_id", std::to_string(*model_id));
                    sets.emplace_back("protocol", protocol);
                    if (location) sets.emplace_back("location", location);
                    if (ip_address) sets.emplace_back("ip_address", ip_address);
                    sets.emplace_back("status", status);
                    if (installed_at) sets.emplace_back("installed_at", installed_at);
                    std::string sql = "UPDATE devices SET ";
                    db::Params params;
                    for (size_t s = 0; s < sets.size(); ++s) {
                        if (s) sql += ", ";
                        sql += sets[s].first + " = ?";
                        params.push_back(sets[s].second);
                    }
                    sql += " WHERE id = ?";
                    params.push_back(std::to_string(device_id));
                    if (!db.exec_params(sql, params))
                        throw std::runtime_error(db.last_error());
                    ++updated;
                } else {
                    db::Params params{*code, *name};
                    params.push_back(model_id ? std::optional<std::string>(
                                                    std::to_string(*model_id))
                                              : std::nullopt);
                    params.push_back(protocol);
                    params.push_back(location);
                    params.push_back(status);
                    params.push_back(std::string("100"));
                    params.push_back(ip_address);
                    params.push_back(installed_at);
                    if (!db.exec_params(
                            "INSERT INTO devices (device_code, name, model_id, protocol, "
                            "location, status, health_score, ip_address, installed_at) "
                            "VALUES (?,?,?,?,?,?,?,?,?)",
                            params))
                        throw std::runtime_error(db.last_error());
                    device_id = db.last_insert_rowid();
                    ++inserted;
                }
                auto gateway_code = tbl::clean_str(cell("gateway_code"));
                if (gateway_code) {
                    auto grow = db.query_one(
                        "SELECT id FROM gateways WHERE gateway_code = ?", {*gateway_code});
                    if (!grow) {
                        warnings.push_back("Row " + std::to_string(i + 2) +
                                           ": gateway_code '" + *gateway_code +
                                           "' not found — device left unlinked");
                    } else {
                        chain::link_gateway(db, device_id,
                                            sql::cell_int(*grow, 0).value_or(0));
                    }
                }
            }
        } catch (const std::exception &e) {
            db.rollback();
            return error_response(400, std::string("Import failed while processing row ") +
                                       std::to_string(current_row) + ": " + e.what());
        }
        db.commit();
        return json_response(
            201, tbl::import_result(upload.filename, (int64_t)table.rows.size(), detected,
                                    inserted, updated, skipped, warnings));
    });
}

void DevicesController::downloadTagsImportTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "dev", err)) return callback(err);
    std::string xlsx = tbl::build_xlsx_template(
        {"设备编号", "位号", "网关编号", "单位", "下限", "上限", "地址"},
        {{"DEV-001", "Methane", "GW-001", "%", "0", "100", "40001"}});
    callback(binary_response(
        200, xlsx,
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        template_disposition("TAG导入模板.xlsx")));
}

void DevicesController::importTags(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "tag.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        tbl::UploadedFile upload;
        if (!tbl::get_upload_file(req, "file", upload, err)) return err;
        tbl::TableData table;
        std::string terr;
        if (!tbl::read_table(upload.raw, upload.filename, table, terr))
            return error_response(400, terr);
        if (table.rows.empty())
            return error_response(400, "File has no data rows");
        tbl::ImportSpec spec = {
            {"device_code", {"device_code", "设备编号", "设备"}},
            {"component_name",
             {"tag_name", "component_name", "component", "tag", "组分", "标签", "参数",
              "位号"}},
            {"gateway_code", {"gateway_code", "网关编号", "网关"}},
            {"unit", {"unit", "单位"}},
            {"low_limit", {"low_limit", "下限", "低限"}},
            {"high_limit", {"high_limit", "上限", "高限"}},
            {"tag_address", {"tag_address", "address", "register", "地址", "寄存器"}},
        };
        auto detected = tbl::detect_columns(table.headers, spec);
        if (!detected.count("device_code") || !detected.count("component_name"))
            return error_response(
                400,
                "Could not detect required columns device_code/tag_name (设备编号/位号)");
        std::map<std::string, size_t> col_idx;
        for (size_t i = 0; i < table.headers.size(); ++i) col_idx[table.headers[i]] = i;
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        std::vector<std::string> warnings;
        int64_t inserted = 0, updated = 0, skipped = 0;
        std::map<std::string, std::optional<int64_t>> device_cache;
        std::map<std::string, std::optional<int64_t>> gateway_cache;
        size_t current_row = 0;
        try {
            for (size_t i = 0; i < table.rows.size(); ++i) {
                current_row = i + 2;
                const auto &row = table.rows[i];
                auto cell = [&](const std::string &field) {
                    return tbl::row_value(row, col_idx, detected, field);
                };
                auto code = tbl::clean_str(cell("device_code"));
                auto component = tbl::clean_str(cell("component_name"));
                if (!code || !component) {
                    ++skipped;
                    warnings.push_back("Row " + std::to_string(i + 2) +
                                       ": missing device_code or tag_name — skipped");
                    continue;
                }
                int64_t device_id = 0;
                auto dit = device_cache.find(*code);
                if (dit != device_cache.end()) {
                    if (!dit->second) {
                        ++skipped;
                        warnings.push_back("Row " + std::to_string(i + 2) +
                                           ": device_code '" + *code +
                                           "' not found — skipped (import devices first)");
                        continue;
                    }
                    device_id = *dit->second;
                } else {
                    auto drow = db.query_one(
                        "SELECT id FROM devices WHERE device_code = ?", {*code});
                    if (!drow) {
                        device_cache[*code] = std::nullopt;
                        ++skipped;
                        warnings.push_back("Row " + std::to_string(i + 2) +
                                           ": device_code '" + *code +
                                           "' not found — skipped (import devices first)");
                        continue;
                    }
                    device_id = sql::cell_int(*drow, 0).value_or(0);
                    device_cache[*code] = device_id;
                }
                std::optional<int64_t> gateway_id;
                auto gateway_code = tbl::clean_str(cell("gateway_code"));
                if (gateway_code) {
                    auto git = gateway_cache.find(*gateway_code);
                    if (git != gateway_cache.end()) {
                        gateway_id = git->second;
                        if (!gateway_id)
                            warnings.push_back("Row " + std::to_string(i + 2) +
                                               ": gateway_code '" + *gateway_code +
                                               "' not found — tag left unlinked to comms");
                    } else {
                        auto grow = db.query_one(
                            "SELECT id FROM gateways WHERE gateway_code = ?", {*gateway_code});
                        if (!grow) {
                            gateway_cache[*gateway_code] = std::nullopt;
                            warnings.push_back("Row " + std::to_string(i + 2) +
                                               ": gateway_code '" + *gateway_code +
                                               "' not found — tag left unlinked to comms");
                        } else {
                            gateway_id = sql::cell_int(*grow, 0);
                            gateway_cache[*gateway_code] = gateway_id;
                        }
                    }
                }
                auto was_existing = db.query_one(
                    "SELECT id FROM device_components WHERE device_id = ? AND "
                    "component_name = ?",
                    {std::to_string(device_id), *component});
                auto device = chain::load_device(db, device_id);
                if (!device)
                    throw std::runtime_error("Device vanished during import");
                chain::get_or_create_tag(db, *device, *component, gateway_id,
                                         tbl::clean_str(cell("unit")),
                                         tbl::clean_number(cell("low_limit")),
                                         tbl::clean_number(cell("high_limit")),
                                         tbl::clean_str(cell("tag_address")));
                if (was_existing) ++updated;
                else ++inserted;
            }
        } catch (const std::exception &e) {
            db.rollback();
            return error_response(400, std::string("Import failed while processing row ") +
                                       std::to_string(current_row) + ": " + e.what());
        }
        db.commit();
        return json_response(
            201, tbl::import_result(upload.filename, (int64_t)table.rows.size(), detected,
                                    inserted, updated, skipped, warnings));
    });
}

}  // namespace aims::http
