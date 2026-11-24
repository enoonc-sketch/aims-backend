// Multi-layer anomaly detection — mirrors app/services/anomaly.py
// (MultiLayerAnomalyDetector + module-level train/score).
//
// L1 rules (frozen / limits / rate of change) -> L2 statistics (Robust Z /
// EWMA / two-sided CUSUM, k=0.5sigma, h=5sigma, reference = first half of
// the series) -> L3 multivariate (trained IsolationForest scoring +
// flow/concentration decouple heuristic, explicitly labelled heuristic)
// -> L4 context suppression (calibration / maintenance / valve switching,
// plus alarm_suppression when a DB + device are supplied).
//
// L3 IsolationForest: training stays offline in Python (sklearn); the
// trained model is exported to ONNX and scored here with ONNX Runtime
// (see onnx_if.h). Without a trained model file the L3 step is skipped,
// exactly as Python behaves when no .joblib exists. No hand-written
// lookalike IsolationForest is used anywhere.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "db.h"
#include "ts_profiler.h"
#include "util_time.h"

namespace aims::anom {

constexpr int kMinTrainingPoints = 20;  // anomaly.MIN_TRAINING_POINTS

struct OperatingContext {
    std::string device_status = "RUNNING";  // RUNNING / STANDBY / CALIBRATING / MAINTENANCE
    bool is_calibrating = false;
    bool in_maintenance_window = false;
    bool valve_switching = false;
    std::optional<std::string> quality;  // data_quality value, e.g. "calibrating"
    std::optional<double> ambient_temp;
    std::optional<double> sample_pressure;
    std::optional<double> sample_flow;
};

struct AnomalyFinding {
    std::string layer;         // L1_RULE / L2_STATISTICAL / L3_MULTIVARIATE
    std::string anomaly_type;  // DATA_FROZEN / ... / CUSUM_SHIFT / ISOLATION_FOREST
    std::string severity;      // LOW / MEDIUM / HIGH / CRITICAL
    double score = 0;
    std::string evidence_summary;
    std::string triggered_at;  // ISO-8601 with +00:00
};

struct DetectionOutput {
    std::string tag;
    bool is_anomalous = false;
    bool suppressed_by_context = false;
    std::optional<std::string> suppression_reason;
    std::vector<AnomalyFinding> findings;
    std::string quality_status = "GOOD";  // GOOD / DEGRADED
};

// Two-sided CUSUM. Returns (direction "上行"/"下行", |S|/sigma, trigger index)
// or nullopt. k = 0.5*sigma, h = 5*sigma by default.
std::optional<std::tuple<std::string, double, int64_t>> cusum(
    const std::vector<double> &arr, double mu, double sigma,
    double k_sigma = 0.5, double h_sigma = 5.0);

// pandas ewm(span=10, adjust=True).mean() final value.
double ewma_span10_last(const std::vector<double> &values);

// L4 suppression check. When db + device_id are given, alarm_suppression is
// consulted first (shelf / maintenance window), like Python.
std::pair<bool, std::optional<std::string>> check_suppression(
    const OperatingContext &context, db::Db *db = nullptr,
    std::optional<int64_t> device_id = std::nullopt,
    const std::string &tag = "",
    std::optional<int64_t> rule_id = std::nullopt);

class MultiLayerAnomalyDetector {
public:
    // models_dir: directory holding diagnosis/*.onnx (Python: models_dir /
    // "diagnosis" / device{id}_{safe}.onnx). Empty => L3 model scoring off.
    explicit MultiLayerAnomalyDetector(std::string models_dir = "");

    DetectionOutput detect(
        const std::string &tag,
        const std::vector<util::TimePoint> &timestamps,
        const std::vector<double> &values,
        const OperatingContext &context = OperatingContext(),
        const std::map<std::string, double> &limits = {},
        const std::map<std::string, std::vector<double>> &correlated_series = {},
        std::optional<int64_t> device_id = std::nullopt,
        const std::string &component_name = "",
        db::Db *db = nullptr,
        std::optional<int64_t> rule_id = std::nullopt,
        double expected_interval_sec = 60.0) const;

private:
    std::string models_dir_;
};

// --- trained-model file handling (mirrors anomaly._model_path) ---
// Safe component stem: non-alphanumeric chars become '_'.
std::string safe_component_stem(const std::string &component_name);
// <models_dir>/diagnosis/device{id}_{safe}.onnx
std::string onnx_model_path(const std::string &models_dir, int64_t device_id,
                            const std::string &component_name);
bool is_trained(const std::string &models_dir, int64_t device_id,
                const std::string &component_name);
// Score recent values against the trained ONNX model. Returns nullopt when
// no model exists or scoring fails. {anomaly_ratio, is_anomaly, n_points}.
struct IfScore {
    double anomaly_ratio = 0;
    bool is_anomaly = false;
    int64_t n_points = 0;
};
std::optional<IfScore> score_model(const std::string &models_dir,
                                   int64_t device_id,
                                   const std::string &component_name,
                                   const std::vector<double> &recent_values);

}  // namespace aims::anom
