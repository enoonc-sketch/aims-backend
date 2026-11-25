// Data-health helpers — mirrors app/services/data_health.py.
#include "data_health.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "data_chain.h"
#include "maintenance_window.h"
#include "sql_util.h"

namespace aims::health {
namespace {

double round1(double v) { return sql::round1(v); }
std::string iso(const std::string &dbv) { return sql::iso_from_db(dbv); }
std::string iso_utc(const std::string &dbv) { return sql::iso_utc_from_db(dbv); }

}  // namespace

nlohmann::json coverage_summary(db::Db &db, int64_t device_id,
                                const std::string &component_name,
                                int expected_interval_minutes, int hours) {
    int expected = std::max(expected_interval_minutes, 1);
    auto now = util::now_utc();
    auto since = util::add_seconds(now, -static_cast<int64_t>(hours) * 3600);
    auto rows = db.query(
        "SELECT time FROM measurements WHERE device_id = ? AND component_name = ? "
        "AND time >= ? ORDER BY time ASC",
        {std::to_string(device_id), component_name, util::format_db(since)});
    std::vector<util::TimePoint> times;
    for (const auto &r : rows) {
        auto s = sql::cell_str(r, 0);
        if (!s) continue;
        auto tp = util::parse_datetime(*s);
        if (tp) times.push_back(*tp);
    }
    int expected_points = std::max(hours * 60 / expected, 1);
    double gap_threshold = expected * 2.0;
    std::vector<double> gaps;
    for (size_t i = 1; i < times.size(); ++i) {
        double mins =
            static_cast<double>(util::to_epoch_seconds(times[i]) -
                                util::to_epoch_seconds(times[i - 1])) /
            60.0;
        if (mins >= gap_threshold) gaps.push_back(mins);
    }
    std::optional<util::TimePoint> last;
    if (!times.empty()) last = times.back();
    double trailing = last ? static_cast<double>(util::to_epoch_seconds(now) -
                                                 util::to_epoch_seconds(*last)) /
                                 60.0
                           : static_cast<double>(hours) * 60.0;
    bool open_gap = trailing >= gap_threshold;
    double longest = 0.0;
    for (double g : gaps) longest = std::max(longest, g);
    if (open_gap) longest = std::max(longest, trailing);
    nlohmann::json out;
    out["device_id"] = device_id;
    out["component_name"] = component_name;
    out["window_hours"] = hours;
    out["expected_interval_minutes"] = expected;
    out["expected_points"] = expected_points;
    out["actual_points"] = static_cast<int>(times.size());
    out["coverage_pct"] =
        round1(std::min(static_cast<double>(times.size()) / expected_points, 1.0) * 100.0);
    out["gap_count"] = static_cast<int>(gaps.size()) + (open_gap ? 1 : 0);
    out["longest_gap_minutes"] = round1(longest);
    out["last_data_at"] =
        last ? nlohmann::json(iso_utc(util::format_db(*last))) : nlohmann::json(nullptr);
    out["currently_stale"] = open_gap;
    return out;
}

nlohmann::json database_health(db::Db &db, const db::Row &database, int recent) {
    // database row: [id, name, last_error]
    int64_t db_id = sql::cell_int(database, 0).value_or(0);
    auto name = sql::cell_str(database, 1).value_or("");
    auto logs = db.query(
        "SELECT id, status, finished_at FROM external_sync_logs WHERE database_id = ? "
        "AND status != 'running' ORDER BY id DESC LIMIT ?",
        {std::to_string(db_id), std::to_string(recent)});
    int ok_count = 0;
    for (const auto &l : logs)
        if (sql::cell_str(l, 1).value_or("") == "success") ++ok_count;
    int consecutive = 0;
    for (const auto &l : logs) {
        if (sql::cell_str(l, 1).value_or("") == "failed") ++consecutive;
        else break;
    }
    auto gap_rows = db.query(
        "SELECT COUNT(*) FROM data_continuity_gaps WHERE database_id = ? AND resolved = 0",
        {std::to_string(db_id)});
    int open_gaps =
        gap_rows.empty() ? 0 : static_cast<int>(sql::cell_int(gap_rows[0], 0).value_or(0));
    std::optional<std::string> last_success;
    for (const auto &l : logs) {
        if (sql::cell_str(l, 1).value_or("") == "success") {
            auto fa = sql::cell_str(l, 2);
            if (fa) last_success = iso_utc(*fa);
            break;
        }
    }
    nlohmann::json out;
    out["database_id"] = db_id;
    out["name"] = name;
    out["runs_considered"] = static_cast<int>(logs.size());
    out["success_rate_pct"] =
        logs.empty() ? nlohmann::json(nullptr)
                     : nlohmann::json(round1(static_cast<double>(ok_count) / logs.size() * 100.0));
    out["consecutive_failures"] = consecutive;
    out["last_success_at"] =
        last_success ? nlohmann::json(*last_success) : nlohmann::json(nullptr);
    auto le = sql::cell_str(database, 2);
    out["last_error"] = le ? nlohmann::json(*le) : nlohmann::json(nullptr);
    out["unresolved_gaps"] = open_gaps;
    return out;
}

nlohmann::json lab_sample_coverage(db::Db &db, int64_t device_id,
                                   const std::string &component_name,
                                   double window_minutes) {
    auto samples = db.query(
        "SELECT id, sample_no, sampled_at FROM lab_samples WHERE device_id = ? "
        "AND component_name = ? ORDER BY sampled_at ASC",
        {std::to_string(device_id), component_name});
    auto gaps = db.query(
        "SELECT id, gap_start, gap_end FROM data_continuity_gaps WHERE device_id = ? "
        "AND component_name = ?",
        {std::to_string(device_id), component_name});
    nlohmann::json items = nlohmann::json::array();
    int covered = 0;
    for (const auto &s : samples) {
        auto sampled = sql::cell_str(s, 2);
        if (!sampled) continue;
        auto t = util::parse_datetime(*sampled);
        if (!t) continue;
        auto lo = util::add_seconds(*t, -static_cast<int64_t>(window_minutes * 60));
        auto hi = util::add_seconds(*t, static_cast<int64_t>(window_minutes * 60));
        auto n = db.query(
            "SELECT COUNT(*) FROM measurements WHERE device_id = ? "
            "AND component_name = ? AND time >= ? AND time <= ?",
            {std::to_string(device_id), component_name, util::format_db(lo),
             util::format_db(hi)});
        int64_t count = n.empty() ? 0 : sql::cell_int(n[0], 0).value_or(0);
        std::optional<int64_t> gap_id;
        if (count == 0) {
            for (const auto &g : gaps) {
                auto gs = sql::cell_str(g, 1);
                auto ge = sql::cell_str(g, 2);
                if (!gs || !ge) continue;
                auto gsp = util::parse_datetime(*gs);
                auto gep = util::parse_datetime(*ge);
                if (gsp && gep && *gsp <= *t && *t <= *gep) {
                    gap_id = sql::cell_int(g, 0);
                    break;
                }
            }
        }
        bool cov = count > 0;
        if (cov) ++covered;
        nlohmann::json item;
        item["sample_id"] = sql::cell_int(s, 0).value_or(0);
        item["sample_no"] = sql::cell_str(s, 1).value_or("");
        item["sampled_at"] = iso_utc(*sampled);
        item["online_points_in_window"] = count;
        item["covered"] = cov;
        item["explained_by_gap_id"] =
            gap_id ? nlohmann::json(*gap_id) : nlohmann::json(nullptr);
        items.push_back(item);
    }
    nlohmann::json out;
    out["device_id"] = device_id;
    out["component_name"] = component_name;
    out["window_minutes"] = window_minutes;
    out["sample_count"] = static_cast<int>(items.size());
    out["covered_count"] = covered;
    out["covered_pct"] = items.empty()
                             ? nlohmann::json(nullptr)
                             : nlohmann::json(round1(static_cast<double>(covered) /
                                                     items.size() * 100.0));
    out["items"] = items;
    return out;
}

nlohmann::json scan_stale_tags(db::Db &db, int stale_minutes) {
    auto now = util::now_utc();
    auto threshold = static_cast<int64_t>(stale_minutes) * 60;
    auto tags = db.query(
        "SELECT id, device_id, component_name, gateway_id, tag_address FROM device_components "
        "WHERE gateway_id IS NOT NULL");
    std::set<int64_t> device_ids;
    for (const auto &t : tags)
        device_ids.insert(sql::cell_int(t, 1).value_or(0));
    std::map<std::pair<int64_t, std::string>, util::TimePoint> last;
    if (!device_ids.empty()) {
        std::string in_list;
        for (int64_t id : device_ids) {
            if (!in_list.empty()) in_list += ",";
            in_list += std::to_string(id);
        }
        auto rows = db.query(
            "SELECT device_id, component_name, MAX(time) FROM measurements "
            "WHERE device_id IN (" +
                in_list + ") GROUP BY device_id, component_name");
        for (const auto &r : rows) {
            auto s = sql::cell_str(r, 2);
            if (!s) continue;
            auto tp = util::parse_datetime(*s);
            if (tp)
                last[{sql::cell_int(r, 0).value_or(0),
                      sql::cell_str(r, 1).value_or("")}] = *tp;
        }
    }
    std::map<int64_t, db::Row> gateways;
    for (const auto &g : db.query("SELECT id, gateway_code, status FROM gateways"))
        gateways[sql::cell_int(g, 0).value_or(0)] = g;
    std::map<int64_t, db::Row> devices;
    if (!device_ids.empty()) {
        std::string in_list;
        for (int64_t id : device_ids) {
            if (!in_list.empty()) in_list += ",";
            in_list += std::to_string(id);
        }
        for (const auto &d : db.query("SELECT id, device_code, status FROM devices "
                                      "WHERE id IN (" +
                                      in_list + ")"))
            devices[sql::cell_int(d, 0).value_or(0)] = d;
    }
    nlohmann::json result;
    result["stale_minutes"] = stale_minutes;
    result["checked_tags"] = static_cast<int>(tags.size());
    result["stale_tags"] = nlohmann::json::array();
    int never_reported = 0;
    int alarms_created = 0;
    int alarms_suppressed = 0;
    nlohmann::json gws_offline = nlohmann::json::array();
    nlohmann::json devs_offline = nlohmann::json::array();
    std::map<int64_t, std::vector<bool>> gw_state;
    std::map<int64_t, std::vector<bool>> dev_state;
    for (const auto &tag : tags) {
        int64_t dev_id = sql::cell_int(tag, 1).value_or(0);
        std::string comp = sql::cell_str(tag, 2).value_or("");
        auto lit = last.find({dev_id, comp});
        if (lit == last.end()) {
            ++never_reported;
            continue;
        }
        int64_t age_s = util::to_epoch_seconds(now) - util::to_epoch_seconds(lit->second);
        bool is_stale = age_s >= threshold;
        int64_t gw_id = sql::cell_int(tag, 3).value_or(0);
        gw_state[gw_id].push_back(is_stale);
        dev_state[dev_id].push_back(is_stale);
        if (!is_stale) continue;
        auto dit = devices.find(dev_id);
        if (dit == devices.end()) continue;
        auto git = gateways.find(gw_id);
        int minutes = static_cast<int>(age_s / 60);
        std::string dev_code = sql::cell_str(dit->second, 1).value_or("");
        std::string gw_code =
            git != gateways.end() ? sql::cell_str(git->second, 1).value_or("") : "";
        std::string tag_addr = sql::cell_str(tag, 4).value_or("");
        nlohmann::json entry;
        entry["device_code"] = dev_code;
        entry["component_name"] = comp;
        entry["gateway_code"] = git != gateways.end() ? nlohmann::json(gw_code)
                                                      : nlohmann::json(nullptr);
        entry["tag_address"] =
            tag_addr.empty() ? nlohmann::json(nullptr) : nlohmann::json(tag_addr);
        entry["last_data_at"] = iso_utc(util::format_db(lit->second));
        entry["silent_minutes"] = minutes;
        auto win = mwin::active_window(db, dev_id, comp, now);
        if (win) {
            entry["suppressed_by_maintenance_window"] = true;
            ++alarms_suppressed;
        } else if (!chain::open_alarm_exists(db, dev_id, std::nullopt, comp, "comm")) {
            chain::DeviceRow device;
            device.id = dev_id;
            device.device_code = dev_code;
            device.status = sql::cell_str(dit->second, 2).value_or("offline");
            std::string msg = dev_code + " " + comp + " 数据中断 " +
                              std::to_string(minutes) + " 分钟（网关 " +
                              (gw_code.empty() ? "-" : gw_code) + "，地址 " +
                              (tag_addr.empty() ? "-" : tag_addr) + "）";
            auto [alarm, _] = chain::raise_alarm(db, device, comp, "comm", "warning", msg,
                                                 std::nullopt, std::nullopt, now);
            entry["alarm_id"] = alarm.id;
            ++alarms_created;
        }
        result["stale_tags"].push_back(entry);
    }
    result["never_reported_tags"] = never_reported;
    result["comm_alarms_created"] = alarms_created;
    result["comm_alarms_suppressed"] = alarms_suppressed;
    for (const auto &[gid, flags] : gw_state) {
        auto git = gateways.find(gid);
        if (git == gateways.end()) continue;
        bool all_stale = !flags.empty() && std::all_of(flags.begin(), flags.end(),
                                                       [](bool b) { return b; });
        if (all_stale && sql::cell_str(git->second, 2).value_or("") != "offline") {
            db.exec_params("UPDATE gateways SET status = 'offline' WHERE id = ?",
                           {std::to_string(gid)});
            gws_offline.push_back(sql::cell_str(git->second, 1).value_or(""));
        }
    }
    for (const auto &[did, flags] : dev_state) {
        auto dit = devices.find(did);
        if (dit == devices.end()) continue;
        bool all_stale = !flags.empty() && std::all_of(flags.begin(), flags.end(),
                                                       [](bool b) { return b; });
        if (all_stale && sql::cell_str(dit->second, 2).value_or("") == "online") {
            db.exec_params("UPDATE devices SET status = 'offline' WHERE id = ?",
                           {std::to_string(did)});
            devs_offline.push_back(sql::cell_str(dit->second, 1).value_or(""));
        }
    }
    result["gateways_marked_offline"] = gws_offline;
    result["devices_marked_offline"] = devs_offline;
    db.commit();
    return result;
}

}  // namespace aims::health
