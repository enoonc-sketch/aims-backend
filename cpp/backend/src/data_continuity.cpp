// Data continuity — mirrors app/services/data_continuity.py.
#include "data_continuity.h"

#include <algorithm>
#include <set>

#include "alarms_hooks.h"
#include "data_chain.h"
#include "diagnosis.h"
#include "ts_profiler.h"
#include "util_time.h"

namespace aims::cont {

namespace {

std::string fmt_double(const std::string &s) { return s; }

}  // namespace

int check_continuity_for_database(db::Db &db, const ExternalDatabaseInfo &database,
                                  const std::vector<int64_t> &device_ids,
                                  int lookback_hours) {
    int expected = std::max(database.expected_interval_minutes == 0
                                ? 60
                                : database.expected_interval_minutes,
                            1);
    util::TimePoint since =
        util::add_seconds(util::now_utc(), -static_cast<int64_t>(lookback_hours) * 3600);
    std::string since_db = util::format_db(since);
    int found = 0;
    std::set<int64_t> devices(device_ids.begin(), device_ids.end());
    for (int64_t device_id : devices) {
        auto comp_rows = db.query(
            "SELECT DISTINCT component_name FROM measurements "
            "WHERE device_id = ? AND time >= ?",
            {std::to_string(device_id), since_db});
        for (const auto &crow : comp_rows) {
            if (!crow[0]) continue;
            std::string component = *crow[0];
            auto time_rows = db.query(
                "SELECT time FROM measurements WHERE device_id = ? AND "
                "component_name = ? AND time >= ? ORDER BY time ASC",
                {std::to_string(device_id), component, since_db});
            std::vector<util::TimePoint> times;
            for (const auto &r : time_rows) {
                if (!r[0]) continue;
                auto tp = util::parse_datetime(*r[0]);
                if (tp) times.push_back(*tp);
            }
            for (size_t i = 1; i < times.size(); ++i) {
                util::TimePoint prev = times[i - 1], curr = times[i];
                double gap_minutes =
                    (util::to_epoch_seconds(curr) - util::to_epoch_seconds(prev)) /
                    60.0;
                if (gap_minutes < expected * 2.0) continue;
                std::string prev_db = util::format_db(prev);
                std::string curr_db = util::format_db(curr);
                auto existing = db.query_one(
                    "SELECT id FROM data_continuity_gaps WHERE device_id = ? AND "
                    "component_name = ? AND gap_start = ? AND gap_end = ?",
                    {std::to_string(device_id), component, prev_db, curr_db});
                if (existing) continue;
                std::string severity = "info";
                // Largest-first thresholds (multiplier, severity).
                const std::pair<double, const char *> thresholds[] = {
                    {10.0, "critical"}, {4.0, "warning"}, {2.0, "info"}};
                for (const auto &[mult, sev] : thresholds) {
                    if (gap_minutes >= expected * mult) {
                        severity = sev;
                        break;
                    }
                }
                if (!db.exec_params(
                        "INSERT INTO data_continuity_gaps (database_id, device_id, "
                        "component_name, gap_start, gap_end, gap_minutes, severity, "
                        "resolved) VALUES (?, ?, ?, ?, ?, ?, ?, 0)",
                        {std::to_string(database.id), std::to_string(device_id),
                         component, prev_db, curr_db,
                         tsprof::py_float_str(gap_minutes), severity}))
                    continue;
                int64_t gap_id = db.last_insert_rowid();
                (void)gap_id;
                ++found;
                if (severity == "warning" || severity == "critical") {
                    auto device = chain::load_device(db, device_id);
                    std::string label =
                        device ? device->device_code : std::to_string(device_id);
                    std::string message =
                        label + " " + component + " 数据断点 " +
                        tsprof::py_fixed_0(gap_minutes) + " 分钟（" + prev_db +
                        " ~ " + curr_db + "），来源数据库「" + database.name + "」";
                    if (!db.exec_params(
                            "INSERT INTO alarms (device_id, component_name, severity, "
                            "message, status) VALUES (?, ?, ?, ?, 'active')",
                            {std::to_string(device_id), component, severity, message}))
                        continue;
                    int64_t alarm_id = db.last_insert_rowid();
                    db.exec_params(
                        "UPDATE data_continuity_gaps SET alarm_id = ? WHERE id = ?",
                        {std::to_string(alarm_id), std::to_string(gap_id)});
                    auto alarm = diag::load_alarm(db, alarm_id);
                    if (alarm)
                        hooks::maybe_create_work_order_for_alarm(db, *alarm);
                }
            }
        }
    }
    return found;
}

}  // namespace aims::cont
