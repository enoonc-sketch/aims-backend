// ROI / total-cost-of-ownership — mirrors app/services/roi_analysis.py.
#pragma once

#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "util_time.h"

namespace aims::roi {

inline constexpr double kDaysPerMonth = 30.4375;

// "preventive" | "corrective" | "other".
std::string classify_order(const std::optional<std::string> &order_type);

std::optional<double> months_between(const std::optional<util::TimePoint> &d0,
                                     const std::optional<util::TimePoint> &d1);

// asset: {purchase_value, depreciation_years, purchase_date}|null.
// records: [{cost, performed_at}]; work_orders: [{order_type, status,
// created_at}]. Returns {metrics, flags, data_gaps, assumptions, formulas,
// thresholds}.
nlohmann::json compute_roi(const std::optional<nlohmann::json> &asset,
                           const nlohmann::json &records, const nlohmann::json &work_orders,
                           int alarms_in_period, int period_months,
                           std::optional<double> annual_benefit = std::nullopt,
                           std::optional<util::TimePoint> now = std::nullopt,
                           const std::optional<nlohmann::json> &thresholds = std::nullopt);

}  // namespace aims::roi
