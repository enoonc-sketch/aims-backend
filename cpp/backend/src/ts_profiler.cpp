// Time-series profiler — mirrors app/services/ts_profiler.py.
#include "ts_profiler.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <map>

namespace aims::tsprof {

double py_round(double value, int ndigits) {
    double scale = std::pow(10.0, ndigits);
    return std::nearbyint(value * scale) / scale;
}

std::string py_float_str(double value) {
    // Shortest round-trip (std::to_chars), then Python's ".0" for integral
    // floats ("60.0", "-0.0"). Python prints 1e-06 as "1e-06"; to_chars
    // prints "1e-06" as well.
    char buf[64];
    auto res = std::to_chars(buf, buf + sizeof(buf), value);
    std::string s(buf, res.ptr);
    if (s.find_first_of(".eE") == std::string::npos) s += ".0";
    return s;
}

std::string py_percent_1(double value) {
    // f"{x:.1%}": value*100 with one decimal + "%", round-half-even.
    double pct = std::nearbyint(value * 1000.0) / 10.0;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.1f%%", pct);
    return buf;
}

std::string py_fixed_0(double value) {
    double r = std::nearbyint(value);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.0f", r);
    return buf;
}

double median_of(std::vector<double> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    size_t n = values.size();
    if (n % 2 == 1) return values[n / 2];
    return (values[n / 2 - 1] + values[n / 2]) / 2.0;
}

double mean_of(const std::vector<double> &values) {
    if (values.empty()) return 0.0;
    double s = 0;
    for (double v : values) s += v;
    return s / static_cast<double>(values.size());
}

double std_of(const std::vector<double> &values) {
    if (values.empty()) return 0.0;
    double m = mean_of(values);
    double s = 0;
    for (double v : values) s += (v - m) * (v - m);
    return std::sqrt(s / static_cast<double>(values.size()));
}

std::pair<double, double> ols_line(const std::vector<double> &x,
                                   const std::vector<double> &y) {
    // Closed form for np.polyfit(x, y, 1).
    size_t n = x.size();
    if (n == 0) return {0.0, 0.0};
    double mx = mean_of(x), my = mean_of(y);
    double sxx = 0, sxy = 0;
    for (size_t i = 0; i < n; ++i) {
        sxx += (x[i] - mx) * (x[i] - mx);
        sxy += (x[i] - mx) * (y[i] - my);
    }
    double slope = sxx > 0 ? sxy / sxx : 0.0;
    return {slope, my - slope * mx};
}

TimeSeriesProfiler::TimeSeriesProfiler(double expected_interval_sec,
                                       double max_missing_ratio,
                                       int freeze_min_points)
    : expected_interval_sec_(std::max(1.0, expected_interval_sec)),
      max_missing_ratio_(max_missing_ratio),
      freeze_min_points_(std::max(3, freeze_min_points)) {}

namespace {

// UTC midnight (start of day) for a time point.
util::TimePoint utc_midnight(util::TimePoint tp) {
    int64_t secs = util::to_epoch_seconds(tp);
    int64_t days = secs >= 0 ? secs / 86400 : (secs - 86399) / 86400;
    return util::from_epoch_seconds(days * 86400);
}

}  // namespace

std::pair<std::vector<AlignedPoint>, QualityReport>
TimeSeriesProfiler::profile_and_align(
    const std::string &tag, const std::vector<util::TimePoint> &timestamps,
    const std::vector<double> &values, double expected_interval_sec,
    bool resample_if_irregular) const {
    double interval = expected_interval_sec > 0
                          ? std::max(1.0, expected_interval_sec)
                          : expected_interval_sec_;
    QualityReport report;
    report.tag = tag;
    report.sample_count = static_cast<int64_t>(timestamps.size());
    report.expected_interval_sec = interval;
    if (!timestamps.empty()) {
        report.start_time = timestamps.front();
        report.end_time = timestamps.back();
    }
    if (timestamps.size() < 5 || timestamps.size() != values.size()) {
        report.is_regular_sampling = false;
        report.irregular_ratio = 1.0;
        report.missing_ratio = 1.0;
        report.is_usable_for_ai = false;
        report.rejection_reasons = {
            "有效样本点不足（少于5个）或时间戳与数值长度不匹配"};
        return {{}, report};
    }

    // 1. Dedup by timestamp (keep last in arrival order), then sort.
    // Python: drop_duplicates(keep="last") on arrival order, then sort.
    std::map<int64_t, double> by_ts;  // epoch seconds -> value (microseconds kept)
    // Keep microsecond precision: key on (seconds, micros).
    struct Key {
        int64_t sec;
        int micros;
        bool operator<(const Key &o) const {
            return sec < o.sec || (sec == o.sec && micros < o.micros);
        }
    };
    std::map<Key, double> dedup;
    for (size_t i = 0; i < timestamps.size(); ++i) {
        if (std::isnan(values[i])) {
            // pd.to_numeric(errors="coerce") turns bad values into NaN;
            // they survive dedup and are dropped only by the final dropna.
            // Keep them as NaN here so the resample grid still sees them.
        }
        int64_t sec = util::to_epoch_seconds(timestamps[i]);
        int micros = util::microseconds_of_second(timestamps[i]);
        dedup[{sec, micros}] = values[i];
    }
    (void)by_ts;
    std::vector<AlignedPoint> raw;
    raw.reserve(dedup.size());
    for (const auto &[k, v] : dedup) {
        util::TimePoint tp = util::from_epoch_seconds(k.sec);
        // Re-attach microseconds.
        tp += std::chrono::microseconds(k.micros);
        raw.push_back({tp, v});
    }

    // 2. Sampling-interval consistency (tolerance +-20%).
    double tolerance = interval * 0.20;
    size_t irregular = 0, ndelta = 0;
    for (size_t i = 1; i < raw.size(); ++i) {
        double d = static_cast<double>(util::to_epoch_seconds(raw[i].time) -
                                       util::to_epoch_seconds(raw[i - 1].time));
        // Sub-second precision: pandas diffs are exact; our epoch-second
        // diffs lose microseconds, which only matters for sub-second series
        // (AIMS intervals are >= 1s). Keep the second-granular diff.
        ++ndelta;
        if (std::fabs(d - interval) > tolerance) ++irregular;
    }
    double irregular_ratio = ndelta > 0
                                 ? static_cast<double>(irregular) / ndelta
                                 : 0.0;
    bool is_regular = irregular_ratio <= 0.10;

    // 3. Resample to the interval grid when irregular (bins align to UTC
    // midnight, pandas resample default origin="start_day"; empty bins stay
    // NaN, no interpolation).
    std::vector<AlignedPoint> aligned;
    double missing_ratio = 0.0;
    if (resample_if_irregular && !is_regular) {
        int64_t step = static_cast<int64_t>(interval);
        util::TimePoint day0 = utc_midnight(raw.front().time);
        int64_t t0 = util::to_epoch_seconds(day0);
        auto bin_of = [&](int64_t sec) {
            return static_cast<int64_t>(std::floor(
                static_cast<double>(sec - t0) / static_cast<double>(step)));
        };
        int64_t first_bin = bin_of(util::to_epoch_seconds(raw.front().time));
        int64_t last_bin = bin_of(util::to_epoch_seconds(raw.back().time));
        std::map<int64_t, std::pair<double, int>> sums;  // bin -> (sum, count)
        for (const auto &p : raw) {
            if (std::isnan(p.value)) continue;  // NaN contributes nothing
            int64_t b = bin_of(util::to_epoch_seconds(p.time));
            auto &slot = sums[b];
            slot.first += p.value;
            slot.second += 1;
        }
        int64_t total_bins = last_bin - first_bin + 1;
        int64_t nan_bins = 0;
        for (int64_t b = first_bin; b <= last_bin; ++b) {
            util::TimePoint bt = util::from_epoch_seconds(t0 + b * step);
            auto it = sums.find(b);
            if (it == sums.end() || it->second.second == 0) {
                ++nan_bins;
                continue;  // empty bin: dropped from `cleaned` below
            }
            aligned.push_back({bt, it->second.first / it->second.second});
        }
        missing_ratio = total_bins > 0
                            ? static_cast<double>(nan_bins) / total_bins
                            : 1.0;
    } else {
        aligned = raw;
        // Regular path: pandas keeps NaN rows in `aligned`, missing_ratio is
        // their share; `cleaned` drops them.
        size_t nan_count = 0;
        for (const auto &p : aligned)
            if (std::isnan(p.value)) ++nan_count;
        missing_ratio = aligned.empty()
                            ? 1.0
                            : static_cast<double>(nan_count) / aligned.size();
    }
    std::vector<AlignedPoint> cleaned;
    cleaned.reserve(aligned.size());
    for (const auto &p : aligned)
        if (!std::isnan(p.value)) cleaned.push_back(p);

    // 4. Flatline: longest run of identical non-zero values.
    bool is_frozen = false;
    double frozen_sec = 0.0;
    if (static_cast<int>(cleaned.size()) >= freeze_min_points_) {
        int best_run = 1, run = 1, best_end = 0;
        for (size_t i = 1; i < cleaned.size(); ++i) {
            if (cleaned[i].value == cleaned[i - 1].value &&
                cleaned[i].value != 0) {
                ++run;
                if (run > best_run) {
                    best_run = run;
                    best_end = static_cast<int>(i);
                }
            } else {
                run = 1;
            }
        }
        if (best_run >= freeze_min_points_) {
            int start_idx = best_end - best_run + 1;
            double span = static_cast<double>(
                util::to_epoch_seconds(cleaned[best_end].time) -
                util::to_epoch_seconds(cleaned[start_idx].time));
            is_frozen = true;
            frozen_sec = span + interval;
        }
    }

    // 5. Step changes: first differences, median/MAD, |z| > 6.
    std::vector<int64_t> step_indices;
    if (cleaned.size() >= 2) {
        std::vector<double> diffs;
        for (size_t i = 1; i < cleaned.size(); ++i)
            diffs.push_back(cleaned[i].value - cleaned[i - 1].value);
        if (diffs.size() >= 5) {
            double med = median_of(diffs);
            std::vector<double> dev;
            for (double d : diffs) dev.push_back(std::fabs(d - med));
            double mad = median_of(dev);
            if (mad == 0) mad = 1e-6;
            for (size_t i = 0; i < diffs.size(); ++i) {
                double z = std::fabs(diffs[i] - med) / (1.4826 * mad);
                if (z > 6.0) step_indices.push_back(static_cast<int64_t>(i));
            }
        }
    }

    // 6. Drift: OLS slope per hour (needs >= 10 points).
    double drift_per_hour = 0.0;
    if (cleaned.size() >= 10) {
        std::vector<double> hours, vals;
        int64_t t0 = util::to_epoch_seconds(cleaned.front().time);
        for (const auto &p : cleaned) {
            hours.push_back((util::to_epoch_seconds(p.time) - t0) / 3600.0);
            vals.push_back(p.value);
        }
        if (hours.back() > 0) {
            auto [slope, intercept] = ols_line(hours, vals);
            (void)intercept;
            drift_per_hour = slope;
        }
    }

    // 7. Dominant period: first ACF peak > 0.5, lag in [4, n/2).
    std::optional<double> dominant_period;
    size_t n = cleaned.size();
    if (n >= 30) {
        std::vector<double> vals;
        for (const auto &p : cleaned) vals.push_back(p.value);
        double m = mean_of(vals);
        std::vector<double> detr(n);
        for (size_t i = 0; i < n; ++i) detr[i] = vals[i] - m;
        if (std_of(detr) >= 1e-6) {
            std::vector<double> acf(n, 0.0);
            for (size_t lag = 0; lag < n; ++lag) {
                double s = 0;
                for (size_t i = 0; i + lag < n; ++i) s += detr[i] * detr[i + lag];
                acf[lag] = s;
            }
            if (acf[0] != 0) {
                for (size_t i = 0; i < n; ++i) acf[i] /= acf[0];
                // Python: for lag in range(4, n // 2)
                for (size_t lag = 4; lag < n / 2; ++lag) {
                    if (acf[lag] > 0.5 && acf[lag] > acf[lag - 1] &&
                        acf[lag] >= acf[lag + 1]) {
                        dominant_period = static_cast<double>(lag) * interval;
                        break;
                    }
                }
            }
        }
    }

    // 8. Usability gate.
    std::vector<std::string> reasons;
    if (missing_ratio > max_missing_ratio_) {
        reasons.push_back("数据缺失率过高(" + py_percent_1(missing_ratio) +
                          " > " + py_percent_1(max_missing_ratio_) + ")");
    }
    if (is_frozen) {
        reasons.push_back("检测到传感器或通讯数据冻结(持续约 " +
                          py_fixed_0(frozen_sec) + " 秒)");
    }
    if (cleaned.size() < 10) {
        reasons.push_back("重采样对齐后有效数据点少于 10 个");
    }

    report.sample_count = static_cast<int64_t>(cleaned.size());
    if (!cleaned.empty()) {
        report.start_time = cleaned.front().time;
        report.end_time = cleaned.back().time;
    } else {
        report.start_time = std::nullopt;
        report.end_time = std::nullopt;
    }
    report.is_regular_sampling = is_regular;
    report.irregular_ratio = py_round(irregular_ratio, 4);
    report.missing_ratio = py_round(missing_ratio, 4);
    report.is_frozen = is_frozen;
    report.frozen_duration_sec = frozen_sec;
    report.has_step_change = !step_indices.empty();
    report.step_change_indices = step_indices;
    report.drift_slope_per_hour = py_round(drift_per_hour, 6);
    report.dominant_period_sec = dominant_period;
    report.is_usable_for_ai = reasons.empty();
    report.rejection_reasons = reasons;
    return {cleaned, report};
}

}  // namespace aims::tsprof
