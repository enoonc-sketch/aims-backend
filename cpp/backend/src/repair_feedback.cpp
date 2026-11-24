// Repair feedback loop — see repair_feedback.h.
#include "repair_feedback.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

#include "diagnosis.h"
#include "ts_profiler.h"
#include "util_time.h"

namespace aims::feedback {
    namespace {

        const std::map<std::string, std::string> kVerdictCn = {
            {"correct", "诊断正确"},
            {"partially_correct", "诊断部分正确"},
            {"incorrect", "诊断有误"},
            {"unrated", "未评价"},
        };
    const std::map<std::string, std::string> kOutcomeCn = {
        {"fixed", "已修复"},
        {"partially_fixed", "部分修复"},
        {"not_fixed", "未修复"},
        {"no_fault_found", "未发现故障"},
    };

std::string fmt_pct0(double x) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.0f%%", x * 100);
    return buf;
}

} // namespace

const char *kVerdicts[3] = {"correct", "partially_correct", "incorrect"};
const char *kOutcomes[4] = {"fixed", "partially_fixed", "not_fixed", "no_fault_found"};

int64_t record_feedback(db::Db &db, int64_t diagnosis_id,
std::optional<int64_t> work_order_id,
std::optional<int64_t> maintenance_record_id,
const std::optional<std::string> &verdict,
const std::optional<std::string> &outcome,
const std::optional<std::string> &root_cause,
const std::optional<std::string> &action_taken) {
    std::optional<std::string> wo_id;
    if (work_order_id) wo_id = std::to_string(*work_order_id);
    std::optional<db::Row> row;
    // NULL-safe lookup: "work_order_id IS?" is not portable (Postgres
    // rejects it), so branch explicitly like Python's == None.
    if (!work_order_id) {
        row = db.query_one(
        "SELECT id, knowledge_document_id FROM ai_diagnosis_feedback "
        "WHERE diagnosis_id =? AND work_order_id IS NULL",
        {std::to_string(diagnosis_id)});
    } else {
    row = db.query_one(
    "SELECT id, knowledge_document_id FROM ai_diagnosis_feedback "
    "WHERE diagnosis_id =? AND work_order_id =?",
    {std::to_string(diagnosis_id), std::to_string(*work_order_id)});
}
int64_t fb_id = -1;
if (!row) {
    db.exec_params(
    "INSERT INTO ai_diagnosis_feedback (diagnosis_id, work_order_id, verdict) "
    "VALUES (?,?, 'unrated')",
    {std::to_string(diagnosis_id), wo_id});
    fb_id = db.last_insert_rowid();
} else {
fb_id = std::stoll(*(*row)[0]);
}
std::string now = util::format_db(util::now_utc());
if (maintenance_record_id)
db.exec_params("UPDATE ai_diagnosis_feedback SET maintenance_record_id =? WHERE id =?",
{std::to_string(*maintenance_record_id), std::to_string(fb_id)});
if (outcome)
db.exec_params("UPDATE ai_diagnosis_feedback SET outcome =? WHERE id =?",
{*outcome, std::to_string(fb_id)});
if (root_cause)
db.exec_params("UPDATE ai_diagnosis_feedback SET actual_root_cause =? WHERE id =?",
{*root_cause, std::to_string(fb_id)});
if (action_taken)
db.exec_params("UPDATE ai_diagnosis_feedback SET actual_action =? WHERE id =?",
{*action_taken, std::to_string(fb_id)});
if (verdict &&
(*verdict == "correct" || *verdict == "partially_correct" || *verdict == "incorrect")) {
    db.exec_params(
    "UPDATE ai_diagnosis_feedback SET verdict =?, rated_at =? WHERE id =?",
    {*verdict, now, std::to_string(fb_id)});
}
return fb_id;
}

nlohmann::json accuracy_stats(db::Db &db, const std::string &component_name,
const std::optional<std::string> &family) {
    auto rows = db.query(
    "SELECT f.verdict, d.symptom FROM ai_diagnosis_feedback f "
    "JOIN ai_diagnoses d ON d.id = f.diagnosis_id "
    "WHERE d.component_name =? ORDER BY f.id DESC LIMIT 500",
    {component_name});
    int total = 0, rated = 0, correct = 0, partial = 0;
    for (const auto &r: rows) {
        std::string verdict = r[0].value_or("unrated");
        std::string symptom = r[1].value_or("");
        if (family && diag::symptom_family(symptom)!= *family) continue;
        ++total;
        if (verdict == "correct" || verdict == "partially_correct" || verdict == "incorrect") {
            ++rated;
            if (verdict == "correct") ++correct;
            if (verdict == "partially_correct") ++partial;
        }
}
nlohmann::json out;
out["component_name"] = component_name;
out["symptom_family"] = family? nlohmann::json(*family): nlohmann::json(nullptr);
out["total"] = total;
out["rated"] = rated;
out["unrated"] = total - rated;
out["correct"] = correct;
out["partially_correct"] = partial;
out["incorrect"] = rated - correct - partial;
out["accuracy"] = rated? nlohmann::json(tsprof::py_round((correct + 0.5 * partial) / rated, 4))
: nlohmann::json(nullptr);
return out;
}

std::pair<double, std::optional<std::string>> calibrate_confidence(
db::Db &db, const std::string &component_name, const std::string &family, double base) {
    auto st = accuracy_stats(db, component_name, family);
    int total = st["total"].get<int>();
    int rated = st["rated"].get<int>();
    if (total == 0) return {base, std::nullopt};
    if (rated < kMinRated) {
        return {base, "该组分同类诊断已有 " + std::to_string(total) + " 次复盘、其中 " +
            std::to_string(rated) + " 次已评价，样本不足 " +
            std::to_string(kMinRated) + " 次，置信度未校准"};
    }
double accuracy = st["accuracy"].get<double>();
double conf = std::max(0.1, std::min(0.97, (1 - kBlend) * base + kBlend * accuracy));
std::string note = "按 " + std::to_string(rated) + " 次已评价的维修复盘校准: 历史同类诊断准确率 " +
fmt_pct0(accuracy) + "，置信度 " + fmt_pct0(base) + " → " + fmt_pct0(conf);
return {conf, note};
}

std::optional<int64_t> write_case_to_kb(db::Db &db, int64_t feedback_id,
std::optional<int64_t> user_id) {
    auto fb = db.query_one(
    "SELECT diagnosis_id, work_order_id, maintenance_record_id, verdict, "
    "knowledge_document_id FROM ai_diagnosis_feedback WHERE id =?",
    {std::to_string(feedback_id)});
    if (!fb) return std::nullopt;
    int64_t diagnosis_id = (*fb)[0]? std::stoll(*(*fb)[0]): 0;
    std::optional<int64_t> wo_id =
    (*fb)[1]? std::optional<int64_t>(std::stoll(*(*fb)[1])): std::nullopt;
    std::optional<int64_t> record_id =
    (*fb)[2]? std::optional<int64_t>(std::stoll(*(*fb)[2])): std::nullopt;
    std::string verdict = (*fb)[3].value_or("unrated");
    std::optional<int64_t> doc_id =
    (*fb)[4]? std::optional<int64_t>(std::stoll(*(*fb)[4])): std::nullopt;

    std::optional<nlohmann::json> record;
    if (record_id) {
        auto r = db.query_one(
        "SELECT outcome, root_cause, action_taken, parts_used FROM maintenance_records "
        "WHERE id =?",
        {std::to_string(*record_id)});
        if (r) {
            auto jcell = [](const std::optional<std::string> &v) {
                return v ? nlohmann::json(*v) : nlohmann::json(nullptr);
            };
            record = nlohmann::json{{"outcome", jcell((*r)[0])},
                {"root_cause", jcell((*r)[1])},
                {"action_taken", jcell((*r)[2])},
                {"parts_used", jcell((*r)[3])}};
        }
}
if (!record) return std::nullopt;
std::string outcome =
(*record)["outcome"].is_string()? (*record)["outcome"].get<std::string>(): "";
if (outcome!= "fixed" && outcome!= "no_fault_found") return std::nullopt;
std::string root_cause =
(*record)["root_cause"].is_string()? (*record)["root_cause"].get<std::string>(): "";
std::string action_taken =
(*record)["action_taken"].is_string()? (*record)["action_taken"].get<std::string>(): "";
if (root_cause.empty() && action_taken.empty()) return std::nullopt;

auto diag = db.query_one(
"SELECT device_id, component_name, symptom, diagnosis, confidence, recommendation "
"FROM ai_diagnoses WHERE id =?",
{std::to_string(diagnosis_id)});
if (!diag) return std::nullopt;
int64_t device_id = (*diag)[0]? std::stoll(*(*diag)[0]): 0;
std::string comp = (*diag)[1].value_or("-");
std::string symptom = (*diag)[2].value_or("-");
std::string diagnosis = (*diag)[3].value_or("-");
double confidence = (*diag)[4]? std::stod(*(*diag)[4]): 0;
std::string recommendation = (*diag)[5].value_or("-");

std::string device_code = "-";
std::optional<std::string> model_name;
std::optional<int64_t> model_id;
if (device_id) {
    auto d = db.query_one("SELECT device_code, model_id FROM devices WHERE id =?",
    {std::to_string(device_id)});
    if (d) {
        device_code = (*d)[0].value_or("-");
        if ((*d)[1]) {
            model_id = std::stoll(*(*d)[1]);
            auto m = db.query_one("SELECT model_name FROM device_models WHERE id =?",
            {std::to_string(*model_id)});
            if (m && (*m)[0]) model_name = *(*m)[0];
        }
}
}
std::string parts_used =
(*record)["parts_used"].is_string()? (*record)["parts_used"].get<std::string>(): "-";
char conf_buf[32];
std::snprintf(conf_buf, sizeof(conf_buf), "%.0f%%", confidence * 100);
std::string verdict_cn = kVerdictCn.count(verdict)? kVerdictCn.at(verdict): verdict;
std::string outcome_cn = kOutcomeCn.count(outcome)? kOutcomeCn.at(outcome): outcome;
std::string content =
"设备 " + device_code + "（型号 " + model_name.value_or("-") + "）组分 " + comp +
"\n症状: " + symptom + "\nAI 诊断（置信度 " + conf_buf + "）: " + diagnosis +
"\nAI 建议: " + recommendation + "\n复盘: " + verdict_cn + "；维修结果: " + outcome_cn +
"\n实际根因: " + (root_cause.empty()? "-": root_cause) +
"\n实际处理: " + (action_taken.empty()? "-": action_taken) +
"\n用料: " + parts_used;

std::optional<int64_t> existing_doc;
if (doc_id) {
    auto d = db.query_scalar("SELECT id FROM knowledge_documents WHERE id =?",
    {std::to_string(*doc_id)});
    if (d) existing_doc = std::stoll(*d);
}
int64_t final_doc_id = 0;
if (!existing_doc) {
    std::string title = "维修案例 " + device_code + " " + comp + " #" +
    (wo_id? std::to_string(*wo_id): "-");
    db.exec_params(
    "INSERT INTO knowledge_documents (title, doc_type, device_model_id, uploaded_by, "
    "status) VALUES (?, 'case',?,?, 'ready')",
    {title,
        model_id? std::optional<std::string>(std::to_string(*model_id)): std::nullopt,
        user_id? std::optional<std::string>(std::to_string(*user_id)): std::nullopt});
    final_doc_id = db.last_insert_rowid();
    db.exec_params(
    "INSERT INTO knowledge_chunks (document_id, chunk_index, content) VALUES (?,?,?)",
    {std::to_string(final_doc_id), "0", content});
    db.exec_params("UPDATE ai_diagnosis_feedback SET knowledge_document_id =? WHERE id =?",
    {std::to_string(final_doc_id), std::to_string(feedback_id)});
} else {
final_doc_id = *existing_doc;
auto chunk = db.query_one(
"SELECT id FROM knowledge_chunks WHERE document_id =? AND chunk_index = 0",
{std::to_string(final_doc_id)});
if (chunk) {
    db.exec_params(
    "UPDATE knowledge_chunks SET content =?, embedding = NULL WHERE id =?",
    {content, *(*chunk)[0]});
} else {
db.exec_params(
"INSERT INTO knowledge_chunks (document_id, chunk_index, content) VALUES (?,?,?)",
{std::to_string(final_doc_id), "0", content});
}
}
return final_doc_id;
}

} // namespace aims::feedback
