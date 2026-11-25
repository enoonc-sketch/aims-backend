// Stage 1 core-chain tests: data quality grading, the ingest chain
// (threshold alarms, deadband recovery, suppression, chatter, DQ alarms),
// diagnosis, suppression, chain trace, comm test and tray summary.
// Mirrors app/services/{data_quality,data_chain,diagnosis_flow,
// alarm_suppression,chain_trace,comm_test,tray_summary}.py.
#include <gtest/gtest.h>

#include <filesystem>

#include "alarms_hooks.h"
#include "alarm_suppression.h"
#include "chain_trace.h"
#include "comm_test.h"
#include "config.h"
#include "data_chain.h"
#include "data_quality.h"
#include "diagnosis.h"
#include "maintenance_window.h"
#include "migrate.h"
#include "seeds.h"
#include "sql_util.h"
#include "tray_summary.h"

using namespace aims;

namespace {
std::string tmp_db_path(const std::string &name) {
    std::filesystem::path p = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove(p, ec);
    return p.string();
}

Settings test_settings() {
    Settings s;
    s.secret_key = "TESTSECRETKEY0123456789abcdefghijklmnopqrstuvwxyz0123456789ABCD";
    s.host = "127.0.0.1";
    s.test_admin_default = true;
    s.rate_limit_enabled = false;
    return s;
}

struct Fixture {
    std::string path;
    std::unique_ptr<db::Db> db;
    Settings settings;
    explicit Fixture(const std::string &name) : path(tmp_db_path(name)), settings(test_settings()) {
        settings.database_url = "sqlite:///" + path;
        db = db::Db::open(settings.database_url);
        EXPECT_TRUE(db != nullptr);
        EXPECT_TRUE(migrate::ensure_schema(*db));
        seeds::init_all(*db, settings);
    }
    ~Fixture() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

util::TimePoint T(const char *s) { return util::parse_datetime(s).value(); }
util::TimePoint ago_min(int m) { return util::add_minutes(util::now_utc(), -m); }

int64_t insert_device(db::Db &db, const std::string &code, const std::string &status = "online") {
    // name / protocol / health_score are NOT NULL in the DDL (their defaults
    // live in the Python model, not in the schema).
    EXPECT_TRUE(db.exec_params(
        "INSERT INTO devices (device_code, name, protocol, status, health_score) "
        "VALUES (?, ?, 'Modbus TCP', ?, 100)",
        {code, code, status}));
    return db.last_insert_rowid();
}

int64_t insert_rule(db::Db &db, int64_t device_id, const std::string &comp,
                    std::optional<double> low, std::optional<double> high,
                    double deadband = 0, int64_t delay = 0, int64_t chatter_window = 60,
                    int64_t chatter_limit = 0) {
    EXPECT_TRUE(db.exec_params(
        "INSERT INTO alarm_rules (device_id, component_name, rule_type, low_limit, high_limit, "
        "severity, is_enabled, deadband, delay_seconds, chatter_window_seconds, chatter_limit) "
        "VALUES (?,?, 'threshold', ?, ?, 'warning', 1, ?, ?, ?, ?)",
        {std::to_string(device_id), comp,
         low ? sql::fmt_double(*low) : std::optional<std::string>{},
         high ? sql::fmt_double(*high) : std::optional<std::string>{}, sql::fmt_double(deadband),
         std::to_string(delay), std::to_string(chatter_window), std::to_string(chatter_limit)}));
    return db.last_insert_rowid();
}

chain::Reading reading(util::TimePoint t, const std::string &comp, double v,
                       const std::string &q = "good") {
    chain::Reading r;
    r.time = t;
    r.component_name = comp;
    r.value = v;
    r.quality = q;
    return r;
}

int count_rows(db::Db &db, const std::string &sql, const db::Params &p = {}) {
    auto n = db.query_scalar(sql, p);
    return n ? std::stoi(*n) : -1;
}

bool has_reason(const dq::Assessment &a, const std::string &reason) {
    return std::find(a.reasons.begin(), a.reasons.end(), reason) != a.reasons.end();
}
}  // namespace

// ------------------------------------------------------------ data quality --

TEST(DataQuality, ClientBadIsBad) {
    util::TimePoint now = util::now_utc();
    dq::ComponentAssessor a(std::nullopt, std::nullopt, {}, false, now);
    auto r = a.assess(10.0, now, "bad");
    EXPECT_EQ(r.quality, dq::BAD);
    EXPECT_TRUE(has_reason(r, "client_bad"));
}

TEST(DataQuality, ClientCalibrationMapsToCalibrating) {
    util::TimePoint now = util::now_utc();
    dq::ComponentAssessor a(std::nullopt, std::nullopt, {}, false, now);
    auto r = a.assess(10.0, now, "calibration");
    EXPECT_EQ(r.quality, dq::CALIBRATING);
}

TEST(DataQuality, FlatlineIsUncertainAfterTenEqualValues) {
    util::TimePoint now = util::now_utc();
    dq::ComponentAssessor a(std::nullopt, std::nullopt, {}, false, now);
    dq::Assessment last;
    for (int i = 0; i < 10; ++i) last = a.assess(5.0, now, "good");
    EXPECT_EQ(last.quality, dq::UNCERTAIN);
    EXPECT_TRUE(has_reason(last, "flatline"));
}

TEST(DataQuality, FlatlineIgnoresZero) {
    util::TimePoint now = util::now_utc();
    dq::ComponentAssessor a(std::nullopt, std::nullopt, {}, false, now);
    dq::Assessment last;
    for (int i = 0; i < 10; ++i) last = a.assess(0.0, now, "good");
    EXPECT_EQ(last.quality, dq::GOOD);
}

TEST(DataQuality, SpikeIsUncertain) {
    util::TimePoint now = util::now_utc();
    dq::ComponentAssessor a(std::nullopt, std::nullopt, {}, false, now);
    for (int i = 0; i < 10; ++i) a.assess(10.0, now, "good");
    auto r = a.assess(100.0, now, "good");
    EXPECT_EQ(r.quality, dq::UNCERTAIN);
    EXPECT_TRUE(has_reason(r, "spike"));
}

TEST(DataQuality, OutOfTagRangeIsUncertain) {
    util::TimePoint now = util::now_utc();
    dq::ComponentAssessor a(0.0, 100.0, {}, false, now);
    auto r = a.assess(200.0, now, "good");
    EXPECT_EQ(r.quality, dq::UNCERTAIN);
    EXPECT_TRUE(has_reason(r, "out_of_tag_range"));
}

TEST(DataQuality, FutureTimestampIsBad) {
    util::TimePoint now = util::now_utc();
    dq::ComponentAssessor a(std::nullopt, std::nullopt, {}, false, now);
    auto r = a.assess(10.0, util::add_minutes(now, 10), "good");
    EXPECT_EQ(r.quality, dq::BAD);
    EXPECT_TRUE(has_reason(r, "future_timestamp"));
}

TEST(DataQuality, StaleTimestampIsUncertainOnlyWhenRealtime) {
    util::TimePoint now = util::now_utc();
    dq::ComponentAssessor live(std::nullopt, std::nullopt, {}, true, now);
    auto r = live.assess(10.0, util::add_seconds(now, -25 * 3600), "good");
    EXPECT_EQ(r.quality, dq::UNCERTAIN);
    EXPECT_TRUE(has_reason(r, "stale_timestamp"));
    dq::ComponentAssessor batch(std::nullopt, std::nullopt, {}, false, now);
    auto r2 = batch.assess(10.0, util::add_seconds(now, -25 * 3600), "good");
    EXPECT_EQ(r2.quality, dq::GOOD);
}

TEST(DataQuality, MaintenanceWindowGradesMaintenance) {
    Fixture f("aims_stage1_dq_window.db");
    int64_t dev = insert_device(*f.db, "DEV-WIN");
    EXPECT_TRUE(f.db->exec_params(
        "INSERT INTO maintenance_windows (device_id, component_name, starts_at, ends_at, "
        "reason, kind, suppressed_breaches) VALUES (?,?,?, ?, 'planned', 'maintenance', 0)",
        {std::to_string(dev), "O2", util::format_db(ago_min(60)), util::format_db(ago_min(-60))}));
    std::vector<dq::RowInput> rows;
    dq::RowInput r;
    r.time = ago_min(1);
    r.component_name = "O2";
    r.value = 21.0;
    rows.push_back(r);
    auto report = dq::assess_rows(*f.db, dev, "online", rows, false);
    EXPECT_EQ(rows[0].quality, dq::MAINTENANCE);
    EXPECT_TRUE(report.by_row.at(0).window_id.has_value());
}

TEST(DataQuality, PriorBadRunCountsConsecutiveBad) {
    Fixture f("aims_stage1_dq_prior.db");
    int64_t dev = insert_device(*f.db, "DEV-PRIOR");
    for (int i = 3; i >= 1; --i)
        EXPECT_TRUE(f.db->exec_params(
            "INSERT INTO measurements (time, device_id, component_name, value, quality) "
            "VALUES (?,?,?,?, 'bad')",
            {util::format_db(ago_min(i)), std::to_string(dev), "O2", "1.0"}));
    EXPECT_EQ(dq::prior_bad_run(*f.db, dev, "O2", util::now_utc()), 3);
}

TEST(DataQuality, ValidateMeasurementFlagsIssues) {
    auto clean = dq::validate_measurement(50.0, "good", 0.0, 100.0, std::nullopt, std::nullopt);
    EXPECT_TRUE(clean.empty());
    auto high = dq::validate_measurement(150.0, "good", 0.0, 100.0, std::nullopt, std::nullopt);
    ASSERT_EQ(high.size(), 1u);
    EXPECT_EQ(high[0].at("rule_code"), "OUT_OF_RANGE_HIGH");
    auto badq = dq::validate_measurement(std::nullopt, "bogus", std::nullopt, std::nullopt,
                                         std::nullopt, std::nullopt);
    EXPECT_GE(badq.size(), 2u);  // QUALITY_CODE_INVALID + VALUE_NOT_NUMERIC
}

// -------------------------------------------------------------- data chain --

TEST(DataChain, ThresholdBreachCreatesAlarmDiagnosisAndWorkOrder) {
    Fixture f("aims_stage1_chain_breach.db");
    int64_t dev = insert_device(*f.db, "DEV-A");
    insert_rule(*f.db, dev, "O2", std::nullopt, 50.0);
    auto device = chain::load_device(*f.db, dev).value();
    std::vector<chain::Reading> rows{reading(ago_min(1), "O2", 60.0)};
    auto out = chain::process_readings(*f.db, device, rows, false);
    ASSERT_EQ(out.alarms.size(), 1u);
    EXPECT_EQ(out.alarms[0].severity, "warning");
    EXPECT_NE(out.alarms[0].message.find("60"), std::string::npos);
    EXPECT_NE(out.alarms[0].message.find("高于上限"), std::string::npos);
    EXPECT_EQ(count_rows(*f.db, "SELECT COUNT(*) FROM alarms WHERE status='active'"), 1);
    ASSERT_EQ(out.diagnoses.size(), 1u);
    ASSERT_EQ(out.work_orders.size(), 1u);
    EXPECT_EQ(out.work_orders[0].order_type, "repair");
    EXPECT_EQ(out.work_orders[0].priority, "medium");
    EXPECT_EQ(count_rows(*f.db, "SELECT COUNT(*) FROM measurements"), 1);
    // TAG auto-created on first sight.
    EXPECT_TRUE(chain::load_tag(*f.db, dev, "O2").has_value());
}

TEST(DataChain, IdempotentUpsert) {
    Fixture f("aims_stage1_chain_upsert.db");
    int64_t dev = insert_device(*f.db, "DEV-B");
    auto device = chain::load_device(*f.db, dev).value();
    util::TimePoint t = ago_min(1);
    std::vector<chain::Reading> rows{reading(t, "O2", 21.0)};
    chain::process_readings(*f.db, device, rows, false);
    std::vector<chain::Reading> rows2{reading(t, "O2", 22.0)};
    chain::process_readings(*f.db, device, rows2, false);
    EXPECT_EQ(count_rows(*f.db, "SELECT COUNT(*) FROM measurements"), 1);
    auto v = f.db->query_scalar("SELECT value FROM measurements");
    ASSERT_TRUE(v.has_value());
    EXPECT_DOUBLE_EQ(std::stod(*v), 22.0);  // conflict row updated in place
}

TEST(DataChain, RecoveryAutoResolvesWithDeadband) {
    Fixture f("aims_stage1_chain_recover.db");
    int64_t dev = insert_device(*f.db, "DEV-C");
    insert_rule(*f.db, dev, "O2", std::nullopt, 50.0, 5.0);
    auto device = chain::load_device(*f.db, dev).value();
    std::vector<chain::Reading> rows{reading(ago_min(5), "O2", 60.0)};
    auto out1 = chain::process_readings(*f.db, device, rows, false);
    ASSERT_EQ(out1.alarms.size(), 1u);
    int64_t alarm_id = out1.alarms[0].id;
    // 44 is inside the recovery band (<= high - deadband = 45).
    std::vector<chain::Reading> rows2{reading(ago_min(1), "O2", 44.0)};
    auto out2 = chain::process_readings(*f.db, device, rows2, false);
    EXPECT_TRUE(out2.alarms.empty());
    auto status = f.db->query_scalar("SELECT status FROM alarms WHERE id = ?",
                                     {std::to_string(alarm_id)});
    ASSERT_TRUE(status.has_value());
    EXPECT_EQ(*status, "resolved");
}

TEST(DataChain, NoAutoResolveWithoutDeadband) {
    Fixture f("aims_stage1_chain_nodead.db");
    int64_t dev = insert_device(*f.db, "DEV-C2");
    insert_rule(*f.db, dev, "O2", std::nullopt, 50.0, 0.0);
    auto device = chain::load_device(*f.db, dev).value();
    std::vector<chain::Reading> rows{reading(ago_min(5), "O2", 60.0)};
    auto out1 = chain::process_readings(*f.db, device, rows, false);
    ASSERT_EQ(out1.alarms.size(), 1u);
    std::vector<chain::Reading> rows2{reading(ago_min(1), "O2", 10.0)};
    chain::process_readings(*f.db, device, rows2, false);
    auto status = f.db->query_scalar("SELECT status FROM alarms WHERE id = ?",
                                     {std::to_string(out1.alarms[0].id)});
    ASSERT_TRUE(status.has_value());
    EXPECT_EQ(*status, "active");  // deadband 0: no auto-resolve (Python parity)
}

TEST(DataChain, MaintenanceWindowSuppressesBreach) {
    Fixture f("aims_stage1_chain_supp.db");
    int64_t dev = insert_device(*f.db, "DEV-D");
    insert_rule(*f.db, dev, "O2", std::nullopt, 50.0);
    EXPECT_TRUE(f.db->exec_params(
        "INSERT INTO maintenance_windows (device_id, component_name, starts_at, ends_at, "
        "reason, kind, suppressed_breaches) VALUES (?,?,?, ?, 'planned', 'maintenance', 0)",
        {std::to_string(dev), "O2", util::format_db(ago_min(60)), util::format_db(ago_min(-60))}));
    auto device = chain::load_device(*f.db, dev).value();
    std::vector<chain::Reading> rows{reading(ago_min(1), "O2", 60.0)};
    auto out = chain::process_readings(*f.db, device, rows, false);
    EXPECT_TRUE(out.alarms.empty());
    ASSERT_EQ(out.suppressed.size(), 1u);
    EXPECT_NE(out.suppressed[0]["reason"].get<std::string>().find("检修窗口"), std::string::npos);
    auto n = f.db->query_scalar(
        "SELECT suppressed_breaches FROM maintenance_windows WHERE device_id = ?",
        {std::to_string(dev)});
    ASSERT_TRUE(n.has_value());
    EXPECT_EQ(std::stoi(*n), 1);
}

TEST(DataChain, ConsecutiveBadCreatesDataQualityAlarm) {
    Fixture f("aims_stage1_chain_dq.db");
    int64_t dev = insert_device(*f.db, "DEV-E");
    auto device = chain::load_device(*f.db, dev).value();
    std::vector<chain::Reading> rows{reading(ago_min(3), "O2", 1.0, "bad"),
                                     reading(ago_min(2), "O2", 1.0, "bad"),
                                     reading(ago_min(1), "O2", 1.0, "bad")};
    auto out = chain::process_readings(*f.db, device, rows, false);
    ASSERT_EQ(out.dq_alarms.size(), 1u);
    EXPECT_EQ(out.dq_alarms[0].alarm_type, "data_quality");
    EXPECT_NE(out.dq_alarms[0].message.find("连续 3 条"), std::string::npos);
    EXPECT_TRUE(out.alarms.empty());  // bad quality never raises threshold alarms
}

TEST(DataChain, ChatterSuppressesAfterLimit) {
    Fixture f("aims_stage1_chain_chatter.db");
    int64_t dev = insert_device(*f.db, "DEV-F");
    insert_rule(*f.db, dev, "O2", std::nullopt, 50.0, 0, 0, 60, 1);
    auto device = chain::load_device(*f.db, dev).value();
    // First breach well inside the 60 s chatter window (now-30s, not now-60s:
    // the window edge is evaluated against the clock at the second call).
    std::vector<chain::Reading> rows{
        reading(util::add_seconds(util::now_utc(), -30), "O2", 60.0)};
    auto out1 = chain::process_readings(*f.db, device, rows, false);
    ASSERT_EQ(out1.alarms.size(), 1u);
    // Resolve the first alarm so the next breach is evaluated again.
    EXPECT_TRUE(f.db->exec_params("UPDATE alarms SET status='resolved' WHERE id = ?",
                                  {std::to_string(out1.alarms[0].id)}));
    std::vector<chain::Reading> rows2{reading(util::add_seconds(util::now_utc(), -30), "O2", 61.0)};
    auto out2 = chain::process_readings(*f.db, device, rows2, false);
    EXPECT_TRUE(out2.alarms.empty());
    ASSERT_EQ(out2.suppressed.size(), 1u);
    EXPECT_EQ(out2.suppressed[0]["reason"].get<std::string>(), "chatter");
    EXPECT_EQ(count_rows(*f.db,
                         "SELECT COUNT(*) FROM alarms WHERE status = 'suppressed'"),
              1);
    // Third breach in the same window: marker already exists, nothing new.
    std::vector<chain::Reading> rows3{reading(util::add_seconds(util::now_utc(), -10), "O2", 62.0)};
    auto out3 = chain::process_readings(*f.db, device, rows3, false);
    EXPECT_TRUE(out3.suppressed.empty());
    EXPECT_EQ(count_rows(*f.db,
                         "SELECT COUNT(*) FROM alarms WHERE status = 'suppressed'"),
              1);
}

TEST(DataChain, RaiseCommAlarmCreatesInspectionWorkOrder) {
    Fixture f("aims_stage1_chain_comm.db");
    int64_t dev = insert_device(*f.db, "DEV-G");
    auto device = chain::load_device(*f.db, dev).value();
    auto [alarm, out] = chain::raise_alarm(*f.db, device, "O2", "comm", "warning",
                                           "通讯中断");
    EXPECT_EQ(alarm.alarm_type, "comm");
    ASSERT_EQ(out.diagnoses.size(), 1u);
    ASSERT_EQ(out.work_orders.size(), 1u);
    EXPECT_EQ(out.work_orders[0].order_type, "inspection");
}

TEST(DataChain, GetOrCreateTagIsStable) {
    Fixture f("aims_stage1_chain_tag.db");
    int64_t dev = insert_device(*f.db, "DEV-H");
    auto device = chain::load_device(*f.db, dev).value();
    auto t1 = chain::get_or_create_tag(*f.db, device, "O2");
    auto t2 = chain::get_or_create_tag(*f.db, device, "O2");
    EXPECT_EQ(t1.id, t2.id);
    EXPECT_EQ(t1.unit, "%");
}

TEST(DataChain, EvaluateAlarmRulesSinglePoint) {
    Fixture f("aims_stage1_chain_single.db");
    int64_t dev = insert_device(*f.db, "DEV-I");
    insert_rule(*f.db, dev, "O2", std::nullopt, 50.0);
    auto device = chain::load_device(*f.db, dev).value();
    auto alarms = chain::evaluate_alarm_rules(*f.db, device, "O2", 60.0);
    ASSERT_EQ(alarms.size(), 1u);
    EXPECT_EQ(count_rows(*f.db, "SELECT COUNT(*) FROM alarms WHERE status='active'"), 1);
    auto ok = chain::evaluate_alarm_rules(*f.db, device, "O2", 10.0);
    EXPECT_TRUE(ok.empty());  // open alarm exists, and 10 does not breach anyway
}

// --------------------------------------------------------------- diagnosis --

TEST(Diagnosis, DriftSymptomDetected) {
    std::vector<double> v{10, 11, 12, 13, 14, 15, 16, 17, 18, 19};
    auto [symptom, info] = diag::detect_symptom(v);
    ASSERT_TRUE(symptom.has_value());
    EXPECT_EQ(*symptom, "drift high_reading high");
}

TEST(Diagnosis, MatchDriftHighRule) {
    // CH4 matches no component-specific rule, so the generic drift rule wins.
    auto m = diag::match_diagnosis("drift high_reading high", "CH4");
    ASSERT_TRUE(m.rule_id.is_string());
    EXPECT_EQ(m.rule_id.get<std::string>(), "drift_high");
    EXPECT_DOUBLE_EQ(m.confidence, 0.78);
    EXPECT_EQ(diag::rule_pack_version(), "1.0");
    // Parity quirk (verified against Python): "O2" substring-matches the
    // CO2 rule's components, so co2_high outscores drift_high there.
    auto m2 = diag::match_diagnosis("drift high_reading high", "O2");
    ASSERT_TRUE(m2.rule_id.is_string());
    EXPECT_EQ(m2.rule_id.get<std::string>(), "co2_high");
    EXPECT_DOUBLE_EQ(m2.confidence, 0.8);
}

TEST(Diagnosis, EndToEndDriftDiagnosis) {
    Fixture f("aims_stage1_diag_drift.db");
    int64_t dev = insert_device(*f.db, "DEV-J");
    auto device = chain::load_device(*f.db, dev).value();
    for (int i = 0; i < 10; ++i)
        EXPECT_TRUE(f.db->exec_params(
            "INSERT INTO measurements (time, device_id, component_name, value, quality) "
            "VALUES (?,?,?,?, 'good')",
            {util::format_db(util::add_minutes(util::now_utc(), -120 + i * 10)),
             std::to_string(dev), "CH4", sql::fmt_double(10.0 + i)}));
    auto [alarm, out] = chain::raise_alarm(*f.db, device, "CH4", "process", "warning",
                                           "DEV-J CH4 读数 19 高于上限");
    (void)out;
    auto diagnosis = diag::diagnose_alarm(*f.db, alarm, "alarm_manual", 1);
    ASSERT_TRUE(diagnosis.has_value());
    ASSERT_TRUE(diagnosis->symptom.has_value());
    EXPECT_EQ(*diagnosis->symptom, "drift high_reading high");
    EXPECT_DOUBLE_EQ(diagnosis->confidence.value_or(0), 0.78);
    EXPECT_EQ(diagnosis->rule_pack_version.value_or(""), "1.0");
    ASSERT_TRUE(diagnosis->evidence.contains("points"));
    EXPECT_EQ(diagnosis->evidence["points"].get<int>(), 10);
}

TEST(Diagnosis, CalibrateConfidenceBlendsAccuracy) {
    Fixture f("aims_stage1_diag_calib.db");
    int64_t dev = insert_device(*f.db, "DEV-K");
    EXPECT_TRUE(f.db->exec_params(
        "INSERT INTO ai_diagnoses (device_id, component_name, symptom, diagnosis, confidence, "
        "source) VALUES (?,?,?,?, 0.7, 'manual')",
        {std::to_string(dev), "O2", "drift high_reading high", "d", "0.7"}));
    int64_t did = f.db->last_insert_rowid();
    for (int i = 0; i < 3; ++i)
        EXPECT_TRUE(f.db->exec_params(
            "INSERT INTO ai_diagnosis_feedback (diagnosis_id, verdict) VALUES (?, 'correct')",
            {std::to_string(did)}));
    auto [conf, note] = diag::calibrate_confidence(*f.db, "O2", "drift", 0.7);
    EXPECT_DOUBLE_EQ(conf, 0.85);  // 0.5*0.7 + 0.5*1.0
    EXPECT_TRUE(note.has_value());
    // Fewer than 3 rated: no calibration.
    auto [conf2, note2] = diag::calibrate_confidence(*f.db, "CO", "drift", 0.7);
    EXPECT_DOUBLE_EQ(conf2, 0.7);
    EXPECT_FALSE(note2.has_value());
}

TEST(Diagnosis, SymptomFamily) {
    EXPECT_EQ(diag::symptom_family(std::string("drift high_reading high")), "drift");
    EXPECT_EQ(diag::symptom_family(std::string("comm timeout")), "comm");
    EXPECT_EQ(diag::symptom_family(std::nullopt), "other");
}

// -------------------------------------------------------------- suppression --

TEST(Suppression, ShelfSuppressesRule) {
    Fixture f("aims_stage1_supp_shelf.db");
    int64_t dev = insert_device(*f.db, "DEV-L");
    int64_t rule = insert_rule(*f.db, dev, "O2", std::nullopt, 50.0);
    EXPECT_TRUE(f.db->exec_params(
        "INSERT INTO alarm_shelves (rule_id, reason, expires_at, created_by) VALUES (?,?,?,1)",
        {std::to_string(rule), "test", util::format_db(ago_min(-60))}));
    auto reason = supp::check_suppression(*f.db, dev, "O2", rule, util::now_utc());
    ASSERT_TRUE(reason.has_value());
    EXPECT_NE(reason->find("屏蔽中"), std::string::npos);
    // Expired shelf no longer suppresses.
    EXPECT_TRUE(f.db->exec_params(
        "UPDATE alarm_shelves SET expires_at = ? WHERE rule_id = ?",
        {util::format_db(ago_min(5)), std::to_string(rule)}));
    EXPECT_FALSE(supp::check_suppression(*f.db, dev, "O2", rule, util::now_utc()).has_value());
}

TEST(Suppression, WindowMatchesByDeviceAndComponent) {
    Fixture f("aims_stage1_supp_win.db");
    int64_t dev = insert_device(*f.db, "DEV-M");
    EXPECT_TRUE(f.db->exec_params(
        "INSERT INTO maintenance_windows (device_id, component_name, starts_at, ends_at, "
        "reason, kind, suppressed_breaches) VALUES (?,?,?, ?, 'planned', 'maintenance', 0)",
        {std::to_string(dev), "O2", util::format_db(ago_min(60)), util::format_db(ago_min(-60))}));
    EXPECT_TRUE(mwin::active_window(*f.db, dev, "O2", util::now_utc()).has_value());
    EXPECT_FALSE(mwin::active_window(*f.db, dev, "CO", util::now_utc()).has_value());
    EXPECT_FALSE(mwin::active_window(*f.db, dev, "O2", ago_min(120)).has_value());
}

// -------------------------------------------------------------- chain trace --

TEST(ChainTrace, ElevenStagesPresent) {
    Fixture f("aims_stage1_trace.db");
    int64_t dev = insert_device(*f.db, "DEV-N");
    auto device = chain::load_device(*f.db, dev).value();
    auto [alarm, out] = chain::raise_alarm(*f.db, device, "O2", "process", "warning",
                                           "DEV-N O2 读数 60 高于上限");
    (void)out;
    auto chain_json = trace::build_chain(*f.db, alarm);
    ASSERT_TRUE(chain_json.contains("stages"));
    EXPECT_EQ(chain_json["stages"].size(), 11u);
    EXPECT_TRUE(chain_json["stages"]["device"].get<bool>());
    EXPECT_EQ(chain_json["alarm_id"].get<int64_t>(), alarm.id);
    // raise_alarm created a repair work order, so the work_order stage is true.
    EXPECT_TRUE(chain_json["stages"]["work_order"].get<bool>());
    EXPECT_TRUE(chain_json["work_order"].is_object());
}

// --------------------------------------------------------------- comm test --

TEST(CommTest, DefaultPorts) {
    EXPECT_EQ(comm::default_port_for("Modbus TCP"), 502);
    EXPECT_EQ(comm::default_port_for("MQTT"), 1883);
    EXPECT_EQ(comm::default_port_for("OPC UA"), 4840);
    EXPECT_EQ(comm::default_port_for("HTTP"), 80);
    EXPECT_EQ(comm::default_port_for("HTTPS"), 443);
    EXPECT_EQ(comm::default_port_for("something else"), 502);
}

TEST(CommTest, MissingHost) {
    auto out = comm::run_test("", std::nullopt, "Modbus TCP", 3.0);
    EXPECT_FALSE(out.success);
    EXPECT_NE(out.message.find("缺少主机地址"), std::string::npos);
}

TEST(CommTest, RefusedConnectionFails) {
    auto out = comm::run_test("127.0.0.1", 1, "Modbus TCP", 3.0);
    EXPECT_FALSE(out.success);
    EXPECT_NE(out.message.find("通讯失败"), std::string::npos);
}

// ------------------------------------------------------------ tray summary --

TEST(TraySummary, CountsActiveAndCritical) {
    Fixture f("aims_stage1_tray.db");
    int64_t dev = insert_device(*f.db, "DEV-O");
    auto device = chain::load_device(*f.db, dev).value();
    auto [a1, o1] = chain::raise_alarm(*f.db, device, "O2", "process", "critical", "crit");
    (void)o1;
    auto [a2, o2] = chain::raise_alarm(*f.db, device, "CO", "process", "warning", "warn");
    (void)o2;
    auto [a3, o3] = chain::raise_alarm(*f.db, device, "NO", "process", "warning", "old");
    (void)o3;
    EXPECT_TRUE(f.db->exec_params("UPDATE alarms SET status='resolved' WHERE id = ?",
                                  {std::to_string(a3.id)}));
    auto s = tray::alarm_summary(*f.db);
    EXPECT_EQ(s["active"].get<int>(), 2);
    EXPECT_EQ(s["critical"].get<int>(), 1);
    EXPECT_EQ(s["max_id"].get<int64_t>(), a3.id);  // max covers resolved too
    EXPECT_EQ(s["latest"].size(), 2u);
}
