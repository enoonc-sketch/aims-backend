// Alarm hooks — see alarms_hooks.h.
#include "alarms_hooks.h"

#include "sql_util.h"

namespace aims::hooks {

std::optional<WorkOrderRow> load_work_order(db::Db &db, int64_t id) {
    auto row = db.query_one(
        "SELECT id, device_id, alarm_id, title, order_type, priority, status, description, "
        "diagnosis_id, sop_id FROM work_orders WHERE id = ?",
        {std::to_string(id)});
    if (!row) return std::nullopt;
    WorkOrderRow w;
    w.id = sql::cell_int(*row, 0).value_or(0);
    w.device_id = sql::cell_int(*row, 1);
    w.alarm_id = sql::cell_int(*row, 2);
    w.title = sql::cell_str(*row, 3).value_or("");
    w.order_type = sql::cell_str(*row, 4);
    w.priority = sql::cell_str(*row, 5);
    w.status = sql::cell_str(*row, 6).value_or("open");
    w.description = sql::cell_str(*row, 7);
    w.diagnosis_id = sql::cell_int(*row, 8);
    w.sop_id = sql::cell_int(*row, 9);
    return w;
}

void attach_diagnosis_to_work_order(db::Db &db, WorkOrderRow &wo,
                                    const std::optional<diag::AlarmInfo> &alarm,
                                    const diag::DiagnosisRow &diagnosis) {
    wo.diagnosis_id = diagnosis.id;
    const auto &ev = diagnosis.evidence;
    if (ev.contains("sop") && !ev["sop"].is_null() && ev["sop"].contains("id") &&
        ev["sop"]["id"].is_number()) {
        wo.sop_id = ev["sop"]["id"].get<int64_t>();
    }
    wo.description = diag::work_order_brief(alarm, diagnosis);
    db.exec_params(
        "UPDATE work_orders SET diagnosis_id = ?, sop_id = ?, description = ? WHERE id = ?",
        {std::to_string(diagnosis.id),
         wo.sop_id ? std::to_string(*wo.sop_id) : std::optional<std::string>{},
         wo.description, std::to_string(wo.id)});
}

std::optional<WorkOrderRow> maybe_create_work_order_for_alarm(
    db::Db &db, const diag::AlarmInfo &alarm,
    const std::optional<diag::DiagnosisRow> &diagnosis) {
    std::string severity = sql::lower_ascii(alarm.severity);
    if (severity != "warning" && severity != "critical") return std::nullopt;

    auto existing = db.query_one(
        "SELECT id FROM work_orders WHERE alarm_id = ? AND status IN ('open','in_progress') "
        "ORDER BY id LIMIT 1",
        {std::to_string(alarm.id)});
    if (existing) {
        auto wo = load_work_order(db, sql::cell_int(*existing, 0).value_or(0));
        if (wo && diagnosis && !wo->diagnosis_id)
            attach_diagnosis_to_work_order(db, *wo, alarm, *diagnosis);
        return wo;
    }

    std::string title = alarm.message.empty()
                            ? "Alarm on component " + alarm.component_name.value_or("-")
                            : alarm.message;
    if (sql::char_count(title) > 200) title = sql::truncate_chars(title, 197) + "...";

    std::string order_type = "repair";
    if (alarm.alarm_type == "comm" || alarm.alarm_type == "data_quality")
        order_type = "inspection";
    std::string priority = "medium";
    if (severity == "critical") priority = "urgent";
    else if (severity == "warning") priority = "medium";
    else if (severity == "info") priority = "low";

    db.exec_params(
        "INSERT INTO work_orders (device_id, alarm_id, title, order_type, priority, status) "
        "VALUES (?,?,?,?,?, 'open')",
        {std::to_string(alarm.device_id), std::to_string(alarm.id), title, order_type,
         priority});
    auto wo = load_work_order(db, db.last_insert_rowid());
    if (!wo) return std::nullopt;
    if (diagnosis) attach_diagnosis_to_work_order(db, *wo, alarm, *diagnosis);
    return wo;
}

std::optional<WorkOrderRow> refresh_open_work_order(db::Db &db, const diag::AlarmInfo &alarm,
                                                    const diag::DiagnosisRow &diagnosis) {
    auto row = db.query_one(
        "SELECT id FROM work_orders WHERE alarm_id = ? AND status IN ('open','in_progress') "
        "ORDER BY id DESC LIMIT 1",
        {std::to_string(alarm.id)});
    if (!row) return std::nullopt;
    auto wo = load_work_order(db, sql::cell_int(*row, 0).value_or(0));
    if (wo) attach_diagnosis_to_work_order(db, *wo, alarm, diagnosis);
    return wo;
}

}  // namespace aims::hooks
