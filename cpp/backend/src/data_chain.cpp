// Data chain — see data_chain.h.
#include "data_chain.h"

#include <algorithm>
#include <cstdio>

#include "alarm_suppression.h"
#include "logger.h"
#include "sql_util.h"

namespace aims::chain {
namespace {

// _LATE_AFTER: readings older than this get flagged as backfill/history data.
constexpr int LATE_AFTER_MIN = 15;

// One evaluation point: (timestamp or nullopt, value, assessment).
// A nullopt timestamp is evaluate_alarm_rules' single-point call: delay and
// late-note logic are skipped, and the alarm keeps the server-default time.
using EvalPoint = std::tuple<std::optional<util::TimePoint>, double, dq::Assessment>;

diag::AlarmInfo insert_alarm(db::Db &db, int64_t device_id, std::optional<int64_t> rule_id,
                             const std::string &component_name, const std::string &alarm_type,
                             const std::string &severity, const std::string &message,
                             std::optional<double> value,
                             std::optional<util::TimePoint> triggered_at) {
    db::Params params{std::to_string(device_id),
                      rule_id ? std::to_string(*rule_id) : std::optional<std::string>{},
                      component_name, alarm_type, severity, message,
                      value ? sql::fmt_double(*value) : std::optional<std::string>{}};
    std::string sql =
        "INSERT INTO alarms (device_id, rule_id, component_name, alarm_type, severity, "
        "message, value, status";
    std::string tail = ") VALUES (?,?,?,?,?,?,?,'active'";
    if (triggered_at) {
        sql += ", triggered_at";
        tail += ",?";
        params.push_back(util::format_db(*triggered_at));
    }
    db.exec_params(sql + tail + ")", params);
    int64_t id = db.last_insert_rowid();
    auto alarm = diag::load_alarm(db, id);
    if (!alarm) throw std::runtime_error("alarm insert failed to reload row");
    return *alarm;
}

std::optional<std::string> breach_direction(const RuleRow &rule, double value) {
    if (rule.low_limit && value < *rule.low_limit) return "低于下限";
    if (rule.high_limit && value > *rule.high_limit) return "高于上限";
    return std::nullopt;
}

bool in_recovery_band(const RuleRow &rule, double value) {
    double dband = rule.deadband;
    if (rule.low_limit && value < *rule.low_limit + dband) return false;
    if (rule.high_limit && value > *rule.high_limit - dband) return false;
    return true;
}

// Start of the breach run in progress before `before` (history look-back).
std::optional<util::TimePoint> breach_run_start(db::Db &db, int64_t device_id,
                                                const std::string &component_name,
                                                const RuleRow &rule,
                                                std::optional<util::TimePoint> before) {
    if (!before) return std::nullopt;
    auto rows = db.query(
        "SELECT time, value, quality FROM measurements WHERE device_id = ? "
        "AND component_name = ? AND time < ? ORDER BY time DESC LIMIT 200",
        {std::to_string(device_id), component_name, util::format_db(*before)});
    std::optional<util::TimePoint> run_start;
    for (const auto &r : rows) {
        auto q = sql::cell_str(r, 2).value_or("");
        if (dq::excluded_from_alarms(q)) continue;
        auto t = sql::cell_str(r, 0);
        auto v = sql::cell_double(r, 1);
        if (!t || !v) continue;
        if (breach_direction(rule, *v)) {
            run_start = util::parse_datetime(*t);
            continue;
        }
        if (in_recovery_band(rule, *v)) break;
        // Neutral zone: neither breach nor recovery — keep looking back.
    }
    return run_start;
}

int auto_resolve_on_recovery(db::Db &db, const RuleRow &rule, const std::string &component_name,
                             const std::vector<EvalPoint> &points,
                             util::TimePoint now) {
    if (rule.deadband <= 0 || points.empty()) return 0;
    const auto &[ts, value, assessment] = points.back();
    (void)ts;
    if (dq::excluded_from_alarms(assessment.quality)) return 0;
    if (!in_recovery_band(rule, value)) return 0;
    auto rows = db.query(
        "SELECT id FROM alarms WHERE rule_id = ? AND status IN ('active','acknowledged')",
        {std::to_string(rule.id)});
    int n = 0;
    for (const auto &r : rows) {
        auto id = sql::cell_int(r, 0);
        if (!id) continue;
        db.exec_params(
            "UPDATE alarms SET status='resolved', resolved_at=?, resolution=? WHERE id=?",
            {util::format_db(now), "自动恢复：读数回落至死区内", std::to_string(*id)});
        ++n;
    }
    return n;
}

int chatter_count(db::Db &db, int64_t rule_id, int64_t window_seconds, util::TimePoint now) {
    auto start = util::add_seconds(now, -window_seconds);
    auto n = db.query_scalar(
        "SELECT COUNT(*) FROM alarms WHERE rule_id = ? AND triggered_at >= ? "
        "AND status != 'suppressed'",
        {std::to_string(rule_id), util::format_db(start)});
    return n ? std::stoi(*n) : 0;
}

bool suppressed_marker_exists(db::Db &db, int64_t rule_id, int64_t window_seconds,
                              util::TimePoint now) {
    auto start = util::add_seconds(now, -window_seconds);
    auto id = db.query_scalar(
        "SELECT id FROM alarms WHERE rule_id = ? AND triggered_at >= ? "
        "AND status = 'suppressed' LIMIT 1",
        {std::to_string(rule_id), util::format_db(start)});
    return id.has_value();
}

void record_chatter_suppression(db::Db &db, ChainOutcome &out, const DeviceRow &device,
                                const std::string &component_name, const RuleRow &rule, int count,
                                util::TimePoint now) {
    int64_t window = rule.chatter_window_seconds ? rule.chatter_window_seconds : 60;
    if (suppressed_marker_exists(db, rule.id, window, now)) return;
    int64_t limit = rule.chatter_limit;
    std::string message = device.device_code + " " + component_name + " 抖动抑制：规则 #" +
                          std::to_string(rule.id) + " 在 " + std::to_string(window) +
                          " 秒内已触发 " + std::to_string(count) + " 次报警（上限 " +
                          std::to_string(limit) + " 次），本窗口内后续触发被抑制";
    db.exec_params(
        "INSERT INTO alarms (device_id, rule_id, component_name, alarm_type, severity, "
        "message, value, status, triggered_at) VALUES (?,?,?, 'process', ?, ?, NULL, "
        "'suppressed', ?)",
        {std::to_string(device.id), std::to_string(rule.id), component_name, rule.severity,
         message, util::format_db(now)});
    out.suppressed.push_back({{"rule_id", rule.id},
                              {"component_name", component_name},
                              {"reason", "chatter"},
                              {"message", message}});
    aims::log::info("data_chain", "chatter suppressed rule=" + std::to_string(rule.id) +
                                      " component=" + component_name +
                                      " count=" + std::to_string(count) +
                                      " limit=" + std::to_string(limit));
}

diag::AlarmInfo new_alarm(db::Db &db, ChainOutcome &out, const DeviceRow &device,
                          const std::string &component_name, const std::string &alarm_type,
                          const std::string &severity, const std::string &message,
                          std::optional<double> value, std::optional<int64_t> rule_id,
                          std::optional<util::TimePoint> triggered_at) {
    diag::AlarmInfo alarm = insert_alarm(db, device.id, rule_id, component_name, alarm_type,
                                         severity, message, value, triggered_at);
    auto [diagnosis, wo] = on_alarm_created(db, alarm);
    if (diagnosis) out.diagnoses.push_back(*diagnosis);
    if (wo) out.work_orders.push_back(*wo);
    return alarm;
}

void bulk_upsert_measurements(db::Db &db, int64_t device_id, const std::vector<Reading> &rows) {
    for (const auto &r : rows) {
        db.exec_params(
            "INSERT INTO measurements (time, device_id, component_name, value, quality, "
            "import_id) VALUES (?,?,?,?,?,?) "
            "ON CONFLICT(time, device_id, component_name) DO UPDATE SET "
            "value=excluded.value, quality=excluded.quality, import_id=excluded.import_id",
            {util::format_db(r.time), std::to_string(device_id), r.component_name,
             sql::fmt_double(r.value), r.quality,
             r.import_id ? std::to_string(*r.import_id) : std::optional<std::string>{}});
    }
}

void evaluate_component(db::Db &db, const DeviceRow &device, const std::string &component_name,
                        const std::vector<EvalPoint> &points,
                        ChainOutcome &out) {
    std::vector<RuleRow> rules;
    for (const auto &r : db.query(
             "SELECT id, device_id, component_name, rule_type, low_limit, high_limit, "
             "severity, is_enabled, deadband, delay_seconds, chatter_window_seconds, "
             "chatter_limit FROM alarm_rules WHERE component_name = ? AND is_enabled "
             "AND (device_id = ? OR device_id IS NULL)",
             {component_name, std::to_string(device.id)})) {
        RuleRow rule;
        rule.id = sql::cell_int(r, 0).value_or(0);
        rule.device_id = sql::cell_int(r, 1);
        rule.component_name = sql::cell_str(r, 2);
        rule.rule_type = sql::cell_str(r, 3).value_or("threshold");
        rule.low_limit = sql::cell_double(r, 4);
        rule.high_limit = sql::cell_double(r, 5);
        rule.severity = sql::cell_str(r, 6).value_or("warning");
        rule.is_enabled = sql::cell_bool(r, 7);
        rule.deadband = sql::cell_double(r, 8).value_or(0);
        rule.delay_seconds = sql::cell_int(r, 9).value_or(0);
        rule.chatter_window_seconds = sql::cell_int(r, 10).value_or(60);
        rule.chatter_limit = sql::cell_int(r, 11).value_or(0);
        rules.push_back(rule);
    }
    util::TimePoint now = util::now_utc();
    for (const RuleRow &rule : rules) {
        double deadband = rule.deadband;
        double delay = static_cast<double>(rule.delay_seconds);
        auto_resolve_on_recovery(db, rule, component_name, points, now);
        if (open_alarm_exists(db, device.id, rule.id)) continue;
        auto reason = supp::check_suppression(db, device.id, component_name, rule.id, now);
        if (reason) {
            out.suppressed.push_back({{"rule_id", rule.id},
                                      {"component_name", component_name},
                                      {"reason", *reason}});
            aims::log::info("data_chain", "alarm suppressed rule=" + std::to_string(rule.id) +
                                              " component=" + component_name +
                                              " reason=" + *reason);
            auto win_now = supp::active_maintenance_window(db, device.id, component_name, now);
            if (win_now) {
                for (const auto &[ts, value, a] : points) {
                    (void)ts;
                    if (a.quality == dq::MAINTENANCE && a.window_id &&
                        breach_direction(rule, value))
                        out.suppressed_breaches[*a.window_id]++;
                }
            }
            continue;
        }
        std::optional<util::TimePoint> first_ts =
            points.empty() ? std::nullopt : std::get<0>(points[0]);
        bool need_history = delay > 0 || deadband > 0;
        std::optional<util::TimePoint> breach_start =
            need_history ? breach_run_start(db, device.id, component_name, rule, first_ts)
                         : std::nullopt;
        bool fresh = !breach_start.has_value();
        for (const auto &[ts, value, assessment] : points) {
            if (assessment.quality == dq::MAINTENANCE) {
                if (assessment.window_id && breach_direction(rule, value))
                    out.suppressed_breaches[*assessment.window_id]++;
            }
            if (dq::excluded_from_alarms(assessment.quality)) continue;
            auto direction = breach_direction(rule, value);
            if (!direction) {
                if (in_recovery_band(rule, value)) {
                    breach_start = std::nullopt;
                    fresh = true;
                }
                continue;
            }
            if (deadband > 0 && !fresh) continue;
            if (!breach_start && ts) breach_start = ts;
            if (delay > 0 && ts && breach_start) {
                double elapsed = std::chrono::duration<double>(*ts - *breach_start).count();
                if (elapsed < delay) continue;
            }
            if (rule.chatter_limit > 0) {
                int64_t window = rule.chatter_window_seconds ? rule.chatter_window_seconds : 60;
                int count = chatter_count(db, rule.id, window, now);
                if (count >= rule.chatter_limit) {
                    record_chatter_suppression(db, out, device, component_name, rule, count, now);
                    break;
                }
            }
            std::string note;
            if (assessment.quality == dq::UNCERTAIN)
                note = "（数据质量存疑：" + dq::describe(assessment.reasons) + "）";
            if (ts && *ts < util::add_minutes(now, -LATE_AFTER_MIN)) {
                note += "（补传/历史数据，读数时间 " + util::format_db(*ts).substr(0, 16) + " UTC）";
            }
            out.alarms.push_back(new_alarm(
                db, out, device, component_name, "process", rule.severity,
                device.device_code + " " + component_name + " 读数 " + sql::fmt_g(value) + " " +
                    *direction + "（规则 #" + std::to_string(rule.id) + "）" + note,
                value, rule.id, ts));
            break;
        }
    }
}

}  // namespace

std::optional<DeviceRow> load_device(db::Db &db, int64_t id) {
    auto row = db.query_one("SELECT id, device_code, status, model_id FROM devices WHERE id = ?",
                            {std::to_string(id)});
    if (!row) return std::nullopt;
    DeviceRow d;
    d.id = sql::cell_int(*row, 0).value_or(0);
    d.device_code = sql::cell_str(*row, 1).value_or("");
    d.status = sql::cell_str(*row, 2).value_or("offline");
    d.model_id = sql::cell_int(*row, 3);
    return d;
}

std::optional<TagRow> load_tag(db::Db &db, int64_t device_id, const std::string &component) {
    auto row = db.query_one(
        "SELECT id, device_id, component_name, unit, is_major, low_limit, high_limit, "
        "gateway_id, tag_address FROM device_components "
        "WHERE device_id = ? AND component_name = ?",
        {std::to_string(device_id), component});
    if (!row) return std::nullopt;
    TagRow t;
    t.id = sql::cell_int(*row, 0).value_or(0);
    t.device_id = sql::cell_int(*row, 1).value_or(0);
    t.component_name = sql::cell_str(*row, 2).value_or("");
    t.unit = sql::cell_str(*row, 3).value_or("%");
    t.is_major = sql::cell_bool(*row, 4);
    t.low_limit = sql::cell_double(*row, 5);
    t.high_limit = sql::cell_double(*row, 6);
    t.gateway_id = sql::cell_int(*row, 7);
    t.tag_address = sql::cell_str(*row, 8);
    return t;
}

TagRow get_or_create_tag(db::Db &db, const DeviceRow &device, const std::string &component_name,
                         std::optional<int64_t> gateway_id,
                         const std::optional<std::string> &unit,
                         const std::optional<double> &low_limit,
                         const std::optional<double> &high_limit,
                         const std::optional<std::string> &tag_address) {
    auto tag = load_tag(db, device.id, component_name);
    if (!tag) {
        // is_major is NOT NULL in the DDL (its True default lives in the
        // Python model); a fresh TAG is always a major component.
        db.exec_params(
            "INSERT INTO device_components (device_id, component_name, unit, is_major, "
            "low_limit, high_limit, gateway_id, tag_address) VALUES (?,?,?,1,?,?,?,?)",
            {std::to_string(device.id), component_name, unit.value_or("%"),
             low_limit ? sql::fmt_double(*low_limit) : std::optional<std::string>{},
             high_limit ? sql::fmt_double(*high_limit) : std::optional<std::string>{},
             gateway_id ? std::to_string(*gateway_id) : std::optional<std::string>{},
             tag_address});
        // Concurrent insert may have hit the unique index: re-read the row
        // the other writer created instead of failing.
        auto created = load_tag(db, device.id, component_name);
        if (!created) throw std::runtime_error("get_or_create_tag failed to reload tag");
        if (gateway_id) link_gateway(db, device.id, *gateway_id);
        return *created;
    }
    bool changed = false;
    if (gateway_id && !tag->gateway_id) {
        tag->gateway_id = gateway_id;
        link_gateway(db, device.id, *gateway_id);
        changed = true;
    }
    if (unit && (tag->unit.empty() || tag->unit == "%")) {
        tag->unit = *unit;
        changed = true;
    }
    if (low_limit && !tag->low_limit) {
        tag->low_limit = low_limit;
        changed = true;
    }
    if (high_limit && !tag->high_limit) {
        tag->high_limit = high_limit;
        changed = true;
    }
    if (tag_address && !tag->tag_address) {
        tag->tag_address = tag_address;
        changed = true;
    }
    if (changed) {
        db.exec_params(
            "UPDATE device_components SET unit=?, low_limit=?, high_limit=?, gateway_id=?, "
            "tag_address=? WHERE id=?",
            {tag->unit,
             tag->low_limit ? sql::fmt_double(*tag->low_limit) : std::optional<std::string>{},
             tag->high_limit ? sql::fmt_double(*tag->high_limit) : std::optional<std::string>{},
             tag->gateway_id ? std::to_string(*tag->gateway_id) : std::optional<std::string>{},
             tag->tag_address, std::to_string(tag->id)});
    }
    return *tag;
}

void link_gateway(db::Db &db, int64_t device_id, int64_t gateway_id) {
    if (db.is_sqlite()) {
        db.exec_params("INSERT OR IGNORE INTO gateway_devices (gateway_id, device_id) VALUES (?,?)",
                       {std::to_string(gateway_id), std::to_string(device_id)});
    } else {
        db.exec_params(
            "INSERT INTO gateway_devices (gateway_id, device_id) VALUES (?,?) "
            "ON CONFLICT DO NOTHING",
            {std::to_string(gateway_id), std::to_string(device_id)});
    }
}

bool open_alarm_exists(db::Db &db, int64_t device_id, std::optional<int64_t> rule_id,
                       const std::optional<std::string> &component_name,
                       const std::string &alarm_type) {
    db::Params params{std::to_string(device_id), alarm_type};
    std::string sql =
        "SELECT id FROM alarms WHERE device_id = ? AND alarm_type = ? "
        "AND status IN ('active','acknowledged')";
    if (rule_id) {
        sql += " AND rule_id = ?";
        params.push_back(std::to_string(*rule_id));
    } else {
        sql += " AND component_name = ?";
        params.push_back(component_name.value_or(""));
    }
    sql += " LIMIT 1";
    return db.query_scalar(sql, params).has_value();
}

std::pair<std::optional<diag::DiagnosisRow>, std::optional<hooks::WorkOrderRow>>
on_alarm_created(db::Db &db, const diag::AlarmInfo &alarm) {
    std::optional<diag::DiagnosisRow> diagnosis;
    try {
        diagnosis = diag::diagnose_alarm(db, alarm, "alarm_auto");
    } catch (const std::exception &e) {
        aims::log::error("data_chain", "auto diagnosis failed for alarm " +
                                           std::to_string(alarm.id) + "; continuing without it: " +
                                           e.what());
    }
    if (diagnosis && !diag::has_grounding_evidence(*diagnosis)) {
        std::string reason = "诊断无测量/规则/知识库依据（仅 AI 推理），按阶段 C 证据契约不生成工单";
        aims::log::info("data_chain", "alarm " + std::to_string(alarm.id) + ": " + reason +
                                          " (diagnosis #" + std::to_string(diagnosis->id) + ")");
        auto ev = diagnosis->evidence;
        ev["work_order_skipped_reason"] = reason;
        diagnosis->evidence = ev;
        db.exec_params("UPDATE ai_diagnoses SET evidence = ? WHERE id = ?",
                       {ev.dump(-1, ' ', true), std::to_string(diagnosis->id)});
        return {diagnosis, std::nullopt};
    }
    std::optional<hooks::WorkOrderRow> wo;
    try {
        wo = hooks::maybe_create_work_order_for_alarm(db, alarm, diagnosis);
    } catch (const std::exception &e) {
        aims::log::error("data_chain", "work order creation failed for alarm " +
                                           std::to_string(alarm.id) + "; alarm kept: " + e.what());
        wo = std::nullopt;
    }
    return {diagnosis, wo};
}

ChainOutcome process_readings(db::Db &db, const DeviceRow &device, std::vector<Reading> &rows,
                              bool realtime) {
    ChainOutcome out;
    out.quality = {{dq::GOOD, 0}, {dq::UNCERTAIN, 0}, {dq::BAD, 0},
                   {dq::CALIBRATING, 0}, {dq::MAINTENANCE, 0}, {dq::COMM_LOST, 0}};
    if (rows.empty()) return out;

    // Grade (in place) — must run before the write (baseline tail is DB-side).
    std::vector<dq::RowInput> grade_rows;
    grade_rows.reserve(rows.size());
    for (const auto &r : rows)
        grade_rows.push_back(dq::RowInput{r.time, r.component_name, r.value, r.quality, r.import_id});
    dq::QualityReport report = dq::assess_rows(db, device.id, device.status, grade_rows, realtime);
    for (size_t i = 0; i < rows.size(); ++i) rows[i].quality = grade_rows[i].quality;
    out.quality = report.summary();

    bulk_upsert_measurements(db, device.id, rows);

    util::TimePoint now = util::now_utc();
    // Per-component groups, in first-appearance order.
    std::vector<std::string> comp_order;
    std::map<std::string, std::vector<size_t>> by_comp;
    for (size_t i = 0; i < rows.size(); ++i) {
        const std::string &comp = rows[i].component_name;
        if (by_comp.find(comp) == by_comp.end()) comp_order.push_back(comp);
        by_comp[comp].push_back(i);
    }
    for (const std::string &comp : comp_order) {
        std::vector<size_t> &idxs = by_comp[comp];
        std::stable_sort(idxs.begin(), idxs.end(),
                         [&](size_t a, size_t b) { return rows[a].time < rows[b].time; });
        get_or_create_tag(db, device, comp);
        std::vector<EvalPoint> points;
        for (size_t i : idxs) {
            auto it = report.by_row.find(i);
            dq::Assessment a = it != report.by_row.end() ? it->second : dq::Assessment{};
            points.emplace_back(rows[i].time, rows[i].value, a);
        }
        evaluate_component(db, device, comp, points, out);

        int run = report.trailing_bad.count(comp) ? report.trailing_bad[comp] : 0;
        bool all_bad = report.all_bad.count(comp) && report.all_bad[comp];
        if (all_bad)
            run += dq::prior_bad_run(db, device.id, comp, rows[idxs[0]].time);
        if (run >= 3 && !open_alarm_exists(db, device.id, std::nullopt, comp, "data_quality")) {
            std::string why;
            auto rit = report.reasons.find(comp);
            if (rit != report.reasons.end()) why = dq::describe(rit->second);
            out.dq_alarms.push_back(new_alarm(
                db, out, device, comp, "data_quality", "warning",
                device.device_code + " " + comp + " 连续 " + std::to_string(run) +
                    " 条读数质量为 bad（" + (why.empty() ? "设备上报" : why) + "）",
                std::nullopt, std::nullopt, rows[idxs.back()].time));
        }

        if (realtime && report.trailing_bad.count(comp) && report.trailing_bad[comp] == 0) {
            for (const auto &r : db.query(
                     "SELECT id FROM alarms WHERE device_id = ? AND component_name = ? "
                     "AND alarm_type = 'comm' AND status IN ('active','acknowledged')",
                     {std::to_string(device.id), comp})) {
                auto id = sql::cell_int(r, 0);
                if (!id) continue;
                db.exec_params("UPDATE alarms SET status='resolved', resolved_at=? WHERE id=?",
                               {util::format_db(now), std::to_string(*id)});
                ++out.comm_alarms_resolved;
            }
        }
    }

    if (!out.suppressed_breaches.empty()) {
        for (const auto &[wid, n] : out.suppressed_breaches) {
            db.exec_params(
                "UPDATE maintenance_windows SET suppressed_breaches = "
                "COALESCE(suppressed_breaches, 0) + ? WHERE id = ?",
                {std::to_string(n), std::to_string(wid)});
        }
    }
    return out;
}

std::vector<diag::AlarmInfo> evaluate_alarm_rules(db::Db &db, const DeviceRow &device,
                                                  const std::string &component_name,
                                                  double value) {
    ChainOutcome out;
    std::vector<EvalPoint> points;
    points.emplace_back(std::nullopt, value, dq::Assessment{});
    evaluate_component(db, device, component_name, points, out);
    return out.alarms;
}

std::pair<diag::AlarmInfo, ChainOutcome> raise_alarm(
    db::Db &db, const DeviceRow &device, const std::string &component_name,
    const std::string &alarm_type, const std::string &severity, const std::string &message,
    std::optional<double> value, std::optional<int64_t> rule_id,
    std::optional<util::TimePoint> triggered_at) {
    ChainOutcome out;
    diag::AlarmInfo alarm = new_alarm(db, out, device, component_name, alarm_type, severity,
                                      message, value, rule_id, triggered_at);
    return {alarm, out};
}

}  // namespace aims::chain
