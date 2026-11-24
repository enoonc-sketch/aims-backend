// Forecasting — mirrors app/services/forecasting.py.
#include "forecasting.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace aims::fc {

namespace {

constexpr double kLowerBound = 1.4901161193847656e-08;  // sqrt(eps), statsmodels

// One Holt SSE evaluation for (alpha, beta, l0, b0). Recurrence verified
// against statsmodels: lvl[0]=l0, b[0]=b0;
// lvl[i] = a*y[i-1] + (1-a)*(lvl[i-1]+b[i-1]);
// b[i]   = be*(lvl[i]-lvl[i-1]) + (1-be)*b[i-1];
// residual[i] = y[i] - (lvl[i]+b[i]).
double holt_sse(const std::vector<double> &y, double alpha, double beta,
                double l0, double b0, std::vector<double> *lvl_out = nullptr,
                std::vector<double> *b_out = nullptr) {
    size_t n = y.size();
    std::vector<double> lvl(n), b(n);
    lvl[0] = l0;
    b[0] = b0;
    for (size_t i = 1; i < n; ++i) {
        lvl[i] = alpha * y[i - 1] + (1.0 - alpha) * (lvl[i - 1] + b[i - 1]);
        b[i] = beta * (lvl[i] - lvl[i - 1]) + (1.0 - beta) * b[i - 1];
    }
    double sse = 0;
    for (size_t i = 0; i < n; ++i) {
        double r = y[i] - (lvl[i] + b[i]);
        sse += r * r;
    }
    if (lvl_out) *lvl_out = std::move(lvl);
    if (b_out) *b_out = std::move(b);
    return sse;
}

// Heuristic initial values (statsmodels _initialization_heuristic,
// non-seasonal, trend='add'): OLS of the first 10 points on x = 1..10.
std::pair<double, double> heuristic_init(const std::vector<double> &y) {
    if (y.size() < 10) {
        return {y.empty() ? 0.0 : y[0],
                y.size() >= 2 ? y[1] - y[0] : 0.0};
    }
    std::vector<double> x(10), yy(y.begin(), y.begin() + 10);
    for (int i = 0; i < 10; ++i) x[i] = i + 1;
    return tsprof::ols_line(x, yy);  // (slope, intercept) -> (b0, l0)
}

// Nelder-Mead minimisation of the Holt SSE over the transformed parameters
// (ua, ub in [0,1], l0, b0 free). Same start and bounds as statsmodels:
// alpha = lb + ua*(1-2*lb), beta = ub_frac * min(alpha, 1).
struct HoltParams {
    double alpha, beta, l0, b0;
};

double holt_sse_transformed(const std::vector<double> &y, const double *p) {
    double alpha = kLowerBound + p[0] * (1.0 - 2.0 * kLowerBound);
    double beta = p[1] * std::min(alpha, 1.0);
    return holt_sse(y, alpha, beta, p[2], p[3]);
}

HoltParams holt_optimise(const std::vector<double> &y) {
    auto [slope0, intercept0] = heuristic_init(y);
    double l0_0 = intercept0, b0_0 = slope0;
    // Several restarts; statsmodels starts at alpha=0.5, beta=0.05.
    const double starts[][2] = {{0.5, 0.05}, {0.9, 0.1}, {0.1, 0.01}, {0.99, 0.5}};
    HoltParams best{0.5, 0.05, l0_0, b0_0};
    double best_t[4] = {0.5, 0.05 / 0.5, l0_0, b0_0};  // transformed coords
    double best_sse = std::numeric_limits<double>::infinity();
    for (const auto &st : starts) {
        // Nelder-Mead in 4 dims.
        double simplex[5][4];
        double f[5];
        double p0[4] = {st[0], st[1], l0_0, b0_0};
        double step[4] = {0.1, 0.1, std::max(1.0, std::fabs(l0_0) * 0.1),
                          std::max(0.1, std::fabs(b0_0) * 0.5 + 0.05)};
        for (int i = 0; i < 5; ++i) {
            for (int j = 0; j < 4; ++j) simplex[i][j] = p0[j];
            if (i > 0) simplex[i][i - 1] += step[i - 1];
            // Clamp the [0,1] coordinates into range.
            simplex[i][0] = std::clamp(simplex[i][0], 0.0, 1.0);
            simplex[i][1] = std::clamp(simplex[i][1], 0.0, 1.0);
            f[i] = holt_sse_transformed(y, simplex[i]);
        }
        auto order = [&]() {
            std::vector<int> idx{0, 1, 2, 3, 4};
            std::sort(idx.begin(), idx.end(),
                      [&](int a, int c) { return f[a] < f[c]; });
            double s[5][4];
            double ff[5];
            for (int i = 0; i < 5; ++i) {
                for (int j = 0; j < 4; ++j) s[i][j] = simplex[idx[i]][j];
                ff[i] = f[idx[i]];
            }
            for (int i = 0; i < 5; ++i) {
                for (int j = 0; j < 4; ++j) simplex[i][j] = s[i][j];
                f[i] = ff[i];
            }
        };
        for (int iter = 0; iter < 2000; ++iter) {
            order();
            // Convergence: simplex diameter in f and x.
            double fspread = std::fabs(f[4] - f[0]);
            double xspread = 0;
            for (int j = 0; j < 4; ++j) {
                double mn = simplex[0][j], mx = simplex[0][j];
                for (int i = 1; i < 5; ++i) {
                    mn = std::min(mn, simplex[i][j]);
                    mx = std::max(mx, simplex[i][j]);
                }
                xspread = std::max(xspread, mx - mn);
            }
            if (fspread < 1e-14 * (1.0 + std::fabs(f[0])) && xspread < 1e-10)
                break;
            // Centroid of the best 4.
            double cen[4] = {0, 0, 0, 0};
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) cen[j] += simplex[i][j] / 4.0;
            double xr[4], fr;
            for (int j = 0; j < 4; ++j) xr[j] = cen[j] + (cen[j] - simplex[4][j]);
            xr[0] = std::clamp(xr[0], 0.0, 1.0);
            xr[1] = std::clamp(xr[1], 0.0, 1.0);
            fr = holt_sse_transformed(y, xr);
            if (fr < f[0]) {
                double xe[4], fe;
                for (int j = 0; j < 4; ++j) xe[j] = cen[j] + 2.0 * (xr[j] - cen[j]);
                xe[0] = std::clamp(xe[0], 0.0, 1.0);
                xe[1] = std::clamp(xe[1], 0.0, 1.0);
                fe = holt_sse_transformed(y, xe);
                if (fe < fr) {
                    for (int j = 0; j < 4; ++j) simplex[4][j] = xe[j];
                    f[4] = fe;
                } else {
                    for (int j = 0; j < 4; ++j) simplex[4][j] = xr[j];
                    f[4] = fr;
                }
            } else if (fr < f[3]) {
                for (int j = 0; j < 4; ++j) simplex[4][j] = xr[j];
                f[4] = fr;
            } else {
                double xc[4], fc;
                if (fr < f[4]) {
                    for (int j = 0; j < 4; ++j)
                        xc[j] = cen[j] + 0.5 * (xr[j] - cen[j]);
                } else {
                    for (int j = 0; j < 4; ++j)
                        xc[j] = cen[j] - 0.5 * (cen[j] - simplex[4][j]);
                }
                xc[0] = std::clamp(xc[0], 0.0, 1.0);
                xc[1] = std::clamp(xc[1], 0.0, 1.0);
                fc = holt_sse_transformed(y, xc);
                if (fc < std::min(fr, f[4])) {
                    for (int j = 0; j < 4; ++j) simplex[4][j] = xc[j];
                    f[4] = fc;
                } else {
                    for (int i = 1; i < 5; ++i) {
                        for (int j = 0; j < 4; ++j)
                            simplex[i][j] = simplex[0][j] + 0.5 * (simplex[i][j] - simplex[0][j]);
                        simplex[i][0] = std::clamp(simplex[i][0], 0.0, 1.0);
                        simplex[i][1] = std::clamp(simplex[i][1], 0.0, 1.0);
                        f[i] = holt_sse_transformed(y, simplex[i]);
                    }
                }
            }
        }
        order();
        if (f[0] < best_sse) {
            best_sse = f[0];
            for (int j = 0; j < 4; ++j) best_t[j] = simplex[0][j];
            double alpha = kLowerBound + simplex[0][0] * (1.0 - 2.0 * kLowerBound);
            best = {alpha, simplex[0][1] * std::min(alpha, 1.0), simplex[0][2],
                    simplex[0][3]};
        }
    }
    // Coordinate-descent polish: Nelder-Mead stalls near the alpha/beta
    // bounds (the optimum sits at the lower bound); a shrinking-step
    // pattern search grinds (l0, b0) and the transformed fractions to
    // machine precision so the fit matches SLSQP's optimum, not just
    // a nearby point. SSE is cheap (O(n)), so this is affordable.
    double step[4] = {1e-2, 1e-2, std::max(1e-3, std::fabs(best_t[2]) * 1e-3),
                      std::max(1e-4, std::fabs(best_t[3]) * 1e-3)};
    for (int round = 0; round < 200; ++round) {
        bool improved = false;
        for (int j = 0; j < 4; ++j) {
            for (double sgn : {-1.0, 1.0}) {
                double q[4] = {best_t[0], best_t[1], best_t[2], best_t[3]};
                q[j] = best_t[j] + sgn * step[j];
                if (j < 2) q[j] = std::clamp(q[j], 0.0, 1.0);
                double fq = holt_sse_transformed(y, q);
                if (fq < best_sse) {
                    best_sse = fq;
                    for (int k = 0; k < 4; ++k) best_t[k] = q[k];
                    improved = true;
                }
            }
        }
        if (!improved) {
            for (int j = 0; j < 4; ++j) step[j] *= 0.5;
            if (step[0] < 1e-13 && step[2] < 1e-13 && step[3] < 1e-13) break;
        }
    }
    {
        double alpha = kLowerBound + best_t[0] * (1.0 - 2.0 * kLowerBound);
        best = {alpha, best_t[1] * std::min(alpha, 1.0), best_t[2], best_t[3]};
    }
    return best;
}

std::pair<std::vector<double>, std::vector<double>> band(
    const std::vector<double> &preds, double resid_std) {
    std::vector<double> lower, upper;
    for (size_t i = 0; i < preds.size(); ++i) {
        double h = 1.96 * resid_std * std::sqrt(static_cast<double>(i) + 1.0);
        lower.push_back(preds[i] - h);
        upper.push_back(preds[i] + h);
    }
    return {lower, upper};
}

}  // namespace

std::string trend_label(const std::vector<double> &values,
                        const std::vector<double> &preds) {
    if (preds.empty()) return "stable";
    double scale = std::fabs(tsprof::mean_of(values)) + 1e-9;
    double delta = preds.back() - preds.front();
    if (std::fabs(delta) / scale < 0.02) return "stable";
    return delta > 0 ? "rising" : "falling";
}

std::pair<std::vector<double>, double> holt_fit_forecast(
    const std::vector<double> &values, int horizon) {
    HoltParams p = holt_optimise(values);
    std::vector<double> lvl, b;
    (void)holt_sse(values, p.alpha, p.beta, p.l0, p.b0, &lvl, &b);
    size_t n = values.size();
    // Final state after incorporating the last observation.
    double ln = p.alpha * values[n - 1] +
                (1.0 - p.alpha) * (lvl[n - 1] + b[n - 1]);
    double bn = p.beta * (ln - lvl[n - 1]) + (1.0 - p.beta) * b[n - 1];
    std::vector<double> preds;
    for (int h = 1; h <= horizon; ++h) preds.push_back(ln + h * bn);
    std::vector<double> resid(n);
    for (size_t i = 0; i < n; ++i) resid[i] = values[i] - (lvl[i] + b[i]);
    return {preds, tsprof::std_of(resid)};
}

std::pair<std::vector<double>, double> ols_fit_forecast(
    const std::vector<double> &values, int horizon) {
    size_t n = values.size();
    std::vector<double> x(n);
    for (size_t i = 0; i < n; ++i) x[i] = static_cast<double>(i);
    auto [slope, intercept] = tsprof::ols_line(x, values);
    std::vector<double> resid(n);
    for (size_t i = 0; i < n; ++i)
        resid[i] = values[i] - (intercept + slope * x[i]);
    std::vector<double> preds;
    for (int h = 1; h <= horizon; ++h)
        preds.push_back(intercept + slope * (static_cast<double>(n) - 1 + h));
    return {preds, tsprof::std_of(resid)};
}

LegacyForecast forecast(const std::vector<double> &values, int horizon) {
    size_t n = values.size();
    if (n == 0) {
        std::vector<double> preds(std::max(0, horizon), 0.0);
        return {preds, "no-data-fallback", "stable", preds, preds};
    }
    if (n == 1) {
        std::vector<double> preds(std::max(0, horizon), values[0]);
        return {preds, "flat-fallback", "stable", preds, preds};
    }
    if (n >= 10) {
        try {
            auto [preds, resid_std] = holt_fit_forecast(values, horizon);
            auto [lower, upper] = band(preds, resid_std);
            return {preds, "holt-linear-trend-v1", trend_label(values, preds),
                    lower, upper};
        } catch (...) {
            // Fall through to OLS, like Python's except-log-and-continue.
        }
    }
    try {
        auto [preds, resid_std] = ols_fit_forecast(values, horizon);
        auto [lower, upper] = band(preds, resid_std);
        return {preds, "ols-linear-regression-v1", trend_label(values, preds),
                lower, upper};
    } catch (...) {
    }
    double slope = values[n - 1] - values[n - 2];
    double last = values[n - 1];
    std::vector<double> preds;
    for (int h = 1; h <= horizon; ++h) preds.push_back(last + slope * h);
    return {preds, "naive-slope-fallback", trend_label(values, preds), preds,
            preds};
}

namespace {

std::vector<double> pred_naive(const std::vector<double> &y, int steps) {
    return std::vector<double>(std::max(0, steps), y.back());
}

std::vector<double> pred_moving_avg(const std::vector<double> &y, int steps) {
    size_t window = std::min<size_t>(5, y.size());
    double m = 0;
    for (size_t i = y.size() - window; i < y.size(); ++i) m += y[i];
    m /= static_cast<double>(window);
    return std::vector<double>(std::max(0, steps), m);
}

std::vector<double> pred_holt(const std::vector<double> &y, int steps) {
    return holt_fit_forecast(y, steps).first;
}

std::vector<double> pred_linear(const std::vector<double> &y, int steps) {
    return ols_fit_forecast(y, steps).first;
}

}  // namespace

EngineOutput VerifiedForecastingEngine::forecast(
    const std::string &tag, const std::vector<util::TimePoint> &timestamps,
    const std::vector<double> &values, int horizon_steps,
    double expected_interval_sec) const {
    tsprof::TimeSeriesProfiler profiler(expected_interval_sec);
    auto [series, q] = profiler.profile_and_align(tag, timestamps, values,
                                                  expected_interval_sec);
    EngineOutput out;
    out.tag = tag;
    out.model_version = kModelVersion;
    out.horizon_steps = horizon_steps;
    out.step_interval_sec = expected_interval_sec;
    if (!q.is_usable_for_ai) {
        out.model_name = "NONE";
        out.data_quality_status = "REJECTED";
        out.applicable_conditions = "数据未通过前置质量门控，拒绝输出不可靠预测";
        out.rejection_reasons = q.rejection_reasons;
        return out;
    }
    std::vector<double> y;
    for (const auto &p : series) y.push_back(p.value);
    int val_size = std::max(3, std::min(static_cast<int>(y.size() * 0.2), 24));
    std::vector<double> train_y(y.begin(), y.end() - val_size);
    std::vector<double> val_y(y.end() - val_size, y.end());

    using CandFn = std::vector<double> (*)(const std::vector<double> &, int);
    const std::pair<const char *, CandFn> candidates[] = {
        {"NaiveBaseline", pred_naive},
        {"MovingAverage", pred_moving_avg},
        {"HoltLinear", pred_holt},
        {"LinearRegression", pred_linear},
    };
    std::string best_model = "NaiveBaseline";
    double best_rmse = std::numeric_limits<double>::infinity();
    std::vector<std::pair<std::string, double>> best_metrics;
    double best_residual_std = 0.0;
    for (const auto &[name, fn] : candidates) {
        std::vector<double> val_pred;
        try {
            val_pred = fn(train_y, val_size);
        } catch (...) {
            continue;
        }
        if (val_pred.size() != val_y.size()) continue;
        std::vector<double> residuals(val_y.size());
        double mae = 0, sq = 0, bias = 0;
        for (size_t i = 0; i < val_y.size(); ++i) {
            residuals[i] = val_y[i] - val_pred[i];
            mae += std::fabs(residuals[i]);
            sq += residuals[i] * residuals[i];
            bias += residuals[i];
        }
        mae /= val_y.size();
        double rmse = std::sqrt(sq / val_y.size());
        bias /= val_y.size();
        double res_std =
            residuals.size() > 1 ? tsprof::std_of(residuals) : mae;
        double margin = 1.96 * std::max(res_std, 1e-6);
        size_t covered = 0;
        for (size_t i = 0; i < val_y.size(); ++i)
            if (val_y[i] >= val_pred[i] - margin &&
                val_y[i] <= val_pred[i] + margin)
                ++covered;
        double coverage = static_cast<double>(covered) / val_y.size();
        std::vector<std::pair<std::string, double>> metrics = {
            {"MAE", tsprof::py_round(mae, 4)},
            {"RMSE", tsprof::py_round(rmse, 4)},
            {"Bias", tsprof::py_round(bias, 4)},
            {"Coverage_95", tsprof::py_round(coverage, 4)},
        };
        bool all_nonzero = true;
        for (double v : val_y)
            if (std::fabs(v) <= 1e-6) all_nonzero = false;
        if (all_nonzero) {
            double mape = 0;
            for (size_t i = 0; i < val_y.size(); ++i)
                mape += std::fabs(residuals[i] / val_y[i]);
            mape /= val_y.size();
            metrics.push_back({"MAPE", tsprof::py_round(mape, 4)});
        }
        if (rmse < best_rmse) {
            best_rmse = rmse;
            best_model = name;
            best_metrics = metrics;
            best_residual_std = res_std;
        }
    }

    std::vector<double> future;
    for (const auto &[name, fn] : candidates)
        if (best_model == name) future = fn(y, horizon_steps);
    util::TimePoint last_ts = series.back().time;
    for (int step = 1; step <= horizon_steps; ++step) {
        util::TimePoint pred_ts = util::add_seconds(
            last_ts, static_cast<int64_t>(step * expected_interval_sec));
        double uncertainty = 1.96 * std::max(best_residual_std, 1e-6) *
                             std::sqrt(1.0 + 0.05 * step);
        double val = future[step - 1];
        out.forecasts.push_back(
            {util::format_iso(pred_ts) + "+00:00",
             tsprof::py_round(val, 4),
             tsprof::py_round(val - uncertainty, 4),
             tsprof::py_round(val + uncertainty, 4)});
    }
    out.model_name = best_model;
    out.validation_metrics = best_metrics;
    out.data_quality_status =
        (!q.is_regular_sampling || q.has_step_change) ? "DEGRADED" : "GOOD";
    out.applicable_conditions =
        "采样间隔=" + tsprof::py_float_str(expected_interval_sec) +
        "s; 样本数=" + std::to_string(y.size()) +
        "; 漂移斜率=" + tsprof::py_float_str(q.drift_slope_per_hour) + "/h; " +
        (q.has_step_change ? "检测到阶跃变化，短期区间已加宽" : "序列平稳");
    return out;
}

}  // namespace aims::fc
