// AiFeedbackController — see ai_feedback_controller.h.
#include "controllers/ai_feedback_controller.h"

#include <algorithm>
#include <chrono>

#include "audit_api.h"
#include "controller_common.h"
#include "controllers/validate.h"
#include "diagnosis.h"
#include "repair_feedback.h"
#include "sql_util.h"

namespace aims::http {
namespace {

// DiagnosisOut shape (app/schemas/ai.py). Row columns:
// id, device_id, alarm_id, component_name, symptom, diagnosis, confidence,
// recommendation, source, evidence, model_version, rule_pack_version,
// confirm_status, confirmed_by, confirmed_cause, repair_verification_result,
// created_at.
nlohmann::json diagnosis_out(const db::Row &r) {
    nlohmann::json out;
    auto str_or_null = [&](size_t i) -> nlohmann::json {
        return r[i] ? nlohmann::json(*r[i]) : nlohmann::json(nullptr);
    };
    auto int_or_null = [&](size_t i) -> nlohmann::json {
        return r[i] ? nlohmann::json(std::stoll(*r[i])) : nlohmann::json(nullptr);
    };
    out["id"] = std::stoll(*r[0]);
    out["device_id"] = std::stoll(*r[1]);
    out["alarm_id"] = int_or_null(2);
    out["component_name"] = str_or_null(3);
    out["symptom"] = str_or_null(4);
    out["diagnosis"] = str_or_null(5);
    out["confidence"] = r[6] ? nlohmann::json(std::stod(*r[6])) : nlohmann::json(nullptr);
    out["recommendation"] = str_or_null(7);
    out["source"] = str_or_null(8);
    if (r[9]) {
        try {
            out["evidence"] = nlohmann::json::parse(*r[9]);
        } catch (...) {
            out["evidence"] = nlohmann::json(nullptr);
        }
    } else {
        out["evidence"] = nlohmann::json(nullptr);
    }
    out["model_version"] = str_or_null(10);
    out["rule_pack_version"] = str_or_null(11);
    out["confirm_status"] = str_or_null(12);
    out["confirmed_by"] = str_or_null(13);
    out["confirmed_cause"] = str_or_null(14);
    out["repair_verification_result"] = str_or_null(15);
    out["created_at"] = r[16] ? nlohmann::json(sql::iso_from_db(*r[16]) + "+00:00")
                              : nlohmann::json(nullptr);
    return out;
}

// FeedbackOut shape. Row columns: id, diagnosis_id, work_order_id,
// maintenance_record_id, verdict, outcome, actual_root_cause, actual_action,
// knowledge_document_id, created_at, rated_at.
nlohmann::json feedback_out(const db::Row &r) {
    nlohmann::json out;
    auto str_or_null = [&](size_t i) -> nlohmann::json {
        return r[i] ? nlohmann::json(*r[i]) : nlohmann::json(nullptr);
    };
    auto int_or_null = [&](size_t i) -> nlohmann::json {
        return r[i] ? nlohmann::json(std::stoll(*r[i])) : nlohmann::json(nullptr);
    };
    auto ts_or_null = [&](size_t i) -> nlohmann::json {
        return r[i] ? nlohmann::json(sql::iso_from_db(*r[i]) + "+00:00")
                    : nlohmann::json(nullptr);
    };
    out["id"] = std::stoll(*r[0]);
    out["diagnosis_id"] = std::stoll(*r[1]);
    out["work_order_id"] = int_or_null(2);
    out["maintenance_record_id"] = int_or_null(3);
    out["verdict"] = str_or_null(4);
    out["outcome"] = str_or_null(5);
    out["actual_root_cause"] = str_or_null(6);
    out["actual_action"] = str_or_null(7);
    out["knowledge_document_id"] = int_or_null(8);
    out["created_at"] = ts_or_null(9);
    out["rated_at"] = ts_or_null(10);
    return out;
}

constexpr const char *kDiagnosisCols =
    "id, device_id, alarm_id, component_name, symptom, diagnosis, confidence, "
    "recommendation, source, evidence, model_version, rule_pack_version, "
    "confirm_status, confirmed_by, confirmed_cause, repair_verification_result, "
    "created_at";
constexpr const char *kFeedbackCols =
    "id, diagnosis_id, work_order_id, maintenance_record_id, verdict, outcome, "
    "actual_root_cause, actual_action, knowledge_document_id, created_at, rated_at";

drogon::HttpResponsePtr problems_response(const nlohmann::json &problems) {
    return json_response(422, nlohmann::json{{"detail", problems}});
}

template <typename F>
void mutating(const drogon::HttpRequestPtr &req,
              std::function<void(const drogon::HttpResponsePtr &)> &&callback, F &&impl) {
    auto t0 = std::chrono::steady_clock::now();
    std::optional<int64_t> uid;
    auto resp = impl(uid);
    audit_api_request(req, uid, static_cast<int>(resp->getStatusCode()), t0);
    callback(resp);
}

bool path_id(const std::string &raw, const std::string &name, int64_t &out,
             nlohmann::json &problems) {
    return val::path_int(raw, name, out, problems);
}

}  // namespace

void AiFeedbackController::listDiagnoses(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    int64_t limit = 50;
    std::optional<int64_t> device_id, alarm_id;
    bool ok = val::query_int(req, "limit", 50, 1, 500, limit, problems);
    // device_id / alarm_id are plain Optional[int] query params (no bounds).
    {
        std::string raw = req->getParameter("device_id");
        if (!raw.empty()) {
            int64_t v = 0;
            if (!val::path_int(raw, "device_id", v, problems)) ok = false;
            else device_id = v;
        }
    }
    {
        std::string raw = req->getParameter("alarm_id");
        if (!raw.empty()) {
            int64_t v = 0;
            if (!val::path_int(raw, "alarm_id", v, problems)) ok = false;
            else alarm_id = v;
        }
    }
    if (!ok) return callback(problems_response(problems));
    std::string sql = "SELECT " + std::string(kDiagnosisCols) +
                      " FROM ai_diagnoses WHERE 1=1";
    db::Params params;
    if (device_id) {
        sql += " AND device_id = ?";
        params.push_back(std::to_string(*device_id));
    }
    if (alarm_id) {
        sql += " AND alarm_id = ?";
        params.push_back(std::to_string(*alarm_id));
    }
    sql += " ORDER BY id DESC LIMIT ?";
    params.push_back(std::to_string(limit));
    auto rows = ctx.db->query(sql, params);
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : rows) out.push_back(diagnosis_out(r));
    return callback(json_response(200, out));
}

void AiFeedbackController::getDiagnosis(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &diagnosis_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(diagnosis_id, "diagnosis_id", id, problems))
        return callback(problems_response(problems));
    auto row = ctx.db->query_one("SELECT " + std::string(kDiagnosisCols) +
                                     " FROM ai_diagnoses WHERE id = ?",
                                 {std::to_string(id)});
    if (!row) return callback(error_response(404, "Diagnosis not found"));
    return callback(json_response(200, diagnosis_out(*row)));
}

void AiFeedbackController::rateDiagnosis(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &diagnosis_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.feedback", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(diagnosis_id, "diagnosis_id", id, problems))
            return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::string verdict;
        std::optional<std::string> actual_root_cause;
        bool ok = val::req_string(*body, "verdict", verdict, problems);
        ok = val::optional_string(*body, "actual_root_cause", std::string::npos,
                                  actual_root_cause, problems) &&
             ok;
        if (!ok) return problems_response(problems);
        // Verdict is checked before the diagnosis exists (Python order).
        bool verdict_ok = verdict == "correct" || verdict == "partially_correct" ||
                          verdict == "incorrect";
        if (!verdict_ok)
            return error_response(
                422, "verdict must be one of ['correct', 'partially_correct', 'incorrect']");
        std::optional<int64_t> work_order_id;
        {
            std::string raw = req->getParameter("work_order_id");
            if (!raw.empty()) {
                int64_t v = 0;
                if (!val::path_int(raw, "work_order_id", v, problems))
                    return problems_response(problems);
                work_order_id = v;
            }
        }
        auto diag_row = diag::load_diagnosis(*ctx.db, id);
        if (!diag_row) return error_response(404, "Diagnosis not found");

        db::Transaction tx(*ctx.db);
        std::string fb_sql =
            "SELECT id, work_order_id, maintenance_record_id FROM ai_diagnosis_feedback "
            "WHERE diagnosis_id = ?";
        db::Params fb_params{std::to_string(id)};
        if (work_order_id) {
            fb_sql += " AND work_order_id = ?";
            fb_params.push_back(std::to_string(*work_order_id));
        }
        fb_sql += " ORDER BY id DESC LIMIT 1";
        auto fb_row = ctx.db->query_one(fb_sql, fb_params);
        std::optional<int64_t> wo_id;
        std::optional<int64_t> record_id;
        if (fb_row) {
            if ((*fb_row)[1]) wo_id = std::stoll(*(*fb_row)[1]);
            if ((*fb_row)[2]) record_id = std::stoll(*(*fb_row)[2]);
        }
        if (!wo_id && work_order_id) {
            auto wo = ctx.db->query_one("SELECT id FROM work_orders WHERE id = ?",
                                        {std::to_string(*work_order_id)});
            if (wo && (*wo)[0]) wo_id = std::stoll(*(*wo)[0]);
        } else if (wo_id) {
            auto wo = ctx.db->query_one("SELECT id FROM work_orders WHERE id = ?",
                                        {std::to_string(*wo_id)});
            if (!wo) wo_id = std::nullopt;
        }
        int64_t fb_id = feedback::record_feedback(*ctx.db, id, wo_id, std::nullopt, verdict,
                                                  std::nullopt, actual_root_cause,
                                                  std::nullopt);
        if (wo_id && record_id) {
            auto rec = ctx.db->query_one(
                "SELECT id FROM maintenance_records WHERE id = ?",
                {std::to_string(*record_id)});
            if (rec) {
                if (actual_root_cause)
                    ctx.db->exec_params(
                        "UPDATE maintenance_records SET root_cause = ? WHERE id = ?",
                        {*actual_root_cause, std::to_string(*record_id)});
                feedback::write_case_to_kb(*ctx.db, fb_id, authed->user.id);
            }
        }
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        auto saved = ctx.db->query_one("SELECT " + std::string(kFeedbackCols) +
                                           " FROM ai_diagnosis_feedback WHERE id = ?",
                                       {std::to_string(fb_id)});
        if (!saved) return error_response(500, "Internal Server Error");
        return json_response(200, feedback_out(*saved));
    });
}

void AiFeedbackController::getDiagnosisResult(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &diagnosis_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(diagnosis_id, "diagnosis_id", id, problems))
        return callback(problems_response(problems));
    auto row = diag::load_diagnosis(*ctx.db, id);
    if (!row) return callback(error_response(404, "Diagnosis not found"));
    return callback(json_response(200, diag::assemble_diagnosis_result(*ctx.db, *row)));
}

void AiFeedbackController::confirmDiagnosis(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &diagnosis_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.feedback", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(diagnosis_id, "diagnosis_id", id, problems))
            return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::string confirm_status;
        std::optional<std::string> confirmed_cause, repair_verification_result, comment;
        bool ok = val::req_string(*body, "confirm_status", confirm_status, problems);
        ok = val::optional_string(*body, "confirmed_cause", std::string::npos, confirmed_cause,
                                  problems) &&
             ok;
        ok = val::optional_string(*body, "repair_verification_result", std::string::npos,
                                  repair_verification_result, problems) &&
             ok;
        ok = val::optional_string(*body, "comment", std::string::npos, comment, problems) &&
             ok;
        if (!ok) return problems_response(problems);
        if (confirm_status != "PENDING_REVIEW" && confirm_status != "CONFIRMED" &&
            confirm_status != "MODIFIED" && confirm_status != "REJECTED") {
            val::add_problem(problems, "enum", val::loc("body", "confirm_status"),
                             "Input should be 'PENDING_REVIEW', 'CONFIRMED', 'MODIFIED' or "
                             "'REJECTED'",
                             confirm_status,
                             nlohmann::json{{"expected", "'PENDING_REVIEW', 'CONFIRMED', "
                                                      "'MODIFIED' or 'REJECTED'"}});
            return problems_response(problems);
        }
        auto diag_row = diag::load_diagnosis(*ctx.db, id);
        if (!diag_row) return error_response(404, "Diagnosis not found");
        if (confirm_status == "MODIFIED") {
            std::string cause = confirmed_cause ? *confirmed_cause : "";
            if (sql::trim_ascii(cause).empty())
                return error_response(422, "MODIFIED 时必须填写 confirmed_cause（实际根因）");
        }
        db::Transaction tx(*ctx.db);
        ctx.db->exec_params(
            "UPDATE ai_diagnoses SET confirm_status = ?, confirmed_by = ? WHERE id = ?",
            {confirm_status, authed->user.username, std::to_string(id)});
        if (confirmed_cause)
            ctx.db->exec_params("UPDATE ai_diagnoses SET confirmed_cause = ? WHERE id = ?",
                                {*confirmed_cause, std::to_string(id)});
        if (repair_verification_result)
            ctx.db->exec_params(
                "UPDATE ai_diagnoses SET repair_verification_result = ? WHERE id = ?",
                {*repair_verification_result, std::to_string(id)});
        std::optional<std::string> verdict;
        if (confirm_status == "CONFIRMED") verdict = "correct";
        else if (confirm_status == "MODIFIED") verdict = "partially_correct";
        else if (confirm_status == "REJECTED") verdict = "incorrect";
        if (verdict) {
            std::optional<int64_t> wo_id;
            if (diag_row->alarm_id) {
                auto wo = ctx.db->query_one(
                    "SELECT id FROM work_orders WHERE alarm_id = ? ORDER BY id DESC LIMIT 1",
                    {std::to_string(*diag_row->alarm_id)});
                if (wo && (*wo)[0]) wo_id = std::stoll(*(*wo)[0]);
            }
            feedback::record_feedback(*ctx.db, id, wo_id, std::nullopt, verdict,
                                      std::nullopt, confirmed_cause, comment);
        }
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        auto saved = ctx.db->query_one("SELECT " + std::string(kDiagnosisCols) +
                                           " FROM ai_diagnoses WHERE id = ?",
                                       {std::to_string(id)});
        if (!saved) return error_response(500, "Internal Server Error");
        return json_response(200, diagnosis_out(*saved));
    });
}

void AiFeedbackController::pendingFeedback(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    int64_t limit = 100;
    if (!val::query_int(req, "limit", 100, 1, 500, limit, problems))
        return callback(problems_response(problems));
    auto rows = ctx.db->query(
        "SELECT f.id, f.diagnosis_id, f.work_order_id, d.device_id, d.component_name, "
        "d.symptom, d.diagnosis, f.outcome, f.actual_root_cause "
        "FROM ai_diagnosis_feedback f JOIN ai_diagnoses d ON d.id = f.diagnosis_id "
        "WHERE f.verdict = 'unrated' ORDER BY f.id DESC LIMIT ?",
        {std::to_string(limit)});
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : rows) {
        nlohmann::json item;
        item["feedback_id"] = std::stoll(*r[0]);
        item["diagnosis_id"] = std::stoll(*r[1]);
        item["work_order_id"] = r[2] ? nlohmann::json(std::stoll(*r[2])) : nlohmann::json(nullptr);
        item["device_id"] = std::stoll(*r[3]);
        item["component_name"] = r[4] ? nlohmann::json(*r[4]) : nlohmann::json(nullptr);
        item["symptom"] = r[5] ? nlohmann::json(*r[5]) : nlohmann::json(nullptr);
        item["ai_diagnosis"] = r[6] ? nlohmann::json(*r[6]) : nlohmann::json(nullptr);
        item["outcome"] = r[7] ? nlohmann::json(*r[7]) : nlohmann::json(nullptr);
        item["actual_root_cause"] = r[8] ? nlohmann::json(*r[8]) : nlohmann::json(nullptr);
        out.push_back(item);
    }
    return callback(json_response(200, out));
}

void AiFeedbackController::feedbackStats(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    std::string component_name = req->getParameter("component_name");
    if (component_name.empty()) {
        val::missing(problems, "query", "component_name", nlohmann::json(nullptr));
        return callback(problems_response(problems));
    }
    std::optional<std::string> family;
    std::string raw_family = req->getParameter("symptom_family");
    if (!raw_family.empty()) family = raw_family;
    auto stats = feedback::accuracy_stats(*ctx.db, component_name, family);
    return callback(json_response(200, stats));
}

}  // namespace aims::http
