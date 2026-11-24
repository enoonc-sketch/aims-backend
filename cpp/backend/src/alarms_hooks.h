// Business hooks around alarms — mirrors app/services/alarms_hooks.py.
// Auto-create work orders for warning/critical alarms; at most one open
// work order per alarm. A diagnosis (when present) rides along with its
// KB excerpts and SOP.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "db.h"
#include "diagnosis.h"

namespace aims::hooks {

struct WorkOrderRow {
    int64_t id = 0;
    std::optional<int64_t> device_id;
    std::optional<int64_t> alarm_id;
    std::string title;
    std::optional<std::string> order_type;
    std::optional<std::string> priority;
    std::string status = "open";
    std::optional<std::string> description;
    std::optional<int64_t> diagnosis_id;
    std::optional<int64_t> sop_id;
};

std::optional<WorkOrderRow> load_work_order(db::Db &db, int64_t id);

// Attach a diagnosis to a work order (diagnosis_id / sop_id / brief text).
void attach_diagnosis_to_work_order(db::Db &db, WorkOrderRow &wo,
                                    const std::optional<diag::AlarmInfo> &alarm,
                                    const diag::DiagnosisRow &diagnosis);

// Create the alarm's work order (or return the existing open one). Returns
// nullopt for info-severity alarms.
std::optional<WorkOrderRow> maybe_create_work_order_for_alarm(
    db::Db &db, const diag::AlarmInfo &alarm,
    const std::optional<diag::DiagnosisRow> &diagnosis = std::nullopt);

// Refresh the alarm's still-open work order with a fresh diagnosis.
std::optional<WorkOrderRow> refresh_open_work_order(db::Db &db, const diag::AlarmInfo &alarm,
                                                    const diag::DiagnosisRow &diagnosis);

}  // namespace aims::hooks
