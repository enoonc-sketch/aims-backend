// Multi-layer anomaly detection — mirrors app/services/anomaly.py.
#include "anomaly.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

#include "alarm_suppression.h"
#include "onnx_if.h"

namespace aims::anom {

namespace {

std::string fmt2(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    return buf;
}
std::string fmt3(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.3f", v);
    return buf;
}

double pearson(const std::vector<double> &x, const std::vector<double> &y) {
    double mx = tsprof::mean_of(x), my = tsprof::mean_of(y);
    double sxy = 0, sxx = 0, syy = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        sxy += (x[i] - mx) * (y[i] - my);
        sxx += (x[i] - mx) * (x[i] - mx);
        syy += (y[i] - my) * (y[i] - my);
    }
    if (sxx <= 0 || syy <= 0) return 0.0;
    return sxy / std::sqrt(sxx * syy);
}

}  // namespace

std::optional<std::tuple<std::string, double, int64_t>> cusum(
    const std::vector<double> &arr, double mu, double sigma, double k_sigma,
    double h_sigma) {
    double k = k_sigma * sigma;
    double h = h_sigma * sigma;
    double s_pos = 0.0, s_neg = 0.0;
    for (size_t i = 0; i < arr.size(); ++i) {
        s_pos = std::max(0.0, s_pos + (arr[i] - mu - k));
        s_neg = std::min(0.0, s_neg + (arr[i] - mu + k));
        if (s_pos > h) return std::make_tuple("上行", s_pos / sigma, (int64_t)i);
        if (s_neg < -h) return std::make_tuple("下行", std::fabs(s_neg) / sigma, (int64_t)i);
    }
    return std::nullopt;
}

double ewma_span10_last(const std::vector<double> &values) {
    // pandas ewm(span=10, adjust=True): alpha = 2/(span+1); weights (1-a)^i.
    const double alpha = 2.0 / 11.0;
    double num = 0, den = 0;
    for (size_t i = 0; i < values.size(); ++i) {
        double w = std::pow(1.0 - alpha, static_cast<double>(values.size() - 1 - i));
        num += w * values[i];
        den += w;
    }
    return den > 0 ? num / den : 0.0;
}

std::pair<bool, std::optional<std::string>> check_suppression(
    const OperatingContext &context, db::Db *db, std::optional<int64_t> device_id,
    const std::string &tag, std::optional<int64_t> rule_id) {
    if (db != nullptr && device_id.has_value()) {
        try {
            auto reason = supp::check_suppression(*db, *device_id, tag, rule_id,
                                                  util::now_utc());
            if (reason) return {true, "报警抑制命中：" + *reason};
        } catch (...) {
            // Python logs and continues with the remaining checks.
        }
    }
    if (context.quality == "calibrating" || context.quality == "maintenance") {
        return {true, "数据质量为 " + *context.quality +
                          "（标定/维护中），异常告警已抑制"};
    }
    if (context.is_calibrating || context.device_status == "CALIBRATING") {
        return {true, "设备当前处于标定（Calibration）状态，标气通入引起的阶跃/越限已自动抑制"};
    }
    if (context.in_maintenance_window || context.device_status == "MAINTENANCE") {
        return {true, "设备处于已批准的维护窗口期（Maintenance Window），异常告警已降级抑制"};
    }
    if (context.valve_switching) {
        return {true, "检测到多流路切换阀动作瞬态，暂缓触发异常报警"};
    }
    return {false, std::nullopt};
}

MultiLayerAnomalyDetector::MultiLayerAnomalyDetector(std::string models_dir)
    : models_dir_(std::move(models_dir)) {}

DetectionOutput MultiLayerAnomalyDetector::detect(
    const std::string &tag, const std::vector<util::TimePoint> &timestamps,
    const std::vector<double> &values, const OperatingContext &context,
    const std::map<std::string, double> &limits,
    const std::map<std::string, std::vector<double>> &correlated_series,
    std::optional<int64_t> device_id, const std::string &component_name,
    db::Db *db, std::optional<int64_t> rule_id,
    double expected_interval_sec) const {
    tsprof::TimeSeriesProfiler profiler(expected_interval_sec);
    auto [series, q] = profiler.profile_and_align(tag, timestamps, values,
                                                  expected_interval_sec);
    std::vector<AnomalyFinding> findings;
    std::string now_iso;
    if (!timestamps.empty()) {
        now_iso = util::format_iso(timestamps.back()) + "+00:00";
    } else {
        now_iso = util::format_iso(util::now_utc()) + "+00:00";
    }
    auto add = [&](const std::string &layer, const std::string &type,
                   const std::string &severity, double score,
                   const std::string &summary) {
        findings.push_back({layer, type, severity, score, summary, now_iso});
    };

    // ---------------- L1 ----------------
    if (q.is_frozen) {
        add("L1_RULE", "DATA_FROZEN", "HIGH", 0.95,
            "测点 " + tag + " 连续冻结约 " +
                tsprof::py_fixed_0(q.frozen_duration_sec) +
                "s，疑似分析仪死机或变送器保持");
    }
    if (!series.empty()) {
        double latest_val = series.back().value;
        auto it = limits.find("high_limit");
        if (it != limits.end() && latest_val > it->second) {
            add("L1_RULE", "HIGH_LIMIT_EXCEEDED", "CRITICAL", 1.0,
                "当前值 " + fmt3(latest_val) + " 超过高限 " +
                    tsprof::py_float_str(it->second));
        }
        it = limits.find("low_limit");
        if (it != limits.end() && latest_val < it->second) {
            add("L1_RULE", "LOW_LIMIT_EXCEEDED", "HIGH", 0.90,
                "当前值 " + fmt3(latest_val) + " 低于低限 " +
                    tsprof::py_float_str(it->second));
        }
        if (series.size() >= 2) {
            it = limits.find("max_roc");
            if (it != limits.end()) {
                double roc = std::fabs(series.back().value -
                                       series[series.size() - 2].value);
                if (roc > it->second) {
                    add("L1_RULE", "RATE_OF_CHANGE_SPIKE", "HIGH", 0.88,
                        "单周期变化率 " + fmt3(roc) + " 超过允许突变阈值 " +
                            tsprof::py_float_str(it->second));
                }
            }
        }
    }

    // ---------------- L2 ----------------
    if (series.size() >= 15 && !q.is_frozen) {
        std::vector<double> arr;
        for (const auto &p : series) arr.push_back(p.value);
        double latest = arr.back();
        // Robust Z: baseline = all but the last point.
        std::vector<double> baseline(arr.begin(), arr.end() - 1);
        double med = tsprof::median_of(baseline);
        std::vector<double> dev;
        for (double v : baseline) dev.push_back(std::fabs(v - med));
        double mad = tsprof::median_of(dev);
        if (mad == 0) mad = 1e-6;
        double robust_z = std::fabs(latest - med) / (1.4826 * mad);
        if (robust_z > 4.0) {
            add("L2_STATISTICAL", "ROBUST_Z_OUTLIER",
                robust_z < 6.0 ? "MEDIUM" : "HIGH",
                tsprof::py_round(std::min(robust_z / 10.0, 0.99), 3),
                "Robust Z-Score=" + fmt2(robust_z) + " (当前=" + fmt3(latest) +
                    ", 历史中位数=" + fmt3(med) + ")");
        }
        // EWMA / CUSUM share the reference period (first half, in-control).
        size_t ref_n = std::max<size_t>(10, arr.size() / 2);
        std::vector<double> ref(arr.begin(), arr.begin() + (long)ref_n);
        double ref_med = tsprof::median_of(ref);
        std::vector<double> ref_dev;
        for (double v : ref) ref_dev.push_back(std::fabs(v - ref_med));
        double ref_mad = tsprof::median_of(ref_dev);
        if (ref_mad == 0) ref_mad = 1e-6;
        double sigma = 1.4826 * ref_mad;

        double ewma_last = ewma_span10_last(arr);
        double ewma_dev = std::fabs(ewma_last - ref_med);
        if (ewma_dev > 2.5 * sigma) {
            add("L2_STATISTICAL", "EWMA_DRIFT", "MEDIUM",
                tsprof::py_round(std::min(ewma_dev / (4.0 * sigma), 0.95), 3),
                "EWMA平滑均值(" + fmt3(ewma_last) + ")相对参考期基准(" +
                    fmt3(ref_med) + ")发生持续漂移");
        }
        auto cu = cusum(arr, ref_med, sigma);
        if (cu) {
            auto [direction, stat, at] = *cu;
            add("L2_STATISTICAL", "CUSUM_SHIFT", stat < 8.0 ? "MEDIUM" : "HIGH",
                tsprof::py_round(std::min(stat / 10.0, 0.95), 3),
                "CUSUM 累积和检出" + direction + "均值偏移（S=" + fmt2(stat) +
                    "σ，触发于第 " + std::to_string(at) +
                    " 个采样点，参考期中位数=" + fmt3(ref_med) +
                    "，k=0.5σ，h=5σ）");
        }
    }

    // ---------------- L3 ----------------
    if (device_id.has_value() && !component_name.empty() && !series.empty()) {
        std::vector<double> vals;
        for (const auto &p : series) vals.push_back(p.value);
        auto res = score_model(models_dir_, *device_id, component_name, vals);
        if (res && res->is_anomaly) {
            add("L3_MULTIVARIATE", "ISOLATION_FOREST",
                res->anomaly_ratio < 0.6 ? "MEDIUM" : "HIGH",
                tsprof::py_round(res->anomaly_ratio, 3),
                "已训练 IsolationForest 判定近 " +
                    std::to_string(res->n_points) + " 点中 " +
                    tsprof::py_fixed_0(res->anomaly_ratio * 100) +
                    "% 为统计异常（该设备+组分历史模型）");
        }
    }
    if (!correlated_series.empty() && series.size() >= 20) {
        std::vector<double> y;
        for (size_t i = series.size() - 20; i < series.size(); ++i)
            y.push_back(series[i].value);
        for (const auto &[co_tag, co_vals] : correlated_series) {
            if (co_vals.size() < 20) continue;
            std::vector<double> x(co_vals.end() - 20, co_vals.end());
            if (tsprof::std_of(x) > 1e-6 && tsprof::std_of(y) > 1e-6) {
                double corr = pearson(x, y);
                if (std::fabs(corr) < 0.15 && context.sample_flow.has_value() &&
                    *context.sample_flow < 0.2) {
                    add("L3_MULTIVARIATE", "FLOW_CONCENTRATION_DECOUPLE", "HIGH",
                        0.89,
                        "样气流量过低(" +
                            tsprof::py_float_str(*context.sample_flow) +
                            ")且与测点 " + co_tag + " 相关性失耦(r=" + fmt2(corr) +
                            ")（启发式规则，非 PCA/马氏距离），疑似气路堵塞或旁通泄漏");
                }
            }
        }
    }

    // ---------------- L4 ----------------
    auto [suppressed, reason] =
        check_suppression(context, db, device_id, tag, rule_id);
    DetectionOutput out;
    out.tag = tag;
    out.is_anomalous = !findings.empty() && !suppressed;
    out.suppressed_by_context = suppressed;
    out.suppression_reason = reason;
    out.findings = findings;
    out.quality_status = q.is_usable_for_ai ? "GOOD" : "DEGRADED";
    return out;
}

std::string safe_component_stem(const std::string &component_name) {
    std::string safe;
    for (char c : component_name.empty() ? std::string("unknown") : component_name) {
        bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9');
        safe += alnum ? c : '_';
    }
    return safe;
}

std::string onnx_model_path(const std::string &models_dir, int64_t device_id,
                            const std::string &component_name) {
    std::filesystem::path d(models_dir);
    d /= "diagnosis";
    d /= "device" + std::to_string(device_id) + "_" +
         safe_component_stem(component_name) + ".onnx";
    return d.string();
}

bool is_trained(const std::string &models_dir, int64_t device_id,
                const std::string &component_name) {
    if (models_dir.empty()) return false;
    return std::filesystem::is_regular_file(
        onnx_model_path(models_dir, device_id, component_name));
}

std::optional<IfScore> score_model(const std::string &models_dir,
                                   int64_t device_id,
                                   const std::string &component_name,
                                   const std::vector<double> &recent_values) {
    if (models_dir.empty() || recent_values.empty()) return std::nullopt;
    std::string path = onnx_model_path(models_dir, device_id, component_name);
    if (!std::filesystem::is_regular_file(path)) return std::nullopt;
    double ratio = onnxif::anomaly_ratio(path, recent_values);
    if (ratio < 0) return std::nullopt;
    IfScore s;
    s.anomaly_ratio = tsprof::py_round(ratio, 3);
    s.is_anomaly = ratio > 0.3;
    s.n_points = static_cast<int64_t>(recent_values.size());
    return s;
}

}  // namespace aims::anom
