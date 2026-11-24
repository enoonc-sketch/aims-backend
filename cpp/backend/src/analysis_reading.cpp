// Data-analysis reading — see analysis_reading.h.
#include "analysis_reading.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

#include "ts_profiler.h"

namespace aims::reading {
namespace {

double mean_v(const std::vector<double> &xs) {
    double s = 0;
    for (double x : xs) s += x;
    return s / static_cast<double>(xs.size());
}
double std_v(const std::vector<double> &xs) {
    double m = mean_v(xs);
    double s = 0;
    for (double x : xs) s += (x - m) * (x - m);
    return std::sqrt(s / static_cast<double>(xs.size()));
}
double median_v(std::vector<double> s) {
    std::sort(s.begin(), s.end());
    size_t n = s.size();
    return n % 2 ? s[n / 2] : (s[n / 2 - 1] + s[n / 2]) / 2;
}

// Python f"{x:.3f}".rstrip("0").rstrip(".")  (or %.3g when |x| >= 1e6).
std::string fmt_f(double x, int nd = 3) {
    char buf[64];
    if (std::fabs(x) < 1e6) {
        std::snprintf(buf, sizeof(buf), "%.*f", nd, x);
        std::string s = buf;
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
        return s;
    }
    std::snprintf(buf, sizeof(buf), "%.3g", x);
    return buf;
}
std::string fmt2(double x) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2f", x);
    return buf;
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
std::string fmt_pct2(double x) {  // f"{x:+.2f}%"
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%+.2f%%", x);
    return buf;
}

nlohmann::json finding(const std::string &sev, const std::string &code,
                       const std::optional<std::string> &series, const std::string &zh,
                       const std::string &en, const nlohmann::json &evidence = nlohmann::json::object()) {
    nlohmann::json f;
    f["severity"] = sev;
    f["code"] = code;
    f["series"] = series ? nlohmann::json(*series) : nlohmann::json(nullptr);
    f["zh"] = zh;
    f["en"] = en;
    f["evidence"] = evidence;
    return f;
}

std::vector<std::optional<double>> floats(const nlohmann::json &vals) {
    std::vector<std::optional<double>> out;
    if (!vals.is_array()) return out;
    for (const auto &v : vals) {
        if (v.is_number()) {
            double f = v.get<double>();
            out.push_back(std::isfinite(f) ? std::optional<double>(f) : std::nullopt);
        } else if (v.is_string()) {
            try {
                size_t used = 0;
                double f = std::stod(v.get<std::string>(), &used);
                out.push_back(used > 0 && std::isfinite(f) ? std::optional<double>(f)
                                                           : std::nullopt);
            } catch (...) {
                out.push_back(std::nullopt);
            }
        } else {
            out.push_back(std::nullopt);
        }
    }
    return out;
}

}  // namespace

std::tuple<double, double, double> linear_fit(const std::vector<double> &ys) {
    size_t n = ys.size();
    if (n < 2) return {0.0, ys.empty() ? 0.0 : ys[0], 0.0};
    double mx = (static_cast<double>(n) - 1) / 2.0;
    double my = mean_v(ys);
    double sxx = 0, sxy = 0, syy = 0;
    for (size_t i = 0; i < n; ++i) {
        double dx = static_cast<double>(i) - mx;
        double dy = ys[i] - my;
        sxx += dx * dx;
        sxy += dx * dy;
        syy += dy * dy;
    }
    double slope = sxx ? sxy / sxx : 0.0;
    double r2 = (sxx && syy) ? (sxy * sxy) / (sxx * syy) : 0.0;
    return {slope, my - slope * mx, r2};
}

std::optional<double> pearson(const std::vector<double> &a, const std::vector<double> &b) {
    if (a.size() != b.size() || a.size() < 3) return std::nullopt;
    double ma = mean_v(a), mb = mean_v(b);
    double saa = 0, sbb = 0, sab = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        saa += (a[i] - ma) * (a[i] - ma);
        sbb += (b[i] - mb) * (b[i] - mb);
        sab += (a[i] - ma) * (b[i] - mb);
    }
    if (!saa || !sbb) return std::nullopt;
    return sab / std::sqrt(saa * sbb);
}

std::vector<int> outlier_indices(const std::vector<double> &xs, double z) {
    if (xs.size() < 5) return {};
    double med = median_v(xs);
    std::vector<double> dev;
    for (double x : xs) dev.push_back(std::fabs(x - med));
    double mad = median_v(dev);
    if (mad == 0) return {};
    std::vector<int> out;
    for (size_t i = 0; i < xs.size(); ++i)
        if (std::fabs(0.6745 * (xs[i] - med) / mad) > z) out.push_back(static_cast<int>(i));
    return out;
}

double flatline_ratio(const std::vector<double> &xs) {
    if (xs.size() < 2) return 0.0;
    int same = 0;
    for (size_t i = 1; i < xs.size(); ++i)
        if (xs[i] == xs[i - 1]) ++same;
    return static_cast<double>(same) / (xs.size() - 1);
}

nlohmann::json read_series(const nlohmann::json &series, bool check_sum,
                           const std::optional<std::vector<std::string>> &sum_components,
                           int max_corr_pairs,
                           const std::optional<nlohmann::json> &thresholds) {
    nlohmann::json th = {
        {"min_points", 5},
        {"missing_warn_pct", 10.0},
        {"flatline_ratio", 0.9},
        {"trend_min_r2", 0.5},
        {"trend_min_change_pct", 2.0},
        {"noise_warn_pct", 5.0},
        {"outlier_z", 3.5},
        {"sum_low", 99.0},
        {"sum_high", 101.0},
        {"strong_corr", 0.9},
    };
    if (thresholds && thresholds->is_object()) th.update(*thresholds);
    auto th_d = [&](const std::string &k) { return th[k].get<double>(); };
    auto th_i = [&](const std::string &k) { return th[k].get<int>(); };

    std::map<std::string, std::vector<std::optional<double>>> raw;
    if (series.is_object())
        for (auto it = series.begin(); it != series.end(); ++it) raw[it.key()] = floats(it.value());

    std::vector<nlohmann::json> stats_out;
    std::vector<nlohmann::json> findings;
    std::map<std::string, std::vector<double>> clean;

    for (auto &[name, vals] : raw) {
        std::vector<double> good;
        for (const auto &v : vals)
            if (v) good.push_back(*v);
        int total = static_cast<int>(vals.size());
        int n = static_cast<int>(good.size());
        int missing = total - n;
        nlohmann::json st;
        st["name"] = name;
        st["count"] = n;
        st["missing"] = missing;
        if (n == 0) {
            findings.push_back(finding("warning", "no_data", name, name + "：没有有效数据",
                                       name + ": no valid data"));
            stats_out.push_back(st);
            continue;
        }
        clean[name] = good;
        double mn = mean_v(good), sd = std_v(good);
        st["min"] = *std::min_element(good.begin(), good.end());
        st["max"] = *std::max_element(good.begin(), good.end());
        st["mean"] = tsprof::py_round(mn, 6);
        st["std"] = tsprof::py_round(sd, 6);
        st["cv_pct"] = mn != 0 ? nlohmann::json(tsprof::py_round(sd / std::fabs(mn) * 100, 3))
                               : nlohmann::json(nullptr);
        st["first"] = good.front();
        st["last"] = good.back();
        if (n < th_i("min_points")) {
            findings.push_back(finding("info", "few_points", name,
                                       name + "：仅 " + std::to_string(n) + " 个有效点，趋势/异常判断不可靠",
                                       name + ": only " + std::to_string(n) +
                                           " valid points — trend/outlier checks are unreliable",
                                       {{"n", n}}));
            stats_out.push_back(st);
            continue;
        }
        auto [slope, intercept, r2] = linear_fit(good);
        double change = slope * (n - 1);
        std::optional<double> change_pct = mn != 0
                                               ? std::optional<double>(change / std::fabs(mn) * 100)
                                               : std::nullopt;
        std::vector<double> resid;
        for (size_t i = 0; i < good.size(); ++i)
            resid.push_back(good[i] - (intercept + slope * static_cast<double>(i)));
        std::optional<double> noise_pct =
            mn != 0 ? std::optional<double>(std_v(resid) / std::fabs(mn) * 100) : std::nullopt;
        st["slope_per_step"] = tsprof::py_round(slope, 8);
        st["r2"] = tsprof::py_round(r2, 4);
        st["fitted_change"] = tsprof::py_round(change, 6);
        st["fitted_change_pct"] =
            change_pct ? nlohmann::json(tsprof::py_round(*change_pct, 3)) : nlohmann::json(nullptr);
        st["noise_pct"] =
            noise_pct ? nlohmann::json(tsprof::py_round(*noise_pct, 3)) : nlohmann::json(nullptr);
        bool big = change_pct ? (std::fabs(*change_pct) >= th_d("trend_min_change_pct"))
                              : (sd > 0 && std::fabs(change) >= 2 * sd);
        if (r2 >= th_d("trend_min_r2") && big) {
            bool up = change > 0;
            std::string pct = change_pct ? fmt_pct2(*change_pct) : fmt_f(change);
            st["trend"] = up ? "rising" : "falling";
            findings.push_back(finding(
                "warning", "trend", name,
                name + "：窗口内呈" + (up ? "上升" : "下降") + "趋势，拟合变化约 " + pct +
                    "（R²=" + fmt2(r2) + "）",
                name + ": " + (up ? "rising" : "falling") + " over the window, fitted change ≈ " +
                    pct + " (R²=" + fmt2(r2) + ")",
                {{"r2", tsprof::py_round(r2, 4)},
                 {"change_pct", change_pct ? nlohmann::json(*change_pct) : nlohmann::json(nullptr)}}));
        } else {
            st["trend"] = "stable";
        }
        if (noise_pct && *noise_pct >= th_d("noise_warn_pct") && st["trend"] == "stable") {
            findings.push_back(finding(
                "warning", "noise", name,
                name + "：围绕均值波动较大（残差标准差约占均值 " + fmt1(*noise_pct) + "%）",
                name + ": noisy — residual std ≈ " + fmt1(*noise_pct) + "% of the mean",
                {{"noise_pct", *noise_pct}}));
        }
        double fr = flatline_ratio(good);
        if (fr >= th_d("flatline_ratio") && n >= 10) {
            findings.push_back(finding(
                "warning", "flatline", name,
                name + "：" + fmt0(fr * 100) + "% 的相邻读数完全相同，疑似传感器卡死/数据未更新",
                name + ": " + fmt0(fr * 100) +
                    "% of consecutive readings are identical — possible stuck sensor or stale data",
                {{"ratio", tsprof::py_round(fr, 3)}}));
        }
        auto out = outlier_indices(good, th_d("outlier_z"));
        if (!out.empty()) {
            st["outliers"] = static_cast<int>(out.size());
            std::string sev =
                (out.size() >= 3 || static_cast<double>(out.size()) / n >= 0.01) ? "warning" : "info";
            int worst = out[0];
            for (int i : out)
                if (std::fabs(good[i] - mn) > std::fabs(good[worst] - mn)) worst = i;
            findings.push_back(finding(
                sev, "outliers", name,
                name + "：发现 " + std::to_string(out.size()) + " 个离群点（最极端值 " +
                    fmt_f(good[worst]) + "，位于第 " + std::to_string(worst + 1) + " 个有效点）",
                name + ": " + std::to_string(out.size()) + " outlier(s) (most extreme " +
                    fmt_f(good[worst]) + " at valid point #" + std::to_string(worst + 1) + ")",
                {{"count", static_cast<int>(out.size())}, {"index", worst}}));
        }
        if (total && static_cast<double>(missing) / total * 100 >= th_d("missing_warn_pct")) {
            findings.push_back(finding(
                "warning", "missing", name,
                name + "：缺失 " + std::to_string(missing) + "/" + std::to_string(total) +
                    " 个读数（" + fmt0(static_cast<double>(missing) / total * 100) + "%）",
                name + ": " + std::to_string(missing) + "/" + std::to_string(total) +
                    " readings missing (" + fmt0(static_cast<double>(missing) / total * 100) + "%)",
                {{"missing", missing}, {"total", total}}));
        }
        stats_out.push_back(st);
    }

    // Component-sum check.
    nlohmann::json sum_check = nullptr;
    std::vector<std::string> wanted;
    if (sum_components) {
        for (const auto &c : *sum_components)
            if (raw.count(c)) wanted.push_back(c);
    } else {
        for (const auto &kv : raw) wanted.push_back(kv.first);
    }
    std::vector<std::string> names, excluded;
    for (const auto &c : wanted) {
        bool any = false;
        for (const auto &v : raw[c])
            if (v) any = true;
        (any ? names : excluded).push_back(c);
    }
    if (check_sum && names.size() >= 2) {
        size_t length = raw[names[0]].size();
        for (const auto &c : names) length = std::min(length, raw[c].size());
        std::vector<double> sums;
        for (size_t i = 0; i < length; ++i) {
            bool all = true;
            double s = 0;
            for (const auto &c : names) {
                if (!raw[c][i]) {
                    all = false;
                    break;
                }
                s += *raw[c][i];
            }
            if (all) sums.push_back(s);
        }
        if (!sums.empty()) {
            int inside = 0;
            for (double s : sums)
                if (th_d("sum_low") <= s && s <= th_d("sum_high")) ++inside;
            double share = static_cast<double>(inside) / sums.size();
            double smin = *std::min_element(sums.begin(), sums.end());
            double smax = *std::max_element(sums.begin(), sums.end());
            double smean = mean_v(sums);
            sum_check = {{"components", names},
                         {"excluded_no_data", excluded},
                         {"samples", static_cast<int>(sums.size())},
                         {"within_range_pct", tsprof::py_round(share * 100, 2)},
                         {"min", tsprof::py_round(smin, 4)},
                         {"max", tsprof::py_round(smax, 4)},
                         {"mean", tsprof::py_round(smean, 4)},
                         {"low", th_d("sum_low")},
                         {"high", th_d("sum_high")}};
            std::string sev = share >= 0.99 ? "info" : (share >= 0.9 ? "warning" : "critical");
            std::string extra = excluded.empty()
                                    ? ""
                                    : "；无数据未计入：" + [&] {
                                          std::string s;
                                          for (size_t i = 0; i < excluded.size(); ++i) {
                                              if (i) s += ", ";
                                              s += excluded[i];
                                          }
                                          return s;
                                      }();
            std::string extra_en = excluded.empty()
                                       ? ""
                                       : "; left out (no data): " + [&] {
                                             std::string s;
                                             for (size_t i = 0; i < excluded.size(); ++i) {
                                                 if (i) s += ", ";
                                                 s += excluded[i];
                                             }
                                             return s;
                                         }();
            findings.push_back(finding(
                sev, "component_sum", std::nullopt,
                "成分总和检查（" + std::to_string(names.size()) + " 个组分）：" + fmt1(share * 100) +
                    "% 的采样点落在 " + fmtg(th_d("sum_low")) + "–" + fmtg(th_d("sum_high")) +
                    "% 内（范围 " + fmt2(smin) + "–" + fmt2(smax) + "，均值 " + fmt2(smean) + "）" +
                    extra,
                "Component-sum check (" + std::to_string(names.size()) +
                    " components): " + fmt1(share * 100) + "% of samples within " +
                    fmtg(th_d("sum_low")) + "–" + fmtg(th_d("sum_high")) + "% (range " + fmt2(smin) +
                    "–" + fmt2(smax) + ", mean " + fmt2(smean) + ")" + extra_en,
                sum_check));
        } else {
            findings.push_back(finding("info", "component_sum", std::nullopt,
                                       "成分总和检查：没有各组分同时有值的采样点",
                                       "Component-sum check: no sample has every component present"));
        }
    }

    // Strongest cross-correlations (equal-length, aligned series only).
    std::vector<nlohmann::json> corr;
    size_t first_len = raw.empty() ? 0 : raw.begin()->second.size();
    std::vector<std::string> ks;
    for (const auto &kv : clean)
        if (raw[kv.first].size() == first_len) ks.push_back(kv.first);
    for (size_t i = 0; i < ks.size(); ++i) {
        for (size_t j = i + 1; j < ks.size(); ++j) {
            const auto &pa = raw[ks[i]];
            const auto &pb = raw[ks[j]];
            std::vector<double> a, b;
            for (size_t k = 0; k < pa.size() && k < pb.size(); ++k) {
                if (pa[k] && pb[k]) {
                    a.push_back(*pa[k]);
                    b.push_back(*pb[k]);
                }
            }
            auto r = pearson(a, b);
            if (r) corr.push_back({{"a", ks[i]},
                                   {"b", ks[j]},
                                   {"r", tsprof::py_round(*r, 4)},
                                   {"n", static_cast<int>(a.size())}});
        }
    }
    std::stable_sort(corr.begin(), corr.end(), [](const nlohmann::json &a, const nlohmann::json &b) {
        return std::fabs(a["r"].get<double>()) > std::fabs(b["r"].get<double>());
    });
    if (static_cast<int>(corr.size()) > max_corr_pairs)
        corr.resize(static_cast<size_t>(max_corr_pairs));
    for (const auto &c : corr) {
        if (std::fabs(c["r"].get<double>()) >= th_d("strong_corr")) {
            double r = c["r"].get<double>();
            findings.push_back(finding(
                "info", "correlation", std::nullopt,
                c["a"].get<std::string>() + " 与 " + c["b"].get<std::string>() + " 高度" +
                    (r > 0 ? "正" : "负") + "相关（r=" + fmt2(r) +
                    ", n=" + std::to_string(c["n"].get<int>()) + "）",
                c["a"].get<std::string>() + " and " + c["b"].get<std::string>() +
                    " are strongly " + (r > 0 ? "positively" : "negatively") + " correlated (r=" +
                    fmt2(r) + ", n=" + std::to_string(c["n"].get<int>()) + ")",
                c));
            break;
        }
    }

    static const std::map<std::string, int> sev_order = {
        {"critical", 0}, {"warning", 1}, {"info", 2}};
    std::stable_sort(findings.begin(), findings.end(),
                     [](const nlohmann::json &a, const nlohmann::json &b) {
                         int sa = sev_order.at(a["severity"].get<std::string>());
                         int sb = sev_order.at(b["severity"].get<std::string>());
                         if (sa != sb) return sa < sb;
                         std::string as = a["series"].is_string() ? a["series"].get<std::string>() : "";
                         std::string bs = b["series"].is_string() ? b["series"].get<std::string>() : "";
                         return as < bs;
                     });
    bool any_warn = false;
    for (const auto &f : findings) {
        std::string s = f["severity"].get<std::string>();
        if (s == "warning" || s == "critical") any_warn = true;
    }
    if (!any_warn && !clean.empty()) {
        findings.push_back(finding("info", "all_clear", std::nullopt,
                                   "未发现明显异常：趋势平稳、无显著离群点/卡死/缺失",
                                   "No notable issues: stable trends, no significant outliers, stuck readings or gaps"));
    }
    return {{"series", stats_out},
            {"findings", findings},
            {"correlations", corr},
            {"sum_check", sum_check},
            {"thresholds", th}};
}

}  // namespace aims::reading
