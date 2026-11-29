// Data quality assessment — see data_quality.h.
#include "data_quality.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <numeric>
#include <set>

#include "maintenance_window.h"
#include "sql_util.h"

namespace aims::dq {
namespace {

constexpr int FUTURE_TOLERANCE_MIN = 5;
constexpr int STALE_AFTER_HOURS = 24;
constexpr double RANGE_TOLERANCE = 0.05;
constexpr int FLATLINE_N = 10;
constexpr int SPIKE_MIN_TAIL = 10;
constexpr double SPIKE_K = 8.0;
constexpr int TAIL_KEEP = 30;

const std::map<std::string, int> &rank_map() {
    static const std::map<std::string, int> m = {
        {GOOD, 0}, {UNCERTAIN, 1}, {CALIBRATING, 2}, {MAINTENANCE, 2}, {COMM_LOST, 3}, {BAD, 4}};
    return m;
}
const std::map<std::string, std::string> &reason_text() {
    static const std::map<std::string, std::string> m = {
        {"not_finite", "数值不是有限数"},
        {"future_timestamp", "时间戳在未来"},
        {"client_bad", "设备/网关上报质量为 bad"},
        {"client_uncertain", "设备/网关上报质量存疑"},
        {"client_calibrating", "设备上报标定中"},
        {"client_maintenance", "设备上报维护中"},
        {"maintenance_window", "处于维护/标定窗口内"},
        {"client_comm_lost", "设备/网关上报通讯中断"},
        {"device_calibrating", "设备处于标定中状态"},
        {"device_maintenance", "设备处于维护中状态"},
        {"out_of_tag_range", "超出 TAG 量程"},
        {"spike", "孤立尖峰"},
        {"flatline", "数值疑似冻结"},
        {"stale_timestamp", "时间戳过旧"},
    };
    return m;
}

double median_sorted(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    if (n % 2 == 1) return v[n / 2];
    return (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

std::vector<double> load_tail(db::Db &db, int64_t device_id, const std::string &component,
                              std::optional<util::TimePoint> before) {
    std::string sql =
        "SELECT value FROM measurements WHERE device_id = ? AND component_name = ? "
        "AND quality NOT IN ('bad','calibrating','maintenance','comm_lost')";
    db::Params params{std::to_string(device_id), component};
    if (before) {
        sql += " AND time < ?";
        params.push_back(util::format_db(*before));
    }
    sql += " ORDER BY time DESC LIMIT 30";
    auto rows = db.query(sql, params);
    std::vector<double> tail;
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
        auto v = sql::cell_double(*it, 0);
        if (v) tail.push_back(*v);
    }
    return tail;
}

}  // namespace

bool excluded_from_alarms(const std::string &quality) {
    return quality == BAD || quality == CALIBRATING || quality == MAINTENANCE ||
           quality == COMM_LOST;
}

std::string worse(const std::string &a, const std::string &b) {
    const auto &m = rank_map();
    int ra = 0, rb = 0;
    auto ia = m.find(a), ib = m.find(b);
    if (ia != m.end()) ra = ia->second;
    if (ib != m.end()) rb = ib->second;
    return ra >= rb ? a : b;
}

std::string describe(const std::vector<std::string> &reasons) {
    const auto &m = reason_text();
    std::string out;
    for (const auto &r : reasons) {
        if (!out.empty()) out += "、";
        auto it = m.find(r);
        out += (it != m.end() ? it->second : r);
    }
    return out;
}

std::optional<std::string> device_quality_override(const std::string &device_status) {
    std::string s = sql::lower_ascii(sql::trim_ascii(device_status));
    if (s == CALIBRATING) return CALIBRATING;
    if (s == MAINTENANCE) return MAINTENANCE;
    return std::nullopt;
}

ComponentAssessor::ComponentAssessor(std::optional<double> low, std::optional<double> high,
                                     std::vector<double> tail, bool realtime,
                                     util::TimePoint now)
    : low_(low), high_(high), realtime_(realtime), now_(now) {
    if (tail.size() > static_cast<size_t>(TAIL_KEEP))
        tail.erase(tail.begin(), tail.end() - TAIL_KEEP);
    recent_ = std::move(tail);
}

Assessment ComponentAssessor::assess(double value, std::optional<util::TimePoint> ts,
                                     const std::string &client_quality) {
    std::vector<std::string> reasons;
    std::string quality = GOOD;

    std::string cq = sql::lower_ascii(sql::trim_ascii(client_quality.empty() ? GOOD : client_quality));
    if (cq == BAD) {
        quality = BAD;
        reasons.push_back("client_bad");
    } else if (cq == UNCERTAIN) {
        quality = UNCERTAIN;
        reasons.push_back("client_uncertain");
    } else if (cq == CALIBRATING || cq == "calibration") {
        quality = CALIBRATING;
        reasons.push_back("client_calibrating");
    } else if (cq == MAINTENANCE) {
        quality = MAINTENANCE;
        reasons.push_back("client_maintenance");
    } else if (cq == COMM_LOST) {
        quality = COMM_LOST;
        reasons.push_back("client_comm_lost");
    }

    if (!std::isfinite(value)) {
        reasons.push_back("not_finite");
        return Assessment{BAD, reasons, std::nullopt};
    }

    if (ts) {
        if (*ts > util::add_minutes(now_, FUTURE_TOLERANCE_MIN)) {
            quality = worse(quality, BAD);
            reasons.push_back("future_timestamp");
        } else if (realtime_ && *ts < util::add_seconds(now_, -STALE_AFTER_HOURS * 3600)) {
            quality = worse(quality, UNCERTAIN);
            reasons.push_back("stale_timestamp");
        }
    }

    if (low_ && high_ && *high_ > *low_) {
        double span = *high_ - *low_;
        double margin = RANGE_TOLERANCE * span;
        if (value < *low_ - margin || value > *high_ + margin) {
            quality = worse(quality, UNCERTAIN);
            reasons.push_back("out_of_tag_range");
        }
    }

    if (quality != BAD) {
        if (recent_.size() >= static_cast<size_t>(FLATLINE_N - 1) && value != 0) {
            size_t take = std::min(recent_.size(), static_cast<size_t>(FLATLINE_N - 1));
            std::vector<double> window(recent_.end() - static_cast<std::ptrdiff_t>(take),
                                       recent_.end());
            window.push_back(value);
            double mn = *std::min_element(window.begin(), window.end());
            double mx = *std::max_element(window.begin(), window.end());
            if (mx == mn) {
                quality = worse(quality, UNCERTAIN);
                reasons.push_back("flatline");
            }
        }
        if (recent_.size() >= static_cast<size_t>(SPIKE_MIN_TAIL)) {
            double med = median_sorted(recent_);
            std::vector<double> devs;
            devs.reserve(recent_.size());
            for (double x : recent_) devs.push_back(std::fabs(x - med));
            double mad = median_sorted(devs);
            double scale = std::max({1.4826 * mad, 0.02 * std::fabs(med), 1e-9});
            auto far = [&](double v) { return std::fabs(v - med) > SPIKE_K * scale; };
            if (far(value) && !far(recent_.back())) {
                quality = worse(quality, UNCERTAIN);
                reasons.push_back("spike");
            }
        }
        recent_.push_back(value);
        if (recent_.size() > static_cast<size_t>(TAIL_KEEP))
            recent_.erase(recent_.begin());
    }

    return Assessment{quality, reasons, std::nullopt};
}

std::map<std::string, int> QualityReport::summary() const {
    std::map<std::string, int> out = {{GOOD, 0}, {UNCERTAIN, 0}, {BAD, 0},
                                      {CALIBRATING, 0}, {MAINTENANCE, 0}, {COMM_LOST, 0}};
    for (const auto &kv : counts) out[kv.first] = kv.second;
    return out;
}

QualityReport assess_rows(db::Db &db, int64_t device_id, const std::string &device_status,
                          std::vector<RowInput> &rows, bool realtime) {
    QualityReport report;
    if (rows.empty()) return report;
    util::TimePoint now = util::now_utc();

    util::TimePoint mn = rows[0].time, mx = rows[0].time;
    for (const auto &r : rows) {
        if (r.time < mn) mn = r.time;
        if (r.time > mx) mx = r.time;
    }
    mwin::WindowSet windows = mwin::load_windows(db, device_id, mn, mx);
    std::optional<std::string> override = device_quality_override(device_status);
    std::optional<std::string> override_reason;
    if (override == CALIBRATING) override_reason = "device_calibrating";
    if (override == MAINTENANCE) override_reason = "device_maintenance";

    std::map<std::string, std::pair<std::optional<double>, std::optional<double>>> tags;
    for (const auto &r : db.query(
             "SELECT component_name, low_limit, high_limit FROM device_components "
             "WHERE device_id = ?",
             {std::to_string(device_id)})) {
        auto name = sql::cell_str(r, 0);
        if (!name) continue;
        tags[*name] = {sql::cell_double(r, 1), sql::cell_double(r, 2)};
    }

    std::vector<std::string> comp_order;
    std::map<std::string, std::vector<size_t>> by_comp;
    for (size_t i = 0; i < rows.size(); ++i) {
        const std::string &comp = rows[i].component_name;
        if (by_comp.find(comp) == by_comp.end()) comp_order.push_back(comp);
        by_comp[comp].push_back(i);
    }

    for (const std::string &comp : comp_order) {
        std::vector<size_t> &idxs = by_comp[comp];
        std::stable_sort(idxs.begin(), idxs.end(), [&](size_t a, size_t b) {
            return rows[a].time < rows[b].time;
        });
        std::optional<double> low, high;
        auto tag = tags.find(comp);
        if (tag != tags.end()) {
            low = tag->second.first;
            high = tag->second.second;
        }
        ComponentAssessor assessor(low, high, load_tail(db, device_id, comp, rows[idxs[0]].time),
                                   realtime, now);
        int run = 0, n_bad = 0;
        std::vector<std::string> reason_keys;
        std::map<std::string, int> reason_counts;
        auto note_reason = [&](const std::string &key) {
            if (reason_counts.find(key) == reason_counts.end()) reason_keys.push_back(key);
            reason_counts[key]++;
        };
        for (size_t i : idxs) {
            RowInput &r = rows[i];
            auto win = windows.match(comp, r.time);
            if (win) {
                Assessment a{MAINTENANCE, {"maintenance_window"}, win->id};
                r.quality = MAINTENANCE;
                report.by_row[i] = a;
                report.counts[MAINTENANCE]++;
                for (const auto &k : a.reasons) note_reason(k);
                run = 0;
                continue;
            }
            Assessment a = assessor.assess(r.value, r.time, r.quality);
            if (override) {
                if (a.quality != *override) {
                    std::vector<std::string> rs = a.reasons;
                    rs.push_back(*override_reason);
                    a = Assessment{worse(*override, a.quality), rs, std::nullopt};
                }
            }
            r.quality = a.quality;
            report.by_row[i] = a;
            report.counts[a.quality]++;
            for (const auto &k : a.reasons) note_reason(k);
            if (a.quality == BAD) {
                ++run;
                ++n_bad;
            } else {
                run = 0;
            }
        }
        report.trailing_bad[comp] = run;
        report.all_bad[comp] = (n_bad == static_cast<int>(idxs.size()));
        report.reasons[comp] = reason_keys;
    }
    return report;
}

int prior_bad_run(db::Db &db, int64_t device_id, const std::string &component,
                  std::optional<util::TimePoint> before, int cap) {
    std::string sql =
        "SELECT quality FROM measurements WHERE device_id = ? AND component_name = ?";
    db::Params params{std::to_string(device_id), component};
    if (before) {
        sql += " AND time < ?";
        params.push_back(util::format_db(*before));
    }
    sql += " ORDER BY time DESC LIMIT ?";
    params.push_back(std::to_string(cap));
    int n = 0;
    for (const auto &r : db.query(sql, params)) {
        auto q = sql::cell_str(r, 0);
        if (!q || *q != BAD) break;
        ++n;
    }
    return n;
}

std::vector<std::map<std::string, std::string>> validate_measurement(
    const std::optional<double> &value, const std::string &quality,
    const std::optional<double> &low, const std::optional<double> &high,
    std::optional<util::TimePoint> source_timestamp,
    std::optional<util::TimePoint> received_at) {
    std::vector<std::map<std::string, std::string>> issues;
    static const std::vector<std::string> codes = {"good", "uncertain", "bad", "stale",
                                                   "estimated", "manual", "calibrating",
                                                   "maintenance", "comm_lost"};
    std::string q = sql::lower_ascii(quality.empty() ? GOOD : quality);
    if (std::find(codes.begin(), codes.end(), q) == codes.end())
        issues.push_back({{"rule_code", "QUALITY_CODE_INVALID"}, {"severity", "error"}});
    if (!value || !std::isfinite(*value)) {
        issues.push_back({{"rule_code", "VALUE_NOT_NUMERIC"}, {"severity", "error"}});
    } else {
        if (low && *value < *low)
            issues.push_back({{"rule_code", "OUT_OF_RANGE_LOW"}, {"severity", "warning"}});
        if (high && *value > *high)
            issues.push_back({{"rule_code", "OUT_OF_RANGE_HIGH"}, {"severity", "warning"}});
    }
    if (source_timestamp && received_at) {
        double delay = std::chrono::duration<double>(*received_at - *source_timestamp).count();
        if (delay > 300)
            issues.push_back({{"rule_code", "STALE_SOURCE"}, {"severity", "warning"}});
    }
    return issues;
}

BatchValidationResult validate_batch_readings(db::Db &db, int64_t device_id,
                                              const std::vector<RowInput> &rows) {
    BatchValidationResult res;
    res.stats.received = static_cast<int>(rows.size());
    if (rows.empty()) return res;

    util::TimePoint future_cutoff = util::add_minutes(util::now_utc(), FUTURE_TOLERANCE_MIN);
    std::set<std::pair<std::string, std::string>> seen_in_batch;
    std::vector<std::pair<RowInput, std::string>> candidates;
    std::vector<std::string> unique_times;
    std::set<std::string> seen_times;

    for (const auto &r : rows) {
        std::string comp = sql::trim_ascii(r.component_name);
        if (comp.empty()) {
            res.stats.blocked++;
            res.stats.block_reasons["missing_component"]++;
            continue;
        }
        if (!std::isfinite(r.value)) {
            res.stats.blocked++;
            res.stats.block_reasons["not_finite"]++;
            continue;
        }
        if (r.time > future_cutoff) {
            res.stats.blocked++;
            res.stats.block_reasons["future_timestamp"]++;
            continue;
        }
        std::string ts = util::format_db(r.time);
        std::pair<std::string, std::string> key{ts, comp};
        if (!seen_in_batch.insert(key).second) {
            res.stats.duplicates++;
            res.stats.block_reasons["batch_duplicate"]++;
            continue;
        }
        RowInput cleaned = r;
        cleaned.component_name = comp;
        candidates.emplace_back(std::move(cleaned), ts);
        if (seen_times.insert(ts).second) unique_times.push_back(ts);
    }

    // Single batched DB duplicate lookup (chunked by 400 to stay well under SQLite param limit).
    std::set<std::pair<std::string, std::string>> existing_in_db;
    constexpr size_t kChunk = 400;
    for (size_t off = 0; off < unique_times.size(); off += kChunk) {
        size_t end = std::min(off + kChunk, unique_times.size());
        std::string placeholders;
        db::Params params{std::to_string(device_id)};
        for (size_t i = off; i < end; ++i) {
            if (i > off) placeholders += ",";
            placeholders += "?";
            params.push_back(unique_times[i]);
        }
        std::string sql =
            "SELECT time, component_name FROM measurements WHERE device_id = ? AND time IN (" +
            placeholders + ")";
        for (const auto &row : db.query(sql, params)) {
            auto t = sql::cell_str(row, 0);
            auto c = sql::cell_str(row, 1);
            if (t && c) existing_in_db.emplace(*t, *c);
        }
    }

    for (auto &[r, ts] : candidates) {
        if (existing_in_db.count({ts, r.component_name})) {
            res.stats.duplicates++;
            res.stats.block_reasons["db_duplicate"]++;
            continue;
        }
        res.accepted_rows.push_back(std::move(r));
    }
    res.stats.accepted = static_cast<int>(res.accepted_rows.size());
    return res;
}

}  // namespace aims::dq