// Lab analysis — see lab_analysis.h.
#include "lab_analysis.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

#include "ts_profiler.h"
#include "util_time.h"

namespace aims::lab {
namespace {

double mean_v(const std::vector<double> &xs) {
    double s = 0;
    for (double x : xs) s += x;
    return s / static_cast<double>(xs.size());
}
double rnd(double v, int nd) { return tsprof::py_round(v, nd); }

std::string fmt2(double x) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2f", x);
    return buf;
}
std::string fmt4(double x) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.4f", x);
    return buf;
}
std::string fmt0(double x) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.0f", x);
    return buf;
}
std::string fmt_signed2(double x) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%+.2f", x);
    return buf;
}

std::optional<double> epoch_of(const nlohmann::json &v) {
    if (!v.is_string()) return std::nullopt;
    auto tp = util::parse_datetime(v.get<std::string>());
    if (!tp) return std::nullopt;
    return std::chrono::duration<double>(tp->time_since_epoch()).count();
}

nlohmann::json chk(const std::string &code, bool ok, const nlohmann::json &value,
                   const nlohmann::json &threshold, const std::string &zh,
                   const std::string &en) {
    static const std::set<std::string> hard = {"pairs", "match_rate", "r2", "mape"};
    return {{"code", code},
            {"ok", ok},
            {"hard", hard.count(code) > 0},
            {"value", value},
            {"threshold", threshold},
            {"zh", zh},
            {"en", en}};
}

}  // namespace

const char *kDisclaimerZh =
    "本结果是基于所列判据的自动合格判定与留痕，不是计量认可（CNAS/ISO 17025）或法定检定；默认阈值为假设值，请按你们的验收标准调整。";
const char *kDisclaimerEn =
    "This is an automated conformity check against the listed criteria, with an audit trail. It is not a metrological accreditation (CNAS / ISO 17025) or legal verification; the default thresholds are assumptions — set them to your own acceptance limits.";

double t_crit_95(int df) {
    static const std::map<int, double> table = {
        {1, 12.706}, {2, 4.303}, {3, 3.182}, {4, 2.776}, {5, 2.571}, {6, 2.447},
        {7, 2.365},  {8, 2.306}, {9, 2.262}, {10, 2.228}, {11, 2.201}, {12, 2.179},
        {13, 2.160}, {14, 2.145}, {15, 2.131}, {16, 2.120}, {17, 2.110}, {18, 2.101},
        {19, 2.093}, {20, 2.086}, {21, 2.080}, {22, 2.074}, {23, 2.069}, {24, 2.064},
        {25, 2.060}, {26, 2.056}, {27, 2.052}, {28, 2.048}, {29, 2.045}, {30, 2.042},
    };
    if (df < 1) return std::numeric_limits<double>::infinity();
    auto it = table.find(df);
    if (it != table.end()) return it->second;
    if (df <= 40) return 2.021;
    if (df <= 60) return 2.000;
    if (df <= 120) return 1.980;
    return 1.960;
}

std::pair<nlohmann::json, nlohmann::json> pair_with_measurements(
    const nlohmann::json &samples, const std::vector<double> &times,
    const std::vector<double> &values, double window_minutes, const std::string &aggregate) {
    if (aggregate != "mean" && aggregate != "median" && aggregate != "nearest")
        throw std::invalid_argument("aggregate must be mean / median / nearest");
    double w = window_minutes * 60.0;
    nlohmann::json pairs = nlohmann::json::array();
    nlohmann::json unmatched = nlohmann::json::array();
    if (!samples.is_array()) return {pairs, unmatched};
    for (const auto &s : samples) {
        nlohmann::json base;
        base["sample_id"] = s.value("id", nlohmann::json(nullptr));
        base["sample_no"] = s.value("sample_no", nlohmann::json(nullptr));
        base["sampled_at"] = s.value("sampled_at", nlohmann::json(nullptr));
        bool has_lab = s.contains("lab_value") && !s["lab_value"].is_null();
        auto t_ep = epoch_of(s.value("sampled_at", nlohmann::json(nullptr)));
        if (!has_lab || !t_ep) {
            nlohmann::json u = base;
            u["reason"] = !has_lab ? "no_lab_value" : "no_time";
            unmatched.push_back(u);
            continue;
        }
        double t0 = *t_ep;
        auto lo = std::lower_bound(times.begin(), times.end(), t0 - w) - times.begin();
        auto hi = std::upper_bound(times.begin(), times.end(), t0 + w) - times.begin();
        if (hi <= lo) {
            nlohmann::json u = base;
            u["reason"] = "no_data_in_window";
            unmatched.push_back(u);
            continue;
        }
        size_t nearest = static_cast<size_t>(lo);
        for (size_t i = static_cast<size_t>(lo) + 1; i < static_cast<size_t>(hi); ++i)
            if (std::fabs(times[i] - t0) < std::fabs(times[nearest] - t0)) nearest = i;
        double online = 0;
        if (aggregate == "nearest") {
            online = values[nearest];
        } else if (aggregate == "median") {
            std::vector<double> sv(values.begin() + lo, values.begin() + hi);
            std::sort(sv.begin(), sv.end());
            size_t n = sv.size();
            online = n % 2 ? sv[n / 2] : (sv[n / 2 - 1] + sv[n / 2]) / 2;
        } else {
            double sum = 0;
            for (size_t i = static_cast<size_t>(lo); i < static_cast<size_t>(hi); ++i)
                sum += values[i];
            online = sum / (hi - lo);
        }
        double labv = s["lab_value"].get<double>();
        double diff = online - labv;
        nlohmann::json p = base;
        p["lab"] = labv;
        p["online"] = rnd(online, 6);
        p["n_points"] = static_cast<int>(hi - lo);
        p["nearest_delta_min"] = rnd(std::fabs(times[nearest] - t0) / 60, 2);
        p["diff"] = rnd(diff, 6);
        p["diff_pct"] = labv != 0 ? nlohmann::json(rnd(diff / labv * 100, 4)) : nlohmann::json(nullptr);
        pairs.push_back(p);
    }
    return {pairs, unmatched};
}

nlohmann::json compare_stats(const nlohmann::json &pairs) {
    int n = pairs.is_array() ? static_cast<int>(pairs.size()) : 0;
    nlohmann::json out;
    out["pairs"] = n;
    if (n < 2) return out;
    std::vector<double> xs, ys;
    for (const auto &p : pairs) {
        xs.push_back(p["lab"].get<double>());
        ys.push_back(p["online"].get<double>());
    }
    double mx = mean_v(xs), my = mean_v(ys);
    double sxx = 0, syy = 0, sxy = 0;
    for (int i = 0; i < n; ++i) {
        sxx += (xs[i] - mx) * (xs[i] - mx);
        syy += (ys[i] - my) * (ys[i] - my);
        sxy += (xs[i] - mx) * (ys[i] - my);
    }
    double slope = sxx ? sxy / sxx : 0.0;
    double intercept = my - slope * mx;
    std::vector<double> diffs;
    for (int i = 0; i < n; ++i) diffs.push_back(ys[i] - xs[i]);
    double bias = mean_v(diffs);
    double sd = 0;
    for (double d : diffs) sd += (d - bias) * (d - bias);
    sd = std::sqrt(sd / (n - 1));
    std::vector<double> pct;
    for (const auto &p : pairs)
        if (p.contains("diff_pct") && !p["diff_pct"].is_null())
            pct.push_back(p["diff_pct"].get<double>());
    double r2 = (sxx && syy) ? rnd((sxy * sxy) / (sxx * syy), 6) : 0.0;
    double t = 0;
    if (sd > 0) {
        t = bias / (sd / std::sqrt(n));
    } else {
        t = bias == 0 ? 0.0 : std::numeric_limits<double>::infinity();
    }
    double tc = t_crit_95(n - 1);
    double mae_sum = 0, rmse_sum = 0, max_abs = 0;
    for (double d : diffs) {
        mae_sum += std::fabs(d);
        rmse_sum += d * d;
        max_abs = std::max(max_abs, std::fabs(d));
    }
    out["slope"] = rnd(slope, 6);
    out["intercept"] = rnd(intercept, 6);
    out["r_squared"] = r2;
    out["bias"] = rnd(bias, 6);
    out["sd_diff"] = rnd(sd, 6);
    out["bias_pct"] = !pct.empty() ? nlohmann::json(rnd(mean_v(pct), 4)) : nlohmann::json(nullptr);
    out["mae"] = rnd(mae_sum / n, 6);
    std::vector<double> abs_pct;
    for (double v : pct) abs_pct.push_back(std::fabs(v));
    out["mape_pct"] = !pct.empty() ? nlohmann::json(rnd(mean_v(abs_pct), 4)) : nlohmann::json(nullptr);
    out["rmse"] = rnd(std::sqrt(rmse_sum / n), 6);
    out["loa_low"] = rnd(bias - 1.96 * sd, 6);
    out["loa_high"] = rnd(bias + 1.96 * sd, 6);
    out["max_abs_dev"] = rnd(max_abs, 6);
    out["t_stat"] = std::isfinite(t) ? nlohmann::json(rnd(t, 4)) : nlohmann::json(nullptr);
    out["t_crit"] = tc;
    out["bias_significant"] = std::fabs(t) > tc;

    std::vector<double> ts;
    bool all_have_time = true;
    for (const auto &p : pairs) {
        if (!p.contains("sampled_at") || p["sampled_at"].is_null()) {
            all_have_time = false;
            break;
        }
        auto e = epoch_of(p["sampled_at"]);
        if (!e) {
            all_have_time = false;
            break;
        }
        ts.push_back(*e);
    }
    if (all_have_time && static_cast<int>(ts.size()) == n && n >= 4 &&
        std::set<double>(ts.begin(), ts.end()).size() > 1) {
        double mt = mean_v(ts);
        double stt = 0, sdd = 0, std_ = 0;
        for (int i = 0; i < n; ++i) {
            stt += (ts[i] - mt) * (ts[i] - mt);
            sdd += (diffs[i] - bias) * (diffs[i] - bias);
            std_ += (ts[i] - mt) * (diffs[i] - bias);
        }
        double r = (stt && sdd) ? std_ / std::sqrt(stt * sdd) : 0.0;
        double tr = std::fabs(r) < 1 ? r * std::sqrt((n - 2) / (1 - r * r))
                                     : std::numeric_limits<double>::infinity();
        out["drift_r"] = rnd(r, 4);
        out["drift_significant"] = std::fabs(tr) > t_crit_95(n - 2);
    } else {
        out["drift_r"] = nullptr;
        out["drift_significant"] = false;
    }
    return out;
}

nlohmann::json link_calibration(const nlohmann::json &pairs,
                                const std::optional<nlohmann::json> &last_calibration,
                                double near_zero_pct, double shrink_ratio) {
    nlohmann::json base = {{"conclusion", "unknown"},
                           {"reason", nullptr},
                           {"before_mean_abs_pct", nullptr},
                           {"after_mean_abs_pct", nullptr},
                           {"pairs_before", 0},
                           {"pairs_after", 0},
                           {"calibrated_at", nullptr}};
    if (!last_calibration) {
        base["reason"] = "no_calibration_record";
        return base;
    }
    auto cal_ep = epoch_of(last_calibration->value("calibrated_at", nlohmann::json(nullptr)));
    if (cal_ep) {
        auto tp = util::from_epoch_seconds(static_cast<int64_t>(std::llround(*cal_ep)));
        base["calibrated_at"] = util::format_iso(tp) + "+00:00";
    }
    std::vector<double> before, after;
    if (pairs.is_array()) {
        for (const auto &p : pairs) {
            if (!p.contains("diff_pct") || p["diff_pct"].is_null()) continue;
            auto t_ep = epoch_of(p.value("sampled_at", nlohmann::json(nullptr)));
            bool is_after = cal_ep && t_ep && *t_ep >= *cal_ep;
            (is_after ? after : before).push_back(std::fabs(p["diff_pct"].get<double>()));
        }
    }
    base["pairs_before"] = static_cast<int>(before.size());
    base["pairs_after"] = static_cast<int>(after.size());
    if (after.empty()) {
        base["reason"] = "no_post_calibration_pairs";
        return base;
    }
    double after_mean = mean_v(after);
    std::optional<double> before_mean =
        before.empty() ? std::nullopt : std::optional<double>(mean_v(before));
    base["after_mean_abs_pct"] = rnd(after_mean, 4);
    base["before_mean_abs_pct"] =
        before_mean ? nlohmann::json(rnd(*before_mean, 4)) : nlohmann::json(nullptr);
    double threshold =
        before_mean ? std::max(near_zero_pct, shrink_ratio * *before_mean) : near_zero_pct;
    if (after_mean <= threshold) {
        base["conclusion"] = "instrument_drift";
        base["reason"] = "deviation returned to near zero after calibration";
    } else {
        base["conclusion"] = "process_change";
        base["reason"] = "deviation persists after calibration";
    }
    return base;
}

nlohmann::json certify(const nlohmann::json &stats, int total_samples,
                       const std::optional<nlohmann::json> &criteria) {
    nlohmann::json c = {{"min_pairs", 5},
                        {"min_match_rate", 0.8},
                        {"min_r2", 0.95},
                        {"max_mape_pct", 5.0},
                        {"max_abs_bias_pct", 3.0},
                        {"bias_not_significant", true},
                        {"no_significant_drift", true}};
    if (criteria && criteria->is_object())
        for (auto it = criteria->begin(); it != criteria->end(); ++it)
            if (!it.value().is_null()) c[it.key()] = it.value();
    c["min_pairs"] = std::max(3, static_cast<int>(c["min_pairs"].get<double>()));
    int n = stats.value("pairs", 0);
    std::vector<nlohmann::json> checks;
    checks.push_back(chk("pairs", n >= c["min_pairs"].get<int>(), n, c["min_pairs"],
                         "有效配对样本 " + std::to_string(n) + " 个（至少 " +
                             std::to_string(c["min_pairs"].get<int>()) + " 个）",
                         std::to_string(n) + " matched pair(s) (need ≥ " +
                             std::to_string(c["min_pairs"].get<int>()) + ")"));
    nlohmann::json disclaimer = {{"zh", kDisclaimerZh}, {"en", kDisclaimerEn}};
    if (n < c["min_pairs"].get<int>()) {
        return {{"status", "insufficient"},
                {"score", 0.0},
                {"checks", checks},
                {"criteria", c},
                {"disclaimer", disclaimer}};
    }
    double rate = total_samples ? static_cast<double>(n) / total_samples : 0.0;
    checks.push_back(chk("match_rate", rate >= c["min_match_rate"].get<double>(), rnd(rate, 3),
                         c["min_match_rate"],
                         "数据匹配率 " + fmt0(rate * 100) + "%（要求 ≥ " +
                             fmt0(c["min_match_rate"].get<double>() * 100) +
                             "%）：在线数据覆盖了多少化验样本",
                         "Match rate " + fmt0(rate * 100) + "% (need ≥ " +
                             fmt0(c["min_match_rate"].get<double>() * 100) +
                             "%): how many lab samples have online data"));
    double r2 = stats.value("r_squared", 0.0);
    checks.push_back(chk("r2", r2 >= c["min_r2"].get<double>(), r2, c["min_r2"],
                         "R² = " + fmt4(r2) + "（要求 ≥ " +
                             tsprof::py_float_str(c["min_r2"].get<double>()) + "）",
                         "R² = " + fmt4(r2) + " (need ≥ " +
                             tsprof::py_float_str(c["min_r2"].get<double>()) + ")"));
    std::optional<double> mape =
        stats.contains("mape_pct") && !stats["mape_pct"].is_null()
            ? std::optional<double>(stats["mape_pct"].get<double>())
            : std::nullopt;
    checks.push_back(chk("mape", mape && *mape <= c["max_mape_pct"].get<double>(),
                         mape ? nlohmann::json(*mape) : nlohmann::json(nullptr),
                         c["max_mape_pct"],
                         mape ? "平均绝对偏差 " + fmt2(*mape) + "%（要求 ≤ " +
                                    tsprof::py_float_str(c["max_mape_pct"].get<double>()) + "%）"
                              : "无法计算平均绝对偏差（化验值含 0）",
                         mape ? "Mean absolute deviation " + fmt2(*mape) + "% (need ≤ " +
                                    tsprof::py_float_str(c["max_mape_pct"].get<double>()) + "%)"
                              : "Mean absolute deviation unavailable (lab value is 0)"));
    std::optional<double> bp =
        stats.contains("bias_pct") && !stats["bias_pct"].is_null()
            ? std::optional<double>(stats["bias_pct"].get<double>())
            : std::nullopt;
    checks.push_back(chk("bias_pct", bp && std::fabs(*bp) <= c["max_abs_bias_pct"].get<double>(),
                         bp ? nlohmann::json(*bp) : nlohmann::json(nullptr),
                         c["max_abs_bias_pct"],
                         bp ? "系统偏差 " + fmt_signed2(*bp) + "%（要求 |偏差| ≤ " +
                                    tsprof::py_float_str(c["max_abs_bias_pct"].get<double>()) + "%）"
                            : "无法计算系统偏差",
                         bp ? "Systematic bias " + fmt_signed2(*bp) + "% (need |bias| ≤ " +
                                    tsprof::py_float_str(c["max_abs_bias_pct"].get<double>()) + "%)"
                            : "Systematic bias unavailable"));
    if (c["bias_not_significant"].get<bool>()) {
        bool sig = stats.value("bias_significant", false);
        checks.push_back(chk("bias_sig", !sig,
                             stats.value("t_stat", nlohmann::json(nullptr)),
                             stats.value("t_crit", nlohmann::json(nullptr)),
                             std::string("配对 t 检验：偏差在 95% 水平上") + (sig ? "显著不为 0" : "与 0 无显著差异"),
                             std::string("Paired t-test: bias is ") +
                                 (sig ? "significantly different from 0"
                                      : "not significantly different from 0") +
                                 " at 95%"));
    }
    if (c["no_significant_drift"].get<bool>()) {
        bool dsig = stats.value("drift_significant", false);
        checks.push_back(chk("drift", !dsig,
                             stats.value("drift_r", nlohmann::json(nullptr)),
                             nlohmann::json(nullptr),
                             std::string("偏差随时间") + (dsig ? "出现显著漂移趋势" : "无显著漂移"),
                             std::string("Deviation shows ") +
                                 (dsig ? "a significant drift over time"
                                       : "no significant drift over time")));
    }
    bool hard_fail = false, soft_fail = false;
    int ok_count = 0;
    for (const auto &k : checks) {
        if (k["ok"].get<bool>()) ++ok_count;
        if (!k["ok"].get<bool>()) {
            if (k["hard"].get<bool>()) hard_fail = true;
            else soft_fail = true;
        }
    }
    std::string status = hard_fail ? "failed" : (soft_fail ? "conditional" : "certified");
    return {{"status", status},
            {"score", rnd(static_cast<double>(ok_count) / checks.size() * 100, 1)},
            {"checks", checks},
            {"criteria", c},
            {"disclaimer", disclaimer}};
}

}  // namespace aims::lab
