// AI diagnosis — mirrors app/services/diagnosis_flow.py (deterministic part),
// app/services/symptom_detect.py, app/services/ai_cores.py match_diagnosis,
// app/services/repair_feedback.py calibrate_confidence.
//
// Stage 1 scope: rule-pack + statistics + builtin templates + SOP lookup +
// feedback calibration. The trained anomaly model (no model file -> skip)
// and RAG knowledge lookup (stage 3; no chunks -> empty) are explicit
// no-ops here, exactly as the Python code behaves with an empty KB.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "db.h"
#include "util_time.h"

namespace aims::diag {

struct DeviceInfo {
    int64_t id = 0;
    std::optional<int64_t> model_id;
};

struct AlarmInfo {
    int64_t id = 0;
    int64_t device_id = 0;
    std::optional<int64_t> rule_id;
    std::optional<std::string> component_name;
    std::string alarm_type = "process";
    std::string severity = "warning";
    std::string message;
    std::optional<double> value;
    std::optional<std::string> triggered_at;  // DB-format string
};

struct DiagnosisRow {
    int64_t id = 0;
    int64_t device_id = 0;
    std::optional<int64_t> alarm_id;
    std::optional<std::string> component_name;
    std::optional<std::string> symptom;
    std::optional<std::string> diagnosis;
    std::optional<double> confidence;
    std::optional<std::string> recommendation;
    std::optional<std::string> source;
    nlohmann::ordered_json evidence = nlohmann::ordered_json::object();
    std::optional<std::string> model_version;
    std::optional<std::string> rule_pack_version;
    std::optional<std::string> confirm_status;
    std::optional<std::string> confirmed_by;
    std::optional<std::string> confirmed_cause;
    std::optional<std::string> repair_verification_result;
    std::optional<std::string> created_at;  // DB-format string
};

std::optional<DiagnosisRow> load_diagnosis(db::Db &db, int64_t id);
std::optional<DeviceInfo> load_device(db::Db &db, int64_t id);
std::optional<AlarmInfo> load_alarm(db::Db &db, int64_t id);

// --- symptom detection (symptom_detect.py) ---
// Trained-model directory for the diagnosis anomaly cross-check
// (anomaly.score in diagnosis_flow.build_draft). Empty = no model lookup,
// exactly like Python when no .joblib exists. Set once from main().
void set_anomaly_models_dir(const std::string &dir);
// Returns (symptom_text or nullopt, info dict). Symptom keywords match the
// rule pack: "noise unstable spike" / "drift high_reading high" /
// "drift low_reading low".
std::pair<std::optional<std::string>, nlohmann::json> detect_symptom(
    const std::vector<double> &values);

// --- rule pack (ai_cores.match_diagnosis) ---
struct MatchedRule {
    std::string diagnosis;
    double confidence = 0.7;
    std::string recommendation;
    nlohmann::json rule_id = nullptr;  // pack rule "id" (string) or null
    std::optional<std::string> severity;
};
MatchedRule match_diagnosis(const std::string &symptom, const std::string &component_name);
std::string rule_pack_version();  // pack "version" or "unknown"

// --- repair feedback calibration (repair_feedback.py) ---
std::string symptom_family(const std::optional<std::string> &symptom);
// (calibrated confidence, note or nullopt)
std::pair<double, std::optional<std::string>> calibrate_confidence(
    db::Db &db, const std::string &component_name, const std::string &family, double base);

// --- evidence ---
std::string current_model_version(db::Db &db);  // latest ai_model_versions or "unknown"
// (usable values, bad count, calibrating/maintenance/comm_lost count)
std::tuple<std::vector<double>, int, int> gather_evidence(
    db::Db &db, int64_t device_id, const std::string &component_name,
    std::optional<util::TimePoint> as_of, int hours = 24);
// SOP pick: {id, title, sop_type, version} or null.
nlohmann::json pick_sop(db::Db &db, std::optional<int64_t> device_model_id,
                        const std::string &family);

// --- draft / persist / diagnose ---
struct Draft {
    int64_t device_id = 0;
    std::string component_name;
    std::string symptom;
    bool symptom_auto_detected = false;
    std::string diagnosis;
    double confidence = 0.4;
    std::string recommendation;
    std::string model_version = "unknown";
    std::string rule_pack_version = "unknown";
    nlohmann::ordered_json evidence = nlohmann::ordered_json::object();
};

// kb_hits override: when set (even to an empty array) the synchronous
// knowledge lookup is skipped — Python's /ai/diagnose passes kb_hits=[]
// and fills evidence["knowledge"] separately via studio_data.kb_search.
// When nullopt the alarm-type-dependent search_hybrid lookup runs
// (diagnosis_flow.kb_lookup, KB_LIMIT=3).
Draft build_draft(db::Db &db, const DeviceInfo &device, const std::string &component_name,
                  const std::optional<std::string> &symptom,
                  const std::optional<AlarmInfo> &alarm,
                  const std::optional<nlohmann::json> &kb_hits = std::nullopt);
DiagnosisRow persist(db::Db &db, const Draft &draft, std::optional<int64_t> alarm_id,
                     const std::string &source, std::optional<int64_t> user_id);
// Returns nullopt when the device is gone or the alarm has no component.
std::optional<DiagnosisRow> diagnose_alarm(db::Db &db, const AlarmInfo &alarm,
                                           const std::string &source = "alarm_auto",
                                           std::optional<int64_t> user_id = std::nullopt);

// --- work orders / evidence contract ---
std::string work_order_brief(const std::optional<AlarmInfo> &alarm,
                             const DiagnosisRow &diagnosis);
// DiagnosisResult evidence items (evidence_items_from_snapshot).
std::vector<nlohmann::json> evidence_items_from_snapshot(
    const nlohmann::ordered_json &evidence, const std::string &component_name);
bool has_grounding_evidence(const DiagnosisRow &diagnosis);

// Assemble one stored diagnosis into the DiagnosisResultSchema contract
// (diagnosis_flow.assemble_diagnosis_result).
nlohmann::json assemble_diagnosis_result(db::Db &db, const DiagnosisRow &diagnosis);

}  // namespace aims::diag
