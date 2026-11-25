// AI diagnosis — see diagnosis.h.
#include "diagnosis.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numeric>

#include "anomaly.h"
#include "data_quality.h"
#include "diagnosis_rules.h" // generated: kDiagnosisRulesJson
#include "logger.h"
#include "rag.h"
#include "sql_util.h"
#include "studio_data.h"

namespace aims::diag {

namespace {
std::string g_anomaly_models_dir;
}  // namespace

void set_anomaly_models_dir(const std::string &dir) { g_anomaly_models_dir = dir; }
namespace {

const nlohmann::json &pack() {
static nlohmann::json p;
static bool loaded = false;
if (!loaded) {
try {
p = nlohmann::json::parse(kDiagnosisRulesJson);
} catch (const std::exception &e) {
aims::log::error("diagnosis", std::string("rule pack parse failed: ") + e.what());
p = nlohmann::json::object();
}
loaded = true;
}
return p;
}

std::string lower_str(std::string s) { return sql::lower_ascii(std::move(s));}

bool contains_ci(const std::string &hay, const std::string &needle) {
std::string h = lower_str(hay), n = lower_str(needle);
return h.find(n)!= std::string::npos;
}

// Python "{:.0%}" — percent rounded to an integer (round-half-even).
std::string pct0(double v) {
long long n = static_cast<long long>(std::nearbyint(v * 100.0));
return std::to_string(n) + "%";
}

double fmean(const std::vector<double> &v) {
if (v.empty()) return 0;
return std::accumulate(v.begin(), v.end(), 0.0) / static_cast<double>(v.size());
}
double pstdev(const std::vector<double> &v) {
if (v.size() < 2) return 0;
double m = fmean(v);
double acc = 0;
for (double x: v) acc += (x - m) * (x - m);
return std::sqrt(acc / static_cast<double>(v.size()));
}
double round_n(double v, int n) {
double p = std::pow(10.0, n);
return std::nearbyint(v * p) / p;
}

struct Builtin {
const char *rule_id;
double confidence;
const char *diagnosis;
const char *recommendation;
};
const Builtin kBuiltinComm = {
"builtin_comm_loss", 0.7,
"该点位长时间没有新数据: 采集通讯链路中断的可能性最大（网关掉电/断网、协议转换或采集程序停止、"
"tag 地址或从站号被改动），也可能是分析仪本身停止输出。",
"1) 在通讯管理里对该网关/设备做连接测试，区分「网络不通」与「协议无响应」。"
"2) 现场检查网关供电、网线与交换机端口。3) 核对 TAG 的 tag_address 与设备侧寄存器/节点是否一致。"
"4) 若通讯正常但仍无数据，检查分析仪是否处于停机/校准/报警锁定状态。",
};
const Builtin kBuiltinQuality = {
"builtin_bad_quality", 0.65,
"该点位连续收到质量为 bad 的读数: 设备/网关自己判定数据不可信（传感器故障、信号线路或采集配置异常），"
"在恢复前这些读数不参与工艺报警与诊断。",
"1) 在设备本体查看该通道的故障/质量标志。2) 检查传感器与信号线路。"
"3) 核对采集配置（量程、缩放系数、地址）。4) 修复后观察质量是否恢复为 good。",
};

} // namespace

std::optional<DiagnosisRow> load_diagnosis(db::Db &db, int64_t id) {
auto row = db.query_one(
"SELECT id, device_id, alarm_id, component_name, symptom, diagnosis, confidence, "
"recommendation, source, evidence, model_version, rule_pack_version, confirm_status, "
"confirmed_by, confirmed_cause, repair_verification_result, created_at "
"FROM ai_diagnoses WHERE id =?",
{std::to_string(id)});
if (!row) return std::nullopt;
DiagnosisRow d;
d.id = sql::cell_int(*row, 0).value_or(0);
d.device_id = sql::cell_int(*row, 1).value_or(0);
d.alarm_id = sql::cell_int(*row, 2);
d.component_name = sql::cell_str(*row, 3);
d.symptom = sql::cell_str(*row, 4);
d.diagnosis = sql::cell_str(*row, 5);
d.confidence = sql::cell_double(*row, 6);
d.recommendation = sql::cell_str(*row, 7);
d.source = sql::cell_str(*row, 8);
auto ev = sql::cell_str(*row, 9);
if (ev) {
try {
d.evidence = nlohmann::ordered_json::parse(*ev);
} catch (...) {
d.evidence = nlohmann::ordered_json::object();
}
}
d.model_version = sql::cell_str(*row, 10);
d.rule_pack_version = sql::cell_str(*row, 11);
d.confirm_status = sql::cell_str(*row, 12);
d.confirmed_by = sql::cell_str(*row, 13);
d.confirmed_cause = sql::cell_str(*row, 14);
d.repair_verification_result = sql::cell_str(*row, 15);
d.created_at = sql::cell_str(*row, 16);
return d;
}

std::optional<DeviceInfo> load_device(db::Db &db, int64_t id) {
auto row = db.query_one("SELECT id, model_id FROM devices WHERE id =?",
{std::to_string(id)});
if (!row) return std::nullopt;
DeviceInfo d;
d.id = sql::cell_int(*row, 0).value_or(0);
d.model_id = sql::cell_int(*row, 1);
return d;
}

std::optional<AlarmInfo> load_alarm(db::Db &db, int64_t id) {
auto row = db.query_one(
"SELECT id, device_id, rule_id, component_name, alarm_type, severity, message, value, "
"triggered_at FROM alarms WHERE id =?",
{std::to_string(id)});
if (!row) return std::nullopt;
AlarmInfo a;
a.id = sql::cell_int(*row, 0).value_or(0);
a.device_id = sql::cell_int(*row, 1).value_or(0);
a.rule_id = sql::cell_int(*row, 2);
a.component_name = sql::cell_str(*row, 3);
a.alarm_type = sql::cell_str(*row, 4).value_or("process");
a.severity = sql::cell_str(*row, 5).value_or("warning");
a.message = sql::cell_str(*row, 6).value_or("");
a.value = sql::cell_double(*row, 7);
a.triggered_at = sql::cell_str(*row, 8);
return a;
}

// ---------------------------------------------------------------- symptom --
std::pair<std::optional<std::string>, nlohmann::json> detect_symptom(
const std::vector<double> &values) {
size_t n = values.size();
nlohmann::json info;
if (n < 6) {
info = {{"reason", "not_enough_points"}, {"n_points", n}};
return {std::nullopt, info};
}
double mean = fmean(values);
double scale = std::fabs(mean) + 1e-9;
// Least-squares line against index 0..n-1.
double xbar = (static_cast<double>(n) - 1) / 2.0;
double num = 0, den = 0;
for (size_t i = 0; i < n; ++i) {
double x = static_cast<double>(i);
num += (x - xbar) * (values[i] - mean);
den += (x - xbar) * (x - xbar);
}
double slope = den? num / den: 0.0;
double intercept = mean - slope * xbar;
std::vector<double> residuals;
residuals.reserve(n);
for (size_t i = 0; i < n; ++i)
residuals.push_back(values[i] - (intercept + slope * static_cast<double>(i)));
double resid_stdev = pstdev(residuals);
double rel_noise = resid_stdev / scale;
double rel_shift = slope * (static_cast<double>(n) - 1) / scale;
info = {{"n_points", n},
{"mean", round_n(mean, 6)},
{"resid_stdev", round_n(resid_stdev, 6)},
{"rel_shift", round_n(rel_shift, 4)},
{"rel_noise", round_n(rel_noise, 4)}};
if (rel_noise > 0.12) return {"noise unstable spike", info};
if (rel_shift > 0.06) return {"drift high_reading high", info};
if (rel_shift < -0.06) return {"drift low_reading low", info};
return {std::nullopt, info};
}

// -------------------------------------------------------------- rule pack --
MatchedRule match_diagnosis(const std::string &symptom, const std::string &component_name) {
const nlohmann::json &p = pack();
std::string symptom_l = lower_str(symptom);
std::string comp_l = lower_str(component_name);
const nlohmann::json *best = nullptr;
int best_score = -1;
if (p.contains("rules") && p["rules"].is_array()) {
for (const auto &rule: p["rules"]) {
int score = 0;
if (rule.contains("symptoms") && rule["symptoms"].is_array()) {
for (const auto &s: rule["symptoms"]) {
if (!s.is_string()) continue;
std::string sl = lower_str(s.get<std::string>());
if (symptom_l.find(sl)!= std::string::npos ||
sl.find(symptom_l)!= std::string::npos)
score += 2;
}
}
std::vector<std::string> comps;
if (rule.contains("components") && rule["components"].is_array()) {
for (const auto &c: rule["components"])
if (c.is_string()) comps.push_back(c.get<std::string>());
}
if (comps.empty()) comps.push_back("*");
bool star = std::find(comps.begin(), comps.end(), "*")!= comps.end();
if (star) {
score += 1;
} else {
for (const auto &c: comps) {
std::string cl = lower_str(c);
if (comp_l.find(cl)!= std::string::npos ||
cl.find(comp_l)!= std::string::npos)
score += 3;
}
}
if (score > best_score) {
best_score = score;
best = &rule;
}
}
}
std::string core = "diagnosis_rules";
if (p.contains("name") && p["name"].is_string()) core = p["name"].get<std::string>();
if (best == nullptr || best_score <= 0) {
nlohmann::json def = p.contains("default")? p["default"]: nlohmann::json::object();
MatchedRule out;
out.diagnosis = (def.contains("diagnosis") && def["diagnosis"].is_string())
? def["diagnosis"].get<std::string>()
: "No matching rule in AI core pack.";
out.confidence = 0.4;
if (def.contains("confidence") && def["confidence"].is_number())
out.confidence = def["confidence"].get<double>();
out.recommendation = (def.contains("recommendation") && def["recommendation"].is_string())
? def["recommendation"].get<std::string>()
: "";
out.rule_id = nullptr;
out.severity = std::nullopt;
return out;
}
MatchedRule out;
out.diagnosis = (best->contains("diagnosis") && (*best)["diagnosis"].is_string())
? (*best)["diagnosis"].get<std::string>()
: "";
if (best->contains("severity") && (*best)["severity"].is_string()) {
out.severity = (*best)["severity"].get<std::string>();
if (*out.severity == "high") out.diagnosis = "[HIGH SEVERITY] " + out.diagnosis;
}
out.confidence = 0.7;
if (best->contains("confidence") && (*best)["confidence"].is_number())
out.confidence = (*best)["confidence"].get<double>();
out.recommendation = (best->contains("recommendation") && (*best)["recommendation"].is_string())
? (*best)["recommendation"].get<std::string>()
: "";
out.rule_id = best->contains("id")? (*best)["id"]: nlohmann::json(nullptr);
return out;
}

std::string rule_pack_version() {
const nlohmann::json &p = pack();
if (p.contains("version") && p["version"].is_string()) {
std::string v = sql::trim_ascii(p["version"].get<std::string>());
if (!v.empty()) return v;
}
return "unknown";
}

// ------------------------------------------------------- feedback calibration --
std::string symptom_family(const std::optional<std::string> &symptom) {
std::string s = lower_str(symptom.value_or(""));
static const char *keys[] = {"comm", "quality", "drift", "noise", "spike",
"response", "flame", "sum", "pressure"};
for (const char *key: keys) {
if (s.find(key)!= std::string::npos)
return std::string(key) == "spike"? "noise": key;
}
if (s.find("high")!= std::string::npos || s.find("low")!= std::string::npos)
return "level";
return "other";
}

std::pair<double, std::optional<std::string>> calibrate_confidence(
db::Db &db, const std::string &component_name, const std::string &family, double base) {
auto rows = db.query(
"SELECT f.verdict, d.symptom FROM ai_diagnosis_feedback f "
"JOIN ai_diagnoses d ON d.id = f.diagnosis_id "
"WHERE d.component_name =? ORDER BY f.id DESC LIMIT 500",
{component_name});
int total = 0, rated = 0, correct = 0, partial = 0;
for (const auto &r: rows) {
auto verdict = sql::cell_str(r, 0);
auto sym = sql::cell_str(r, 1);
if (!verdict) continue;
if (symptom_family(sym)!= family) continue;
++total;
if (*verdict == "correct" || *verdict == "partially_correct" || *verdict == "incorrect") {
++rated;
if (*verdict == "correct") ++correct;
if (*verdict == "partially_correct") ++partial;
}
}
if (total == 0) return {base, std::nullopt};
if (rated < 3) {
return {base, "该组分同类诊断已有 " + std::to_string(total) + " 次复盘、其中 " +
std::to_string(rated) + " 次已评价，样本不足 3 次，置信度未校准"};
}
double accuracy = std::nearbyint((correct + 0.5 * partial) / rated * 10000.0) / 10000.0;
double conf = std::max(0.1, std::min(0.97, 0.5 * base + 0.5 * accuracy));
std::string note = "按 " + std::to_string(rated) + " 次已评价的维修复盘校准: 历史同类诊断准确率 " +
pct0(accuracy) + "，置信度 " + pct0(base) + " → " + pct0(conf);
return {conf, note};
}

// ---------------------------------------------------------------- evidence --
std::string current_model_version(db::Db &db) {
auto v = db.query_scalar(
"SELECT version FROM ai_model_versions ORDER BY id DESC LIMIT 1");
if (!v) return "unknown";
std::string s = sql::trim_ascii(*v);
return s.empty()? "unknown": s;
}

std::tuple<std::vector<double>, int, int> gather_evidence(
db::Db &db, int64_t device_id, const std::string &component_name,
std::optional<util::TimePoint> as_of, int hours) {
util::TimePoint end = as_of.value_or(util::now_utc());
util::TimePoint start = util::add_seconds(end, -hours * 3600);
std::string sstart = util::format_db(start), send = util::format_db(end);
std::vector<double> values;
for (const auto &r: db.query(
"SELECT value FROM measurements WHERE device_id =? AND component_name =? "
"AND time >=? AND time <=? "
"AND quality NOT IN ('bad','calibrating','maintenance','comm_lost') "
"ORDER BY time ASC",
{std::to_string(device_id), component_name, sstart, send})) {
auto v = sql::cell_double(r, 0);
if (v) values.push_back(*v);
}
auto bad = db.query_scalar(
"SELECT COUNT(*) FROM measurements WHERE device_id =? AND component_name =? "
"AND time >=? AND time <=? AND quality = 'bad'",
{std::to_string(device_id), component_name, sstart, send});
auto qex = db.query_scalar(
"SELECT COUNT(*) FROM measurements WHERE device_id =? AND component_name =? "
"AND time >=? AND time <=? AND quality IN ('calibrating','maintenance','comm_lost')",
{std::to_string(device_id), component_name, sstart, send});
return {values, bad? std::stoi(*bad): 0, qex? std::stoi(*qex): 0};
}

nlohmann::json pick_sop(db::Db &db, std::optional<int64_t> device_model_id,
const std::string &family) {
if (!device_model_id) return nullptr;
std::string wanted = "Maintenance";
if (family == "drift" || family == "sum") wanted = "Calibration";
std::vector<std::string> types{wanted};
if (wanted!= "Maintenance") types.push_back("Maintenance");
for (const auto &t: types) {
auto row = db.query_one(
"SELECT id, title, sop_type, version FROM maintenance_sop "
"WHERE device_model_id =? AND sop_type =? "
"AND (version IS NULL OR version!= 'AI-draft') ORDER BY id LIMIT 1",
{std::to_string(*device_model_id), t});
if (!row) continue;
nlohmann::json out;
out["id"] = sql::cell_int(*row, 0).value_or(0);
out["title"] = sql::cell_str(*row, 1).value_or("");
out["sop_type"] = sql::cell_str(*row, 2).value_or("");
auto ver = sql::cell_str(*row, 3);
out["version"] = ver? nlohmann::json(*ver): nlohmann::json(nullptr);
return out;
}
return nullptr;
}

// ------------------------------------------------------------------- draft --
Draft build_draft(db::Db &db, const DeviceInfo &device, const std::string &component_name,
                  const std::optional<std::string> &symptom,
                  const std::optional<AlarmInfo> &alarm,
                  const std::optional<nlohmann::json> &kb_hits_override) {
Draft d;
d.device_id = device.id;
d.component_name = component_name;
std::string alarm_type = alarm? alarm->alarm_type: "process";
std::optional<util::TimePoint> as_of;
if (alarm && alarm->triggered_at) as_of = util::parse_datetime(*alarm->triggered_at);
auto [recent, bad_excluded, quality_excluded] =
gather_evidence(db, device.id, component_name, as_of);

std::string symptom_text = symptom? sql::trim_ascii(*symptom): "";
bool auto_detected = false;
const Builtin *builtin = nullptr;
if (alarm_type == "comm") builtin = &kBuiltinComm;
else if (alarm_type == "data_quality") builtin = &kBuiltinQuality;

MatchedRule matched;
if (builtin) {
if (symptom_text.empty())
symptom_text = alarm_type == "comm"? "comm loss": "data quality bad";
matched.diagnosis = builtin->diagnosis;
matched.confidence = builtin->confidence;
matched.recommendation = builtin->recommendation;
matched.rule_id = builtin->rule_id;
matched.severity = std::nullopt;
} else {
if (symptom_text.empty()) {
auto [detected, info] = detect_symptom(recent);
std::string direction;
if (alarm && alarm->rule_id && alarm->value) {
auto rr = db.query_one(
"SELECT low_limit, high_limit FROM alarm_rules WHERE id =?",
{std::to_string(*alarm->rule_id)});
if (rr) {
auto lo = sql::cell_double(*rr, 0), hi = sql::cell_double(*rr, 1);
if (lo && *alarm->value < *lo) direction = "low_reading low";
else if (hi && *alarm->value > *hi) direction = "high_reading high";
}
}
std::string merged_src = (detected? *detected: "") + " " + direction;
std::vector<std::string> tokens;
{
std::string cur;
for (char c: merged_src) {
if (c == ' ' || c == '\t' || c == '\n') {
if (!cur.empty()) {
if (std::find(tokens.begin(), tokens.end(), cur) == tokens.end())
tokens.push_back(cur);
cur.clear();
}
} else {
cur += c;
}
}
if (!cur.empty() &&
std::find(tokens.begin(), tokens.end(), cur) == tokens.end())
tokens.push_back(cur);
}
std::string merged;
for (size_t i = 0; i < tokens.size(); ++i) {
if (i) merged += " ";
merged += tokens[i];
}
symptom_text = merged.empty()? "unknown": merged;
auto_detected =!merged.empty();
}
matched = match_diagnosis(symptom_text, component_name);
}

std::string family = symptom_family(symptom_text);
double confidence = matched.confidence;
std::string diagnosis = matched.diagnosis;
std::string recommendation = matched.recommendation;
if (auto_detected)
diagnosis = "[Symptom auto-detected as '" + symptom_text + "' from recent data] " + diagnosis;

auto [cal_conf, feedback_note] = calibrate_confidence(db, component_name, family, confidence);
confidence = cal_conf;

// Anomaly model cross-check (diagnosis_flow.build_draft): only for
// reading-type diagnoses (no builtin), only when a trained ONNX model
// exists for this device+component. Without a model file this is skipped,
// exactly as Python's anomaly.score returns None.
nlohmann::json anomaly_info = nullptr;
if (!builtin && !recent.empty() && !g_anomaly_models_dir.empty()) {
    auto res = anom::score_model(g_anomaly_models_dir, device.id, component_name,
                                 recent);
    if (res) {
        anomaly_info = {{"is_anomaly", res->is_anomaly},
                        {"anomaly_ratio", res->anomaly_ratio}};
        if (res->is_anomaly) {
            confidence = std::min(0.97, confidence + 0.15);
            diagnosis += " (Confirmed by trained anomaly model: " +
                         tsprof::py_fixed_0(res->anomaly_ratio * 100) +
                         "% of recent readings are statistically unusual for this "
                         "component.)";
        } else {
            confidence = std::max(0.15, confidence - 0.1);
            diagnosis += " (Note: trained anomaly model finds recent readings "
                         "statistically normal for this component.)";
        }
    }
}

// Knowledge lookup (diagnosis_flow.kb_lookup, stage C): search_hybrid with
// the alarm-type-dependent query, limit 3 (KB_LIMIT). Never throws — a
// broken index must not sink the diagnosis.
nlohmann::json kb_hits = nlohmann::json::array();
std::optional<std::string> rag_trace_id;
if (kb_hits_override) {
    kb_hits = *kb_hits_override;
} else {
{
    std::string q = alarm_type == "comm"
                        ? component_name + " 通讯 网关 " + symptom_text
                        : alarm_type == "data_quality"
                              ? component_name + " 数据质量 传感器 " + symptom_text
                              : component_name + " " + symptom_text + " analyzer";
    try {
        auto [hits, trace_id] = rag::search_hybrid(db, q, 3, std::nullopt, rag::Filters{},
                                                    std::nullopt, device.id, true);
        rag_trace_id = trace_id;
        for (const auto &[chunk, title, score] : hits) {
            if (!(score > 0)) continue;
            nlohmann::json h;
            h["document_id"] = chunk.document_id;
            h["document_title"] = title;
            h["chunk_id"] = chunk.id;
            h["score"] = tsprof::py_round(score, 4);
            h["excerpt"] = studio::excerpt(chunk.content);
            h["rag_trace_id"] = trace_id;
            kb_hits.push_back(h);
        }
    } catch (const std::exception &e) {
        log::error("diagnosis", std::string("knowledge lookup failed: ") + e.what());
    }
}
}

std::string model_version = current_model_version(db);
std::string rule_version = rule_pack_version();

d.symptom = symptom_text;
d.symptom_auto_detected = auto_detected;
d.diagnosis = diagnosis;
d.confidence = confidence;
d.recommendation = recommendation;
d.model_version = model_version;
d.rule_pack_version = rule_version;

nlohmann::ordered_json ev;
ev["alarm_type"] = alarm_type;
ev["rule_id"] = matched.rule_id;
ev["model_version"] = model_version;
ev["rule_pack_version"] = rule_version;
ev["window_hours"] = 24;
ev["points"] = static_cast<int>(recent.size());
ev["bad_excluded"] = bad_excluded;
ev["quality_excluded"] = quality_excluded;
ev["as_of"] = as_of? nlohmann::ordered_json(sql::iso_plus00(*as_of))
: nlohmann::ordered_json(nullptr);
ev["anomaly"] = anomaly_info;
ev["feedback_note"] = feedback_note? nlohmann::ordered_json(*feedback_note)
: nlohmann::ordered_json(nullptr);
ev["knowledge"] = kb_hits;
ev["rag_trace_id"] = kb_hits.empty() ? nlohmann::json(nullptr)
                                     : nlohmann::json(kb_hits[0].value("rag_trace_id", ""));
ev["sop"] = pick_sop(db, device.model_id, family);
d.evidence = ev;
return d;
}

DiagnosisRow persist(db::Db &db, const Draft &draft, std::optional<int64_t> alarm_id,
const std::string &source, std::optional<int64_t> user_id) {
std::string ev_json = draft.evidence.dump(-1, ' ', true); // SQLAlchemy JSON storage
db.exec_params(
"INSERT INTO ai_diagnoses (device_id, component_name, symptom, diagnosis, confidence, "
"recommendation, requested_by, alarm_id, source, evidence, model_version, "
"rule_pack_version) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
{std::to_string(draft.device_id), draft.component_name, draft.symptom, draft.diagnosis,
sql::fmt_double(draft.confidence), draft.recommendation,
user_id? std::to_string(*user_id): std::optional<std::string>{},
alarm_id? std::to_string(*alarm_id): std::optional<std::string>{}, source, ev_json,
draft.model_version, draft.rule_pack_version});
int64_t id = db.last_insert_rowid();
auto row = load_diagnosis(db, id);
if (!row) throw std::runtime_error("diagnosis persist failed to reload row");
return *row;
}

std::optional<DiagnosisRow> diagnose_alarm(db::Db &db, const AlarmInfo &alarm,
const std::string &source,
std::optional<int64_t> user_id) {
auto device = load_device(db, alarm.device_id);
if (!device ||!alarm.component_name) return std::nullopt;
Draft draft = build_draft(db, *device, *alarm.component_name, std::nullopt, alarm);
return persist(db, draft, alarm.id, source, user_id);
}

// ------------------------------------------------------------- work orders --
std::string work_order_brief(const std::optional<AlarmInfo> &alarm,
const DiagnosisRow &diagnosis) {
std::vector<std::string> lines;
if (alarm) lines.push_back("" + alarm->message);
std::string source_cn = "手动诊断";
if (diagnosis.source) {
if (*diagnosis.source == "alarm_auto") source_cn = "报警自动诊断";
else if (*diagnosis.source == "alarm_manual") source_cn = "手动重跑";
else source_cn = *diagnosis.source;
}
lines.push_back("症状: " +
diagnosis.symptom.value_or("") + "；置信度 " +
pct0(diagnosis.confidence.value_or(0)));
lines.push_back("模型版本: " + diagnosis.model_version.value_or("unknown") + "；规则包版本: " +
diagnosis.rule_pack_version.value_or("unknown"));
lines.push_back("诊断: " + diagnosis.diagnosis.value_or(""));
lines.push_back("建议: " + diagnosis.recommendation.value_or(""));
const auto &ev = diagnosis.evidence;
int window_hours = ev.contains("window_hours") && ev["window_hours"].is_number()
? ev["window_hours"].get<int>()
: 24;
int points = ev.contains("points") && ev["points"].is_number()? ev["points"].get<int>(): 0;
std::string basis = "近 " + std::to_string(window_hours) + "h 有效读数 " +
std::to_string(points) + " 条";
if (ev.contains("bad_excluded") && ev["bad_excluded"].is_number() &&
ev["bad_excluded"].get<int>()!= 0)
basis += "（已剔除 bad 质量 " + std::to_string(ev["bad_excluded"].get<int>()) + " 条）";
if (ev.contains("quality_excluded") && ev["quality_excluded"].is_number() &&
ev["quality_excluded"].get<int>()!= 0)
basis += "（已剔除标定中/维护中/通讯中断 " +
std::to_string(ev["quality_excluded"].get<int>()) + " 条）";
if (ev.contains("feedback_note") && ev["feedback_note"].is_string())
basis += "；" + ev["feedback_note"].get<std::string>();
lines.push_back("" + basis);
if (ev.contains("knowledge") && ev["knowledge"].is_array() &&!ev["knowledge"].empty()) {
lines.push_back("");
int i = 0;
for (const auto &h: ev["knowledge"]) {
++i;
std::string title = (h.contains("document_title") && h["document_title"].is_string())
? h["document_title"].get<std::string>()
: "-";
std::string excerpt = (h.contains("excerpt") && h["excerpt"].is_string())
? h["excerpt"].get<std::string>()
: "";
lines.push_back(std::to_string(i) + ". 《" + title + "》" + excerpt);
}
}
if (ev.contains("sop") &&!ev["sop"].is_null()) {
const auto &sop = ev["sop"];
std::string title = sop.contains("title")? sop["title"].get<std::string>(): "";
std::string sop_type = sop.contains("sop_type")? sop["sop_type"].get<std::string>(): "";
std::string version = "-";
if (sop.contains("version") && sop["version"].is_string()) version = sop["version"].get<std::string>();
lines.push_back("《" + title + "》（" + sop_type + "，v" + version + "）");
}
std::string out;
for (size_t i = 0; i < lines.size(); ++i) {
if (i) out += "\n";
out += lines[i];
}
return out;
}

// ------------------------------------------------------- evidence contract --
std::vector<nlohmann::json> evidence_items_from_snapshot(
const nlohmann::ordered_json &evidence, const std::string &component_name) {
const nlohmann::ordered_json &ev = evidence;
std::vector<nlohmann::json> items;
int points = 0;
if (ev.contains("points") && ev["points"].is_number()) points = ev["points"].get<int>();
int window_hours = 24;
if (ev.contains("window_hours") && ev["window_hours"].is_number())
window_hours = ev["window_hours"].get<int>();
int bad_ex = 0, q_ex = 0;
if (ev.contains("bad_excluded") && ev["bad_excluded"].is_number())
bad_ex = ev["bad_excluded"].get<int>();
if (ev.contains("quality_excluded") && ev["quality_excluded"].is_number())
q_ex = ev["quality_excluded"].get<int>();
if (points > 0) {
items.push_back(
{{"source_type", "RAW_MEASUREMENT"},
{"reference_id", component_name.empty()? "measurement": component_name},
{"description", "近 " + std::to_string(window_hours) + "h 有效读数 " +
std::to_string(points) + " 条（已剔除 bad " +
std::to_string(bad_ex) + " 条、标定/维护/通讯中断 " +
std::to_string(q_ex) + " 条）"},
{"observed_value", std::to_string(points) + " points"},
{"timestamp", ev.contains("as_of")? ev["as_of"]: nlohmann::ordered_json(nullptr)}});
}
if (ev.contains("anomaly") &&!ev["anomaly"].is_null()) {
const auto &an = ev["anomaly"];
bool is_an = an.contains("is_anomaly") && an["is_anomaly"].is_boolean() &&
an["is_anomaly"].get<bool>();
std::string ratio = "?";
if (an.contains("anomaly_ratio") && an["anomaly_ratio"].is_number())
ratio = sql::fmt_double(an["anomaly_ratio"].get<double>());
items.push_back(
{{"source_type", "STATISTICAL_METRIC"},
{"reference_id", "isolation_forest"},
{"description", std::string("已训练异常模型交叉验证：") +
(is_an? "近期读数统计异常": "近期读数统计正常")},
{"observed_value", "anomaly_ratio=" + ratio},
{"timestamp", nullptr}});
}
if (ev.contains("rule_id") &&!ev["rule_id"].is_null()) {
std::string rid = ev["rule_id"].is_string()? ev["rule_id"].get<std::string>()
: ev["rule_id"].dump();
items.push_back({{"source_type", "RULE_MATCH"},
{"reference_id", rid},
{"description", "诊断规则包/内置模板命中：" + rid},
{"observed_value", nullptr},
{"timestamp", nullptr}});
}
if (ev.contains("knowledge") && ev["knowledge"].is_array()) {
for (const auto &hit: ev["knowledge"]) {
int chunk_id = hit.contains("chunk_id") && hit["chunk_id"].is_number()
? hit["chunk_id"].get<int>()
: 0;
std::string title = (hit.contains("document_title") && hit["document_title"].is_string())
? hit["document_title"].get<std::string>()
: "-";
std::string excerpt = (hit.contains("excerpt") && hit["excerpt"].is_string())
? hit["excerpt"].get<std::string>()
: "";
std::string score = "?";
if (hit.contains("score") && hit["score"].is_number())
score = sql::fmt_double(hit["score"].get<double>());
items.push_back({{"source_type", "KNOWLEDGE_BASE"},
{"reference_id", "chunk_" + std::to_string(chunk_id)},
{"description", "《" + title + "》" + excerpt},
{"observed_value", "score=" + score},
{"timestamp", nullptr}});
}
}
if (ev.contains("sop") &&!ev["sop"].is_null()) {
const auto &sop = ev["sop"];
int sid = sop.contains("id") && sop["id"].is_number()? sop["id"].get<int>(): 0;
std::string title = sop.contains("title")? sop["title"].get<std::string>(): "";
std::string sop_type = sop.contains("sop_type")? sop["sop_type"].get<std::string>(): "";
std::string version = "-";
if (sop.contains("version") && sop["version"].is_string()) version = sop["version"].get<std::string>();
items.push_back({{"source_type", "KNOWLEDGE_BASE"},
{"reference_id", "sop_" + std::to_string(sid)},
{"description", "建议 SOP《" + title + "》（" + sop_type + "，v" + version + "）"},
{"observed_value", nullptr},
{"timestamp", nullptr}});
}
if (items.empty()) {
items.push_back(
{{"source_type", "AI_INFERENCE"},
{"reference_id", "ai_inference"},
{"description", "无测量数据、规则命中或知识库依据，本结论为 AI 推理（非手册事实），须人工核实后方可处置"},
{"observed_value", nullptr},
{"timestamp", nullptr}});
}
return items;
}

bool has_grounding_evidence(const DiagnosisRow &diagnosis) {
auto items = evidence_items_from_snapshot(
diagnosis.evidence, diagnosis.component_name.value_or(""));
for (const auto &it: items) {
if (it.value("source_type", "")!= "AI_INFERENCE") return true;
}
return false;
}

nlohmann::json assemble_diagnosis_result(db::Db &db, const DiagnosisRow &diagnosis) {
const nlohmann::ordered_json &ev = diagnosis.evidence;
std::string device_name;
{
auto row = db.query_one("SELECT name FROM devices WHERE id = ?",
{std::to_string(diagnosis.device_id)});
if (row && (*row)[0]) device_name = *(*row)[0];
}
std::string severity = "warning";
if (diagnosis.alarm_id) {
auto alarm = load_alarm(db, *diagnosis.alarm_id);
if (alarm) severity = alarm->severity;
}
for (char &c : severity) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
auto items = evidence_items_from_snapshot(ev, diagnosis.component_name.value_or(""));
nlohmann::json kb_refs = nlohmann::json::array();
if (ev.contains("knowledge") && ev["knowledge"].is_array()) {
for (const auto &h : ev["knowledge"]) {
int cid = h.contains("chunk_id") && h["chunk_id"].is_number()
? h["chunk_id"].get<int>()
: 0;
kb_refs.push_back("chunk_" + std::to_string(cid));
}
}
std::vector<std::string> steps;
if (diagnosis.recommendation) {
std::string rec = *diagnosis.recommendation;
size_t start = 0;
while (start <= rec.size()) {
size_t nl = rec.find('\n', start);
std::string part = rec.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
std::string t = sql::trim_ascii(part);
if (!t.empty()) steps.push_back(t);
if (nl == std::string::npos) break;
start = nl + 1;
}
if (steps.empty()) steps.push_back(rec);
}
double confidence = diagnosis.confidence ? *diagnosis.confidence : 0.0;
confidence = std::max(0.0, std::min(1.0, confidence));
std::string diagnosed_at;
if (diagnosis.created_at) {
diagnosed_at = sql::iso_from_db(*diagnosis.created_at) + "+00:00";
} else {
diagnosed_at = sql::iso_plus00(util::now_utc());
}
nlohmann::json out;
out["diagnosis_id"] = std::to_string(diagnosis.id);
out["device_id"] = diagnosis.device_id;
out["device_name"] = device_name;
out["tag"] = diagnosis.component_name ? nlohmann::json(*diagnosis.component_name)
: nlohmann::json("");
out["diagnosed_at"] = diagnosed_at;
out["anomaly_category"] = diagnosis.symptom ? nlohmann::json(*diagnosis.symptom)
: nlohmann::json("unknown");
out["severity"] = severity;
out["probable_causes"] = diagnosis.diagnosis
? nlohmann::json::array({*diagnosis.diagnosis})
: nlohmann::json::array();
out["evidences"] = items;
out["rag_trace_id"] = ev.contains("rag_trace_id")
? nlohmann::json(ev["rag_trace_id"])
: nlohmann::json(nullptr);
out["related_knowledge_refs"] = kb_refs;
out["recommended_steps"] = steps;
out["confidence"] = confidence;
out["model_version"] = diagnosis.model_version ? nlohmann::json(*diagnosis.model_version)
: nlohmann::json("unknown");
out["confirm_status"] = diagnosis.confirm_status ? nlohmann::json(*diagnosis.confirm_status)
: nlohmann::json("PENDING_REVIEW");
out["confirmed_by"] = diagnosis.confirmed_by ? nlohmann::json(*diagnosis.confirmed_by)
: nlohmann::json(nullptr);
out["confirmed_cause"] = diagnosis.confirmed_cause ? nlohmann::json(*diagnosis.confirmed_cause)
: nlohmann::json(nullptr);
out["repair_verification_result"] =
diagnosis.repair_verification_result
? nlohmann::json(*diagnosis.repair_verification_result)
: nlohmann::json(nullptr);
return out;
}

} // namespace aims::diag
