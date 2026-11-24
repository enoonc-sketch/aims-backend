// AI text generation — see ai_generate.h.
#include "ai_generate.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>

#include "ts_profiler.h"

namespace aims::ai_gen {
namespace {

std::string lower_ascii(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string t(const std::string &lang, const std::string &zh, const std::string &en) {
    return lang == "zh" ? zh : en;
}

std::string jstr(const nlohmann::json &j, const std::string &key, const std::string &def = "") {
    if (!j.is_object() || !j.contains(key) || j[key].is_null()) return def;
    if (j[key].is_string()) return j[key].get<std::string>();
    if (j[key].is_number_integer()) return std::to_string(j[key].get<int64_t>());
    if (j[key].is_number_float()) return tsprof::py_float_str(j[key].get<double>());
    return j[key].dump();
}

double jf64(const nlohmann::json &j, const std::string &key, double def = 0) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_number()) return def;
    return j[key].get<double>();
}

int64_t ji64(const nlohmann::json &j, const std::string &key, int64_t def = 0) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_number_integer()) return def;
    return j[key].get<int64_t>();
}

// ---- number scanner (Python _NUM, std::regex has no lookbehind) ----------
// Units, longest match first, case-insensitive; optional single space
// between number and unit.
const std::vector<std::string> kUnits = {
    "months", "month", "hours", "hour", "days", "day", "l/min", "sccm",
    "ppm", "ppb", "psi", "bar", "kpa", "mpa", "℃", "°c", "°f", "nm",
    "ml", "min", "%", "分钟", "小时", "个月", "月", "年",
};

bool is_word_char_at(const std::string &s, size_t i) {
    // Python \w in Unicode mode: [a-zA-Z0-9_] plus Unicode word chars.
    // Decode the code point ending at byte i (walk back over continuation
    // bytes) and classify it.
    size_t start = i;
    while (start > 0 && (static_cast<unsigned char>(s[start]) & 0xC0) == 0x80) --start;
    unsigned char c = static_cast<unsigned char>(s[start]);
    if (c < 0x80) return std::isalnum(c) || c == '_' || c == '.';  // (?<![\w.])
    uint32_t cp = 0;
    if ((c & 0xE0) == 0xC0 && start + 1 < s.size())
        cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[start + 1]) & 0x3F);
    else if ((c & 0xF0) == 0xE0 && start + 2 < s.size())
        cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[start + 1]) & 0x3F) << 6) |
             (static_cast<unsigned char>(s[start + 2]) & 0x3F);
    else if ((c & 0xF8) == 0xF0 && start + 3 < s.size())
        cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[start + 1]) & 0x3F) << 12) |
             ((static_cast<unsigned char>(s[start + 2]) & 0x3F) << 6) |
             (static_cast<unsigned char>(s[start + 3]) & 0x3F);
    else
        return true;
    // CJK punctuation / full-width punctuation are NOT word chars.
    if ((cp >= 0x3000 && cp <= 0x303F) || (cp >= 0xFF00 && cp <= 0xFF0F) ||
        (cp >= 0xFF1A && cp <= 0xFF20) || (cp >= 0xFF3B && cp <= 0xFF40) ||
        (cp >= 0xFF5B && cp <= 0xFF65))
        return false;
    return true;
}

struct NumTok {
    std::string raw;        // as written, e.g. "1,200.5"
    std::string full;       // raw + optional space + unit, as written
    std::string norm;       // _norm_num(raw)
    std::string unit;       // matched unit text ("" when none)
    bool has_unit = false;
    bool small = false;     // no "." and value <= 20
};

std::string norm_num(const std::string &tok) {
    std::string digits;
    for (char c : tok)
        if (c != ',') digits.push_back(c);
    double v = 0;
    try {
        v = std::stod(digits);
    } catch (...) {
    }
    if (v == std::floor(v) && std::fabs(v) < 1e15) {
        return std::to_string(static_cast<long long>(v));
    }
    double r = std::round(v * 1e6) / 1e6;
    std::ostringstream ss;
    ss << r;
    return ss.str();
}

// Match a unit at position pos (after optional single space). Returns the
// unit text and the position after it, or nullopt.
std::optional<std::pair<std::string, size_t>> match_unit(const std::string &s, size_t pos) {
    size_t p = pos;
    if (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
    std::string rest_lower = lower_ascii(s.substr(p));
    for (const auto &u : kUnits) {
        if (rest_lower.rfind(lower_ascii(u), 0) == 0) {
            return std::make_pair(s.substr(p, u.size()), p + u.size());
        }
    }
    return std::nullopt;
}

std::vector<NumTok> scan_numbers(const std::string &text) {
    std::vector<NumTok> out;
    size_t i = 0, n = text.size();
    while (i < n) {
        if (!std::isdigit(static_cast<unsigned char>(text[i]))) {
            ++i;
            continue;
        }
        if (i > 0 && is_word_char_at(text, i - 1)) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < n && (std::isdigit(static_cast<unsigned char>(text[j])) || text[j] == ',')) ++j;
        if (j < n && text[j] == '.' && j + 1 < n &&
            std::isdigit(static_cast<unsigned char>(text[j + 1]))) {
            ++j;
            while (j < n && std::isdigit(static_cast<unsigned char>(text[j]))) ++j;
        }
        std::string raw = text.substr(i, j - i);
        NumTok tok;
        tok.raw = raw;
        tok.norm = norm_num(raw);
        tok.small = raw.find('.') == std::string::npos &&
                    [&] {
                        std::string d;
                        for (char c : raw)
                            if (c != ',') d.push_back(c);
                        try {
                            return std::stod(d) <= 20;
                        } catch (...) {
                            return false;
                        }
                    }();
        auto unit = match_unit(text, j);
        if (unit) {
            tok.unit = unit->first;
            tok.has_unit = true;
            tok.full = text.substr(i, unit->second - i);
            i = unit->second;
        } else {
            tok.full = raw;
            i = j;
        }
        out.push_back(tok);
    }
    return out;
}

std::string unit_class(const std::string &unit) {
    static const std::map<std::string, std::string> m = {
        {"month", "month"}, {"months", "month"}, {"个月", "month"}, {"月", "month"},
        {"hour", "hour"},   {"hours", "hour"},   {"小时", "hour"},
        {"day", "day"},     {"days", "day"},     {"天", "day"},
        {"min", "min"},     {"分钟", "min"},     {"年", "year"},
    };
    std::string u = lower_ascii(trim(unit));
    auto it = m.find(u);
    return it != m.end() ? it->second : u;
}

const std::map<std::string, std::map<std::string, std::vector<std::string>>> kGenericSteps = {
    {"Calibration",
     {{"zh",
       {"确认分析仪处于可校准状态，记录当前读数与报警",
        "准备有证标准气体/标准样品，核对有效期与浓度",
        "按厂家手册对分析仪隔离并通入零点气，待读数稳定后做零点校准",
        "通入量程标准气，待读数稳定后做量程校准",
        "恢复采样并复核：用标准气再测一次，确认偏差在验收范围内",
        "记录校准前后读数、标准物质批号、操作人，并更新校准记录"}},
      {"en",
       {"Confirm the analyzer can be calibrated; record current readings and alarms",
        "Prepare certified calibration gas / standards and check expiry and concentration",
        "Isolate the analyzer per the manual, introduce zero gas and zero-calibrate once the reading is stable",
        "Introduce span gas and span-calibrate once stable",
        "Restore sampling and verify with the standard again; confirm deviation is within acceptance limits",
        "Record before/after readings, standard lot numbers and operator; update the calibration record"}}}},
    {"Replacement",
     {{"zh",
       {"确认更换范围与备件型号，核对备件库存与到货状态",
        "按规程停用并隔离分析仪，泄压、断电并挂牌上锁",
        "拆下旧部件，检查安装面/密封件，记录旧件状态",
        "安装新部件，按力矩和方向要求紧固，检查密封",
        "恢复供气/供电，做泄漏检查与自检",
        "重新校准并观察稳定性，记录更换部件、批号与日期"}},
      {"en",
       {"Confirm scope and spare part model; check stock and delivery",
        "Take the analyzer out of service per procedure: depressurise, isolate power, lock-out/tag-out",
        "Remove the old part; inspect mating surfaces and seals; record its condition",
        "Fit the new part to the specified torque/orientation and check the seals",
        "Restore gas/power; run a leak check and self-test",
        "Recalibrate, watch stability, and record the part, lot number and date"}}}},
    {"Maintenance",
     {{"zh",
       {"查看历史工单、报警与上次保养记录",
        "外观与环境检查：管线、接头、伴热、过滤器、样品处理系统",
        "检查载气/仪表气压力与流量，必要时更换过滤器/干燥剂",
        "检查关键参数（温度、压力、流量）是否在正常范围",
        "按需清洁或更换易耗件，并做功能自检",
        "记录检查结果与更换件，安排下次保养"}},
      {"en",
       {"Review past work orders, alarms and the last service record",
        "Inspect condition and environment: tubing, fittings, heat tracing, filters, sample conditioning",
        "Check carrier / instrument-gas pressure and flow; replace filters / dryers if needed",
        "Check key parameters (temperature, pressure, flow) are in range",
        "Clean or replace consumables as required; run a functional self-test",
        "Record findings and replaced parts; schedule the next service"}}}},
};

}  // namespace

std::vector<std::string> ungrounded_numbers(const std::string &text,
                                            const std::string &facts_text) {
    std::set<std::string> known;
    std::set<std::pair<std::string, std::string>> known_with_unit;
    for (const auto &m : scan_numbers(facts_text)) {
        known.insert(m.norm);
        if (m.has_unit) known_with_unit.emplace(m.norm, unit_class(m.unit));
    }
    std::vector<std::string> bad;
    for (const auto &m : scan_numbers(text)) {
        if (m.small) {
            if (!m.has_unit || known_with_unit.count({m.norm, unit_class(m.unit)})) continue;
        } else if (known.count(m.norm)) {
            continue;
        }
        bad.push_back(trim(m.full));
    }
    return bad;
}

std::optional<std::string> normalize_sop_type(const std::string &value) {
    std::string v = lower_ascii(trim(value));
    if (v == "calibration") return "Calibration";
    if (v == "replacement") return "Replacement";
    if (v == "maintenance") return "Maintenance";
    return std::nullopt;
}

std::string strict_system(const std::string &lang) {
    return t(lang,
             "你是工业在线分析仪运维助手。只能使用用户提供的资料与数字；资料里没有的规格、数值、步骤细节一律写“以厂家手册为准”，不要编造。用中文简洁回答。",
             "You are an industrial process-analyzer O&M assistant. Use ONLY the material and figures provided; for any spec, value or step detail that is not in the material write 'per the manufacturer manual' — never invent. Answer concisely in English.");
}

std::pair<std::string, std::string> sop_template(const nlohmann::json &ctx,
                                                 const std::string &lang) {
    const auto &d = ctx["device"];
    std::string st = jstr(ctx, "sop_type", "Maintenance");
    static const std::map<std::string, std::string> type_zh = {
        {"Calibration", "校准"}, {"Replacement", "更换"}, {"Maintenance", "维护保养"}};
    auto it = type_zh.find(st);
    std::string zh_type = it != type_zh.end() ? it->second : st;
    std::string title = t(lang, jstr(d, "code") + " " + zh_type + "作业指导书（AI 草稿）",
                          jstr(d, "code") + " " + st + " SOP (AI draft)");
    std::vector<std::string> L;
    L.push_back("# " + title);
    L.push_back("");
    L.push_back(t(lang,
                  "> ⚠ **草稿：由 AI 依据平台数据生成，未经批准，执行前必须由具备资质的人员审核。**",
                  "> ⚠ **DRAFT — generated by AI from platform data. Not approved; must be reviewed by a qualified person before use.**"));
    L.push_back("");
    L.push_back(t(lang, "## 1. 适用对象", "## 1. Scope"));
    L.push_back(t(lang,
                  "- 设备：" + jstr(d, "code") + "（" + (jstr(d, "name").empty() ? "-" : jstr(d, "name")) +
                      "）\n- 型号：" + (jstr(d, "model").empty() ? "未登记" : jstr(d, "model")) +
                      "　厂商：" + (jstr(d, "manufacturer").empty() ? "-" : jstr(d, "manufacturer")) +
                      "　类型：" + (jstr(d, "analyzer_type").empty() ? "-" : jstr(d, "analyzer_type")) +
                      "\n- 位置：" + (jstr(d, "location").empty() ? "-" : jstr(d, "location")),
                  "- Device: " + jstr(d, "code") + " (" + (jstr(d, "name").empty() ? "-" : jstr(d, "name")) +
                      ")\n- Model: " + (jstr(d, "model").empty() ? "unregistered" : jstr(d, "model")) +
                      "  Manufacturer: " + (jstr(d, "manufacturer").empty() ? "-" : jstr(d, "manufacturer")) +
                      "  Type: " + (jstr(d, "analyzer_type").empty() ? "-" : jstr(d, "analyzer_type")) +
                      "\n- Location: " + (jstr(d, "location").empty() ? "-" : jstr(d, "location"))));
    if (ctx.contains("component") && !ctx["component"].is_null() &&
        !jstr(ctx, "component").empty())
        L.push_back(t(lang, "- 关注组分：" + jstr(ctx, "component"),
                      "- Component of interest: " + jstr(ctx, "component")));
    L.push_back("");
    L.push_back(t(lang, "## 2. 作业前确认（来自平台当前数据）",
                  "## 2. Pre-checks (from current platform data)"));
    std::vector<std::string> pre;
    if (ctx.contains("open_alarms") && ctx["open_alarms"].is_array()) {
        int n = 0;
        for (const auto &a : ctx["open_alarms"]) {
            if (n++ >= 5) break;
            pre.push_back(t(lang,
                            "- 存在活动报警：[" + jstr(a, "severity") + "] " + jstr(a, "component") +
                                " " + jstr(a, "message"),
                            "- Active alarm: [" + jstr(a, "severity") + "] " + jstr(a, "component") +
                                " " + jstr(a, "message")));
        }
    }
    if (ctx.contains("open_work_orders") && ctx["open_work_orders"].is_array()) {
        int n = 0;
        for (const auto &w : ctx["open_work_orders"]) {
            if (n++ >= 5) break;
            pre.push_back(t(lang,
                            "- 未关闭工单 #" + std::to_string(ji64(w, "id")) + "：" + jstr(w, "title") +
                                "（" + jstr(w, "order_type") + "，" + jstr(w, "priority") + "）",
                            "- Open work order #" + std::to_string(ji64(w, "id")) + ": " +
                                jstr(w, "title") + " (" + jstr(w, "order_type") + ", " +
                                jstr(w, "priority") + ")"));
        }
    }
    if (ctx.contains("last_diagnosis") && !ctx["last_diagnosis"].is_null()) {
        const auto &dg = ctx["last_diagnosis"];
        pre.push_back(t(lang,
                        "- 最近一次 AI 诊断（" + jstr(dg, "component") + "）：" + jstr(dg, "diagnosis"),
                        "- Latest AI diagnosis (" + jstr(dg, "component") + "): " +
                            jstr(dg, "diagnosis")));
    }
    if (ctx.contains("correlation") && !ctx["correlation"].is_null()) {
        const auto &corr = ctx["correlation"];
        pre.push_back(t(lang,
                        "- 最近一次化验比对：R²=" + jstr(corr, "r_squared") + "，平均偏差 " +
                            jstr(corr, "mean_deviation"),
                        "- Latest lab comparison: R²=" + jstr(corr, "r_squared") +
                            ", mean deviation " + jstr(corr, "mean_deviation")));
    }
    if (pre.empty())
        pre.push_back(t(lang, "- 平台上没有该设备的活动报警、未关闭工单或诊断记录",
                        "- No active alarms, open work orders or diagnoses on record for this device"));
    for (const auto &p : pre) L.push_back(p);
    L.push_back("");
    L.push_back(t(lang, "## 3. 安全", "## 3. Safety"));
    L.push_back(t(lang,
                  "- 按现场规程办理作业许可，佩戴所需防护用品；涉及可燃/有毒气体时先确认气体检测与通风。\n- 具体隔离、泄压、上锁挂牌要求以厂家手册和现场规程为准。",
                  "- Obtain the work permit per site rules and wear the required PPE; for flammable/toxic gases confirm gas detection and ventilation first.\n- Isolation, depressurisation and lock-out/tag-out details: per the manufacturer manual and site procedures."));
    L.push_back("");
    L.push_back(t(lang, "## 4. 备件与耗材", "## 4. Spare parts and consumables"));
    if (ctx.contains("spare_parts") && ctx["spare_parts"].is_array() &&
        !ctx["spare_parts"].empty()) {
        int n = 0;
        for (const auto &p : ctx["spare_parts"]) {
            if (n++ >= 8) break;
            bool out = jf64(p, "stock_qty", 0) <= 0;
            std::string low = out ? (lang == "zh" ? " ⚠ 库存为 0" : " ⚠ out of stock") : "";
            L.push_back("- " + jstr(p, "part_code") + " " + jstr(p, "name") + "：" +
                        t(lang, "库存", "stock") + " " +
                        std::to_string(static_cast<long long>(jf64(p, "stock_qty", 0))) + low);
        }
    } else {
        L.push_back(t(lang, "- 平台没有登记该型号的备件，请按厂家手册准备。",
                      "- No spare parts registered for this model; prepare per the manufacturer manual."));
    }
    L.push_back("");
    L.push_back(t(lang, "## 5. 作业步骤", "## 5. Procedure"));
    if (ctx.contains("base_sop") && !ctx["base_sop"].is_null()) {
        const auto &base = ctx["base_sop"];
        L.push_back(t(lang,
                      "*以下取自 SOP 库《" + jstr(base, "title") + "》（版本 " +
                          (jstr(base, "version").empty() ? "-" : jstr(base, "version")) +
                          "），为已有的规范内容：*",
                      "*Taken from the SOP library “" + jstr(base, "title") + "” (version " +
                          (jstr(base, "version").empty() ? "-" : jstr(base, "version")) +
                          ") — existing vetted content:*"));
        L.push_back("");
        L.push_back(trim(jstr(base, "content")));
    } else {
        L.push_back(t(lang,
                      "*SOP 库中没有该型号的此类规程，以下为通用步骤，务必对照厂家手册补全具体参数：*",
                      "*The SOP library has no procedure for this model and type. The steps below are GENERIC — complete the specifics from the manufacturer manual:*"));
        const auto &steps = kGenericSteps.at(st).at(lang == "zh" ? "zh" : "en");
        for (size_t i = 0; i < steps.size(); ++i)
            L.push_back(std::to_string(i + 1) + ". " + steps[i]);
    }
    L.push_back("");
    L.push_back(t(lang, "## 6. 验收", "## 6. Acceptance"));
    L.push_back(t(lang, "- 验收偏差范围：以厂家手册/你们的验收标准为准（本草稿不设定具体数值）。",
                  "- Acceptance limits: per the manufacturer manual / your own acceptance standard (this draft does not set specific values)."));
    if (ctx.contains("kb") && ctx["kb"].is_array() && !ctx["kb"].empty()) {
        L.push_back("");
        L.push_back(t(lang, "## 7. 参考知识库资料", "## 7. Knowledge-base references"));
        int i = 0;
        for (const auto &k : ctx["kb"])
            L.push_back("- [" + std::to_string(++i) + "] " + jstr(k, "title") + "：" +
                        jstr(k, "excerpt"));
    }
    L.push_back("");
    L.push_back(t(lang, "## 8. 记录与签署", "## 8. Records and sign-off"));
    L.push_back(t(lang,
                  "- 记录：作业前后读数、使用的标准物质/备件批号、发现的问题。\n- 执行人：________　审核人：________　日期：________",
                  "- Record: before/after readings, standard / part lot numbers, findings.\n- Performed by: ________  Reviewed by: ________  Date: ________"));
    std::ostringstream ss;
    for (size_t i = 0; i < L.size(); ++i) {
        if (i) ss << "\n";
        ss << L[i];
    }
    return {title, ss.str()};
}

std::string sop_prompt(const nlohmann::json &ctx, const std::string &template_text,
                       const std::string &lang) {
    std::string kb;
    if (ctx.contains("kb") && ctx["kb"].is_array()) {
        int i = 0;
        for (const auto &k : ctx["kb"]) {
            if (!kb.empty()) kb += "\n";
            kb += "[" + std::to_string(++i) + "] " + jstr(k, "title") + ": " + jstr(k, "excerpt");
        }
    }
    if (kb.empty()) kb = "(none)";
    std::string st = jstr(ctx, "sop_type", "Maintenance");
    return "Write a " + st + " standard operating procedure (SOP) in " +
           (lang == "zh" ? "Chinese" : "English") +
           " in Markdown for the analyzer below. It is a DRAFT for human review: keep the draft banner.\n"
           "Rules: use only the facts in the DRAFT and KNOWLEDGE sections; keep every ⚠, stock and alarm fact; do not invent specifications, "
           "tolerances, torques or part numbers — write 'per the manufacturer manual' instead; cite knowledge as [n].\n\n"
           "KNOWLEDGE:\n" + kb +
           "\n\nDRAFT (already assembled from platform data — improve wording, order and completeness, keep the facts):\n" +
           template_text;
}

namespace {
std::string money(const nlohmann::json &v) {
    if (v.is_null()) return "-";
    if (!v.is_number()) return "-";
    double d = v.get<double>();
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.0f", d);
    std::string s = buf;
    // Group thousands with commas (locale may differ; do it manually).
    std::string out;
    bool neg = !s.empty() && s[0] == '-';
    std::string digits = neg ? s.substr(1) : s;
    int n = static_cast<int>(digits.size());
    for (int i = 0; i < n; ++i) {
        if (i && (n - i) % 3 == 0) out += ",";
        out += digits[i];
    }
    return neg ? "-" + out : out;
}
std::string money_val(const nlohmann::json &m, const std::string &key) {
    if (!m.is_object() || !m.contains(key)) return "-";
    return money(m[key]);
}
}  // namespace

std::string roi_template(const nlohmann::json &res, const std::string &lang) {
    const auto &m = res["metrics"];
    std::vector<std::string> P;
    if (m.contains("purchase_value") && !m["purchase_value"].is_null()) {
        P.push_back(t(lang,
                      "该设备购置价值 " + money_val(m, "purchase_value") + "，按直线法折旧，账面净值约 " +
                          money_val(m, "net_book_value") + "（" + jstr(m, "net_book_value_pct") + "%）。",
                      "Purchase value " + money_val(m, "purchase_value") +
                          "; straight-line depreciated, net book value ≈ " +
                          money_val(m, "net_book_value") + " (" + jstr(m, "net_book_value_pct") + "%)."));
    }
    P.push_back(t(lang,
                  "近 " + jstr(m, "period_months") + " 个月共 " + jstr(m, "work_orders") +
                      " 张工单（故障性 " + jstr(m, "corrective_orders") + "、预防性 " +
                      jstr(m, "preventive_orders") + "），" + jstr(m, "maintenance_records") +
                      " 条维护记录，记录的维护成本 " + money_val(m, "maintenance_cost") +
                      "，期间报警 " + jstr(m, "alarms") + " 次。",
                  "Last " + jstr(m, "period_months") + " months: " + jstr(m, "work_orders") +
                      " work orders (" + jstr(m, "corrective_orders") + " corrective, " +
                      jstr(m, "preventive_orders") + " preventive), " +
                      jstr(m, "maintenance_records") +
                      " maintenance records, recorded maintenance cost " +
                      money_val(m, "maintenance_cost") + ", " + jstr(m, "alarms") + " alarm(s)."));
    if (m.contains("maintenance_cost_ratio_pct") && !m["maintenance_cost_ratio_pct"].is_null()) {
        P.push_back(t(lang,
                      "年化维护成本约 " + money_val(m, "annual_maintenance_cost") + "，占购置价值 " +
                          jstr(m, "maintenance_cost_ratio_pct") + "%；期间总成本（折旧+维护）" +
                          money_val(m, "total_cost_period") + "。",
                      "Annualised maintenance cost ≈ " + money_val(m, "annual_maintenance_cost") +
                          ", " + jstr(m, "maintenance_cost_ratio_pct") +
                          "% of purchase value; period total cost (depreciation + maintenance) " +
                          money_val(m, "total_cost_period") + "."));
    }
    if (m.contains("roi_pct") && !m["roi_pct"].is_null()) {
        std::string pb = m.contains("payback_months") && !m["payback_months"].is_null()
                             ? jstr(m, "payback_months")
                             : "";
        P.push_back(t(lang,
                      "按你提供的年化收益 " + money_val(m, "annual_benefit") + "：期间 ROI " +
                          jstr(m, "roi_pct") + "%" +
                          (!pb.empty() ? "，静态回收期约 " + pb + " 个月。" : "，按当前收益与维护成本无法回收购置成本。"),
                      "With your annual benefit of " + money_val(m, "annual_benefit") +
                          ": period ROI " + jstr(m, "roi_pct") + "%" +
                          (!pb.empty() ? ", simple payback ≈ " + pb + " months."
                                       : "; the purchase cost is not recovered at this benefit and maintenance cost.")));
    }
    if (res.contains("flags") && res["flags"].is_array())
        for (const auto &f : res["flags"]) P.push_back("⚠ " + jstr(f, lang));
    if (res.contains("data_gaps") && res["data_gaps"].is_array())
        for (const auto &g : res["data_gaps"]) P.push_back("ℹ " + jstr(g, lang));
    std::ostringstream ss;
    for (size_t i = 0; i < P.size(); ++i) {
        if (i) ss << "\n\n";
        ss << P[i];
    }
    return ss.str();
}

std::string roi_prompt(const nlohmann::json &res, const std::string &template_text,
                       const std::string &lang) {
    (void)res;
    return "Write a short (≤ 200 words) ROI / total-cost-of-ownership assessment for one analyzer in " +
           std::string(lang == "zh" ? "Chinese" : "English") +
           ", with a clear recommendation (keep / improve preventive maintenance / plan replacement) justified by the facts. "
           "Use ONLY the figures below; do not add or change any number; mention data gaps.\n\nFACTS:\n" +
           template_text;
}

std::string reading_template(const nlohmann::json &res, const std::string &lang) {
    const auto &fs = res["findings"];
    int crit = 0, warn = 0;
    for (const auto &f : fs) {
        if (jstr(f, "severity") == "critical") ++crit;
        if (jstr(f, "severity") == "warning") ++warn;
    }
    std::string head = t(lang,
                         "共读取 " + std::to_string(res["series"].size()) + " 条序列，发现 " +
                             std::to_string(crit) + " 个严重、" + std::to_string(warn) + " 个警告。",
                         "Read " + std::to_string(res["series"].size()) + " series: " +
                             std::to_string(crit) + " critical, " + std::to_string(warn) +
                             " warning finding(s).");
    static const std::map<std::string, std::string> mark = {
        {"critical", "🔴"}, {"warning", "🟠"}, {"info", "🔵"}};
    std::ostringstream ss;
    ss << head << "\n\n";
    int n = 0;
    for (const auto &f : fs) {
        if (n++ >= 10) break;
        auto it = mark.find(jstr(f, "severity"));
        ss << (it != mark.end() ? it->second : "") << " " << jstr(f, lang) << "\n";
    }
    std::string out = ss.str();
    if (!out.empty() && out.back() == '\n') out.pop_back();
    return out;
}

std::string reading_prompt(const nlohmann::json &res, const std::string &template_text,
                           const std::string &lang) {
    (void)res;
    return "You are reading analyzer data for an operator. Summarise in ≤ 150 words in " +
           std::string(lang == "zh" ? "Chinese" : "English") +
           ": the most important issue first, a likely cause only if the facts support one, and the next check to make. Use ONLY these facts; add no numbers.\n\nFACTS:\n" +
           template_text;
}

std::string status_text(const std::string &status, const std::string &lang) {
    static const std::map<std::string, std::pair<std::string, std::string>> m = {
        {"certified", {"通过（认证）", "Certified"}},
        {"conditional", {"有条件通过", "Conditional"}},
        {"failed", {"未通过", "Not certified"}},
        {"insufficient", {"数据不足，无法认证", "Insufficient data"}},
    };
    auto it = m.find(status);
    if (it == m.end()) return status;
    return lang == "zh" ? it->second.first : it->second.second;
}

std::string cert_template(const std::string &dev, const std::string &comp,
                          const nlohmann::json &stats, const nlohmann::json &cert,
                          double window, int unmatched, const std::string &lang) {
    std::ostringstream wss;
    wss << window;
    std::string window_s = wss.str();
    // Python %g formatting: drop trailing ".0".
    if (window_s.size() > 2 && window_s.substr(window_s.size() - 2) == ".0")
        window_s = window_s.substr(0, window_s.size() - 2);
    std::string status = jstr(cert, "status");
    char score_buf[32];
    std::snprintf(score_buf, sizeof(score_buf), "%.0f", jf64(cert, "score"));
    std::string head = t(lang,
                         dev + " · " + comp + "：" + status_text(status, "zh") +
                             "（判据通过率 " + score_buf + "%）。",
                         dev + " · " + comp + ": " + status_text(status, "en") +
                             " (criteria passed " + score_buf + "%).");
    std::string basis = t(lang,
                          "在线值取自数据分析数据：采样时刻前后 ±" + window_s + " 分钟内的测量值；" +
                              std::to_string(ji64(stats, "pairs")) + " 个样本成功配对，" +
                              std::to_string(unmatched) + " 个没有在线数据。",
                          "Online values come from the analysis data: measurements within ±" + window_s +
                              " min of the sampling time; " + std::to_string(ji64(stats, "pairs")) +
                              " sample(s) paired, " + std::to_string(unmatched) + " had no online data.");
    std::vector<std::string> lines = {head, basis, ""};
    if (cert.contains("checks") && cert["checks"].is_array())
        for (const auto &k : cert["checks"])
            lines.push_back((k.value("ok", false) ? "✓ " : "✗ ") + jstr(k, lang));
    if (status == "conditional") {
        lines.push_back("");
        lines.push_back(t(lang, "精度指标合格，但存在系统偏差/漂移，建议校准或排查后复核。",
                          "Accuracy criteria pass, but there is a systematic bias or drift — recalibrate or investigate, then re-check."));
    } else if (status == "failed") {
        lines.push_back("");
        lines.push_back(t(lang, "关键精度/覆盖指标未达标，不建议以该在线值替代化验值；请检查校准、采样同步与样品处理。",
                          "Key accuracy / coverage criteria are not met; do not use the online value in place of the lab value — check calibration, sampling synchronisation and sample handling."));
    } else if (status == "insufficient") {
        lines.push_back("");
        lines.push_back(t(lang, "请补充化验样本或确认样本时间与在线数据时间范围重叠。",
                          "Add lab samples or make sure the sample times overlap the online data."));
    }
    lines.push_back("");
    lines.push_back(jstr(cert["disclaimer"], lang));
    std::ostringstream ss;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) ss << "\n";
        ss << lines[i];
    }
    return ss.str();
}

std::string cert_prompt(const std::string &template_text, const std::string &lang) {
    return "Explain this lab-vs-online comparison result to a plant chemist in ≤ 120 words in " +
           std::string(lang == "zh" ? "Chinese" : "English") +
           ": what the verdict means, the main reason, and one concrete next step. Use ONLY these facts; add no numbers; keep the disclaimer meaning.\n\nFACTS:\n" +
           template_text;
}

}  // namespace aims::ai_gen
