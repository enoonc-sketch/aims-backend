// Time-series profiler — mirrors app/services/ts_profiler.py.
//
// Window-level pre-check for prediction / anomaly detection: timestamp
// validation, dedup + sort, irregular-sampling detection (tolerance +-20%),
// explicit resampling (empty bins stay missing, never interpolated), flatline
// (same口径 as data_quality: FLATLINE_N identical non-zero values), step
// changes (first-difference MAD, z > 6), drift slope (OLS / hour) and the
// dominant period (autocorrelation peak). Sequences that fail the gate get
// is_usable_for_ai=false with the exact rejection strings Python emits.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "util_time.h"

namespace aims::tsprof {

constexpr int kFlatlineN = 10;  // data_quality.FLATLINE_N

struct QualityReport {
    std::string tag;
    int64_t sample_count = 0;  // len(cleaned)
    std::optional<util::TimePoint> start_time;
    std::optional<util::TimePoint> end_time;
    double expected_interval_sec = 60.0;
    bool is_regular_sampling = false;
    double irregular_ratio = 0.0;  // rounded to 4dp, like Python
    double missing_ratio = 0.0;    // rounded to 4dp
    bool is_frozen = false;
    double frozen_duration_sec = 0.0;
    bool has_step_change = false;
    std::vector<int64_t> step_change_indices;
    double drift_slope_per_hour = 0.0;  // rounded to 6dp
    std::optional<double> dominant_period_sec;
    bool is_usable_for_ai = true;
    std::vector<std::string> rejection_reasons;
};

struct AlignedPoint {
    util::TimePoint time{};
    double value = 0;
};

// Python round-half-even (banker's rounding), as used by round(x, ndigits).
double py_round(double value, int ndigits);
// Python str(float): shortest round-trip, always with ".0" for integral floats.
std::string py_float_str(double value);
// Python f"{x:.1%}" (percent, 1 decimal) and f"{x:.0f}".
std::string py_percent_1(double value);
std::string py_fixed_0(double value);

class TimeSeriesProfiler {
public:
    explicit TimeSeriesProfiler(double expected_interval_sec = 60.0,
                                double max_missing_ratio = 0.25,
                                int freeze_min_points = kFlatlineN);
    // Returns (aligned series with NaN bins removed, report).
    std::pair<std::vector<AlignedPoint>, QualityReport> profile_and_align(
        const std::string &tag, const std::vector<util::TimePoint> &timestamps,
        const std::vector<double> &values, double expected_interval_sec = -1,
        bool resample_if_irregular = true) const;

private:
    double expected_interval_sec_;
    double max_missing_ratio_;
    int freeze_min_points_;
};

// --- shared statistics helpers (also used by forecasting / anomaly) ---
double median_of(std::vector<double> values);
double mean_of(const std::vector<double> &values);
// Population standard deviation (numpy std, ddof=0).
double std_of(const std::vector<double> &values);
// Ordinary least squares, degree 1: returns (slope, intercept).
std::pair<double, double> ols_line(const std::vector<double> &x,
                                   const std::vector<double> &y);

}  // namespace aims::tsprof
