// MaintenanceController — see maintenance_controller.h.
#include "controllers/maintenance_controller.h"

#include <regex>
#include <set>

#include "controllers/stage4_common.h"
#include "diagnosis.h"
#include "pdf_text.h"
#include "repair_feedback.h"

namespace aims::http {
namespace {

constexpr const char *kWoCols =
    "id, device_id, alarm_id, title, order_type, priority, status, assigned_to, "
    "created_by, due_date, closed_at, created_at, description, diagnosis_id, sop_id";

nlohmann::json wo_json(const db::Row &w) {
    nlohmann::json out;
    out["id"] = sql::cell_int(w, 0).value_or(0);
    out["device_id"] = sql::cell_json_int(w, 1);
    out["alarm_id"] = sql::cell_json_int(w, 2);
    out["title"] = sql::cell_str(w, 3).value_or("");
    out["order_type"] = sql::cell_str(w, 4).value_or("repair");
    out["priority"] = sql::cell_str(w, 5).value_or("medium");
    out["status"] = sql::cell_str(w, 6).value_or("open");
    out["assigned_to"] = sql::cell_json_int(w, 7);
    out["created_by"] = sql::cell_json_int(w, 8);
    out["due_date"] = j_str(sql::cell_str(w, 9));
    out["closed_at"] = j_iso(sql::cell_str(w, 10));
    out["created_at"] = j_iso(sql::cell_str(w, 11));
    out["description"] = j_str(sql::cell_str(w, 12));
    out["diagnosis_id"] = sql::cell_json_int(w, 13);
    out["sop_id"] = sql::cell_json_int(w, 14);
    return out;
}

std::optional<db::Row> load_wo(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kWoCols + " FROM work_orders WHERE id = ?",
                        {std::to_string(id)});
}

constexpr const char *kRecordCols =
    "id, work_order_id, device_id, action_taken, parts_used, cost, performed_by, "
    "performed_at, outcome, root_cause";

nlohmann::json record_json(const db::Row &r) {
    nlohmann::json out;
    out["id"] = sql::cell_int(r, 0).value_or(0);
    out["work_order_id"] = sql::cell_json_int(r, 1);
    out["device_id"] = sql::cell_json_int(r, 2);
    out["action_taken"] = j_str(sql::cell_str(r, 3));
    out["parts_used"] = j_str(sql::cell_str(r, 4));
    out["cost"] = sql::cell_json_number(r, 5);
    out["performed_by"] = sql::cell_json_int(r, 6);
    out["performed_at"] = j_iso(sql::cell_str(r, 7));
    out["outcome"] = j_str(sql::cell_str(r, 8));
    out["root_cause"] = j_str(sql::cell_str(r, 9));
    return out;
}

constexpr const char *kSopCols =
    "id, device_model_id, sop_type, title, content, version, created_at";

nlohmann::json sop_json(const db::Row &s) {
    nlohmann::json out;
    out["id"] = sql::cell_int(s, 0).value_or(0);
    out["device_model_id"] = sql::cell_json_int(s, 1);
    out["sop_type"] = sql::cell_str(s, 2).value_or("");
    out["title"] = sql::cell_str(s, 3).value_or("");
    out["content"] = sql::cell_str(s, 4).value_or("");
    out["version"] = sql::cell_str(s, 5).value_or("1.0");
    out["created_at"] = j_iso(sql::cell_str(s, 6));
    return out;
}

constexpr const char *kPartCols =
    "id, part_code, name, device_model_id, stock_qty, unit_price, supplier, updated_at";

nlohmann::json part_json(const db::Row &p) {
    nlohmann::json out;
    out["id"] = sql::cell_int(p, 0).value_or(0);
    out["part_code"] = sql::cell_str(p, 1).value_or("");
    out["name"] = sql::cell_str(p, 2).value_or("");
    out["device_model_id"] = sql::cell_json_int(p, 3);
    out["stock_qty"] = sql::cell_int(p, 4).value_or(0);
    out["unit_price"] = sql::cell_json_number(p, 5);
    out["supplier"] = j_str(sql::cell_str(p, 6));
    out["updated_at"] = j_iso(sql::cell_str(p, 7));
    return out;
}

bool has_perm(db::Db &db, const auth::UserRow &user, const std::string &code) {
    return auth::has_permission(db, user, code);
}

std::string lower_str(std::string s) { return sql::lower_ascii(s); }

}  // namespace

void MaintenanceController::listWorkOrders(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    std::string device_id = req->getParameter("device_id");
    std::string status = req->getParameter("status");
    std::string priority = req->getParameter("priority");
    AppContext &ctx = app_context();
    std::string sql = std::string("SELECT ") + kWoCols + " FROM work_orders";
    db::Params params;
    std::vector<std::string> conds;
    if (!device_id.empty()) {
        conds.push_back("device_id = ?");
        params.push_back(device_id);
    }
    if (!status.empty()) {
        conds.push_back("status = ?");
        params.push_back(status);
    }
    if (!priority.empty()) {
        conds.push_back("priority = ?");
        params.push_back(priority);
    }
    if (!conds.empty()) {
        sql += " WHERE ";
        for (size_t i = 0; i < conds.size(); ++i) {
            if (i) sql += " AND ";
            sql += conds[i];
        }
    }
    sql += " ORDER BY created_at DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(skip));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &w : ctx.db->query(sql, params)) out.push_back(wo_json(w));
    callback(json_response(200, out));
}

void MaintenanceController::getWorkOrder(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback, const std::string &id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t wid = 0;
    if (!path_id(id, wid, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto wo = load_wo(*ctx.db, wid);
    if (!wo) return callback(error_response(404, "Work order not found"));
    callback(json_response(200, wo_json(*wo)));
}

void MaintenanceController::createWorkOrder(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.create", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<int64_t> device_id, alarm_id, assigned_to, created_by;
        std::string title, order_type = "repair", priority = "medium", status = "open";
        std::optional<std::string> due_date;
        bool ok = val::opt_int(*body, "device_id", device_id, problems);
        ok = val::opt_int(*body, "alarm_id", alarm_id, problems) && ok;
        ok = val::req_string(*body, "title", title, problems) && ok;
        ok = val::def_string(*body, "order_type", "repair", order_type, problems) && ok;
        ok = val::def_string(*body, "priority", "medium", priority, problems) && ok;
        ok = val::def_string(*body, "status", "open", status, problems) && ok;
        ok = val::opt_int(*body, "assigned_to", assigned_to, problems) && ok;
        ok = val::opt_int(*body, "created_by", created_by, problems) && ok;
        ok = val::opt_date(*body, "due_date", due_date, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        if (lower_str(order_type) == "calibration" &&
            !has_perm(*ctx.db, authed->user, "calibration.write"))
            return error_response(403, "Permission required: calibration.write");
        if (device_id && !load_device_row(*ctx.db, *device_id))
            return error_response(404, "Device not found");
        auto opt_id = [](const std::optional<int64_t> &v) -> std::optional<std::string> {
            return v ? std::optional<std::string>(std::to_string(*v)) : std::nullopt;
        };
        ctx.db->exec_params(
            "INSERT INTO work_orders (device_id, alarm_id, title, order_type, priority, "
            "status, assigned_to, created_by, due_date, created_at) VALUES (?,?,?,?,?,?,?,?,?,?)",
            {opt_id(device_id), opt_id(alarm_id), title, order_type, priority, status,
             opt_id(assigned_to), opt_id(created_by), due_date,
             util::format_db(util::now_utc())});
        ctx.db->commit();
        auto wo = load_wo(*ctx.db, ctx.db->last_insert_rowid());
        if (!wo) return error_response(500, "Failed to create work order");
        return json_response(201, wo_json(*wo));
    });
}

void MaintenanceController::updateWorkOrder(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback, const std::string &id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t wid = 0;
        if (!path_id(id, wid, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::optional<std::optional<std::string>> title, order_type, priority, status;
        std::optional<std::optional<int64_t>> assigned_to;
        std::optional<std::optional<std::string>> due_date;
        bool ok = patch_opt_string(*body, "title", title, problems);
        ok = patch_opt_string(*body, "order_type", order_type, problems) && ok;
        ok = patch_opt_string(*body, "priority", priority, problems) && ok;
        ok = patch_opt_string(*body, "status", status, problems) && ok;
        ok = patch_opt_int(*body, "assigned_to", assigned_to, problems) && ok;
        if (body->contains("due_date")) {
            if (body->at("due_date").is_null()) {
                due_date = std::optional<std::string>{};
            } else {
                std::string d;
                if (!val::req_date(*body, "due_date", d, problems)) ok = false;
                else due_date = d;
            }
        }
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto wo = load_wo(*ctx.db, wid);
        if (!wo) return error_response(404, "Work order not found");
        std::vector<std::pair<std::string, std::optional<std::string>>> sets;
        auto set_str = [&](const char *col,
                           const std::optional<std::optional<std::string>> &v) {
            if (v) sets.emplace_back(col, *v);
        };
        set_str("title", title);
        set_str("order_type", order_type);
        set_str("priority", priority);
        set_str("status", status);
        set_str("due_date", due_date);
        if (assigned_to)
            sets.emplace_back("assigned_to", *assigned_to
                                                 ? std::optional<std::string>(
                                                       std::to_string(**assigned_to))
                                                 : std::nullopt);
        std::string new_status = status && *status ? **status : sql::cell_str(*wo, 6).value_or("");
        std::optional<std::string> closed_at = sql::cell_str(*wo, 10);
        if ((new_status == "done" || new_status == "cancelled") && !closed_at) {
            sets.emplace_back("closed_at", util::format_db(util::now_utc()));
        }
        if (!sets.empty()) {
            std::string sql = "UPDATE work_orders SET ";
            db::Params params;
            for (size_t i = 0; i < sets.size(); ++i) {
                if (i) sql += ", ";
                sql += sets[i].first + " = ?";
                params.push_back(sets[i].second);
            }
            sql += " WHERE id = ?";
            params.push_back(std::to_string(wid));
            ctx.db->exec_params(sql, params);
            ctx.db->commit();
        }
        wo = load_wo(*ctx.db, wid);
        return json_response(200, wo_json(*wo));
    });
}

void MaintenanceController::closeWorkOrder(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback, const std::string &id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.close", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t wid = 0;
        if (!path_id(id, wid, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        auto wo = load_wo(*ctx.db, wid);
        if (!wo) return error_response(404, "Work order not found");
        std::string now = util::format_db(util::now_utc());
        ctx.db->exec_params("UPDATE work_orders SET status='done', closed_at=? WHERE id=?",
                            {now, std::to_string(wid)});
        auto diag_id = sql::cell_int(*wo, 13);
        if (diag_id)
            feedback::record_feedback(*ctx.db, *diag_id, wid, std::nullopt, std::nullopt,
                                      std::nullopt, std::nullopt, std::nullopt);
        ctx.db->commit();
        wo = load_wo(*ctx.db, wid);
        return json_response(200, wo_json(*wo));
    });
}

void MaintenanceController::completeWorkOrder(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback, const std::string &id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.close", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t wid = 0;
        if (!path_id(id, wid, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::string action_taken, outcome;
        std::optional<std::string> root_cause, parts_used, diagnosis_verdict;
        std::optional<double> cost;
        std::optional<int64_t> performed_by;
        bool ok = val::req_string(*body, "action_taken", action_taken, problems);
        // outcome: Literal fixed/partially_fixed/not_fixed/no_fault_found
        if (!body->contains("outcome")) {
            val::missing(problems, "body", "outcome", *body);
            ok = false;
        } else if (!body->at("outcome").is_string()) {
            val::add_problem(problems, "string_type", val::loc("body", "outcome"),
                             "Input should be a valid string", body->at("outcome"));
            ok = false;
        } else {
            outcome = body->at("outcome").get<std::string>();
            static const std::set<std::string> kOutcomes = {"fixed", "partially_fixed",
                                                            "not_fixed", "no_fault_found"};
            if (!kOutcomes.count(outcome)) {
                val::add_problem(problems, "literal_error", val::loc("body", "outcome"),
                                 "Input should be 'fixed', 'partially_fixed', 'not_fixed' or "
                                 "'no_fault_found'",
                                 body->at("outcome"));
                ok = false;
            }
        }
        ok = val::opt_string(*body, "root_cause", std::string::npos, root_cause, problems) &&
             ok;
        ok = val::opt_string(*body, "parts_used", std::string::npos, parts_used, problems) &&
             ok;
        ok = val::opt_double(*body, "cost", cost, problems) && ok;
        ok = val::opt_int(*body, "performed_by", performed_by, problems) && ok;
        if (body->contains("diagnosis_verdict") && !body->at("diagnosis_verdict").is_null()) {
            if (!body->at("diagnosis_verdict").is_string()) {
                val::add_problem(problems, "string_type", val::loc("body", "diagnosis_verdict"),
                                 "Input should be a valid string",
                                 body->at("diagnosis_verdict"));
                ok = false;
            } else {
                std::string v = body->at("diagnosis_verdict").get<std::string>();
                static const std::set<std::string> kVerdicts = {
                    "correct", "partially_correct", "incorrect"};
                if (!kVerdicts.count(v)) {
                    val::add_problem(problems, "literal_error",
                                     val::loc("body", "diagnosis_verdict"),
                                     "Input should be 'correct', 'partially_correct' or "
                                     "'incorrect'",
                                     body->at("diagnosis_verdict"));
                    ok = false;
                } else {
                    diagnosis_verdict = v;
                }
            }
        }
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto wo = load_wo(*ctx.db, wid);
        if (!wo) return error_response(404, "Work order not found");
        std::string order_type = sql::cell_str(*wo, 4).value_or("");
        if (lower_str(order_type) == "calibration" &&
            !has_perm(*ctx.db, authed->user, "calibration.write"))
            return error_response(403, "Permission required: calibration.write");
        std::string status = sql::cell_str(*wo, 6).value_or("");
        if (status == "done" || status == "cancelled" || status == "closed")
            return error_response(409, "Work order already " + status);
        std::string now = util::format_db(util::now_utc());
        auto dev_id = sql::cell_int(*wo, 1);
        auto alarm_id = sql::cell_int(*wo, 2);
        auto diag_id = sql::cell_int(*wo, 13);
        ctx.db->exec_params(
            "INSERT INTO maintenance_records (work_order_id, device_id, action_taken, "
            "parts_used, cost, performed_by, performed_at, outcome, root_cause) "
            "VALUES (?,?,?,?,?,?,?,?,?)",
            {std::to_string(wid),
             dev_id ? std::optional<std::string>(std::to_string(*dev_id)) : std::nullopt,
             action_taken, parts_used,
             cost ? std::optional<std::string>(sql::fmt_double(*cost)) : std::nullopt,
             std::to_string(performed_by.value_or(authed->user.id)), now, outcome, root_cause});
        int64_t record_id = ctx.db->last_insert_rowid();
        std::optional<std::string> alarm_status;
        if (outcome == "fixed" || outcome == "no_fault_found") {
            ctx.db->exec_params("UPDATE work_orders SET status='done', closed_at=? WHERE id=?",
                                {now, std::to_string(wid)});
            if (alarm_id) {
                auto alarm = ctx.db->query_one("SELECT status FROM alarms WHERE id = ?",
                                               {std::to_string(*alarm_id)});
                if (alarm && sql::cell_str(*alarm, 0).value_or("") != "resolved") {
                    ctx.db->exec_params(
                        "UPDATE alarms SET status='resolved', resolved_at=? WHERE id=?",
                        {now, std::to_string(*alarm_id)});
                }
                alarm_status = "resolved";
            }
        } else {
            ctx.db->exec_params("UPDATE work_orders SET status='in_progress' WHERE id=?",
                                {std::to_string(wid)});
            if (alarm_id) {
                auto alarm = ctx.db->query_one("SELECT status FROM alarms WHERE id = ?",
                                               {std::to_string(*alarm_id)});
                if (alarm) alarm_status = sql::cell_str(*alarm, 0);
            }
        }
        std::optional<int64_t> fb_id, kb_doc_id;
        if (diag_id) {
            int64_t fid = feedback::record_feedback(
                *ctx.db, *diag_id, wid, record_id, diagnosis_verdict, outcome, root_cause,
                action_taken);
            fb_id = fid;
            auto kb = feedback::write_case_to_kb(*ctx.db, fid, authed->user.id);
            if (kb) kb_doc_id = *kb;
        }
        ctx.db->commit();
        wo = load_wo(*ctx.db, wid);
        auto record = ctx.db->query_one(std::string("SELECT ") + kRecordCols +
                                            " FROM maintenance_records WHERE id = ?",
                                        {std::to_string(record_id)});
        nlohmann::json out;
        out["work_order"] = wo_json(*wo);
        out["record"] = record ? record_json(*record) : nlohmann::json(nullptr);
        out["alarm_id"] = alarm_id ? nlohmann::json(*alarm_id) : nlohmann::json(nullptr);
        out["alarm_status"] =
            alarm_status ? nlohmann::json(*alarm_status) : nlohmann::json(nullptr);
        out["feedback_id"] = fb_id ? nlohmann::json(*fb_id) : nlohmann::json(nullptr);
        out["knowledge_document_id"] =
            kb_doc_id ? nlohmann::json(*kb_doc_id) : nlohmann::json(nullptr);
        return json_response(200, out);
    });
}

void MaintenanceController::downloadWorkOrderTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    std::string xlsx = tbl::build_xlsx_template(
        {"标题", "设备编号", "类型", "优先级", "状态", "截止日期"},
        {{"更换采样探头", "DEV-001", "repair", "high", "open", "2026-10-01"}});
    callback(binary_response(
        200, xlsx,
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        template_disposition("工单导入模板.xlsx")));
}

void MaintenanceController::importWorkOrders(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.create", err);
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
            {"title", {"title", "标题", "工单标题"}},
            {"device_code", {"device_code", "设备编号", "设备"}},
            {"order_type", {"order_type", "type", "类型", "工单类型"}},
            {"priority", {"priority", "优先级"}},
            {"status", {"status", "状态"}},
            {"due_date", {"due_date", "截止日期", "计划日期"}},
        };
        auto detected = tbl::detect_columns(table.headers, spec);
        if (!detected.count("title"))
            return error_response(400, "Could not detect required column title (标题)");
        std::map<std::string, size_t> col_idx;
        for (size_t i = 0; i < table.headers.size(); ++i) col_idx[table.headers[i]] = i;
        AppContext &ctx = app_context();
        std::vector<std::string> warnings;
        int inserted = 0, skipped = 0;
        std::map<std::string, std::optional<int64_t>> device_cache;
        static const std::set<std::string> kTypes = {"repair", "calibration", "inspection",
                                                     "replacement"};
        static const std::set<std::string> kPriorities = {"low", "medium", "high", "urgent"};
        static const std::set<std::string> kStatuses = {"open", "in_progress", "done",
                                                        "cancelled"};
        for (size_t i = 0; i < table.rows.size(); ++i) {
            const auto &row = table.rows[i];
            auto title = tbl::clean_str(tbl::row_value(row, col_idx, detected, "title"));
            if (!title) {
                ++skipped;
                warnings.push_back("Row " + std::to_string(i + 2) + ": missing title — skipped");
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
                                           *device_code +
                                           "' not found — work order left unlinked");
                    device_id = did;
                } else {
                    device_id = cit->second;
                }
            }
            std::string order_type = lower_str(
                tbl::clean_str(tbl::row_value(row, col_idx, detected, "order_type"))
                    .value_or("repair"));
            if (!kTypes.count(order_type)) order_type = "repair";
            std::string priority = lower_str(
                tbl::clean_str(tbl::row_value(row, col_idx, detected, "priority"))
                    .value_or("medium"));
            if (!kPriorities.count(priority)) priority = "medium";
            std::string status = lower_str(
                tbl::clean_str(tbl::row_value(row, col_idx, detected, "status"))
                    .value_or("open"));
            if (!kStatuses.count(status)) status = "open";
            auto due_date =
                tbl::clean_date(tbl::row_value(row, col_idx, detected, "due_date"));
            ctx.db->exec_params(
                "INSERT INTO work_orders (device_id, title, order_type, priority, status, "
                "due_date, created_at) VALUES (?,?,?,?,?,?,?)",
                {device_id ? std::optional<std::string>(std::to_string(*device_id))
                           : std::nullopt,
                 *title, order_type, priority, status, due_date,
                 util::format_db(util::now_utc())});
            ++inserted;
        }
        ctx.db->commit();
        auto result = tbl::import_result(upload.filename, static_cast<int>(table.rows.size()),
                                         detected, inserted, 0, skipped, warnings);
        return json_response(201, result);
    });
}

void MaintenanceController::listRecords(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    std::string work_order_id = req->getParameter("work_order_id");
    std::string device_id = req->getParameter("device_id");
    AppContext &ctx = app_context();
    std::string sql = std::string("SELECT ") + kRecordCols + " FROM maintenance_records";
    db::Params params;
    std::vector<std::string> conds;
    if (!work_order_id.empty()) {
        conds.push_back("work_order_id = ?");
        params.push_back(work_order_id);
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
    sql += " ORDER BY performed_at DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(skip));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(sql, params)) out.push_back(record_json(r));
    callback(json_response(200, out));
}

void MaintenanceController::createRecord(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<int64_t> work_order_id, device_id, performed_by;
        std::optional<std::string> action_taken, parts_used, root_cause, outcome;
        std::optional<double> cost;
        bool ok = val::opt_int(*body, "work_order_id", work_order_id, problems);
        ok = val::opt_int(*body, "device_id", device_id, problems) && ok;
        ok = val::opt_string(*body, "action_taken", std::string::npos, action_taken,
                             problems) &&
             ok;
        ok = val::opt_string(*body, "parts_used", std::string::npos, parts_used, problems) &&
             ok;
        ok = val::opt_double(*body, "cost", cost, problems) && ok;
        ok = val::opt_int(*body, "performed_by", performed_by, problems) && ok;
        if (body->contains("outcome") && !body->at("outcome").is_null()) {
            if (!body->at("outcome").is_string()) {
                val::add_problem(problems, "string_type", val::loc("body", "outcome"),
                                 "Input should be a valid string", body->at("outcome"));
                ok = false;
            } else {
                std::string v = body->at("outcome").get<std::string>();
                static const std::set<std::string> kOutcomes = {
                    "fixed", "partially_fixed", "not_fixed", "no_fault_found"};
                if (!kOutcomes.count(v)) {
                    val::add_problem(problems, "literal_error", val::loc("body", "outcome"),
                                     "Input should be 'fixed', 'partially_fixed', "
                                     "'not_fixed' or 'no_fault_found'",
                                     body->at("outcome"));
                    ok = false;
                } else {
                    outcome = v;
                }
            }
        }
        ok = val::opt_string(*body, "root_cause", std::string::npos, root_cause, problems) &&
             ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto opt_id = [](const std::optional<int64_t> &v) -> std::optional<std::string> {
            return v ? std::optional<std::string>(std::to_string(*v)) : std::nullopt;
        };
        ctx.db->exec_params(
            "INSERT INTO maintenance_records (work_order_id, device_id, action_taken, "
            "parts_used, cost, performed_by, performed_at, outcome, root_cause) "
            "VALUES (?,?,?,?,?,?,?,?,?)",
            {opt_id(work_order_id), opt_id(device_id), action_taken, parts_used,
             cost ? std::optional<std::string>(sql::fmt_double(*cost)) : std::nullopt,
             opt_id(performed_by), util::format_db(util::now_utc()), outcome, root_cause});
        ctx.db->commit();
        auto row = ctx.db->query_one(std::string("SELECT ") + kRecordCols +
                                         " FROM maintenance_records WHERE id = ?",
                                     {std::to_string(ctx.db->last_insert_rowid())});
        if (!row) return error_response(500, "Failed to create record");
        return json_response(201, record_json(*row));
    });
}

void MaintenanceController::listSop(const drogon::HttpRequestPtr &req,
                                    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    std::string model_id = req->getParameter("device_model_id");
    std::string sop_type = req->getParameter("sop_type");
    AppContext &ctx = app_context();
    std::string sql = std::string("SELECT ") + kSopCols + " FROM maintenance_sop";
    db::Params params;
    std::vector<std::string> conds;
    if (!model_id.empty()) {
        conds.push_back("device_model_id = ?");
        params.push_back(model_id);
    }
    if (!sop_type.empty()) {
        conds.push_back("sop_type = ?");
        params.push_back(sop_type);
    }
    if (!conds.empty()) {
        sql += " WHERE ";
        for (size_t i = 0; i < conds.size(); ++i) {
            if (i) sql += " AND ";
            sql += conds[i];
        }
    }
    nlohmann::json out = nlohmann::json::array();
    for (const auto &s : ctx.db->query(sql, params)) out.push_back(sop_json(s));
    callback(json_response(200, out));
}

void MaintenanceController::generateSop(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    std::string device_raw = req->getParameter("device_id");
    std::string sop_type = req->getParameter("sop_type");
    if (device_raw.empty()) {
        val::missing(problems, "query", "device_id", nlohmann::json(nullptr));
        return callback(problems_response(problems));
    }
    if (sop_type.empty()) {
        val::missing(problems, "query", "sop_type", nlohmann::json(nullptr));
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
    AppContext &ctx = app_context();
    auto device = load_device_row(*ctx.db, device_id);
    if (!device) return callback(error_response(404, "Device not found"));
    auto model_id = sql::cell_int(*device, 3);
    if (!model_id)
        return callback(error_response(404, "Device has no associated device model"));
    auto sop = ctx.db->query_one(
        std::string("SELECT ") + kSopCols +
            " FROM maintenance_sop WHERE device_model_id = ? AND sop_type = ? ORDER BY id "
            "LIMIT 1",
        {std::to_string(*model_id), sop_type});
    if (!sop)
        return callback(error_response(
            404, "No SOP found for model_id=" + std::to_string(*model_id) +
                     ", type=" + sop_type));
    callback(json_response(200, sop_json(*sop)));
}

void MaintenanceController::createSop(const drogon::HttpRequestPtr &req,
                                      std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<int64_t> device_model_id;
        std::string sop_type, title, content, version = "1.0";
        bool ok = val::opt_int(*body, "device_model_id", device_model_id, problems);
        ok = val::req_string(*body, "sop_type", sop_type, problems) && ok;
        ok = val::req_string(*body, "title", title, problems) && ok;
        ok = val::req_string(*body, "content", content, problems) && ok;
        ok = val::def_string(*body, "version", "1.0", version, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        if (device_model_id) {
            auto m = ctx.db->query_one("SELECT id FROM device_models WHERE id = ?",
                                       {std::to_string(*device_model_id)});
            if (!m) return error_response(404, "Device model not found");
        }
        ctx.db->exec_params(
            "INSERT INTO maintenance_sop (device_model_id, sop_type, title, content, "
            "version, created_at) VALUES (?,?,?,?,?,?)",
            {device_model_id ? std::optional<std::string>(std::to_string(*device_model_id))
                             : std::nullopt,
             sop_type, title, content, version, util::format_db(util::now_utc())});
        ctx.db->commit();
        auto row = ctx.db->query_one(std::string("SELECT ") + kSopCols +
                                         " FROM maintenance_sop WHERE id = ?",
                                     {std::to_string(ctx.db->last_insert_rowid())});
        if (!row) return error_response(500, "Failed to create SOP");
        return json_response(201, sop_json(*row));
    });
}

void MaintenanceController::listSpareParts(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "maint", err)) return callback(err);
    std::string model_id = req->getParameter("device_model_id");
    std::string low_stock = req->getParameter("low_stock_below");
    AppContext &ctx = app_context();
    std::string sql = std::string("SELECT ") + kPartCols + " FROM spare_parts";
    db::Params params;
    std::vector<std::string> conds;
    if (!model_id.empty()) {
        conds.push_back("device_model_id = ?");
        params.push_back(model_id);
    }
    if (!low_stock.empty()) {
        conds.push_back("stock_qty < ?");
        params.push_back(low_stock);
    }
    if (!conds.empty()) {
        sql += " WHERE ";
        for (size_t i = 0; i < conds.size(); ++i) {
            if (i) sql += " AND ";
            sql += conds[i];
        }
    }
    nlohmann::json out = nlohmann::json::array();
    for (const auto &p : ctx.db->query(sql, params)) out.push_back(part_json(p));
    callback(json_response(200, out));
}

void MaintenanceController::createSparePart(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::string part_code, name;
        std::optional<int64_t> device_model_id;
        int64_t stock_qty = 0;
        std::optional<double> unit_price;
        std::optional<std::string> supplier;
        bool ok = val::req_string(*body, "part_code", part_code, problems);
        ok = val::req_string(*body, "name", name, problems) && ok;
        ok = val::opt_int(*body, "device_model_id", device_model_id, problems) && ok;
        ok = val::def_int(*body, "stock_qty", 0, stock_qty, problems) && ok;
        ok = val::opt_double(*body, "unit_price", unit_price, problems) && ok;
        ok = val::opt_string(*body, "supplier", std::string::npos, supplier, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        if (count_where(*ctx.db, "SELECT COUNT(*) FROM spare_parts WHERE part_code = ?",
                        {part_code}) > 0)
            return error_response(409, "part_code already exists");
        ctx.db->exec_params(
            "INSERT INTO spare_parts (part_code, name, device_model_id, stock_qty, "
            "unit_price, supplier, updated_at) VALUES (?,?,?,?,?,?,?)",
            {part_code, name,
             device_model_id ? std::optional<std::string>(std::to_string(*device_model_id))
                             : std::nullopt,
             std::to_string(stock_qty),
             unit_price ? std::optional<std::string>(sql::fmt_double(*unit_price))
                        : std::nullopt,
             supplier, util::format_db(util::now_utc())});
        ctx.db->commit();
        auto row = ctx.db->query_one(std::string("SELECT ") + kPartCols +
                                         " FROM spare_parts WHERE id = ?",
                                     {std::to_string(ctx.db->last_insert_rowid())});
        if (!row) return error_response(500, "Failed to create spare part");
        return json_response(201, part_json(*row));
    });
}

void MaintenanceController::updateSparePart(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback, const std::string &id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t pid = 0;
        if (!path_id(id, pid, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::optional<std::optional<std::string>> name, supplier;
        std::optional<std::optional<int64_t>> stock_qty;
        std::optional<std::optional<double>> unit_price;
        bool ok = patch_opt_string(*body, "name", name, problems);
        ok = patch_opt_int(*body, "stock_qty", stock_qty, problems) && ok;
        ok = patch_opt_double(*body, "unit_price", unit_price, problems) && ok;
        ok = patch_opt_string(*body, "supplier", supplier, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto part = ctx.db->query_one(std::string("SELECT ") + kPartCols +
                                          " FROM spare_parts WHERE id = ?",
                                      {std::to_string(pid)});
        if (!part) return error_response(404, "Spare part not found");
        std::vector<std::pair<std::string, std::optional<std::string>>> sets;
        if (name) sets.emplace_back("name", *name);
        if (stock_qty)
            sets.emplace_back("stock_qty", *stock_qty
                                               ? std::optional<std::string>(
                                                     std::to_string(**stock_qty))
                                               : std::nullopt);
        if (unit_price)
            sets.emplace_back("unit_price", *unit_price
                                                ? std::optional<std::string>(
                                                      sql::fmt_double(**unit_price))
                                                : std::nullopt);
        if (supplier) sets.emplace_back("supplier", *supplier);
        if (!sets.empty()) {
            std::string sql = "UPDATE spare_parts SET ";
            db::Params params;
            for (size_t i = 0; i < sets.size(); ++i) {
                if (i) sql += ", ";
                sql += sets[i].first + " = ?";
                params.push_back(sets[i].second);
            }
            sql += ", updated_at = ? WHERE id = ?";
            params.push_back(util::format_db(util::now_utc()));
            params.push_back(std::to_string(pid));
            ctx.db->exec_params(sql, params);
            ctx.db->commit();
        }
        part = ctx.db->query_one(std::string("SELECT ") + kPartCols +
                                     " FROM spare_parts WHERE id = ?",
                                 {std::to_string(pid)});
        return json_response(200, part_json(*part));
    });
}

void MaintenanceController::adjustStock(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback, const std::string &id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "maintenance.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t pid = 0;
        if (!path_id(id, pid, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        int64_t delta = 0;
        bool ok = val::req_int(*body, "delta", delta, problems);
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        auto part = ctx.db->query_one(std::string("SELECT ") + kPartCols +
                                          " FROM spare_parts WHERE id = ?",
                                      {std::to_string(pid)});
        if (!part) return error_response(404, "Spare part not found");
        int64_t new_qty = sql::cell_int(*part, 4).value_or(0) + delta;
        if (new_qty < 0)
            return error_response(400, "Resulting stock_qty cannot be negative");
        ctx.db->exec_params(
            "UPDATE spare_parts SET stock_qty = ?, updated_at = ? WHERE id = ?",
            {std::to_string(new_qty), util::format_db(util::now_utc()), std::to_string(pid)});
        ctx.db->commit();
        part = ctx.db->query_one(std::string("SELECT ") + kPartCols +
                                     " FROM spare_parts WHERE id = ?",
                                 {std::to_string(pid)});
        return json_response(200, part_json(*part));
    });
}

void MaintenanceController::analyzeFaultPdf(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.run", err);
        if (!authed) return err;
        uid = authed->user.id;
        std::string component_name = req->getParameter("component_name");
        // multipart file upload, pdf only
        tbl::UploadedFile upload;
        if (!tbl::get_upload_file(req, "file", upload, err, {"pdf"})) return err;
        size_t pdf_pos = upload.raw.find("%PDF-");
        if (pdf_pos == std::string::npos || pdf_pos > 1024) {
            return error_response(400, "File content is not a valid PDF");
        }
        for (const char *marker : {"/JavaScript", "/Launch", "/OpenAction"}) {
            if (upload.raw.find(marker) != std::string::npos)
                return error_response(
                    400, "PDF 包含可执行动作（/JavaScript、/Launch 等），出于安全考虑拒绝解析");
        }
        auto parsed = pdf::extract_pdf_text(upload.raw);
        if (!parsed)
            // extract_pdf_text only fails now on a structurally unreadable
            // file (no startxref); pypdf reports that exact failure as
            // "Stream has ended unexpectedly" at PdfReader init.
            return error_response(422, "不是有效的 PDF 文件：Stream has ended unexpectedly");
        if (parsed->text.empty() || parsed->text.find_first_not_of(" \t\r\n") == std::string::npos)
            return error_response(
                422,
                "该 PDF 没有文本层（可能是扫描件或图片），无法直接解析；请先做 OCR，或改用结构化导入（CSV/Excel）");
        // analyze_text
        static const std::vector<std::string> kKeywords = {
            "fault", "failure", "failed", "error", "alarm", "warning", "trip", "shutdown",
            "leak", "drift", "noise", "blocked", "overheat", "over range", "out of range",
            "故障", "报警", "异常", "跳车", "联锁", "泄漏", "漂移", "堵塞", "过热", "超限",
            "失效", "偏差",
        };
        std::string text = parsed->text;
        std::vector<std::string> lines;
        {
            size_t pos = 0;
            while (pos <= text.size()) {
                size_t e = text.find('\n', pos);
                std::string ln = text.substr(pos, e == std::string::npos ? std::string::npos
                                                                          : e - pos);
                std::string t = sql::trim_ascii(ln);
                if (!t.empty()) lines.push_back(t);
                if (e == std::string::npos) break;
                pos = e + 1;
            }
        }
        std::regex code_re(R"(\b([A-Z]{1,4}[-_ ]?\d{1,6})\b)");
        std::regex value_re(
            R"((-?\d+(?:\.\d+)?)\s*(ppm|ppb|%|vol%|mol%|°C|℃|K|bar|kPa|MPa|psi|mA|V|L/min|mL/min|s|min|h)\b)",
            std::regex::icase);
        std::regex tag_re(R"(\b([A-Z]{1,6}[-_]\d{2,5}[A-Z]?)\b)");
        nlohmann::json patterns = nlohmann::json::array();
        for (const auto &ln : lines) {
            std::string low = sql::lower_ascii(ln);
            std::vector<std::string> hits;
            for (const auto &kw : kKeywords)
                if (low.find(sql::lower_ascii(kw)) != std::string::npos) hits.push_back(kw);
            if (hits.empty()) continue;
            nlohmann::json p;
            p["line"] = tbl::first_n_codepoints(ln, 400);
            nlohmann::json kws = nlohmann::json::array();
            for (size_t i = 0; i < hits.size() && i < 5; ++i) kws.push_back(hits[i]);
            p["keywords"] = kws;
            std::set<std::string> codes;
            for (std::sregex_iterator it(ln.begin(), ln.end(), code_re), end; it != end; ++it)
                codes.insert((*it)[1].str());
            nlohmann::json carr = nlohmann::json::array();
            size_t ci = 0;
            for (const auto &c : codes) {
                if (ci++ >= 5) break;
                carr.push_back(c);
            }
            p["codes"] = carr;
            nlohmann::json vals = nlohmann::json::array();
            size_t vi = 0;
            for (std::sregex_iterator it(ln.begin(), ln.end(), value_re), end; it != end;
                 ++it) {
                if (vi++ >= 5) break;
                vals.push_back((*it)[1].str() + " " + (*it)[2].str());
            }
            p["values"] = vals;
            patterns.push_back(p);
            if (patterns.size() >= 50) break;
        }
        nlohmann::json values = nlohmann::json::array();
        for (std::sregex_iterator it(text.begin(), text.end(), value_re), end; it != end;
             ++it) {
            if (values.size() >= 100) break;
            nlohmann::json v;
            v["value"] = std::stod((*it)[1].str());
            v["unit"] = (*it)[2].str();
            values.push_back(v);
        }
        std::set<std::string> tags, codes_all;
        for (std::sregex_iterator it(text.begin(), text.end(), tag_re), end; it != end; ++it)
            tags.insert((*it)[1].str());
        for (std::sregex_iterator it(text.begin(), text.end(), code_re), end; it != end; ++it)
            codes_all.insert((*it)[1].str());
        nlohmann::json tag_arr = nlohmann::json::array();
        size_t ti = 0;
        for (const auto &t : tags) {
            if (ti++ >= 20) break;
            tag_arr.push_back(t);
        }
        nlohmann::json code_arr = nlohmann::json::array();
        size_t cai = 0;
        for (const auto &c : codes_all) {
            if (cai++ >= 50) break;
            code_arr.push_back(c);
        }
        nlohmann::json keyword_counts = nlohmann::json::object();
        std::string low_text = sql::lower_ascii(text);
        for (const auto &kw : kKeywords) {
            std::string lk = sql::lower_ascii(kw);
            size_t n = 0, pos = 0;
            while ((pos = low_text.find(lk, pos)) != std::string::npos) {
                ++n;
                pos += lk.size();
            }
            if (n) keyword_counts[kw] = n;
        }
        nlohmann::json suggestions = nlohmann::json::array();
        for (const auto &kw : kKeywords) {
            if (low_text.find(sql::lower_ascii(kw)) == std::string::npos) continue;
            auto match = diag::match_diagnosis(kw, component_name);
            nlohmann::json s;
            s["trigger"] = kw;
            nlohmann::json rule;
            rule["diagnosis"] = match.diagnosis;
            rule["confidence"] = match.confidence;
            rule["recommendation"] = match.recommendation;
            rule["rule_id"] = match.rule_id;
            rule["severity"] = match.severity ? nlohmann::json(*match.severity)
                                              : nlohmann::json(nullptr);
            rule["core"] = "AIMS Analyzer Diagnosis Rules";
            s["rule"] = rule;
            suggestions.push_back(s);
            if (suggestions.size() >= 5) break;
        }
        nlohmann::json out;
        out["ok"] = true;
        out["filename"] = upload.filename;
        out["pages"] = parsed->pages;
        out["chars"] = static_cast<int>(tbl::codepoint_count(parsed->text));
        out["text_excerpt"] = tbl::first_n_codepoints(parsed->text, 4000);
        out["patterns"] = patterns;
        out["values"] = values;
        out["tags"] = tag_arr;
        out["codes"] = code_arr;
        out["keyword_counts"] = keyword_counts;
        out["line_count"] = static_cast<int>(lines.size());
        out["diagnosis_suggestions"] = suggestions;
        out["warnings"] = nlohmann::json::array();
        out["note"] = "解析结果仅作故障分析参考，不会自动写入数据库或创建工单";
        return json_response(200, out);
    });
}

}  // namespace aims::http
