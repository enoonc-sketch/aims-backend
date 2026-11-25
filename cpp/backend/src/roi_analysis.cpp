// ROI analysis — see roi_analysis.h.
#include "roi_analysis.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

#include "ts_profiler.h"

namespace aims::roi {
namespace {

std::string lower_ascii(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}
std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
std::string fmt1(double x) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.1f", x);
    return buf;
}
std::string fmt0(double x) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.0f", x);
    return buf;
}
std::string fmtg(double x) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%g", x);
    return buf;
}
double rnd(double v, int nd) { return tsprof::py_round(v, nd); }

nlohmann::json msg(const std::string &code, const std::string &sev, const std::string &zh,
                   const std::string &en) {
    return {{"code", code}, {"severity", sev}, {"zh", zh}, {"en", en}};
}

std::optional<util::TimePoint> aware(const nlohmann::json &v) {
    if (v.is_null()) return std::nullopt;
    if (v.is_string()) return util::parse_datetime(v.get<std::string>());
    return std::nullopt;
}

}  // namespace

std::string classify_order(const std::optional<std::string> &order_type) {
    static const std::set<std::string> preventive = {
        "calibration", "inspection", "maintenance", "preventive", "routine",
        "校准", "巡检", "保养", "预防性维护"};
    static const std::set<std::string> corrective = {
        "repair", "replacement", "fault", "corrective", "emergency", "breakdown",
        "维修", "更换", "故障", "抢修"};
    std::string t = lower_ascii(trim(order_type.value_or("")));
    if (preventive.count(t)) return "preventive";
    if (corrective.count(t)) return "corrective";
    return "other";
}

std::optional<double> months_between(const std::optional<util::TimePoint> &d0,
                                     const std::optional<util::TimePoint> &d1) {
    if (!d0 || !d1) return std::nullopt;
    double seconds = std::chrono::duration<double>(*d1 - *d0).count();
    return std::max(0.0, seconds / 86400 / kDaysPerMonth);
}

nlohmann::json compute_roi(const std::optional<nlohmann::json> &asset,
                           const nlohmann::json &records, const nlohmann::json &work_orders,
                           int alarms_in_period, int period_months,
                           std::optional<double> annual_benefit,
                           std::optional<util::TimePoint> now,
                           const std::optional<nlohmann::json> &thresholds) {
    nlohmann::json th = {{"maint_ratio_high_pct", 15.0},
                         {"corrective_share_high_pct", 60.0},
                         {"nbv_low_pct", 20.0}};
    if (thresholds && thresholds->is_object()) th.update(*thresholds);
    util::TimePoint now_tp = now ? *now : util::now_utc();
    period_months = std::max(1, period_months);
    auto start = now_tp - std::chrono::duration_cast<util::TimePoint::duration>(
                              std::chrono::duration<double>(kDaysPerMonth * period_months * 86400));

    std::vector<nlohmann::json> recs, wos;
    if (records.is_array())
        for (const auto &r : records) {
            auto t = aware(r.value("performed_at", nlohmann::json(nullptr)));
            if ((t ? *t : now_tp) >= start) recs.push_back(r);
        }
    if (work_orders.is_array())
        for (const auto &w : work_orders) {
            auto t = aware(w.value("created_at", nlohmann::json(nullptr)));
            if ((t ? *t : now_tp) >= start) wos.push_back(w);
        }
    std::vector<nlohmann::json> with_cost;
    for (const auto &r : recs)
        if (r.contains("cost") && !r["cost"].is_null()) with_cost.push_back(r);
    double maint_cost = 0;
    for (const auto &r : with_cost) maint_cost += r["cost"].get<double>();
    maint_cost = rnd(maint_cost, 2);
    int corrective = 0, preventive = 0, other = 0;
    for (const auto &w : wos) {
        std::string k = classify_order(w.contains("order_type") && !w["order_type"].is_null()
                                           ? std::optional<std::string>(w["order_type"].get<std::string>())
                                           : std::nullopt);
        if (k == "corrective") ++corrective;
        else if (k == "preventive") ++preventive;
        else ++other;
    }

    nlohmann::json m;
    m["period_months"] = period_months;
    m["maintenance_cost"] = maint_cost;
    m["maintenance_records"] = static_cast<int>(recs.size());
    m["records_with_cost"] = static_cast<int>(with_cost.size());
    m["work_orders"] = static_cast<int>(wos.size());
    m["corrective_orders"] = corrective;
    m["preventive_orders"] = preventive;
    m["other_orders"] = other;
    m["corrective_share_pct"] =
        !wos.empty() ? nlohmann::json(rnd(static_cast<double>(corrective) / wos.size() * 100, 1))
                     : nlohmann::json(nullptr);
    m["alarms"] = alarms_in_period;
    m["cost_per_work_order"] = (!wos.empty() && maint_cost != 0)
                                   ? nlohmann::json(rnd(maint_cost / wos.size(), 2))
                                   : nlohmann::json(nullptr);
    m["annual_maintenance_cost"] = rnd(maint_cost * 12 / period_months, 2);

    std::vector<nlohmann::json> gaps, assumptions;
    std::vector<nlohmann::json> formulas = {
        msg("f_ann", "info", "年化维护成本 = 期间维护成本 × 12 ÷ 期间月数",
            "Annualised maintenance cost = period maintenance cost × 12 ÷ period months")};

    std::optional<double> pv;
    if (asset && asset->contains("purchase_value") && !(*asset)["purchase_value"].is_null())
        pv = (*asset)["purchase_value"].get<double>();
    if (!asset) {
        gaps.push_back(msg("no_asset", "warning", "该设备未关联资产，无法计算购置价值、折旧、净值等指标",
                           "No asset is linked to this device — purchase value, depreciation and net book value cannot be computed"));
    } else if (!pv || *pv == 0) {
        gaps.push_back(msg("no_purchase_value", "warning", "资产未填写购置价值，无法计算折旧与占比类指标",
                           "The asset has no purchase value — depreciation and ratio metrics cannot be computed"));
    }
    if (recs.empty()) {
        gaps.push_back(msg("no_records", "info", "期间内没有维护记录，维护成本按 0 计",
                           "No maintenance records in the period — maintenance cost counts as 0"));
    } else if (with_cost.empty()) {
        gaps.push_back(msg("no_costs", "warning",
                           "期间内有 " + std::to_string(recs.size()) + " 条维护记录，但都没有填写费用",
                           std::to_string(recs.size()) +
                               " maintenance record(s) in the period, none with a cost"));
    } else if (with_cost.size() < recs.size()) {
        gaps.push_back(msg("some_costs_missing", "info",
                           std::to_string(recs.size() - with_cost.size()) + " 条维护记录没有费用，未计入",
                           std::to_string(recs.size() - with_cost.size()) +
                               " record(s) without a cost were not counted"));
    }

    std::optional<double> dep_period;
    if (pv && *pv != 0) {
        int years = 10;
        if (asset->contains("depreciation_years") && !(*asset)["depreciation_years"].is_null())
            years = (*asset)["depreciation_years"].get<int>();
        double monthly = *pv / std::max(years * 12, 1);
        std::optional<double> age = months_between(
            aware(asset->value("purchase_date", nlohmann::json(nullptr))), now_tp);
        if (!age) {
            age = static_cast<double>(period_months);
            gaps.push_back(msg("no_purchase_date", "info", "资产未填写购置日期，净值按“已使用期间月数”估算",
                               "The asset has no purchase date — net book value is estimated from the period length"));
            assumptions.push_back(msg("age_assumed", "info", "净值假设设备已使用的时间等于所选期间",
                                      "Net book value assumes the asset's age equals the selected period"));
        }
        dep_period = rnd(std::min(monthly * period_months, *pv), 2);
        double nbv = rnd(std::max(*pv - monthly * *age, 0.0), 2);
        m["purchase_value"] = rnd(*pv, 2);
        m["depreciation_years"] = years;
        m["asset_age_months"] = rnd(*age, 1);
        m["monthly_depreciation"] = rnd(monthly, 2);
        m["depreciation_in_period"] = *dep_period;
        m["net_book_value"] = nbv;
        m["net_book_value_pct"] = rnd(nbv / *pv * 100, 1);
        m["maintenance_cost_ratio_pct"] = rnd(m["annual_maintenance_cost"].get<double>() / *pv * 100, 2);
        m["total_cost_period"] = rnd(*dep_period + maint_cost, 2);
        formulas.push_back(msg("f_dep", "info", "月折旧 = 购置价值 ÷ (折旧年限 × 12)（直线法）",
                               "Monthly depreciation = purchase value ÷ (depreciation years × 12) (straight line)"));
        formulas.push_back(msg("f_ratio", "info", "维护成本占比 = 年化维护成本 ÷ 购置价值",
                               "Maintenance cost ratio = annualised maintenance cost ÷ purchase value"));
        formulas.push_back(msg("f_tco", "info", "期间总成本 = 期间折旧 + 期间维护成本",
                               "Period total cost = period depreciation + period maintenance cost"));
    }

    if (annual_benefit && *annual_benefit >= 0) {
        double benefit_period = rnd(*annual_benefit * period_months / 12, 2);
        m["annual_benefit"] = rnd(*annual_benefit, 2);
        m["benefit_period"] = benefit_period;
        if (dep_period) {
            double cost_period = *dep_period + maint_cost;
            m["net_benefit_period"] = rnd(benefit_period - cost_period, 2);
            m["roi_pct"] = cost_period != 0
                               ? nlohmann::json(rnd((benefit_period - cost_period) / cost_period * 100, 1))
                               : nlohmann::json(nullptr);
            double net_monthly = *annual_benefit / 12 - m["annual_maintenance_cost"].get<double>() / 12;
            m["payback_months"] = (pv && *pv != 0 && net_monthly > 0)
                                      ? nlohmann::json(rnd(*pv / net_monthly, 1))
                                      : nlohmann::json(nullptr);
            formulas.push_back(msg("f_roi", "info", "ROI = (期间收益 − 期间总成本) ÷ 期间总成本",
                                   "ROI = (period benefit − period total cost) ÷ period total cost"));
            formulas.push_back(msg("f_payback", "info", "回收期(月) = 购置价值 ÷ (月收益 − 月维护成本)",
                                   "Payback (months) = purchase value ÷ (monthly benefit − monthly maintenance cost)"));
            assumptions.push_back(msg("benefit_input", "info", "收益为你输入的估计值，平台无法核实",
                                      "The benefit is your own estimate; the platform cannot verify it"));
        } else {
            gaps.push_back(msg("roi_needs_asset", "warning", "已提供年化收益，但缺少购置价值，无法计算 ROI 与回收期",
                               "An annual benefit was given but the purchase value is missing — ROI and payback cannot be computed"));
        }
    } else {
        gaps.push_back(msg("no_benefit", "info",
                           "未提供年化收益：以下只有成本侧指标，无法给出 ROI% 与回收期（平台不记录设备带来的收益）",
                           "No annual benefit provided — only cost-side indicators are shown; ROI % and payback need a benefit estimate (the platform does not record it)"));
    }

    std::vector<nlohmann::json> flags;
    if (m.contains("maintenance_cost_ratio_pct") && !m["maintenance_cost_ratio_pct"].is_null()) {
        double ratio = m["maintenance_cost_ratio_pct"].get<double>();
        if (ratio >= th["maint_ratio_high_pct"].get<double>()) {
            flags.push_back(msg("high_maintenance_ratio", "warning",
                                "年化维护成本约占购置价值的 " + fmt1(ratio) + "%（阈值 " +
                                    fmtg(th["maint_ratio_high_pct"].get<double>()) +
                                    "%），建议评估继续维修与更换的成本对比",
                                "Annualised maintenance cost is ≈ " + fmt1(ratio) +
                                    "% of purchase value (threshold " +
                                    fmtg(th["maint_ratio_high_pct"].get<double>()) +
                                    "%) — compare repair vs replace"));
        }
    }
    if (!m["corrective_share_pct"].is_null()) {
        double share = m["corrective_share_pct"].get<double>();
        if (!wos.empty() && wos.size() >= 3 && share >= th["corrective_share_high_pct"].get<double>()) {
            flags.push_back(msg("corrective_heavy", "warning",
                                "故障性工单占比 " + fmt0(share) + "%（" + std::to_string(corrective) +
                                    "/" + std::to_string(wos.size()) + "），预防性维护偏少",
                                "Corrective orders are " + fmt0(share) + "% of work orders (" +
                                    std::to_string(corrective) + "/" + std::to_string(wos.size()) +
                                    ") — little preventive maintenance"));
        }
    }
    if (m.contains("net_book_value_pct") && !m["net_book_value_pct"].is_null()) {
        double pct = m["net_book_value_pct"].get<double>();
        if (pct <= th["nbv_low_pct"].get<double>()) {
            flags.push_back(msg("near_end_of_life", "info",
                                "账面净值仅剩购置价值的 " + fmt0(pct) + "%，接近折旧期末，建议规划更新预算",
                                "Net book value is only " + fmt0(pct) +
                                    "% of purchase value — near the end of its depreciation life; plan a replacement budget"));
        }
    }
    if (m.contains("roi_pct") && !m["roi_pct"].is_null() && m["roi_pct"].get<double>() < 0) {
        flags.push_back(msg("negative_roi", "warning",
                            "按所填收益，期间 ROI 为 " + fmt1(m["roi_pct"].get<double>()) +
                                "%（收益不足以覆盖期间总成本）",
                            "With the benefit you entered, period ROI is " +
                                fmt1(m["roi_pct"].get<double>()) +
                                "% (benefit does not cover total cost)"));
    }
    if (!wos.empty() && preventive == 0 && wos.size() >= 3) {
        flags.push_back(msg("no_preventive", "info", "期间没有任何预防性（校准/巡检/保养）工单",
                            "No preventive (calibration / inspection / maintenance) work orders in the period"));
    }

    assumptions.push_back(msg("order_classes", "info",
                              "工单类型归类：校准/巡检/保养 = 预防性；维修/更换/故障 = 故障性；其他不计入占比分子",
                              "Order types: calibration / inspection / maintenance = preventive; repair / replacement / fault = corrective; others are not counted as corrective"));
    return {{"metrics", m},
            {"flags", flags},
            {"data_gaps", gaps},
            {"assumptions", assumptions},
            {"formulas", formulas},
            {"thresholds", th}};
}

}  // namespace aims::roi
