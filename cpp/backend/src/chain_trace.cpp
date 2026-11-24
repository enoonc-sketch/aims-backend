// Chain trace — see chain_trace.h.
#include "chain_trace.h"

#include "data_quality.h"
#include "sql_util.h"

namespace aims::trace {
namespace {

std::optional<std::string> iso_utc(const std::optional<std::string> &db_time) {
    if (!db_time) return std::nullopt;
    auto tp = util::parse_datetime(*db_time);
    if (!tp) return std::nullopt;
    return sql::iso_plus00(*tp);
}

nlohmann::json post_repair_check(db::Db &db, const diag::AlarmInfo &alarm,
                                 const nlohmann::json &wo_out) {
    if (!wo_out.contains("closed_at") || !wo_out["closed_at"].is_string() ||
        !alarm.component_name)
        return nullptr;
    std::string closed = wo_out["closed_at"].get<std::string>();
    auto since_tp = sql::parse_iso_wall(closed);
    if (!since_tp) return nullptr;
    std::string since_db = util::format_db(*since_tp);
    auto rows = db.query(
        "SELECT value, quality FROM measurements WHERE device_id = ? AND component_name = ? "
        "AND time > ?",
        {std::to_string(alarm.device_id), *alarm.component_name, since_db});
    int usable = 0, breaches = 0;
    std::optional<int64_t> rule_id = alarm.rule_id;
    std::optional<double> lo, hi;
    if (rule_id) {
        auto rr = db.query_one("SELECT low_limit, high_limit FROM alarm_rules WHERE id = ?",
                               {std::to_string(*rule_id)});
        if (rr) {
            lo = sql::cell_double(*rr, 0);
            hi = sql::cell_double(*rr, 1);
        }
    }
    for (const auto &r : rows) {
        auto q = sql::cell_str(r, 1).value_or("");
        if (dq::excluded_from_alarms(q)) continue;
        ++usable;
        auto v = sql::cell_double(r, 0);
        if (v && ((lo && *v < *lo) || (hi && *v > *hi))) ++breaches;
    }
    std::optional<int64_t> recurred;
    if (rule_id || true) {
        auto row = db.query_one(
            "SELECT id FROM alarms WHERE device_id = ? AND component_name = ? "
            "AND alarm_type = ? AND id != ? AND triggered_at > ? ORDER BY id LIMIT 1",
            {std::to_string(alarm.device_id), *alarm.component_name, alarm.alarm_type,
             std::to_string(alarm.id), since_db});
        if (row) recurred = sql::cell_int(*row, 0);
    }
    std::string verdict = "stable";
    if (usable == 0) verdict = "no_data_yet";
    else if (recurred || breaches > 0) verdict = "recurred";
    return {{"since", sql::iso_plus00(*since_tp)},
            {"readings_after_repair", static_cast<int>(rows.size())},
            {"usable_readings", usable},
            {"breaching_readings", breaches},
            {"recurred_alarm_id", recurred ? nlohmann::json(*recurred) : nlohmann::json(nullptr)},
            {"verdict", verdict}};
}

}  // namespace

nlohmann::json build_chain(db::Db &db, const diag::AlarmInfo &alarm) {
    static const char *kStages[] = {"device", "tag", "communication", "realtime_data",
                                    "data_quality", "alarm", "ai_diagnosis", "knowledge_base",
                                    "work_order", "repair_result", "ai_feedback"};
    nlohmann::json stage = nlohmann::json::object();
    for (const char *s : kStages) stage[s] = false;
    std::vector<std::string> break_points;
    std::string comp = alarm.component_name.value_or("");

    // Device
    nlohmann::json device_out = nullptr;
    auto dev = db.query_one(
        "SELECT id, device_code, name, status, health_score, model_id FROM devices WHERE id = ?",
        {std::to_string(alarm.device_id)});
    if (dev) {
        stage["device"] = true;
        device_out = {{"id", sql::cell_int(*dev, 0).value_or(0)},
                      {"device_code", sql::cell_str(*dev, 1).value_or("")},
                      {"name", sql::cell_str(*dev, 2).value_or("")},
                      {"status", sql::cell_str(*dev, 3).value_or("")},
                      {"health_score", sql::cell_double(*dev, 4).value_or(0)},
                      {"model_id", sql::cell_json_int(*dev, 5)}};
    }

    // TAG
    nlohmann::json tag_out = nullptr;
    std::optional<int64_t> tag_gateway_id;
    std::optional<std::string> tag_address;
    if (!comp.empty()) {
        auto tag = db.query_one(
            "SELECT id, component_name, unit, tag_address, low_limit, high_limit, gateway_id "
            "FROM device_components WHERE device_id = ? AND component_name = ?",
            {std::to_string(alarm.device_id), comp});
        if (tag) {
            stage["tag"] = true;
            tag_out = {{"id", sql::cell_int(*tag, 0).value_or(0)},
                       {"component_name", sql::cell_str(*tag, 1).value_or("")},
                       {"unit", sql::cell_str(*tag, 2).value_or("")},
                       {"tag_address", sql::cell_str(*tag, 3) ? nlohmann::json(*sql::cell_str(*tag, 3)) : nlohmann::json(nullptr)},
                       {"low_limit", sql::cell_json_number(*tag, 4)},
                       {"high_limit", sql::cell_json_number(*tag, 5)},
                       {"gateway_id", sql::cell_json_int(*tag, 6)}};
            tag_gateway_id = sql::cell_int(*tag, 6);
            tag_address = sql::cell_str(*tag, 3);
        }
    }
    if (tag_out.is_null()) break_points.push_back("该组分没有对应的 TAG(设备→TAG 断开)");

    // Communication
    nlohmann::json comm_out = nullptr;
    bool has_gateway = false;
    if (tag_gateway_id) {
        auto gw = db.query_one(
            "SELECT id, gateway_code, status, protocol, last_heartbeat FROM gateways WHERE id = ?",
            {std::to_string(*tag_gateway_id)});
        if (gw) {
            has_gateway = true;
            stage["communication"] = true;
            comm_out = {{"gateway_id", sql::cell_int(*gw, 0).value_or(0)},
                        {"gateway_code", sql::cell_str(*gw, 1).value_or("")},
                        {"status", sql::cell_str(*gw, 2).value_or("")},
                        {"protocol", sql::cell_str(*gw, 3) ? nlohmann::json(*sql::cell_str(*gw, 3)) : nlohmann::json(nullptr)},
                        {"last_heartbeat", iso_utc(sql::cell_str(*gw, 4)) ? nlohmann::json(*iso_utc(sql::cell_str(*gw, 4))) : nlohmann::json(nullptr)}};
        }
    }
    if (!tag_out.is_null() && !has_gateway)
        break_points.push_back("TAG 没有绑定网关(TAG→通讯 断开): 无法追溯这条数据是怎么采集上来的");
    else if (has_gateway && (!tag_address || tag_address->empty()))
        break_points.push_back("TAG 已绑定网关但没有 tag_address: 网关推送无法映射到这个 TAG");

    // Realtime data + data quality
    nlohmann::json latest = nlohmann::json::array();
    nlohmann::json quality_24h = {{"good", 0}, {"uncertain", 0}, {"bad", 0}};
    if (!comp.empty()) {
        for (const auto &r : db.query(
                 "SELECT time, value, quality, import_id FROM measurements "
                 "WHERE device_id = ? AND component_name = ? ORDER BY time DESC LIMIT 10",
                 {std::to_string(alarm.device_id), comp})) {
            latest.push_back({{"time", iso_utc(sql::cell_str(r, 0)) ? nlohmann::json(*iso_utc(sql::cell_str(r, 0))) : nlohmann::json(nullptr)},
                              {"value", sql::cell_json_number(r, 1)},
                              {"quality", sql::cell_str(r, 2).value_or("")},
                              {"import_id", sql::cell_json_int(r, 3)}});
        }
        std::string end_db = alarm.triggered_at.value_or("");
        if (end_db.empty()) end_db = util::format_db(util::now_utc());
        for (const auto &r : db.query(
                 "SELECT quality, COUNT(*) FROM measurements WHERE device_id = ? "
                 "AND component_name = ? AND time <= ? GROUP BY quality",
                 {std::to_string(alarm.device_id), comp, end_db})) {
            auto q = sql::cell_str(r, 0).value_or("");
            auto n = sql::cell_int(r, 1).value_or(0);
            quality_24h[q] = n;
        }
    }
    stage["realtime_data"] = !latest.empty();
    stage["data_quality"] = !latest.empty();
    if (latest.empty()) break_points.push_back("该点位在库里没有任何实时数据");
    if (quality_24h.contains("bad") && quality_24h["bad"].is_number() &&
        quality_24h["bad"].get<int>() > 0)
        break_points.push_back("该点位存在 " + std::to_string(quality_24h["bad"].get<int>()) +
                               " 条 bad 质量读数(已被排除在报警与诊断证据之外)");
    if (quality_24h.contains("maintenance") && quality_24h["maintenance"].is_number() &&
        quality_24h["maintenance"].get<int>() > 0)
        break_points.push_back("该点位有 " + std::to_string(quality_24h["maintenance"].get<int>()) +
                               " 条读数处于维护/标定窗口内(已被排除在报警与诊断证据之外)");

    // Alarm
    stage["alarm"] = true;
    nlohmann::json alarm_out = {
        {"id", alarm.id},
        {"alarm_type", alarm.alarm_type},
        {"severity", alarm.severity},
        {"status", "active"},  // replaced below from the DB row
        {"message", alarm.message},
        {"value", alarm.value ? nlohmann::json(*alarm.value) : nlohmann::json(nullptr)},
        {"rule_id", alarm.rule_id ? nlohmann::json(*alarm.rule_id) : nlohmann::json(nullptr)},
        {"triggered_at", iso_utc(alarm.triggered_at) ? nlohmann::json(*iso_utc(alarm.triggered_at)) : nlohmann::json(nullptr)},
        {"resolved_at", nullptr},
    };
    {
        auto full = db.query_one(
            "SELECT status, resolved_at FROM alarms WHERE id = ?",
            {std::to_string(alarm.id)});
        if (full) {
            alarm_out["status"] = sql::cell_str(*full, 0).value_or("");
            auto ra = iso_utc(sql::cell_str(*full, 1));
            alarm_out["resolved_at"] = ra ? nlohmann::json(*ra) : nlohmann::json(nullptr);
        }
    }

    // AI diagnosis + knowledge base
    nlohmann::json diag_out = nullptr;
    nlohmann::json kb_out = {{"references", nlohmann::json::array()}, {"sop", nullptr}};
    std::optional<diag::DiagnosisRow> diag;
    {
        auto row = db.query_one(
            "SELECT id FROM ai_diagnoses WHERE alarm_id = ? ORDER BY id DESC LIMIT 1",
            {std::to_string(alarm.id)});
        if (row) diag = diag::load_diagnosis(db, sql::cell_int(*row, 0).value_or(0));
    }
    stage["ai_diagnosis"] = diag.has_value();
    if (diag) {
        const auto &ev = diag->evidence;
        nlohmann::json ev_pick = nlohmann::json::object();
        for (const char *k : {"points", "bad_excluded", "window_hours", "anomaly",
                              "feedback_note", "rule_id"}) {
            ev_pick[k] = ev.contains(k) ? ev[k] : nlohmann::ordered_json(nullptr);
        }
        diag_out = {{"id", diag->id},
                    {"source", diag->source ? nlohmann::json(*diag->source) : nlohmann::json(nullptr)},
                    {"symptom", diag->symptom ? nlohmann::json(*diag->symptom) : nlohmann::json(nullptr)},
                    {"diagnosis", diag->diagnosis ? nlohmann::json(*diag->diagnosis) : nlohmann::json(nullptr)},
                    {"confidence", diag->confidence ? nlohmann::json(*diag->confidence) : nlohmann::json(nullptr)},
                    {"recommendation", diag->recommendation ? nlohmann::json(*diag->recommendation) : nlohmann::json(nullptr)},
                    {"created_at", iso_utc(diag->created_at) ? nlohmann::json(*iso_utc(diag->created_at)) : nlohmann::json(nullptr)},
                    {"evidence", ev_pick}};
        nlohmann::json refs = nlohmann::json::array();
        if (ev.contains("knowledge") && ev["knowledge"].is_array()) refs = ev["knowledge"];
        kb_out["references"] = refs;
        kb_out["sop"] = ev.contains("sop") ? ev["sop"] : nlohmann::ordered_json(nullptr);
    } else {
        break_points.push_back("这条报警没有 AI 诊断(报警→AI诊断 断开); 可调 POST /alarms/{id}/diagnose");
    }
    stage["knowledge_base"] = (!kb_out["references"].empty() || !kb_out["sop"].is_null());
    if (diag && !stage["knowledge_base"].get<bool>())
        break_points.push_back("诊断没有命中任何知识库内容或 SOP(AI诊断→知识库 没有产出): 知识库缺这一类故障的资料");

    // Work order
    nlohmann::json wo_out = nullptr;
    nlohmann::json repair_out = {{"records", nlohmann::json::array()},
                                 {"post_repair_check", nullptr}};
    nlohmann::json fb_out = nullptr;
    std::optional<int64_t> wo_id;
    {
        auto row = db.query_one(
            "SELECT id FROM work_orders WHERE alarm_id = ? ORDER BY id DESC LIMIT 1",
            {std::to_string(alarm.id)});
        if (row) wo_id = sql::cell_int(*row, 0);
    }
    if (!wo_id) {
        std::string sev = sql::lower_ascii(alarm.severity);
        if (sev == "warning" || sev == "critical")
            break_points.push_back("warning/critical 报警没有工单(报警→工单 断开)");
    } else {
        auto wo = db.query_one(
            "SELECT id, status, priority, order_type, title, diagnosis_id, sop_id, "
            "description, closed_at FROM work_orders WHERE id = ?",
            {std::to_string(*wo_id)});
        if (wo) {
            stage["work_order"] = true;
            std::string wo_status = sql::cell_str(*wo, 1).value_or("");
            wo_out = {{"id", sql::cell_int(*wo, 0).value_or(0)},
                      {"status", wo_status},
                      {"priority", sql::cell_str(*wo, 2) ? nlohmann::json(*sql::cell_str(*wo, 2)) : nlohmann::json(nullptr)},
                      {"order_type", sql::cell_str(*wo, 3) ? nlohmann::json(*sql::cell_str(*wo, 3)) : nlohmann::json(nullptr)},
                      {"title", sql::cell_str(*wo, 4).value_or("")},
                      {"diagnosis_id", sql::cell_json_int(*wo, 5)},
                      {"sop_id", sql::cell_json_int(*wo, 6)},
                      {"has_ai_brief", [&] {
                           auto d = sql::cell_str(*wo, 7);
                           return d.has_value() && !d->empty();
                       }()},
                      {"closed_at", iso_utc(sql::cell_str(*wo, 8)) ? nlohmann::json(*iso_utc(sql::cell_str(*wo, 8))) : nlohmann::json(nullptr)}};
            if (diag && !sql::cell_int(*wo, 5))
                break_points.push_back("工单没有携带 AI 诊断(诊断→工单 断开)");
            nlohmann::json records = nlohmann::json::array();
            bool any_outcome = false;
            for (const auto &r : db.query(
                     "SELECT id, outcome, action_taken, root_cause, parts_used, cost, "
                     "performed_at FROM maintenance_records WHERE work_order_id = ? ORDER BY id",
                     {std::to_string(*wo_id)})) {
                if (sql::cell_str(r, 1)) any_outcome = true;
                records.push_back(
                    {{"id", sql::cell_int(r, 0).value_or(0)},
                     {"outcome", sql::cell_str(r, 1) ? nlohmann::json(*sql::cell_str(r, 1)) : nlohmann::json(nullptr)},
                     {"action_taken", sql::cell_str(r, 2) ? nlohmann::json(*sql::cell_str(r, 2)) : nlohmann::json(nullptr)},
                     {"root_cause", sql::cell_str(r, 3) ? nlohmann::json(*sql::cell_str(r, 3)) : nlohmann::json(nullptr)},
                     {"parts_used", sql::cell_str(r, 4) ? nlohmann::json(*sql::cell_str(r, 4)) : nlohmann::json(nullptr)},
                     {"cost", sql::cell_json_number(r, 5)},
                     {"performed_at", iso_utc(sql::cell_str(r, 6)) ? nlohmann::json(*iso_utc(sql::cell_str(r, 6))) : nlohmann::json(nullptr)}});
            }
            repair_out["records"] = records;
            stage["repair_result"] = any_outcome;
            if ((wo_status == "done" || wo_status == "closed") && !any_outcome)
                break_points.push_back("工单已关闭但没有维修结果(工单→维修结果 断开): 是用 close 直接关掉的");
            if (wo_status == "open" || wo_status == "in_progress")
                break_points.push_back("工单尚未完成");
            repair_out["post_repair_check"] = post_repair_check(db, alarm, wo_out);

            if (diag) {
                auto fb = db.query_one(
                    "SELECT id, verdict, outcome, actual_root_cause, knowledge_document_id, "
                    "rated_at FROM ai_diagnosis_feedback WHERE diagnosis_id = ? "
                    "AND work_order_id = ? LIMIT 1",
                    {std::to_string(diag->id), std::to_string(*wo_id)});
                if (fb) {
                    std::string verdict = sql::cell_str(*fb, 1).value_or("");
                    fb_out = {{"id", sql::cell_int(*fb, 0).value_or(0)},
                              {"verdict", verdict},
                              {"outcome", sql::cell_str(*fb, 2) ? nlohmann::json(*sql::cell_str(*fb, 2)) : nlohmann::json(nullptr)},
                              {"actual_root_cause", sql::cell_str(*fb, 3) ? nlohmann::json(*sql::cell_str(*fb, 3)) : nlohmann::json(nullptr)},
                              {"knowledge_document_id", sql::cell_json_int(*fb, 4)},
                              {"rated_at", iso_utc(sql::cell_str(*fb, 5)) ? nlohmann::json(*iso_utc(sql::cell_str(*fb, 5))) : nlohmann::json(nullptr)}};
                    stage["ai_feedback"] = verdict != "unrated";
                    if (verdict == "unrated")
                        break_points.push_back("维修结果已记录但还没评价 AI 诊断对不对(维修结果→AI反馈 未完成)");
                } else if (any_outcome) {
                    break_points.push_back("有维修结果但没有 AI 反馈记录");
                }
            }
        }
    }

    bool closed_loop = true;
    for (const char *s : kStages)
        if (!stage[s].get<bool>()) closed_loop = false;

    return {{"alarm_id", alarm.id},
            {"stages", stage},
            {"closed_loop", closed_loop},
            {"break_points", break_points},
            {"device", device_out},
            {"tag", tag_out},
            {"communication", comm_out},
            {"realtime_data", {{"latest", latest}}},
            {"data_quality", quality_24h},
            {"alarm", alarm_out},
            {"ai_diagnosis", diag_out},
            {"knowledge_base", kb_out},
            {"work_order", wo_out},
            {"repair_result", repair_out},
            {"ai_feedback", fb_out}};
}

}  // namespace aims::trace
