// Lab correlation / comparison + AI certification — mirrors
// app/services/lab_analysis.py.
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aims::lab {

double t_crit_95(int df);

// samples: [{id, sample_no, sampled_at (ISO), lab_value}]; times: epoch
// seconds ascending; values: analyzer measurements. aggregate: "mean" |
// "median" | "nearest". Returns (pairs, unmatched).
std::pair<nlohmann::json, nlohmann::json> pair_with_measurements(
    const nlohmann::json &samples, const std::vector<double> &times,
    const std::vector<double> &values, double window_minutes = 30.0,
    const std::string &aggregate = "mean");

// Regression + agreement statistics of online (y) against lab (x).
nlohmann::json compare_stats(const nlohmann::json &pairs);

// Link the comparison to the most recent calibration record.
// last_calibration: null, or {"calibrated_at": ISO str}.
nlohmann::json link_calibration(const nlohmann::json &pairs,
                                const std::optional<nlohmann::json> &last_calibration,
                                double near_zero_pct = 1.0, double shrink_ratio = 0.25);

// Evaluate stats (from compare_stats) against the criteria.
// Returns {status, score, checks, criteria, disclaimer}.
nlohmann::json certify(const nlohmann::json &stats, int total_samples,
                       const std::optional<nlohmann::json> &criteria = std::nullopt);

extern const char *kDisclaimerZh;
extern const char *kDisclaimerEn;

}  // namespace aims::lab
