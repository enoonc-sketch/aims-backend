// Data-analysis reading — mirrors app/services/analysis_reading.py.
// Pure deterministic logic: every number is computed here; an LLM only
// phrases the result afterwards.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace aims::reading {

// Named, time-ordered series: {"CH4": [1.2, null, 3.4, ...], ...}.
// check_sum / sum_components: component-sum check (gas composition ≈ 100%).
// thresholds: optional overrides of THRESHOLDS.
// Returns {"series": [...], "findings": [...], "correlations": [...],
// "sum_check": {...}|null, "thresholds": {...}}.
nlohmann::json read_series(const nlohmann::json &series, bool check_sum = false,
                           const std::optional<std::vector<std::string>> &sum_components = std::nullopt,
                           int max_corr_pairs = 5,
                           const std::optional<nlohmann::json> &thresholds = std::nullopt);

// (slope per step, intercept, R²) of ys against 0..n-1.
std::tuple<double, double, double> linear_fit(const std::vector<double> &ys);
std::optional<double> pearson(const std::vector<double> &a, const std::vector<double> &b);
std::vector<int> outlier_indices(const std::vector<double> &xs, double z = 3.5);
double flatline_ratio(const std::vector<double> &xs);

}  // namespace aims::reading
