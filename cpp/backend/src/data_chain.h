// Auto-linking pipeline — mirrors app/services/data_chain.py:
//
//   设备 -> TAG -> 通讯 -> 实时数据 -> 数据质量 -> 报警 -> AI诊断 -> 知识库 -> 工单
//
// Every ingest path feeds readings through process_readings so a value
// breaching a configured limit produces an Alarm and, from it, a diagnosis
// and a work order — the same chain a live value would go through.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "alarms_hooks.h"
#include "data_quality.h"
#include "db.h"
#include "diagnosis.h"
#include "util_time.h"

namespace aims::chain {

struct DeviceRow {
    int64_t id = 0;
    std::string device_code;
    std::string status = "offline";
    std::optional<int64_t> model_id;
};

std::optional<DeviceRow> load_device(db::Db &db, int64_t id);

struct TagRow {
    int64_t id = 0;
    int64_t device_id = 0;
    std::string component_name;
    std::string unit = "%";
    bool is_major = true;
    std::optional<double> low_limit;
    std::optional<double> high_limit;
    std::optional<int64_t> gateway_id;
    std::optional<std::string> tag_address;
};

std::optional<TagRow> load_tag(db::Db &db, int64_t device_id, const std::string &component);

struct RuleRow {
    int64_t id = 0;
    std::optional<int64_t> device_id;
    std::optional<std::string> component_name;
    std::string rule_type = "threshold";
    std::optional<double> low_limit;
    std::optional<double> high_limit;
    std::string severity = "warning";
    bool is_enabled = true;
    double deadband = 0;
    int64_t delay_seconds = 0;
    int64_t chatter_window_seconds = 60;
    int64_t chatter_limit = 0;
};

// One reading flowing through the chain. quality starts as the
// client-reported quality and is graded in place by process_readings.
struct Reading {
    util::TimePoint time{};
    std::string component_name;
    double value = 0;
    std::string quality = "good";
    std::optional<int64_t> import_id;
};

struct ChainOutcome {
    std::map<std::string, int> quality;              // six keys, zero-filled
    dq::BatchQualityStats batch_stats;               // batch pre-validation stats (P0)
    std::map<int64_t, int> suppressed_breaches;      // window id -> count
    std::vector<diag::AlarmInfo> alarms;             // process threshold alarms
    std::vector<diag::AlarmInfo> dq_alarms;          // data-quality alarms
    std::vector<nlohmann::json> suppressed;          // suppressed, with reason
    int comm_alarms_resolved = 0;
    std::vector<diag::DiagnosisRow> diagnoses;
    std::vector<hooks::WorkOrderRow> work_orders;
};

// Device -> TAG (create on first sight; fill in missing fields on later ones).
TagRow get_or_create_tag(db::Db &db, const DeviceRow &device, const std::string &component_name,
                         std::optional<int64_t> gateway_id = std::nullopt,
                         const std::optional<std::string> &unit = std::nullopt,
                         const std::optional<double> &low_limit = std::nullopt,
                         const std::optional<double> &high_limit = std::nullopt,
                         const std::optional<std::string> &tag_address = std::nullopt);

// TAG -> 通讯: ensure the (gateway, device) link exists.
void link_gateway(db::Db &db, int64_t device_id, int64_t gateway_id);

bool open_alarm_exists(db::Db &db, int64_t device_id,
                       std::optional<int64_t> rule_id = std::nullopt,
                       const std::optional<std::string> &component_name = std::nullopt,
                       const std::string &alarm_type = "process");

// Alarm -> AI diagnosis -> knowledge -> work order. Diagnosis/work-order
// failures never swallow the alarm itself.
std::pair<std::optional<diag::DiagnosisRow>, std::optional<hooks::WorkOrderRow>>
on_alarm_created(db::Db &db, const diag::AlarmInfo &alarm);

// Main entry: grade -> store (idempotent upsert) -> TAG -> alarms ->
// diagnosis -> work orders. Caller commits.
ChainOutcome process_readings(db::Db &db, const DeviceRow &device, std::vector<Reading> &rows,
                              bool realtime);

// Single-reading compat entry (assumes quality good).
std::vector<diag::AlarmInfo> evaluate_alarm_rules(db::Db &db, const DeviceRow &device,
                                                  const std::string &component_name,
                                                  double value);

// Non-reading alarm entry (e.g. comm-loss scan): same alarm->diagnosis->WO chain.
std::pair<diag::AlarmInfo, ChainOutcome> raise_alarm(
    db::Db &db, const DeviceRow &device, const std::string &component_name,
    const std::string &alarm_type, const std::string &severity, const std::string &message,
    std::optional<double> value = std::nullopt, std::optional<int64_t> rule_id = std::nullopt,
    std::optional<util::TimePoint> triggered_at = std::nullopt);

}  // namespace aims::chain
