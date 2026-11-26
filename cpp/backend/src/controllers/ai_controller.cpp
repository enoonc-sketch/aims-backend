// AiController — mirrors app/api/v1/ai.py (stage 2 subset).
#include "controllers/ai_controller.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <regex>

#ifndef _WIN32
#include <sys/utsname.h>
#endif

#include "ai_context.h"
#include "ai_cores.h"
#include "alarms_hooks.h"
#include "anomaly.h"
#include "audit.h"
#include "audit_api.h"
#include "controller_common.h"
#include "controllers/validate.h"
#include "data_chain.h"
#include "diagnosis.h"
#include "download_mirrors.h"
#include "engine_installer.h"
#include "forecasting.h"
#include "health_weights.h"  // generated: kHealthWeightsJson
#include "llm_engine.h"
#include "model_recommend.h"
#include "model_registry.h"
#include "py_packages.h"
#include "rag.h"
#include "sql_util.h"
#include "studio_data.h"
#include "system_info.h"

namespace aims::http {

namespace {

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

// --- shared helpers ---

struct SeriesPoint {
    util::TimePoint time{};
    double value = 0;
};

// _recent_series: last `hours` hours, excluding bad / calibrating /
// maintenance / comm_lost quality (uncertain still counts).
std::vector<SeriesPoint> recent_series(db::Db &db, int64_t device_id,
                                       const std::string &component,
                                       int hours) {
    util::TimePoint since =
        util::add_seconds(util::now_utc(), -static_cast<int64_t>(hours) * 3600);
    auto rows = db.query(
        "SELECT time, value FROM measurements WHERE device_id = ? AND "
        "component_name = ? AND time >= ? AND quality NOT IN ('bad', "
        "'calibrating', 'maintenance', 'comm_lost') ORDER BY time ASC",
        {std::to_string(device_id), component, util::format_db(since)});
    std::vector<SeriesPoint> out;
    for (const auto &r : rows) {
        if (!r[0] || !r[1]) continue;
        auto tp = util::parse_datetime(*r[0]);
        if (!tp) continue;
        out.push_back({*tp, std::stod(*r[1])});
    }
    return out;
}

nlohmann::json prediction_point_json(const util::TimePoint &t, double value,
                                     std::optional<double> lower,
                                     std::optional<double> upper) {
    nlohmann::json p;
    p["time"] = util::format_iso(t) + "+00:00";
    p["value"] = value;
    p["lower"] = lower ? nlohmann::json(*lower) : nlohmann::json(nullptr);
    p["upper"] = upper ? nlohmann::json(*upper) : nlohmann::json(nullptr);
    return p;
}

void persist_prediction(db::Db &db, int64_t device_id, const std::string &component,
                        int64_t horizon_hours,
                        const std::vector<nlohmann::json> &points,
                        const std::string &model_name) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto &p : points) arr.push_back(p);
    db.exec_params(
        "INSERT INTO ai_predictions (device_id, component_name, horizon_hours, "
        "predicted_values, model_name) VALUES (?, ?, ?, ?, ?)",
        {std::to_string(device_id), component, std::to_string(horizon_hours),
         arr.dump(), model_name});
}

// DiagnosisResult JSON (app/schemas/ai.py), incl. symptom_auto_detected and
// references built from evidence["knowledge"] (Python's /ai/diagnose).
nlohmann::json diagnosis_result_json(const diag::DiagnosisRow &row,
                                     const diag::Draft &draft) {
    nlohmann::json out;
    out["id"] = row.id;
    out["alarm_id"] = row.alarm_id ? nlohmann::json(*row.alarm_id) : nlohmann::json(nullptr);
    out["device_id"] = row.device_id;
    out["component_name"] = row.component_name ? nlohmann::json(*row.component_name)
                                               : nlohmann::json(draft.component_name);
    out["symptom"] = row.symptom ? nlohmann::json(*row.symptom)
                                 : nlohmann::json(draft.symptom);
    out["symptom_auto_detected"] = draft.symptom_auto_detected;
    out["diagnosis"] = row.diagnosis ? nlohmann::json(*row.diagnosis)
                                     : nlohmann::json(draft.diagnosis);
    out["confidence"] = row.confidence ? nlohmann::json(*row.confidence)
                                       : nlohmann::json(draft.confidence);
    out["recommendation"] = row.recommendation ? nlohmann::json(*row.recommendation)
                                               : nlohmann::json(draft.recommendation);
    out["created_at"] = row.created_at
                            ? nlohmann::json(sql::iso_from_db(*row.created_at))
                            : nlohmann::json(nullptr);
    out["model_version"] = row.model_version ? nlohmann::json(*row.model_version)
                                             : nlohmann::json(nullptr);
    out["rule_pack_version"] = row.rule_pack_version
                                   ? nlohmann::json(*row.rule_pack_version)
                                   : nlohmann::json(nullptr);
    out["evidence"] = draft.evidence;
    out["references"] = nlohmann::json::array();
    if (draft.evidence.contains("knowledge") && draft.evidence["knowledge"].is_array()) {
        for (const auto &h : draft.evidence["knowledge"]) {
            nlohmann::json r;
            r["document_id"] = h.value("document_id", nlohmann::json(nullptr));
            r["document_title"] = h.value("document_title", nlohmann::json(nullptr));
            r["chunk_id"] = h.value("chunk_id", nlohmann::json(nullptr));
            r["score"] = h.value("score", nlohmann::json(nullptr));
            r["excerpt"] = h.value("excerpt", nlohmann::json(nullptr));
            out["references"].push_back(r);
        }
    }
    return out;
}

// Health weights pack (cores/ai/health_weights.json), with Python's
// hard-coded fallback when the pack is missing.
struct HealthPack {
    double base_score = 100;
    std::map<std::string, double> penalties = {
        {"active_alarm_warning", 5}, {"active_alarm_critical", 15},
        {"device_status_warning", 10}, {"device_status_fault", 25},
        {"device_status_offline", 20}, {"low_data_availability", 8},
        {"trained_anomaly_detected", 12}};
    int min_expected_points_24h = 4;
};

HealthPack load_health_pack() {
    HealthPack pack;
    try {
        auto j = nlohmann::json::parse(kHealthWeightsJson);
        if (j.contains("base_score") && j["base_score"].is_number())
            pack.base_score = j["base_score"].get<double>();
        if (j.contains("penalties") && j["penalties"].is_object()) {
            for (auto &[k, v] : j["penalties"].items())
                if (v.is_number()) pack.penalties[k] = v.get<double>();
        }
        if (j.contains("min_expected_points_24h") &&
            j["min_expected_points_24h"].is_number())
            pack.min_expected_points_24h = j["min_expected_points_24h"].get<int>();
    } catch (...) {
        // Fall back to the defaults above, like Python's `pack or {...}`.
    }
    return pack;
}

double penalty_of(const HealthPack &pack, const std::string &key, double dflt) {
    auto it = pack.penalties.find(key);
    return it != pack.penalties.end() ? it->second : dflt;
}

// --- stage 3 helpers ---

// Superuser gate (deps.get_current_superuser): 403 "Superuser required".
std::optional<auth::Authenticated> require_superuser(
    const drogon::HttpRequestPtr &req, drogon::HttpResponsePtr &err_out) {
    auto authed = require_user(req, err_out);
    if (!authed) return std::nullopt;
    if (!authed->user.is_superuser) {
        err_out = error_response(403, "Superuser required");
        return std::nullopt;
    }
    return authed;
}

// First 50 code points (Python's message[:50] slices code points, not bytes).
std::string first_50_codepoints(const std::string &s) {
    size_t i = 0;
    int n = 0;
    while (i < s.size() && n < 50) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = (c < 0x80) ? 1 : (c < 0xE0) ? 2 : (c < 0xF0) ? 3 : 4;
        if (i + len > s.size()) break;
        i += len;
        ++n;
    }
    return s.substr(0, i);
}

// FastAPI bool query parsing: true/1/yes/on (case-insensitive) -> true,
// false/0/no/off -> false; anything else is a 422 bool_type problem.
bool parse_query_bool(const std::string &raw, bool &out) {
    std::string s;
    for (char c : raw) s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s == "true" || s == "1" || s == "yes" || s == "on") {
        out = true;
        return true;
    }
    if (s == "false" || s == "0" || s == "no" || s == "off") {
        out = false;
        return true;
    }
    return false;
}

std::string machine_arch() {
#ifdef _WIN32
    const char *arch = std::getenv("PROCESSOR_ARCHITECTURE");
    return arch ? arch : "unknown";
#else
    struct utsname u;
    if (uname(&u) == 0) return u.machine;
    return "unknown";
#endif
}

// Upsert one system_settings row (key is the primary key).
void upsert_setting(db::Db &db, const std::string &key, const std::string &value) {
    auto existing = db.query_scalar("SELECT value FROM system_settings WHERE key = ?", {key});
    if (existing) {
        db.exec_params("UPDATE system_settings SET value = ? WHERE key = ?",
                       {value, key});
    } else {
        db.exec_params("INSERT INTO system_settings (key, value) VALUES (?, ?)",
                       {key, value});
    }
}

}  // namespace

void AiController::predict(const drogon::HttpRequestPtr &req,
                           std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.run", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        std::string component;
        int64_t horizon_hours = 24;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        ok = val::req_string(*body, "component_name", component, problems) && ok;
        std::optional<int64_t> h_opt;
        if (body->contains("horizon_hours") && (*body)["horizon_hours"].is_null()) {
            // Explicit null fails a defaulted (non-Optional) field in Pydantic.
            val::add_problem(problems, "int_type",
                             nlohmann::json::array({"body", "horizon_hours"}),
                             "Input should be a valid integer", nullptr);
            ok = false;
        } else {
            ok = val::opt_int(*body, "horizon_hours", h_opt, problems) && ok;
        }
        if (h_opt) horizon_hours = *h_opt;
        if (!ok) return problems_response(problems);
        auto device = chain::load_device(*ctx.db, device_id);
        if (!device) return error_response(404, "Device not found");

        auto rows = recent_series(*ctx.db, device_id, component, 24 * 7);
        std::vector<util::TimePoint> timestamps;
        std::vector<double> values;
        for (const auto &r : rows) {
            timestamps.push_back(r.time);
            values.push_back(r.value);
        }
        util::TimePoint now = util::now_utc();

        auto legacy_fallback = [&](const std::vector<std::string> &reasons) {
            fc::LegacyForecast lf = fc::forecast(values, (int)horizon_hours);
            std::vector<nlohmann::json> points;
            for (int64_t h = 1; h <= horizon_hours; ++h) {
                std::optional<double> lo, up;
                if (h - 1 < (int64_t)lf.lower.size()) lo = lf.lower[h - 1];
                if (h - 1 < (int64_t)lf.upper.size()) up = lf.upper[h - 1];
                points.push_back(prediction_point_json(
                    util::add_seconds(now, h * 3600), lf.preds[h - 1], lo, up));
            }
            db::Transaction tx(*ctx.db);
            persist_prediction(*ctx.db, device_id, component, horizon_hours, points,
                               lf.model_name);
            tx.commit();
            nlohmann::json out;
            out["device_id"] = device_id;
            out["component_name"] = component;
            out["horizon_hours"] = horizon_hours;
            out["model_name"] = lf.model_name;
            out["trend"] = lf.trend;
            out["predicted_values"] = points;
            out["model_version"] = nullptr;
            out["validation_metrics"] = nlohmann::json::object();
            out["data_quality_status"] = "DEGRADED";
            out["applicable_conditions"] =
                "数据未通过 VerifiedForecastingEngine 质量门控，已回退旧 forecast()";
            out["rejection_reasons"] = reasons;
            return json_response(200, out);
        };

        // Infer the sampling interval (median of positive diffs).
        std::vector<double> diffs;
        for (size_t i = 1; i < timestamps.size(); ++i) {
            double d = static_cast<double>(util::to_epoch_seconds(timestamps[i]) -
                                           util::to_epoch_seconds(timestamps[i - 1]));
            if (d > 0) diffs.push_back(d);
        }
        double inferred_interval = 3600.0;
        if (!diffs.empty()) {
            std::sort(diffs.begin(), diffs.end());
            size_t n = diffs.size();
            inferred_interval = n % 2 == 1
                                    ? diffs[n / 2]
                                    : (diffs[n / 2 - 1] + diffs[n / 2]) / 2.0;
        }
        double horizon_sec = static_cast<double>(horizon_hours) * 3600.0;
        double engine_interval = std::max(inferred_interval, horizon_sec / 500.0);
        int horizon_steps =
            std::max(1, (int)std::ceil(horizon_sec / engine_interval));

        fc::EngineOutput engine_out;
        try {
            engine_out = fc::VerifiedForecastingEngine().forecast(
                std::to_string(device_id) + ":" + component, timestamps, values,
                horizon_steps, engine_interval);
        } catch (...) {
            return legacy_fallback({"VerifiedForecastingEngine 执行异常，已回退旧 forecast()"});
        }

        if (engine_out.data_quality_status == "REJECTED") {
            bool frozen = false;
            for (const auto &r : engine_out.rejection_reasons)
                if (r.find("冻结") != std::string::npos) frozen = true;
            if (frozen) {
                // Frozen series: hard reject — no prediction, no record.
                nlohmann::json out;
                out["device_id"] = device_id;
                out["component_name"] = component;
                out["horizon_hours"] = horizon_hours;
                out["model_name"] = engine_out.model_name;
                out["trend"] = nullptr;
                out["predicted_values"] = nlohmann::json::array();
                out["model_version"] = engine_out.model_version;
                out["validation_metrics"] = nlohmann::json::object();
                out["data_quality_status"] = "REJECTED";
                out["applicable_conditions"] = engine_out.applicable_conditions;
                out["rejection_reasons"] = engine_out.rejection_reasons;
                return json_response(200, out);
            }
            return legacy_fallback(engine_out.rejection_reasons);
        }

        // Sample the engine grid down to horizon_hours hourly points.
        int n = (int)engine_out.forecasts.size();
        int64_t h_count = horizon_hours;
        std::vector<nlohmann::json> points;
        for (int64_t h = 1; h <= h_count; ++h) {
            int idx = std::min(n - 1, (int)std::nearbyint((h * n) / (double)h_count) - 1);
            if (idx < 0) idx = 0;
            const auto &ep = engine_out.forecasts[idx];
            points.push_back(prediction_point_json(util::add_seconds(now, h * 3600),
                                                   ep.predicted_value, ep.lower_bound,
                                                   ep.upper_bound));
        }
        std::vector<double> point_values;
        for (const auto &p : points) point_values.push_back(p["value"].get<double>());
        db::Transaction tx(*ctx.db);
        persist_prediction(*ctx.db, device_id, component, horizon_hours, points,
                           engine_out.model_name);
        tx.commit();
        nlohmann::json metrics = nlohmann::json::object();
        for (const auto &[k, v] : engine_out.validation_metrics) metrics[k] = v;
        nlohmann::json out;
        out["device_id"] = device_id;
        out["component_name"] = component;
        out["horizon_hours"] = horizon_hours;
        out["model_name"] = engine_out.model_name;
        out["trend"] = fc::trend_label(values, point_values);
        out["predicted_values"] = points;
        out["model_version"] = engine_out.model_version;
        out["validation_metrics"] = metrics;
        out["data_quality_status"] = engine_out.data_quality_status;
        out["applicable_conditions"] = engine_out.applicable_conditions;
        out["rejection_reasons"] = nlohmann::json::array();
        return json_response(200, out);
    });
}

void AiController::diagnose(const drogon::HttpRequestPtr &req,
                            std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.run", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        std::string component;
        std::optional<std::string> symptom;
        std::optional<int64_t> alarm_id;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        ok = val::req_string(*body, "component_name", component, problems) && ok;
        ok = val::optional_string(*body, "symptom", 1000, symptom, problems) && ok;
        ok = val::opt_int(*body, "alarm_id", alarm_id, problems) && ok;
        if (!ok) return problems_response(problems);
        auto device = diag::load_device(*ctx.db, device_id);
        if (!device) return error_response(404, "Device not found");
        std::optional<diag::AlarmInfo> alarm;
        if (alarm_id) {
            alarm = diag::load_alarm(*ctx.db, *alarm_id);
            if (!alarm) return error_response(404, "Alarm not found");
            if (alarm->device_id != device_id)
                return error_response(422, "alarm_id does not belong to device_id");
        }
        // kb_hits=[]: the knowledge base is bound below via kb_search
        // (async retrieval in Python), not the synchronous lookup.
        db::Transaction tx(*ctx.db);
        diag::Draft draft;
        diag::DiagnosisRow row;
        try {
            draft = diag::build_draft(*ctx.db, *device, component, symptom, alarm,
                                      nlohmann::json::array());
            std::string symptom_text = draft.symptom;
            // LLM enrichment: real local model if downloaded, else external
            // API if configured. Replaces the diagnosis text and bumps
            // confidence by 0.1, capped at 0.95.
            auto llm = llm::chat_local(
                *ctx.db, ctx.settings,
                "Refine this analyzer diagnosis briefly.\nDevice=" +
                    std::to_string(device_id) + ", component=" + component +
                    ", symptom=" + symptom_text + ".\nRule pack says: " + draft.diagnosis +
                    "\nRecommendation: " + draft.recommendation,
                std::string("You are an industrial analyzer fault-diagnosis assistant. "
                            "Be concise and concrete."));
            if (llm) {
                draft.diagnosis = *llm;
                draft.confidence = std::min(0.95, draft.confidence + 0.1);
            }
            // Bind the diagnosis to the knowledge base.
            auto kb = studio::kb_search(*ctx.db, ctx.settings,
                                        component + " " + symptom_text + " analyzer", 3);
            nlohmann::json knowledge = nlohmann::json::array();
            for (const auto &h : kb) knowledge.push_back(h);
            draft.evidence["knowledge"] = knowledge;
            // kb_search hits carry no trace; with kb_hits=[] the draft's
            // rag_trace_id is null, exactly as Python's /ai/diagnose.
            draft.evidence["rag_trace_id"] = nlohmann::json(nullptr);
            row = diag::persist(*ctx.db, draft, alarm_id,
                                alarm ? "alarm_manual" : "manual", authed->user.id);
            if (alarm) hooks::refresh_open_work_order(*ctx.db, *alarm, row);
        } catch (const std::exception &) {
            return error_response(500, "Internal Server Error");
        }
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        auto saved = diag::load_diagnosis(*ctx.db, row.id);
        if (!saved) return error_response(500, "Internal Server Error");
        return json_response(200, diagnosis_result_json(*saved, draft));
    });
}

void AiController::trainDiagnosis(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.admin", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        std::string component;
        int64_t days = 30;
        // device_id / component_name / days arrive as query params on this
        // endpoint (FastAPI: plain function parameters, not a body model).
        bool ok = val::query_int(req, "device_id", std::nullopt, std::nullopt,
                                 std::nullopt, device_id, problems, true);
        std::string raw_comp = req->getParameter("component_name");
        if (raw_comp.empty()) {
            val::missing(problems, "query", "component_name",
                         nlohmann::json(nullptr));
            ok = false;
        } else {
            component = raw_comp;
        }
        ok = val::query_int(req, "days", 30, std::nullopt, std::nullopt, days,
                            problems) &&
             ok;
        if (!ok) return problems_response(problems);
        auto device = chain::load_device(*ctx.db, device_id);
        if (!device) return error_response(404, "Device not found");
        auto values_rows = recent_series(*ctx.db, device_id, component, 24 * (int)days);
        if ((int)values_rows.size() < anom::kMinTrainingPoints) {
            return error_response(422, "Not enough history to train (" +
                                           std::to_string(values_rows.size()) +
                                           " points, need " +
                                           std::to_string(anom::kMinTrainingPoints) +
                                           "+). Try a longer `days` window or wait for more data.");
        }
        // Training itself stays offline in Python (sklearn IsolationForest,
        // exported to ONNX — see cpp/tests/export_if_onnx.py). This endpoint
        // validates exactly like Python (404 / 422 above) and reports the
        // handoff instead of pretending a model was trained.
        return error_response(
            501, "Anomaly model training runs offline with the Python trainer "
                 "(sklearn IsolationForest, exported to ONNX for C++ scoring); "
                 "the C++ backend cannot train it in-process.");
    });
}

void AiController::healthScore(const drogon::HttpRequestPtr &req,
                               std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                               const std::string &device_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!val::path_int(device_id, "device_id", id, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto device = chain::load_device(*ctx.db, id);
    if (!device) return callback(error_response(404, "Device not found"));
    HealthPack pack = load_health_pack();
    nlohmann::json factors;
    double score = pack.base_score;
    auto dev_row = ctx.db->query_one(
        "SELECT status, health_score FROM devices WHERE id = ?",
        {std::to_string(id)});
    std::string status;
    double stored_health = 100;
    if (dev_row) {
        if ((*dev_row)[0]) status = *(*dev_row)[0];
        if ((*dev_row)[1]) stored_health = std::stod(*(*dev_row)[1]);
    }
    factors["base_health_score"] = stored_health;
    std::string st = status;
    std::transform(st.begin(), st.end(), st.begin(), ::tolower);
    std::string key = "device_status_" + st;
    auto pit = pack.penalties.find(key);
    if (pit != pack.penalties.end()) {
        score -= pit->second;
        factors["status"] = st;
        factors["status_penalty"] = pit->second;
    }
    auto active = ctx.db->query(
        "SELECT severity FROM alarms WHERE device_id = ? AND status = 'active'",
        {std::to_string(id)});
    int warn_n = 0, crit_n = 0;
    for (const auto &r : active) {
        if (!r[0]) continue;
        std::string sev = *r[0];
        std::transform(sev.begin(), sev.end(), sev.begin(), ::tolower);
        if (sev == "warning") ++warn_n;
        if (sev == "critical") ++crit_n;
    }
    double wpen = penalty_of(pack, "active_alarm_warning", 5) * warn_n;
    double cpen = penalty_of(pack, "active_alarm_critical", 15) * crit_n;
    score -= wpen + cpen;
    factors["alarms_warning"] = warn_n;
    factors["alarms_critical"] = crit_n;
    factors["alarm_penalty"] = wpen + cpen;
    util::TimePoint since24 = util::add_seconds(util::now_utc(), -24 * 3600);
    auto cnt = ctx.db->query_scalar(
        "SELECT COUNT(*) FROM measurements WHERE device_id = ? AND time >= ?",
        {std::to_string(id), util::format_db(since24)});
    int recent_count = cnt ? std::stoi(*cnt) : 0;
    factors["recent_measurement_count_24h"] = recent_count;
    if (recent_count < pack.min_expected_points_24h) {
        double dpen = penalty_of(pack, "low_data_availability", 8);
        score -= dpen;
        factors["data_availability_penalty"] = dpen;
    }
    // Trained anomaly-model penalty (ONNX model present => trained).
    std::string models_dir;
    const char *env_models = std::getenv("AIMS_MODELS_DIR");
    models_dir = env_models && *env_models ? env_models : "cores/models";
    auto comps = ctx.db->query(
        "SELECT DISTINCT component_name FROM measurements WHERE device_id = ? "
        "AND time >= ?",
        {std::to_string(id), util::format_db(since24)});
    double anomaly_penalty = 0.0;
    std::vector<std::string> anomalous_components;
    int checked = 0;
    for (const auto &r : comps) {
        if (checked >= 25) break;
        if (!r[0]) continue;
        std::string comp = *r[0];
        ++checked;
        if (!anom::is_trained(models_dir, id, comp)) continue;
        auto rows = recent_series(*ctx.db, id, comp, 24);
        std::vector<double> vals;
        for (const auto &p : rows) vals.push_back(p.value);
        if (vals.empty()) continue;
        auto res = anom::score_model(models_dir, id, comp, vals);
        if (res && res->is_anomaly) {
            anomaly_penalty += penalty_of(pack, "trained_anomaly_detected", 12) *
                               res->anomaly_ratio;
            anomalous_components.push_back(comp);
        }
    }
    if (anomaly_penalty != 0.0) {
        score -= anomaly_penalty;
        factors["anomaly_penalty"] = tsprof::py_round(anomaly_penalty, 2);
        factors["anomalous_components"] = anomalous_components;
    }
    score = std::max(0.0, std::min(100.0, score));
    score = tsprof::py_round(0.5 * score + 0.5 * stored_health, 2);
    db::Transaction tx(*ctx.db);
    ctx.db->exec_params(
        "INSERT INTO ai_health_scores (device_id, score, factors) VALUES (?, ?, ?)",
        {std::to_string(id), tsprof::py_float_str(score), factors.dump()});
    tx.commit();
    nlohmann::json out;
    out["device_id"] = id;
    out["score"] = score;
    out["factors"] = factors;
    return callback(json_response(200, out));
}

// --- stage 3: chat / cores / models / engines ---------------------------

void AiController::chat(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.run", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::string message;
        std::optional<int64_t> session_id;
        std::optional<bool> use_rag;
        std::optional<int64_t> device_id;
        bool ok = val::req_string(*body, "message", message, problems);
        ok = val::opt_int(*body, "session_id", session_id, problems) && ok;
        ok = val::opt_bool(*body, "use_rag", use_rag, problems, false) && ok;
        ok = val::opt_int(*body, "device_id", device_id, problems) && ok;
        if (!ok) return problems_response(problems);

        db::Transaction tx(*ctx.db);
        int64_t sid = 0;
        if (session_id) {
            auto row = ctx.db->query_one(
                "SELECT id FROM ai_chat_sessions WHERE id = ?", {std::to_string(*session_id)});
            if (row) sid = *session_id;
        }
        if (sid == 0) {
            ctx.db->exec_params("INSERT INTO ai_chat_sessions (title, user_id) VALUES (?, ?)",
                                {first_50_codepoints(message), std::to_string(authed->user.id)});
            auto row = ctx.db->query_one("SELECT last_insert_rowid()");
            if (!row || !(*row)[0]) return error_response(500, "Internal Server Error");
            sid = std::stoll(*(*row)[0]);
        }
        ctx.db->exec_params(
            "INSERT INTO ai_chat_messages (session_id, role, content) VALUES (?, ?, ?)",
            {std::to_string(sid), "user", message});

        std::string live_context = ctx::gather_live_context(*ctx.db, message, device_id);
        std::string answer;
        std::vector<std::string> sources;
        if (use_rag.value_or(false)) {
            auto [ans, srcs] = rag::rag_answer(*ctx.db, ctx.settings, message, 5, live_context);
            answer = ans;
            sources = srcs;
        } else {
            auto prompts = ai_cores::prompts(ctx.settings.models_dir);
            std::optional<std::string> system;
            if (prompts.contains("system_chat") && prompts["system_chat"].is_string())
                system = prompts["system_chat"].get<std::string>();
            std::string prompt =
                "以下是平台当前的实时数据，回答问题时请参考（如与问题无关可忽略）：\n\n" +
                live_context + "\n\n用户问题：" + message;
            auto llm_answer = llm::chat_local(*ctx.db, ctx.settings, prompt, system);
            if (llm_answer) {
                answer = *llm_answer;
            } else {
                auto reason = llm::unavailable_reason("llm");
                std::string preamble = "Offline AI-core mode.";
                if (prompts.contains("offline_preamble") &&
                    prompts["offline_preamble"].is_string())
                    preamble = prompts["offline_preamble"].get<std::string>();
                answer = preamble + (reason ? " (" + *reason + ")" : "") +
                         " Download a local LLM in AI Center → 模型下载, set use_rag=true to "
                         "use the knowledge base, or configure AI_API_KEY for an external LLM.";
                if (!live_context.empty())
                    answer += "\n\n以下是与你的问题相关的平台实时数据：\n" + live_context;
            }
        }
        nlohmann::json sources_json = sources.empty() ? nlohmann::json(nullptr)
                                                      : nlohmann::json(sources);
        ctx.db->exec_params(
            "INSERT INTO ai_chat_messages (session_id, role, content, sources) "
            "VALUES (?, ?, ?, ?)",
            {std::to_string(sid), "assistant", answer,
             sources_json.is_null()
                 ? std::nullopt
                 : std::optional<std::string>(sources_json.dump())});
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        nlohmann::json out;
        out["session_id"] = sid;
        out["answer"] = answer;
        out["reply"] = answer;
        out["sources"] = sources;
        return json_response(200, out);
    });
}

void AiController::coresInfo(const drogon::HttpRequestPtr &req,
                             std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    auto cores = ai_cores::list_ai_cores(ctx.settings.models_dir);
    auto pack_name = [&](const std::string &name) -> nlohmann::json {
        auto pack = ai_cores::load_json_core(ctx.settings.models_dir, name);
        if (pack.contains("name") && pack["name"].is_string()) return pack["name"];
        return nlohmann::json(nullptr);
    };
    bool available = false;
    for (const auto &c : cores)
        if (c.value("available", false)) available = true;
    nlohmann::json out;
    out["available"] = available;
    out["cores"] = cores;
    out["diagnosis_pack"] = pack_name("diagnosis_rules.json");
    out["health_pack"] = pack_name("health_weights.json");
    out["prompt_pack"] = pack_name("rag_prompts.json");
    out["prediction_pack"] = pack_name("prediction_baseline.json");
    return callback(json_response(200, out));
}

void AiController::listCores(const drogon::HttpRequestPtr &req,
                             std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    return callback(json_response(
        200, ai_cores::list_core_packs_from_db(*ctx.db, ctx.settings.models_dir)));
}

void AiController::downloadCore(const drogon::HttpRequestPtr &req,
                                std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                const std::string &core_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.admin", err);
        if (!authed) return err;
        uid = authed->user.id;
        try {
            auto out = ai_cores::download_core_to_db(*ctx.db, ctx.settings.models_dir, core_id);
            return json_response(200, out);
        } catch (const std::exception &e) {
            std::string msg = e.what();
            if (msg.rfind("unknown core", 0) == 0)
                return error_response(404, "Unknown core id: " + core_id);
            if (msg.rfind("local core missing", 0) == 0)
                return error_response(404, msg);
            return error_response(502, "Download failed: " + msg);
        }
    });
}

void AiController::downloadAllCores(const drogon::HttpRequestPtr &req,
                                    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.admin", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json results = nlohmann::json::array();
        for (const auto &entry : ai_cores::load_manifest(ctx.settings.models_dir)) {
            try {
                results.push_back(ai_cores::download_core_to_db(*ctx.db, ctx.settings.models_dir,
                                                                 entry.id));
            } catch (const std::exception &e) {
                nlohmann::json row;
                row["id"] = entry.id;
                row["name"] = entry.name.empty() ? nlohmann::json(nullptr)
                                                 : nlohmann::json(entry.name);
                row["in_db"] = false;
                row["error"] = e.what();
                results.push_back(row);
            }
        }
        return json_response(200, results);
    });
}

void AiController::getDownloadMirrors(const drogon::HttpRequestPtr &req,
                                      std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    return callback(json_response(200, dl::describe(dl::get_config(ctx.db))));
}

void AiController::updateDownloadMirrors(const drogon::HttpRequestPtr &req,
                                         std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.admin", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<std::string> mode, ghproxy_base, hf_mirror_base;
        bool ok = val::optional_string(*body, "mode", std::string::npos, mode, problems);
        ok = val::optional_string(*body, "ghproxy_base", std::string::npos, ghproxy_base,
                                  problems) &&
             ok;
        ok = val::optional_string(*body, "hf_mirror_base", std::string::npos, hf_mirror_base,
                                  problems) &&
             ok;
        if (!ok) return problems_response(problems);
        if (!mode && !ghproxy_base && !hf_mirror_base)
            return json_response(200, dl::describe(dl::get_config(ctx.db)));
        // Registry validation: mode must be one of the three choices.
        if (mode && *mode != "auto" && *mode != "mirror_first" && *mode != "primary_only")
            return error_response(422, "设置值不合法：download.mirror_mode 只能是以下之一："
                                       "auto / mirror_first / primary_only（收到 '" +
                                           *mode + "'）");
        std::vector<std::string> keys;
        db::Transaction tx(*ctx.db);
        if (mode) {
            upsert_setting(*ctx.db, dl::kSettingMode, dl::normalize_mode(mode));
            keys.push_back(dl::kSettingMode);
        }
        if (ghproxy_base) {
            upsert_setting(*ctx.db, dl::kSettingGhproxy, *ghproxy_base);
            keys.push_back(dl::kSettingGhproxy);
        }
        if (hf_mirror_base) {
            upsert_setting(*ctx.db, dl::kSettingHfMirror, *hf_mirror_base);
            keys.push_back(dl::kSettingHfMirror);
        }
        std::sort(keys.begin(), keys.end());
        nlohmann::json detail;
        detail["keys"] = keys;
        audit::record(*ctx.db, authed->user.id, "SETTING_UPSERT", "system_settings",
                      "download-mirrors", detail.dump(), client_ip(req));
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        // Effective config: env overrides still win where set.
        return json_response(200, dl::describe(dl::get_config(ctx.db)));
    });
}

void AiController::engineInfo(const drogon::HttpRequestPtr &req,
                              std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    bool installed = llm::llama_backend_available();
    std::string lib_path = llm::llama_library_path();
    nlohmann::json native = engine::list_engines(ctx.settings.models_dir);
    nlohmann::json native_installed = nlohmann::json::array();
    for (const auto &e : native)
        if (e.value("installed", false)) native_installed.push_back(e);
    auto hw = sysinfo::get_system_info();
    nlohmann::json out;
    out["engine"] = "llama.cpp (llama-cpp-python)";
    out["version"] = installed ? nlohmann::json(llm::kLlamaCppPythonVersion)
                               : nlohmann::json(nullptr);
    nlohmann::json path_json = nullptr;
    if (!lib_path.empty()) {
        auto slash = lib_path.rfind('/');
        path_json = slash == std::string::npos ? lib_path : lib_path.substr(0, slash);
    }
    out["path"] = path_json;
    out["arch"] = machine_arch();
    out["installed"] = installed;
    out["native_engines"] = native;
    out["native_installed"] = native_installed;
    out["status"] = llm::status_json(*ctx.db, ctx.settings);
    nlohmann::json params;
    params["ctx"] = ctx.settings.ai_local_llm_ctx;
    params["threads"] = ctx.settings.ai_local_llm_threads;
    params["gpu_layers"] = ctx.settings.ai_local_llm_gpu_layers;
    params["max_tokens"] = ctx.settings.ai_local_llm_max_tokens;
    out["params"] = params;
    nlohmann::json hardware;
    hardware["cpu_cores"] = hw["cpu_cores"];
    hardware["total_ram_gb"] = hw["total_ram_gb"];
    hardware["available_ram_gb"] = hw["available_ram_gb"];
    hardware["gpu_detected"] = hw["gpu_detected"];
    hardware["gpu_source"] = hw["gpu_source"];
    out["hardware"] = hardware;
    return callback(json_response(200, out));
}

void AiController::modelsStatus(const drogon::HttpRequestPtr &req,
                                std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    return callback(json_response(200, llm::status_json(*ctx.db, ctx.settings)));
}

void AiController::modelsRecommend(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    bool ok = true;
    std::string prefer = req->getParameter("prefer");
    if (prefer.empty()) prefer = "small";
    if (prefer != "small" && prefer != "quality") {
        val::add_problem(problems, "string_pattern_mismatch", val::loc("query", "prefer"),
                         "String should match pattern '^(small|quality)$'", prefer,
                         nlohmann::json{{"pattern", "^(small|quality)$"}});
        ok = false;
    }
    std::string lang = req->getParameter("lang");
    if (lang.empty()) lang = "zh";
    if (lang != "zh" && lang != "en") {
        val::add_problem(problems, "string_pattern_mismatch", val::loc("query", "lang"),
                         "String should match pattern '^(zh|en)$'", lang,
                         nlohmann::json{{"pattern", "^(zh|en)$"}});
        ok = false;
    }
    double max_params_b = 4.0;
    std::string raw_max = req->getParameter("max_params_b");
    if (!raw_max.empty()) {
        try {
            size_t used = 0;
            max_params_b = std::stod(raw_max, &used);
            if (used != raw_max.size()) throw std::invalid_argument("trailing");
        } catch (...) {
            val::add_problem(problems, "float_parsing", val::loc("query", "max_params_b"),
                             "Input should be a valid number, unable to parse string as a number",
                             raw_max);
            ok = false;
        }
        if (ok && max_params_b <= 0) {
            val::add_problem(problems, "greater_than", val::loc("query", "max_params_b"),
                             "Input should be greater than 0", raw_max,
                             nlohmann::json{{"gt", 0}});
            ok = false;
        }
        if (ok && max_params_b > 70) {
            val::add_problem(problems, "less_than_equal", val::loc("query", "max_params_b"),
                             "Input should be less than or equal to 70", raw_max,
                             nlohmann::json{{"le", 70}});
            ok = false;
        }
    }
    bool diversify = true, overseas_first = false;
    std::string raw_div = req->getParameter("diversify");
    if (!raw_div.empty() && !parse_query_bool(raw_div, diversify)) {
        val::add_problem(problems, "bool_type", val::loc("query", "diversify"),
                         "Input should be a valid boolean", raw_div);
        ok = false;
    }
    std::string raw_ov = req->getParameter("overseas_first");
    if (!raw_ov.empty() && !parse_query_bool(raw_ov, overseas_first)) {
        val::add_problem(problems, "bool_type", val::loc("query", "overseas_first"),
                         "Input should be a valid boolean", raw_ov);
        ok = false;
    }
    if (!ok) return callback(problems_response(problems));
    return callback(json_response(200, recommend::recommend_models(
                                           *ctx.db, ctx.settings.models_dir, prefer, lang,
                                           max_params_b, diversify, overseas_first)));
}

void AiController::setActiveModel(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.admin", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::string kind, core_id;
        bool ok = val::req_string(*body, "kind", kind, problems);
        ok = val::req_string(*body, "core_id", core_id, problems) && ok;
        if (!ok) return problems_response(problems);
        if (kind != "llm" && kind != "embedding")
            return error_response(400, "kind must be 'llm' or 'embedding'");
        auto entry = ai_cores::get_manifest_entry(ctx.settings.models_dir, core_id);
        if (!entry || ai_cores::entry_kind(*entry) != kind)
            return error_response(404, "No " + kind + " model with id " + core_id);
        if (!ai_cores::get_model_path(*ctx.db, ctx.settings.models_dir, core_id))
            return error_response(409, core_id +
                                           " has not been downloaded yet — download it first.");
        registry::set_active(ctx.settings.models_dir, kind, core_id);
        llm::unload(kind);
        return json_response(200, llm::status_json(*ctx.db, ctx.settings));
    });
}

void AiController::unloadCore(const drogon::HttpRequestPtr &req,
                              std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                              const std::string &core_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.admin", err);
        if (!authed) return err;
        uid = authed->user.id;
        try {
            auto out = ai_cores::unload_model(*ctx.db, ctx.settings.models_dir, core_id,
                                              ctx.settings);
            return json_response(200, out["status"]);
        } catch (const ai_cores::ModelDeleteError &e) {
            return error_response(400, e.what());
        } catch (const std::exception &e) {
            std::string msg = e.what();
            if (msg.rfind("unknown core", 0) == 0)
                return error_response(404, "Unknown core id: " + core_id);
            return error_response(500, "Internal Server Error");
        }
    });
}

void AiController::deleteCore(const drogon::HttpRequestPtr &req,
                              std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                              const std::string &core_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_superuser(req, err);
        if (!authed) return err;
        uid = authed->user.id;
        bool confirm = false;
        std::string raw = req->getParameter("confirm");
        if (!raw.empty()) parse_query_bool(raw, confirm);
        if (!confirm)
            return error_response(
                400, "删除模型是破坏性操作：请带 ?confirm=true 重新请求（模型文件将被移除，可重新下载）");
        try {
            auto out = ai_cores::delete_model(*ctx.db, ctx.settings.models_dir, core_id,
                                              ctx.settings);
            out.erase("status");
            return json_response(200, out);
        } catch (const ai_cores::ModelDeleteError &e) {
            return error_response(409, e.what());
        } catch (const std::exception &e) {
            std::string msg = e.what();
            if (msg.rfind("unknown core", 0) == 0)
                return error_response(404, "Unknown core id: " + core_id);
            return error_response(500, "Internal Server Error");
        }
    });
}

void AiController::scanLocal(const drogon::HttpRequestPtr &req,
                             std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_superuser(req, err);
        if (!authed) return err;
        uid = authed->user.id;
        auto out = ai_cores::scan_local_models(*ctx.db, ctx.settings.models_dir);
        return json_response(200, out);
    });
}

void AiController::coreContent(const drogon::HttpRequestPtr &req,
                               std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                               const std::string &core_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    auto content = ai_cores::get_core_pack_content(*ctx.db, core_id);
    if (!content) return callback(error_response(404, "Core not downloaded to database yet"));
    return callback(json_response(200, *content));
}

void AiController::listPackages(const drogon::HttpRequestPtr &req,
                                std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    return callback(json_response(200, pypkg::list_packages(llm::llama_backend_available())));
}

void AiController::installPackage(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                  const std::string &package_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_superuser(req, err);
        if (!authed) return err;
        uid = authed->user.id;
        (void)package_id;
        // The native binary has no pip environment: the frozen-EXE branch
        // of the Python endpoint fires first, before the package whitelist.
        return error_response(
            400, "离线安装版不支持在线安装 AI 依赖包。请使用对应版本的完整安装包。");
    });
}

void AiController::listEngines(const drogon::HttpRequestPtr &req,
                               std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ai", err)) return callback(err);
    AppContext &ctx = app_context();
    // NativeEngineOut adds `version` (null when uninstalled); the raw
    // service dicts used by GET /ai/engine do not carry it.
    auto engines = engine::list_engines(ctx.settings.models_dir);
    for (auto &e : engines)
        e["version"] = e.value("version", nlohmann::json(nullptr));
    return callback(json_response(200, engines));
}

void AiController::installEngine(const drogon::HttpRequestPtr &req,
                                 std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                 const std::string &engine_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_superuser(req, err);
        if (!authed) return err;
        uid = authed->user.id;
        try {
            auto out = engine::install_engine(engine_id, ctx.settings.models_dir);
            return json_response(200, out);
        } catch (const engine::EngineInstallError &e) {
            std::string msg = e.what();
            if (msg.rfind("下载", 0) == 0 || msg.rfind("在 llama.cpp", 0) == 0 ||
                msg.rfind("引擎包", 0) == 0)
                return error_response(502, msg);
            return error_response(400, msg);
        }
    });
}

void AiController::uninstallEngine(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                   const std::string &engine_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_superuser(req, err);
        if (!authed) return err;
        uid = authed->user.id;
        bool confirm = false;
        std::string raw = req->getParameter("confirm");
        if (!raw.empty()) parse_query_bool(raw, confirm);
        if (!confirm) return error_response(400, "卸载需显式传 confirm=true");
        try {
            auto out = engine::uninstall_engine(engine_id, ctx.settings.models_dir);
            return json_response(200, out);
        } catch (const engine::EngineInstallError &e) {
            return error_response(400, e.what());
        }
    });
}

}  // namespace aims::http
