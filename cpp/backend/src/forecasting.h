// Forecasting — mirrors app/services/forecasting.py.
//
// Legacy forecast(): Holt (statsmodels, initialization_method="estimated",
// optimized=True) for >= 10 points, OLS for 3-9, flat/naive fallbacks.
// VerifiedForecastingEngine: ts_profiler gate, 4 candidates backtested on
// the last 20% (3..24 points), RMSE selection, MAE/RMSE/Bias/Coverage_95
// (+MAPE when all validation values are non-zero).
//
// Holt note: statsmodels fits [alpha, beta, initial_level, initial_trend]
// with SLSQP on the SSE of the one-step-ahead residuals, starting from
// alpha=0.5, beta=0.05 and the heuristic OLS initial values, with
// alpha in [sqrt(eps), 1-sqrt(eps)] and beta in [0, alpha]. Re-implementing
// SLSQP bit-for-bit is out of scope; this port minimises the *identical*
// SSE (same recurrence, same residuals, same start, same bounds) with a
// Nelder-Mead simplex + restarts, so the fitted optimum — and therefore the
// forecasts — agree with statsmodels to the optimiser's tolerance. The
// measured agreement is reported in the stage-2 report and the unit tests
// (golden values taken from the Python implementation).
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "ts_profiler.h"
#include "util_time.h"

namespace aims::fc {

// (predicted values, model name, meta{trend, lower, upper})
struct LegacyForecast {
    std::vector<double> preds;
    std::string model_name;
    std::string trend;
    std::vector<double> lower;
    std::vector<double> upper;
};

std::string trend_label(const std::vector<double> &values,
                        const std::vector<double> &preds);
LegacyForecast forecast(const std::vector<double> &values, int horizon);

// Holt fit + forecast, sharing the implementation between legacy forecast()
// and the VerifiedForecastingEngine Holt candidate (Python: one shared
// _holt_fit_forecast). Returns (predictions, in-sample residual std).
std::pair<std::vector<double>, double> holt_fit_forecast(
    const std::vector<double> &values, int horizon);
// OLS fit + forecast. Returns (predictions, in-sample residual std).
std::pair<std::vector<double>, double> ols_fit_forecast(
    const std::vector<double> &values, int horizon);

struct ForecastPointOut {
    std::string timestamp;  // ISO-8601 with +00:00
    double predicted_value = 0;  // rounded to 4dp
    double lower_bound = 0;
    double upper_bound = 0;
};

struct EngineOutput {
    std::string tag;
    std::string model_name = "NONE";  // or NaiveBaseline/MovingAverage/HoltLinear/LinearRegression
    std::string model_version = "2.0.0";
    int horizon_steps = 12;
    double step_interval_sec = 60.0;
    std::vector<ForecastPointOut> forecasts;
    // MAE / RMSE / Bias / Coverage_95 (+ MAPE), all rounded to 4dp.
    std::vector<std::pair<std::string, double>> validation_metrics;
    std::string data_quality_status = "REJECTED";  // GOOD / DEGRADED / REJECTED
    std::string applicable_conditions;
    std::vector<std::string> rejection_reasons;
};

class VerifiedForecastingEngine {
public:
    static constexpr const char *kModelVersion = "2.0.0";
    EngineOutput forecast(const std::string &tag,
                          const std::vector<util::TimePoint> &timestamps,
                          const std::vector<double> &values, int horizon_steps = 12,
                          double expected_interval_sec = 60.0) const;
};

}  // namespace aims::fc
