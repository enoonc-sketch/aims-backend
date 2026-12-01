// CommunicationController — see communication_controller.h.
#include "controllers/communication_controller.h"

#include <openssl/crypto.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/statvfs.h>
#endif

#include <algorithm>
#include <map>
#include <set>

#include "audit.h"
#include "comm_test.h"
#include "controllers/stage4_common.h"
#include "data_chain.h"
#include "data_health.h"
#include "ingest_spool.h"
#include "settings_registry.h"
#include "ssrf_guard.h"

namespace aims::http {
namespace {

// Read the effective ingest.live_window_minutes (system_settings, else 15).
int live_window_minutes(db::Db &db) {
    auto row = db.query_one("SELECT value FROM system_settings WHERE \"key\" = ?",
                            {"ingest.live_window_minutes"});
    if (row) {
        auto v = sql::cell_str(*row, 0);
        if (v) {
            try {
                return std::stoi(*v);
            } catch (...) {
            }
        }
    }
    return 15;
}

bool disk_room_ok(db::Db &db) {
    std::string path = db.sqlite_path();
    if (path.empty()) path = ".";
    else {
        auto slash = path.rfind('/');
        if (slash != std::string::npos) path = path.substr(0, slash);
    }
#ifdef _WIN32
    ULARGE_INTEGER avail{};
    if (!GetDiskFreeSpaceExA(path.c_str(), &avail, nullptr, nullptr)) return true;  // probe failed: don't block
    uint64_t free_bytes = static_cast<uint64_t>(avail.QuadPart);
#else
    struct statvfs st {};
    if (statvfs(path.c_str(), &st) != 0) return true;  // probe failed: don't block
    uint64_t free_bytes =
        static_cast<uint64_t>(st.f_bavail) * static_cast<uint64_t>(st.f_bsize);
#endif
    return free_bytes >= (1ull << 30);
}

}  // namespace

void CommunicationController::testConnection(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    // mutating(): AuditMiddleware parity — one API_POST row per mutating
    // request, including validation/auth failures.
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
    drogon::HttpResponsePtr err;
    auto authed = require_permission(req, "communication.write", err);
    if (!authed) return err;
    uid = authed->user.id;
    auto body = parse_body(req, err);
    if (!body) return err;
    nlohmann::json problems = nlohmann::json::array();
    std::string host;
    std::optional<std::string> protocol_opt;
    std::optional<int64_t> port;
    double timeout = 3.0;
    bool ok = val::req_string(*body, "host", host, problems);
    ok = val::opt_int(*body, "port", port, problems) && ok;
    ok = val::opt_string(*body, "protocol", std::string::npos, protocol_opt, problems) && ok;
    std::string protocol = protocol_opt.value_or("");
    // timeout: default 3.0, ge 0.5 le 15
    if (body->contains("timeout") && !body->at("timeout").is_null()) {
        double t = 0;
        if (!val::req_double(*body, "timeout", t, problems)) ok = false;
        else {
            if (t < 0.5) {
                val::add_problem(problems, "greater_than_equal",
                                 val::loc("body", "timeout"),
                                 "Input should be greater than or equal to 0.5",
                                 body->at("timeout"), nlohmann::json{{"ge", 0.5}});
                ok = false;
            } else if (t > 15) {
                val::add_problem(problems, "less_than_equal", val::loc("body", "timeout"),
                                 "Input should be less than or equal to 15",
                                 body->at("timeout"), nlohmann::json{{"le", 15}});
                ok = false;
            } else {
                timeout = t;
            }
        }
    }
    if (!ok) return problems_response(problems);
    if (port && (*port < 1 || *port > 65535))
        return error_response(400, "端口号不合法: " + std::to_string(*port));
    // "host:port" misfill: strip the numeric suffix.
    std::string h = sql::trim_ascii(host);
    if (std::count(h.begin(), h.end(), ':') == 1 && h.front() != '[') {
        auto colon = h.rfind(':');
        std::string suffix = h.substr(colon + 1);
        bool digits = !suffix.empty() &&
                      std::all_of(suffix.begin(), suffix.end(), [](char c) {
                          return c >= '0' && c <= '9';
                      });
        if (digits) h = h.substr(0, colon);
    }
    AppContext &ctx = app_context();
    std::string ssrf_err;
    std::string target = h;
    if (!ssrf::check_probe_target(*ctx.db, target, ssrf_err))
        return error_response(400, ssrf_err);
    int eff_port = port ? static_cast<int>(*port) : comm::default_port_for(protocol);
    auto outcome = comm::run_test(h, eff_port, protocol, timeout);
    nlohmann::json out;
    out["success"] = outcome.success;
    out["latency_ms"] = outcome.latency_ms ? nlohmann::json(*outcome.latency_ms)
                                           : nlohmann::json(nullptr);
    out["message"] = outcome.message;
    out["detail"] = outcome.detail ? nlohmann::json(*outcome.detail) : nlohmann::json(nullptr);
    return json_response(200, out);
    });
}

void CommunicationController::gatewayIngest(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    // No user auth here (H-03). Still rate-limited and audit-logged.
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        (void)uid;  // ingest has no user; the API row records user_id null
        if (auto limited = rate_limit_check(req)) return limited;
        drogon::HttpResponsePtr err;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::string gateway_code;
        bool ok = val::req_string(*body, "gateway_code", gateway_code, problems);
        std::optional<bool> backfill;
        ok = val::opt_bool(*body, "backfill", backfill, problems) && ok;
        // points: required list, 1..5000 items
        struct Point {
            std::string tag_address;
            double value = 0;
            std::optional<util::TimePoint> time;
            std::string quality = "good";
        };
        std::vector<Point> points;
        if (!body->contains("points")) {
            val::missing(problems, "body", "points", *body);
            ok = false;
        } else if (!body->at("points").is_array()) {
            val::add_problem(problems, "list_type", val::loc("body", "points"),
                             "Input should be a valid list", body->at("points"));
            ok = false;
        } else {
            const auto &arr = body->at("points");
            if (arr.empty()) {
                val::add_problem(problems, "too_short", val::loc("body", "points"),
                                 "List should have at least 1 item after validation, not 0",
                                 arr,
                                 nlohmann::json{{"field_type", "List"},
                                                {"min_length", 1},
                                                {"actual_length", 0}});
                ok = false;
            } else if (arr.size() > 5000) {
                val::add_problem(problems, "too_long", val::loc("body", "points"),
                                 "List should have at most 5000 items after validation, not " +
                                     std::to_string(arr.size()),
                                 arr,
                                 nlohmann::json{{"field_type", "List"},
                                                {"max_length", 5000},
                                                {"actual_length", arr.size()}});
                ok = false;
            } else {
                for (size_t i = 0; i < arr.size(); ++i) {
                    const auto &p = arr[i];
                    Point pt;
                    nlohmann::json loc = nlohmann::json::array({"body", "points", i});
                    if (!p.is_object()) {
                        val::add_problem(problems, "model_type", loc,
                                         "Input should be a valid dictionary or instance of "
                                         "IngestPoint",
                                         p);
                        ok = false;
                        continue;
                    }
                    auto sub = [&](const std::string &f) {
                        nlohmann::json l = loc;
                        l.push_back(f);
                        return l;
                    };
                    if (!p.contains("tag_address")) {
                        val::missing(problems, "body",
                                     "points", p);  // replaced below
                        problems.back()["loc"] = sub("tag_address");
                        ok = false;
                    } else if (!p["tag_address"].is_string()) {
                        val::add_problem(problems, "string_type", sub("tag_address"),
                                         "Input should be a valid string", p["tag_address"]);
                        ok = false;
                    } else {
                        pt.tag_address = p["tag_address"].get<std::string>();
                    }
                    if (!p.contains("value")) {
                        val::missing(problems, "body", "points", p);
                        problems.back()["loc"] = sub("value");
                        ok = false;
                    } else {
                        double v = 0;
                        std::string et, em;
                        if (!val::parse_float_value(p["value"], v, et, em)) {
                            val::add_problem(problems, et, sub("value"), em, p["value"]);
                            ok = false;
                        } else {
                            pt.value = v;
                        }
                    }
                    if (p.contains("time") && !p["time"].is_null()) {
                        if (!p["time"].is_string()) {
                            val::add_problem(problems, "datetime_type", sub("time"),
                                             "Input should be a valid datetime", p["time"]);
                            ok = false;
                        } else {
                            auto tp = sql::parse_iso_wall(p["time"].get<std::string>());
                            if (!tp) {
                                val::add_problem(problems, "datetime_parsing", sub("time"),
                                                 "Input should be a valid datetime or date, "
                                                 "invalid character in year",
                                                 p["time"]);
                                ok = false;
                            } else {
                                pt.time = *tp;
                            }
                        }
                    }
                    if (p.contains("quality") && !p["quality"].is_null()) {
                        if (!p["quality"].is_string()) {
                            val::add_problem(problems, "string_type", sub("quality"),
                                             "Input should be a valid string", p["quality"]);
                            ok = false;
                        } else {
                            pt.quality = p["quality"].get<std::string>();
                        }
                    }
                    points.push_back(pt);
                }
            }
        }
        if (!ok) return problems_response(problems);

        AppContext &ctx = app_context();
        // H-03: unknown gateway and wrong key both answer 401.
        auto gw_row = ctx.db->query_one(
            "SELECT id, gateway_code, ingest_secret_hash, status FROM gateways "
            "WHERE gateway_code = ?",
            {gateway_code});
        std::string presented = req->getHeader("X-Gateway-Key");
        bool key_ok = false;
        if (gw_row) {
            auto stored = sql::cell_str(*gw_row, 2);
            if (!presented.empty() && stored && !stored->empty()) {
                // Constant-time compare (no timing oracle on the key hash).
                const std::string got = sha256_hex(presented);
                key_ok = got.size() == stored->size() &&
                         CRYPTO_memcmp(got.data(), stored->data(), got.size()) == 0;
            }
        }
        if (!gw_row || !key_ok) {
            nlohmann::json detail;
            detail["reason"] = gw_row ? "key mismatch" : "unknown gateway";
            audit::record(*ctx.db, std::nullopt, "INGEST_AUTH_FAILED", "gateways",
                          gateway_code, detail.dump(), client_ip(req));
            ctx.db->commit();
            return error_response(401, "Invalid gateway key");
        }
        int64_t gw_id = sql::cell_int(*gw_row, 0).value_or(0);
        std::string gw_code = sql::cell_str(*gw_row, 1).value_or("");

        if (!disk_room_ok(*ctx.db))
            return error_response(
                429, "磁盘剩余空间不足，批量写入已熔断拒绝；请清理数据或扩容后重发");

        auto tags = ctx.db->query(
            "SELECT device_id, component_name, tag_address FROM device_components "
            "WHERE gateway_id = ?",
            {std::to_string(gw_id)});
        std::map<std::string, std::pair<int64_t, std::string>> by_addr;
        for (const auto &t : tags) {
            std::string addr = sql::trim_ascii(sql::cell_str(t, 2).value_or(""));
            if (!addr.empty())
                by_addr[addr] = {sql::cell_int(t, 0).value_or(0),
                                 sql::cell_str(t, 1).value_or("")};
        }
        auto now = util::now_utc();
        std::vector<std::string> unmapped;
        struct Key {
            int64_t dev;
            std::string comp;
            util::TimePoint ts;
            bool operator<(const Key &o) const {
                if (dev != o.dev) return dev < o.dev;
                if (comp != o.comp) return comp < o.comp;
                return ts < o.ts;
            }
        };
        std::map<Key, chain::Reading> keyed;
        for (const auto &pt : points) {
            std::string addr = sql::trim_ascii(pt.tag_address);
            auto it = by_addr.find(addr);
            if (it == by_addr.end()) {
                if (std::find(unmapped.begin(), unmapped.end(), pt.tag_address) ==
                    unmapped.end())
                    unmapped.push_back(pt.tag_address);
                continue;
            }
            util::TimePoint ts = pt.time.value_or(now);
            chain::Reading r;
            r.time = ts;
            r.component_name = it->second.second;
            r.value = pt.value;
            r.quality = pt.quality;
            keyed[{it->second.first, it->second.second, ts}] = r;
        }
        int accepted_total = static_cast<int>(keyed.size());
        std::optional<util::TimePoint> newest, oldest;
        for (const auto &[k, _] : keyed) {
            if (!newest || k.ts > *newest) newest = k.ts;
            if (!oldest || k.ts < *oldest) oldest = k.ts;
        }
        bool is_backfill;
        if (backfill) {
            is_backfill = *backfill;
        } else {
            int window = live_window_minutes(*ctx.db);
            is_backfill = newest.has_value() &&
                          *newest < util::add_minutes(now, -window);
        }
        // Skip (point, time) pairs already in the DB.
        int dup = 0;
        std::map<std::pair<int64_t, std::string>, std::vector<util::TimePoint>> by_series;
        for (const auto &[k, _] : keyed) by_series[{k.dev, k.comp}].push_back(k.ts);
        for (const auto &[series, times] : by_series) {
            std::string in_list;
            for (const auto &t : times) {
                if (!in_list.empty()) in_list += ",";
                in_list += "'" + util::format_db(t) + "'";
            }
            auto existing = ctx.db->query(
                "SELECT time FROM measurements WHERE device_id = ? AND component_name = ? "
                "AND time IN (" +
                    in_list + ")",
                {std::to_string(series.first), series.second});
            for (const auto &e : existing) {
                auto s = sql::cell_str(e, 0);
                if (!s) continue;
                auto tp = util::parse_datetime(*s);
                if (!tp) continue;
                if (keyed.erase({series.first, series.second, *tp})) ++dup;
            }
        }
        std::map<int64_t, std::vector<chain::Reading>> rows_by_device;
        for (const auto &[k, r] : keyed) rows_by_device[k.dev].push_back(r);

        nlohmann::json result;
        result["gateway_code"] = gw_code;
        result["accepted"] = accepted_total - dup;
        result["duplicates_skipped"] = dup;
        result["unmapped_addresses"] = unmapped;
        nlohmann::json quality = {{"good", 0}, {"uncertain", 0}, {"bad", 0}};
        result["alarms_created"] = 0;
        result["data_quality_alarms_created"] = 0;
        result["comm_alarms_resolved"] = 0;
        result["work_orders_created"] = 0;
        result["backfill"] = is_backfill;
        result["spooled"] = 0;
        result["oldest_point_time"] =
            oldest ? nlohmann::json(sql::iso_plus00(*oldest)) : nlohmann::json(nullptr);
        result["newest_point_time"] =
            newest ? nlohmann::json(sql::iso_plus00(*newest)) : nlohmann::json(nullptr);
        result["lag_seconds"] = newest ? nlohmann::json(std::max<int64_t>(
                                     0, util::to_epoch_seconds(now) -
                                            util::to_epoch_seconds(*newest)))
                                       : nlohmann::json(nullptr);

        std::vector<spool::SpoolReading> spooled_rows;
        for (auto &[dev_id, rows] : rows_by_device) {
            auto dev_row = load_device_row(*ctx.db, dev_id);
            if (!dev_row) {
                for (const auto &r : rows)
                    spooled_rows.push_back(
                        {dev_id, r.component_name, util::format_iso(r.time), r.value, r.quality});
                continue;
            }
            chain::DeviceRow device;
            device.id = dev_id;
            device.device_code = sql::cell_str(*dev_row, 1).value_or("");
            device.status = sql::cell_str(*dev_row, 6).value_or("offline");
            ctx.db->exec("SAVEPOINT ingest_dev");
            try {
                auto out = chain::process_readings(*ctx.db, device, rows, !is_backfill);
                if (device.status == "offline" && !is_backfill) {
                    ctx.db->exec_params("UPDATE devices SET status='online' WHERE id = ?",
                                        {std::to_string(dev_id)});
                }
                ctx.db->exec("RELEASE SAVEPOINT ingest_dev");
                for (const auto &[k, v] : out.quality) {
                    int cur = quality.contains(k) ? quality[k].get<int>() : 0;
                    quality[k] = cur + v;
                }
                result["alarms_created"] =
                    result["alarms_created"].get<int>() + static_cast<int>(out.alarms.size());
                result["data_quality_alarms_created"] =
                    result["data_quality_alarms_created"].get<int>() +
                    static_cast<int>(out.dq_alarms.size());
                result["comm_alarms_resolved"] =
                    result["comm_alarms_resolved"].get<int>() + out.comm_alarms_resolved;
                result["work_orders_created"] =
                    result["work_orders_created"].get<int>() +
                    static_cast<int>(out.work_orders.size());
            } catch (...) {
                ctx.db->exec("ROLLBACK TO SAVEPOINT ingest_dev");
                ctx.db->exec("RELEASE SAVEPOINT ingest_dev");
                for (const auto &r : rows)
                    spooled_rows.push_back(
                        {dev_id, r.component_name, util::format_iso(r.time), r.value, r.quality});
            }
        }
        if (!rows_by_device.empty()) {
            ctx.db->exec_params(
                "UPDATE gateways SET status='online', last_heartbeat=? WHERE id = ?",
                {util::format_db(now), std::to_string(gw_id)});
        }
        ctx.db->exec_params(
            "INSERT INTO gateway_ingest_log (gateway_id, received_at, points_received, "
            "accepted, duplicates_skipped, unmapped, oldest_point_time, newest_point_time, "
            "is_backfill) VALUES (?,?,?,?,?,?,?,?,?)",
            {std::to_string(gw_id), util::format_db(now), std::to_string(points.size()),
             std::to_string(result["accepted"].get<int>()), std::to_string(dup),
             std::to_string(static_cast<int>(unmapped.size())),
             oldest ? std::optional<std::string>(util::format_db(*oldest)) : std::nullopt,
             newest ? std::optional<std::string>(util::format_db(*newest)) : std::nullopt,
             is_backfill ? "1" : "0"});
        if (!ctx.db->commit()) {
            ctx.db->rollback();
            spooled_rows.clear();
            for (const auto &[dev_id, rows] : rows_by_device)
                for (const auto &r : rows)
                    spooled_rows.push_back(
                        {dev_id, r.component_name, util::format_iso(r.time), r.value, r.quality});
            result["alarms_created"] = 0;
            result["data_quality_alarms_created"] = 0;
            result["comm_alarms_resolved"] = 0;
            result["work_orders_created"] = 0;
            quality = {{"good", 0}, {"uncertain", 0}, {"bad", 0}};
        }
        result["quality"] = quality;
        if (!spooled_rows.empty()) {
            try {
                int spooled = spool::spool_rows(ctx.db->sqlite_path(), gw_code, spooled_rows,
                                                is_backfill);
                result["spooled"] = spooled;
                result["accepted"] =
                    std::max(0, result["accepted"].get<int>() - spooled);
            } catch (...) {
                return error_response(503, "数据落库与本地缓冲均失败，请稍后重发");
            }
        }
        return json_response(200, result);
    });
}

void CommunicationController::gatewaySyncStatus(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "comm", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t hours = 24;
    bool ok = val::query_int(req, "hours", 24, 1, 720, hours, problems);
    if (!ok) return callback(problems_response(problems));
    std::string gateway_code = req->getParameter("gateway_code");
    AppContext &ctx = app_context();
    auto now = util::now_utc();
    auto since = util::add_seconds(now, -hours * 3600);
    std::string sql = "SELECT id, gateway_code, status, last_heartbeat FROM gateways ";
    db::Params params;
    if (!gateway_code.empty()) {
        sql += "WHERE gateway_code = ? ";
        params.push_back(gateway_code);
    }
    sql += "ORDER BY gateway_code";
    nlohmann::json out = nlohmann::json::array();
    for (const auto &gw : ctx.db->query(sql, params)) {
        int64_t gw_id = sql::cell_int(gw, 0).value_or(0);
        auto logs = ctx.db->query(
            "SELECT received_at, accepted, duplicates_skipped, is_backfill, "
            "oldest_point_time, newest_point_time FROM gateway_ingest_log "
            "WHERE gateway_id = ? AND received_at >= ? ORDER BY received_at DESC",
            {std::to_string(gw_id), util::format_db(since)});
        std::optional<db::Row> last_any;
        if (logs.empty()) {
            last_any = ctx.db->query_one(
                "SELECT received_at, accepted, duplicates_skipped, is_backfill, "
                "oldest_point_time, newest_point_time FROM gateway_ingest_log "
                "WHERE gateway_id = ? ORDER BY received_at DESC LIMIT 1",
                {std::to_string(gw_id)});
        } else {
            last_any = logs[0];
        }
        std::optional<util::TimePoint> newest;
        auto consider = [&](const std::optional<std::string> &s) {
            if (!s) return;
            auto tp = util::parse_datetime(*s);
            if (tp && (!newest || *tp > *newest)) newest = *tp;
        };
        for (const auto &l : logs) consider(sql::cell_str(l, 5));
        if (last_any) consider(sql::cell_str(*last_any, 5));
        int batches = static_cast<int>(logs.size());
        int bf_batches = 0, pts = 0, pts_bf = 0, dups = 0;
        std::optional<util::TimePoint> oldest_bf;
        for (const auto &l : logs) {
            int acc = static_cast<int>(sql::cell_int(l, 1).value_or(0));
            pts += acc;
            dups += static_cast<int>(sql::cell_int(l, 2).value_or(0));
            if (sql::cell_bool(l, 3)) {
                ++bf_batches;
                pts_bf += acc;
                auto o = sql::cell_str(l, 4);
                if (o) {
                    auto tp = util::parse_datetime(*o);
                    if (tp && (!oldest_bf || *tp < *oldest_bf)) oldest_bf = *tp;
                }
            }
        }
        nlohmann::json item;
        item["gateway_code"] = sql::cell_str(gw, 1).value_or("");
        item["gateway_status"] = sql::cell_str(gw, 2).value_or("");
        item["last_heartbeat"] = j_iso_utc(sql::cell_str(gw, 3));
        item["hours"] = hours;
        item["batches"] = batches;
        item["backfill_batches"] = bf_batches;
        item["points_accepted"] = pts;
        item["points_backfilled"] = pts_bf;
        item["duplicates_skipped"] = dups;
        item["last_ingest_at"] =
            last_any ? j_iso_utc(sql::cell_str(*last_any, 0)) : nlohmann::json(nullptr);
        item["newest_point_time"] =
            newest ? nlohmann::json(sql::iso_plus00(*newest)) : nlohmann::json(nullptr);
        item["lag_seconds"] = newest ? nlohmann::json(std::max<int64_t>(
                                   0, util::to_epoch_seconds(now) -
                                          util::to_epoch_seconds(*newest)))
                                     : nlohmann::json(nullptr);
        item["oldest_backfilled_point"] =
            oldest_bf ? nlohmann::json(sql::iso_plus00(*oldest_bf)) : nlohmann::json(nullptr);
        out.push_back(item);
    }
    callback(json_response(200, out));
}

void CommunicationController::scanStale(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
    drogon::HttpResponsePtr err;
    auto authed = require_permission(req, "communication.write", err);
    if (!authed) return err;
    uid = authed->user.id;
    nlohmann::json problems = nlohmann::json::array();
    int64_t stale_minutes = 15;
    bool ok = val::query_int(req, "stale_minutes", 15, 1, 7 * 24 * 60, stale_minutes, problems);
    if (!ok) return problems_response(problems);
    AppContext &ctx = app_context();
    auto result = health::scan_stale_tags(*ctx.db, static_cast<int>(stale_minutes));
    return json_response(200, result);
    });
}

}  // namespace aims::http
