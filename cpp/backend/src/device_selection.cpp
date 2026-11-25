// Device search & selection — see device_selection.h.
#include "device_selection.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

#include "ts_profiler.h"

namespace aims::devsel {

// Forward declarations: defined below the anonymous namespace.
std::string normalize(const std::string &text);
std::string canon_component(const nlohmann::json &name);
std::string component_display(const std::string &key);

namespace {

// ---- UTF-8 helpers --------------------------------------------------------
size_t utf8_decode(const std::string &s, size_t i, uint32_t &cp) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { cp = c; return 1; }
    if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
        cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
        return 2;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
        cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
             (static_cast<unsigned char>(s[i + 2]) & 0x3F);
        return 3;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
        cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
             ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
             (static_cast<unsigned char>(s[i + 3]) & 0x3F);
        return 4;
    }
    cp = 0xFFFD;
    return 1;
}
void utf8_encode(uint32_t cp, std::string &out) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}
bool is_ascii_str(const std::string &s) {
    for (unsigned char c : s)
        if (c >= 128) return false;
    return true;
}
std::string lower_ascii(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}
std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
std::string join_str(const std::vector<std::string> &items, const std::string &sep = ", ") {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += sep;
        out += items[i];
    }
    return out;
}
bool is_word_char_lo(uint32_t cp) {  // [a-z0-9_-] after normalisation
    return (cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9') || cp == '_' || cp == '-';
}
bool is_word_char_loose(uint32_t cp) {  // [a-z0-9] for _term_in
    return (cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9');
}

// ---- vocabulary -----------------------------------------------------------
// canonical key -> (display name, aliases)
const std::vector<std::pair<std::string, std::pair<std::string, std::vector<std::string>>>> kComponents = {
    {"nitrogen", {"Nitrogen", {"nitrogen", "n2", "氮气", "氮"}}},
    {"oxygen", {"Oxygen", {"oxygen", "o2", "氧气"}}},
    {"carbon monoxide", {"Carbon Monoxide", {"carbon monoxide", "co", "一氧化碳"}}},
    {"carbon dioxide", {"Carbon Dioxide", {"carbon dioxide", "co2", "二氧化碳"}}},
    {"methane", {"Methane", {"methane", "ch4", "甲烷"}}},
    {"ethylene", {"Ethylene", {"ethylene", "c2h4", "乙烯"}}},
    {"propylene", {"Propylene", {"propylene", "c3h6", "丙烯"}}},
    {"ethane", {"Ethane", {"ethane", "c2h6", "乙烷"}}},
    {"propane", {"Propane", {"propane", "c3h8", "丙烷"}}},
    {"hydrogen", {"Hydrogen", {"hydrogen", "h2", "氢气", "氢"}}},
    {"hydrogen sulfide", {"Hydrogen Sulfide", {"hydrogen sulfide", "hydrogen sulphide", "h2s", "硫化氢"}}},
    {"1,3-butadiene", {"1,3-Butadiene", {"1,3-butadiene", "butadiene", "丁二烯"}}},
    {"all butenes", {"All Butenes", {"all butenes", "butenes", "丁烯"}}},
    {"all pentenes", {"All Pentenes", {"all pentenes", "pentenes", "戊烯"}}},
    {"isobutane", {"Isobutane", {"isobutane", "i-butane", "异丁烷"}}},
    {"n-butane", {"n-Butane", {"n-butane", "正丁烷"}}},
    {"isopentane", {"Isopentane", {"isopentane", "i-pentane", "异戊烷"}}},
    {"n-pentane", {"n-Pentane", {"n-pentane", "正戊烷"}}},
    {"hexane+", {"Hexane+", {"hexane+", "hexane", "c6+", "己烷"}}},
};
const std::map<std::string, std::vector<std::string>> kStatusAliases = {
    {"online", {"online", "在线", "运行中"}},
    {"offline", {"offline", "离线", "掉线"}},
    {"fault", {"fault", "faulty", "故障"}},
    {"warning", {"warning", "告警", "报警", "预警"}},
};
const std::map<std::string, std::vector<std::string>> kTypeAliases = {
    {"GC", {"gc", "gas chromatograph", "chromatograph", "气相色谱", "色谱"}},
    {"FTIR", {"ftir", "傅里叶", "红外光谱"}},
    {"IR", {"ir", "infrared", "红外"}},
    {"MS", {"ms", "mass spectrometer", "mass spec", "质谱"}},
    {"UV", {"uv", "紫外"}},
};
const std::map<std::string, std::vector<std::string>> kProtocolAliases = {
    {"Modbus TCP", {"modbus tcp", "modbustcp", "modbus"}},
    {"OPC UA", {"opc ua", "opc-ua", "opcua"}},
    {"MQTT", {"mqtt"}},
    {"REST API", {"rest api"}},
    {"HART", {"hart"}},
};
const std::set<std::string> kStopEn = {
    "a", "an", "the", "of", "for", "with", "that", "which", "who", "and", "or", "to",
    "me", "my", "find", "search", "show", "list", "give", "get", "need", "want",
    "device", "devices", "analyzer", "analyzers", "analyser", "analysers", "unit",
    "units", "can", "could", "please", "is", "are", "any", "all", "measure",
    "measures", "measuring", "recommend", "select", "selection", "best", "good",
    "i", "we", "you", "it", "in", "on", "at", "by"};
// Sorted longest-first (Python _STOP_CN is pre-sorted by len desc).
const std::vector<std::string> kStopCn = {
    "请帮我", "找一下", "有哪些", "有没有", "能够测", "可以测", "请问", "帮我", "找出", "找到", "查一下", "查找", "搜索", "检索", "一下", "哪些", "哪个", "哪台", "设备", "分析仪", "仪器", "一台", "一个", "能测", "可测", "测量", "推荐", "选型", "选择", "需要", "想要", "适合", "所有", "全部", "现在", "目前", "当前", "状态", "并且", "而且", "或者", "请", "的", "和", "与", "及", "我",
};

// [(alias, (canonical keys...))] sorted longest alias first.
using AliasList = std::vector<std::pair<std::string, std::vector<std::string>>>;
AliasList build_alias_list(const std::map<std::string, std::vector<std::string>> &table,
                           bool include_key = false) {
    std::map<std::string, std::vector<std::string>> by_alias;
    for (const auto &kv : table) {
        std::vector<std::string> names = kv.second;
        if (include_key) names.push_back(kv.first);
        for (const auto &a : names) {
            std::string na = normalize(a);
            if (na.empty()) continue;
            auto &keys = by_alias[na];
            if (std::find(keys.begin(), keys.end(), kv.first) == keys.end())
                keys.push_back(kv.first);
        }
    }
    AliasList out(by_alias.begin(), by_alias.end());
    // Sort by (-code-point length, alias), like Python's (-len(alias), alias).
    auto cp_len = [](const std::string &s) {
        size_t n = 0;
        for (size_t i = 0; i < s.size();) {
            uint32_t cp = 0;
            i += utf8_decode(s, i, cp);
            ++n;
        }
        return n;
    };
    std::sort(out.begin(), out.end(), [&](const auto &a, const auto &b) {
        size_t la = cp_len(a.first), lb = cp_len(b.first);
        if (la != lb) return la > lb;
        return a.first < b.first;
    });
    return out;
}

const AliasList &comp_aliases() {
    static AliasList list = [] {
        std::map<std::string, std::vector<std::string>> table;
        for (const auto &c : kComponents) table[c.first] = c.second.second;
        return build_alias_list(table, true);
    }();
    return list;
}
const AliasList &status_aliases() {
    static AliasList list = build_alias_list(kStatusAliases);
    return list;
}
const AliasList &type_aliases() {
    static AliasList list = build_alias_list(kTypeAliases);
    return list;
}
const AliasList &proto_aliases() {
    static AliasList list = build_alias_list(kProtocolAliases);
    return list;
}
const std::map<std::string, std::string> &alias_to_comp() {
    static std::map<std::string, std::string> m = [] {
        std::map<std::string, std::string> out;
        for (const auto &kv : comp_aliases())
            if (!kv.second.empty()) out[kv.first] = kv.second[0];
        return out;
    }();
    return m;
}

// Find every alias in `text`; return (canonical keys in order found, text
// with the matched spans blanked out).
std::pair<std::vector<std::string>, std::string> extract(std::string text,
                                                         const AliasList &alias_list) {
    std::vector<std::string> found;
    for (const auto &kv : alias_list) {
        const std::string &alias = kv.first;
        bool hit = false;
        if (is_ascii_str(alias)) {
            size_t pos = 0;
            while (true) {
                size_t p = text.find(alias, pos);
                if (p == std::string::npos) break;
                // (?<![a-z0-9_-]) ... (?![a-z0-9_-])
                bool before_ok = true, after_ok = true;
                if (p > 0) {
                    uint32_t cp = 0;
                    // char before p: decode the code point ending at p-1
                    size_t start = p - 1;
                    while (start > 0 &&
                           (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80)
                        --start;
                    utf8_decode(text, start, cp);
                    before_ok = !is_word_char_lo(cp);
                }
                size_t after = p + alias.size();
                if (after < text.size()) {
                    uint32_t cp = 0;
                    utf8_decode(text, after, cp);
                    after_ok = !is_word_char_lo(cp);
                }
                if (before_ok && after_ok) {
                    text.replace(p, alias.size(), " ");
                    hit = true;
                    pos = p + 1;
                } else {
                    pos = p + 1;
                }
            }
        } else {
            if (text.find(alias) != std::string::npos) {
                size_t pos = 0;
                while ((pos = text.find(alias, pos)) != std::string::npos) {
                    text.replace(pos, alias.size(), " ");
                    pos += 1;
                }
                hit = true;
            }
        }
        if (hit)
            for (const auto &k : kv.second)
                if (std::find(found.begin(), found.end(), k) == found.end())
                    found.push_back(k);
    }
    return {found, text};
}

std::vector<std::string> split_values(const nlohmann::json &value) {
    std::vector<std::string> raw;
    if (value.is_null()) return raw;
    if (value.is_array()) {
        for (const auto &v : value) raw.push_back(v.is_string() ? v.get<std::string>() : v.dump());
    } else if (value.is_string()) {
        std::string s = value.get<std::string>();
        std::string cur;
        for (size_t i = 0; i < s.size();) {
            uint32_t cp = 0;
            size_t n = utf8_decode(s, i, cp);
            std::string ch = s.substr(i, n);
            if (ch == ";" || ch == "；" || ch == "|" || ch == "、" || ch == "\n") {
                raw.push_back(cur);
                cur.clear();
            } else {
                cur += ch;
            }
            i += n;
        }
        raw.push_back(cur);
    } else {
        raw.push_back(value.dump());
    }
    std::vector<std::string> out;
    for (auto &v : raw) {
        std::string t = trim(v);
        if (!t.empty()) out.push_back(t);
    }
    return out;
}

std::vector<std::string> clean_terms(const std::string &text) {
    std::vector<std::string> terms;
    std::string cjk_text = text;
    for (const auto &sw : kStopCn) {
        size_t pos = 0;
        while ((pos = cjk_text.find(sw, pos)) != std::string::npos) {
            cjk_text.replace(pos, sw.size(), " ");
            pos += 1;
        }
    }
    // CJK runs of length >= 2.
    size_t i = 0;
    while (i < cjk_text.size()) {
        uint32_t cp = 0;
        size_t n = utf8_decode(cjk_text, i, cp);
        if (cp >= 0x4E00 && cp <= 0x9FFF) {
            size_t j = i;
            std::string run;
            size_t run_len = 0;
            while (j < cjk_text.size()) {
                uint32_t c2 = 0;
                size_t n2 = utf8_decode(cjk_text, j, c2);
                if (c2 < 0x4E00 || c2 > 0x9FFF) break;
                run += cjk_text.substr(j, n2);
                ++run_len;
                j += n2;
            }
            if (run_len >= 2 && std::find(terms.begin(), terms.end(), run) == terms.end())
                terms.push_back(run);
            i = j;
        } else {
            i += n;
        }
    }
    // ASCII tokens: [a-z0-9][a-z0-9_\-\./:]*
    i = 0;
    while (i < text.size()) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!alnum) {
            ++i;
            continue;
        }
        size_t j = i + 1;
        while (j < text.size()) {
            unsigned char d = static_cast<unsigned char>(text[j]);
            bool ok = (d >= 'a' && d <= 'z') || (d >= '0' && d <= '9') || d == '_' || d == '-' ||
                      d == '.' || d == '/' || d == ':';
            if (!ok) break;
            ++j;
        }
        std::string tok = text.substr(i, j - i);
        size_t a = tok.find_first_not_of("-_./:");
        size_t b = tok.find_last_not_of("-_./:");
        std::string stripped = (a == std::string::npos) ? "" : tok.substr(a, b - a + 1);
        if (!stripped.empty() && !kStopEn.count(stripped) &&
            std::find(terms.begin(), terms.end(), stripped) == terms.end())
            terms.push_back(stripped);
        i = j;
    }
    return terms;
}

std::string low(const nlohmann::json &v) {
    if (v.is_null()) return "";
    if (v.is_string()) return normalize(v.get<std::string>());
    return normalize(v.dump());
}

std::vector<std::string> comp_names(const nlohmann::json &profile) {
    std::vector<std::string> out;
    if (!profile.contains("components") || !profile["components"].is_array()) return out;
    for (const auto &c : profile["components"]) {
        std::string n;
        if (c.is_object()) {
            if (c.contains("name") && !c["name"].is_null()) n = c["name"].get<std::string>();
        } else if (c.is_string()) {
            n = c.get<std::string>();
        } else {
            n = c.dump();
        }
        if (!n.empty() && n != "None") out.push_back(n);
    }
    return out;
}

std::set<std::string> comp_keys(const nlohmann::json &profile) {
    std::set<std::string> out;
    for (const auto &n : comp_names(profile)) out.insert(canon_component(nlohmann::json(n)));
    return out;
}

std::set<std::string> data_keys(const nlohmann::json &profile) {
    std::set<std::string> out;
    if (!profile.contains("components_with_data") || !profile["components_with_data"].is_array())
        return out;
    for (const auto &n : profile["components_with_data"])
        if (n.is_string()) out.insert(canon_component(n));
    return out;
}

bool type_matches(const nlohmann::json &profile, const std::vector<std::string> &types) {
    std::string at = low(profile.value("analyzer_type", nlohmann::json(nullptr)));
    std::string mn = low(profile.value("model_name", nlohmann::json(nullptr)));
    for (const auto &t : types) {
        std::string tl = normalize(t);
        if (!tl.empty() && (at == tl || (!mn.empty() && mn.rfind(tl, 0) == 0))) return true;
    }
    return false;
}

bool protocol_matches(const nlohmann::json &profile, const std::vector<std::string> &protocols) {
    std::string pr = low(profile.value("protocol", nlohmann::json(nullptr)));
    for (const auto &p : protocols) {
        std::string lp = normalize(p);
        if (!lp.empty() && pr.find(lp) != std::string::npos) return true;
    }
    return false;
}

std::map<std::string, std::string> searchable(const nlohmann::json &profile) {
    auto names = comp_names(profile);
    std::vector<std::string> parts;
    for (const auto &n : names) parts.push_back(normalize(n));
    for (const auto &n : names) parts.push_back(canon_component(nlohmann::json(n)));
    std::string comp_blob = join_str(parts, " | ");
    std::string asset = normalize((profile.contains("asset_code") && !profile["asset_code"].is_null()
                                       ? profile["asset_code"].get<std::string>()
                                       : "") +
                                  " " +
                                  (profile.contains("asset_name") && !profile["asset_name"].is_null()
                                       ? profile["asset_name"].get<std::string>()
                                       : ""));
    std::string gws;
    if (profile.contains("gateways") && profile["gateways"].is_array()) {
        std::vector<std::string> g;
        for (const auto &x : profile["gateways"])
            if (x.is_string()) g.push_back(x.get<std::string>());
        gws = join_str(g, " ");
    }
    return {{"device_code", low(profile.value("device_code", nlohmann::json(nullptr)))},
            {"name", low(profile.value("name", nlohmann::json(nullptr)))},
            {"model_name", low(profile.value("model_name", nlohmann::json(nullptr)))},
            {"manufacturer", low(profile.value("manufacturer", nlohmann::json(nullptr)))},
            {"location", low(profile.value("location", nlohmann::json(nullptr)))},
            {"ip_address", low(profile.value("ip_address", nlohmann::json(nullptr)))},
            {"analyzer_type", low(profile.value("analyzer_type", nlohmann::json(nullptr)))},
            {"components", comp_blob},
            {"asset", asset},
            {"gateways", normalize(gws)},
            {"protocol", low(profile.value("protocol", nlohmann::json(nullptr)))},
            {"status", low(profile.value("status", nlohmann::json(nullptr)))}};
}

bool term_in(const std::string &term, const std::string &text) {
    if (term.size() <= 2 && is_ascii_str(term)) {
        // (?<![a-z0-9])term
        size_t pos = 0;
        while ((pos = text.find(term, pos)) != std::string::npos) {
            if (pos == 0) return true;
            size_t start = pos - 1;
            while (start > 0 && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) --start;
            uint32_t cp = 0;
            utf8_decode(text, start, cp);
            if (!is_word_char_loose(cp)) return true;
            pos += 1;
        }
        return false;
    }
    return text.find(term) != std::string::npos;
}

const std::vector<std::pair<std::string, int>> kFieldWeights = {
    {"name", 35}, {"model_name", 30}, {"manufacturer", 20}, {"location", 20},
    {"ip_address", 15}, {"analyzer_type", 15}, {"components", 15}, {"asset", 15},
    {"gateways", 15}, {"protocol", 10}, {"status", 5},
};

nlohmann::json reason(const std::string &code, bool ok, const std::string &zh,
                      const std::string &en) {
    return {{"code", code}, {"ok", ok}, {"zh", zh}, {"en", en}};
}

std::string fit_of(const std::vector<std::string> &required,
                   const std::vector<std::string> &covered) {
    if (required.empty()) return "n/a";
    if (covered.size() == required.size()) return "full";
    return covered.empty() ? "none" : "partial";
}

double keyword_hit(const nlohmann::json &profile, const std::vector<std::string> &keywords) {
    if (keywords.empty()) return 0.0;
    auto f = searchable(profile);
    std::string blob = f["device_code"] + " " + f["name"] + " " + f["model_name"] + " " +
                       f["manufacturer"] + " " + f["location"];
    int hit = 0;
    for (const auto &k : keywords)
        if (term_in(k, blob)) ++hit;
    return static_cast<double>(hit) / keywords.size();
}

struct Signal {
    double possible = 0;
    double earned = 0;
    std::vector<nlohmann::json> reasons;
};

Signal cert_signal(const nlohmann::json &profile, const std::vector<std::string> &covered) {
    Signal out;
    nlohmann::json certs = profile.value("certifications", nlohmann::json::object());
    std::vector<std::pair<std::string, nlohmann::json>> relevant;
    if (certs.is_object()) {
        for (const auto &k : covered) {
            if (!certs.contains(k)) continue;
            const auto &c = certs[k];
            std::string st = c.value("status", "");
            if (st == "certified" || st == "conditional" || st == "failed")
                relevant.emplace_back(k, c);
        }
    }
    if (relevant.empty()) return out;
    static const std::map<std::string, double> credit = {
        {"certified", 1.0}, {"conditional", 0.5}, {"failed", 0.0}};
    double sum = 0;
    for (const auto &kv : relevant) {
        bool expired = kv.second.value("expired", false);
        sum += expired ? 0.3 : credit.at(kv.second["status"].get<std::string>());
    }
    double share = sum / relevant.size();
    std::vector<std::string> names;
    for (const auto &kv : relevant) names.push_back(component_display(kv.first));
    std::set<std::string> tag_set;
    for (const auto &kv : relevant) {
        std::string tag = kv.second["status"].get<std::string>();
        if (kv.second.value("expired", false)) tag += "(expired)";
        tag_set.insert(tag);
    }
    std::vector<std::string> tags(tag_set.begin(), tag_set.end());
    bool ok = share >= 0.99;
    out.possible = 8.0;
    out.earned = 8.0 * share;
    out.reasons.push_back(reason("certification", ok,
                                "化验认证：" + join_str(names) + " — " + join_str(tags, "/"),
                                "Lab certification: " + join_str(names) + " — " + join_str(tags, "/")));
    return out;
}

Signal cost_signal(const nlohmann::json &profile) {
    Signal out;
    static const std::map<std::string, double> penalty = {
        {"high_maintenance_ratio", 4.0}, {"corrective_heavy", 4.0}, {"negative_roi", 4.0}};
    static const std::map<std::string, std::pair<std::string, std::string>> text = {
        {"high_maintenance_ratio", {"维护成本占比偏高", "high maintenance-cost ratio"}},
        {"corrective_heavy", {"故障性工单占比偏高", "mostly corrective work orders"}},
        {"negative_roi", {"按当前收益估算 ROI 为负", "negative ROI at the current benefit estimate"}},
        {"near_end_of_life", {"账面净值接近折旧期末", "near the end of its depreciation life"}},
    };
    std::vector<std::string> flags;
    if (profile.contains("roi_flags") && profile["roi_flags"].is_array())
        for (const auto &f : profile["roi_flags"])
            if (f.is_string()) flags.push_back(f.get<std::string>());
    std::vector<std::string> penalized;
    for (const auto &f : flags)
        if (penalty.count(f)) penalized.push_back(f);
    if (!penalized.empty()) {
        double pen = 0;
        for (const auto &f : penalized) pen += penalty.at(f);
        pen = std::min(6.0, pen);
        out.possible = 6.0;
        out.earned = 6.0 - pen;
        std::vector<std::string> zh, en;
        for (const auto &f : penalized) {
            zh.push_back(text.at(f).first);
            en.push_back(text.at(f).second);
        }
        out.reasons.push_back(reason("cost_health", pen == 0,
                                    "维护成本健康度提示：" + join_str(zh, "、"),
                                    "Maintenance cost flags: " + join_str(en)));
    }
    if (std::find(flags.begin(), flags.end(), "near_end_of_life") != flags.end()) {
        auto t = text.at("near_end_of_life");
        out.reasons.push_back(reason("near_end_of_life", true, t.first, t.second));
    }
    return out;
}

int cert_link_count(const nlohmann::json &profile) {
    int n = 0;
    if (profile.contains("certifications") && profile["certifications"].is_object()) {
        for (auto it = profile["certifications"].begin(); it != profile["certifications"].end(); ++it) {
            std::string st = it.value().value("status", "");
            if (st == "certified" || st == "conditional" || st == "failed") ++n;
        }
    }
    return n;
}

std::optional<std::string> cert_link_detail(const nlohmann::json &profile) {
    std::vector<std::string> pairs;
    if (profile.contains("certifications") && profile["certifications"].is_object()) {
        for (auto it = profile["certifications"].begin(); it != profile["certifications"].end(); ++it) {
            std::string st = it.value().value("status", "");
            if (st == "certified" || st == "conditional" || st == "failed") {
                std::string name = it.value().contains("component_name") &&
                                           it.value()["component_name"].is_string()
                                       ? it.value()["component_name"].get<std::string>()
                                       : it.key();
                pairs.push_back(name + ":" + st);
            }
        }
    }
    std::sort(pairs.begin(), pairs.end());
    if (pairs.size() > 5) pairs.resize(5);
    if (pairs.empty()) return std::nullopt;
    return join_str(pairs);
}

std::pair<int, int> tier_of(const nlohmann::json &r) {
    static const std::map<std::string, int> fit_order = {
        {"full", 0}, {"partial", 1}, {"n/a", 0}, {"none", 2}};
    std::string fit = r.value("fit", "");
    int tier = fit_order.count(fit) ? fit_order.at(fit) : 0;
    int type_bad = (r.contains("type_ok") && !r["type_ok"].is_null() && !r["type_ok"].get<bool>()) ? 1 : 0;
    return {tier, type_bad};
}

}  // namespace

std::string normalize(const std::string &text) {
    // NFKC approximation: full-width ASCII -> ASCII, ideographic space -> space.
    std::string out;
    size_t i = 0;
    while (i < text.size()) {
        uint32_t cp = 0;
        size_t n = utf8_decode(text, i, cp);
        if (cp == 0x3000) {
            out.push_back(' ');
        } else if (cp >= 0xFF01 && cp <= 0xFF5E) {
            out.push_back(static_cast<char>(cp - 0xFEE0));
        } else if (cp >= 'A' && cp <= 'Z') {
            out.push_back(static_cast<char>(cp - 'A' + 'a'));
        } else {
            out.append(text.substr(i, n));
        }
        i += n;
    }
    // Collapse whitespace.
    std::string collapsed;
    bool in_ws = false;
    for (char c : out) {
        bool ws = c == ' ' || c == '\t' || c == '\n' || c == '\r';
        if (ws) {
            if (!in_ws) collapsed.push_back(' ');
            in_ws = true;
        } else {
            collapsed.push_back(c);
            in_ws = false;
        }
    }
    return trim(collapsed);
}

std::string canon_component(const nlohmann::json &name) {
    std::string n = name.is_string() ? normalize(name.get<std::string>()) : normalize(name.dump());
    // Drop a trailing unit in brackets, e.g. "H2S (ppm)".
    // Python: re.sub(r"\s*[\(\[（].*?[\)\]）]\s*$", "", n)
    size_t len = n.size();
    for (size_t p = 0; p < len;) {
        uint32_t cp = 0;
        size_t pn = utf8_decode(n, p, cp);
        bool open = cp == '(' || cp == '[' || cp == 0xFF08;  // （ U+FF08
        if (!open) {
            p += pn;
            continue;
        }
        // Try every closer after p (shortest first, like the lazy regex).
        for (size_t c = p + pn; c < len;) {
            uint32_t cp2 = 0;
            size_t cn = utf8_decode(n, c, cp2);
            bool close = cp2 == ')' || cp2 == ']' || cp2 == 0xFF09;  // ） U+FF09
            if (close) {
                size_t after = c + cn;
                bool rest_ws = true;
                for (size_t k = after; k < len; ++k)
                    if (n[k] != ' ' && n[k] != '\t' && n[k] != '\n' && n[k] != '\r') {
                        rest_ws = false;
                        break;
                    }
                if (rest_ws) {
                    size_t strip_from = p;
                    while (strip_from > 0 &&
                           (n[strip_from - 1] == ' ' || n[strip_from - 1] == '\t'))
                        --strip_from;
                    return trim(n.substr(0, strip_from));
                }
            }
            c += cn;
        }
        p += pn;
    }
    auto it = alias_to_comp().find(n);
    return it != alias_to_comp().end() ? it->second : n;
}

std::string component_display(const std::string &key) {
    for (const auto &c : kComponents)
        if (c.first == key) return c.second.first;
    return key;
}

nlohmann::json parse_query(const std::optional<std::string> &q) {
    std::string text = normalize(q.value_or(""));
    auto [comps, t1] = extract(text, comp_aliases());
    auto [protos, t2] = extract(t1, proto_aliases());
    auto [types, t3] = extract(t2, type_aliases());
    auto [statuses, t4] = extract(t3, status_aliases());
    nlohmann::json out;
    out["terms"] = clean_terms(t4);
    out["components"] = comps;
    out["statuses"] = statuses;
    out["analyzer_types"] = types;
    out["protocols"] = protos;
    return out;
}

bool has_facets(const nlohmann::json &parsed) {
    auto non_empty = [](const nlohmann::json &p, const std::string &k) {
        return p.contains(k) && p[k].is_array() && !p[k].empty();
    };
    return non_empty(parsed, "components") || non_empty(parsed, "statuses") ||
           non_empty(parsed, "analyzer_types") || non_empty(parsed, "protocols");
}

nlohmann::json merge_filters(const nlohmann::json &parsed, const nlohmann::json &status,
                             const nlohmann::json &analyzer_type, const nlohmann::json &component,
                             const nlohmann::json &protocol) {
    nlohmann::json out = parsed;
    if (!out.contains("terms")) out["terms"] = nlohmann::json::array();
    if (!out.contains("components")) out["components"] = nlohmann::json::array();
    if (!out.contains("statuses")) out["statuses"] = nlohmann::json::array();
    if (!out.contains("analyzer_types")) out["analyzer_types"] = nlohmann::json::array();
    if (!out.contains("protocols")) out["protocols"] = nlohmann::json::array();
    auto add = [&](const std::string &key, const std::string &val) {
        if (val.empty()) return;
        for (const auto &v : out[key])
            if (v.is_string() && v.get<std::string>() == val) return;
        out[key].push_back(val);
    };
    for (const auto &v : split_values(status)) {
        auto [st, _] = extract(normalize(v), status_aliases());
        add("statuses", st.empty() ? normalize(v) : st[0]);
    }
    for (const auto &v : split_values(analyzer_type)) {
        auto [ty, _] = extract(normalize(v), type_aliases());
        if (!ty.empty()) {
            for (const auto &t : ty) add("analyzer_types", t);
        } else {
            std::string up;
            for (char c : trim(v))
                up.push_back((c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c);
            add("analyzer_types", up);
        }
    }
    for (const auto &v : split_values(component)) add("components", canon_component(nlohmann::json(v)));
    for (const auto &v : split_values(protocol)) {
        auto [pr, _] = extract(normalize(v), proto_aliases());
        add("protocols", pr.empty() ? trim(v) : pr[0]);
    }
    return out;
}

nlohmann::json describe_parsed(const nlohmann::json &parsed) {
    nlohmann::json out;
    out["terms"] = parsed.value("terms", nlohmann::json::array());
    std::vector<std::string> comps;
    if (parsed.contains("components"))
        for (const auto &k : parsed["components"])
            if (k.is_string()) comps.push_back(component_display(k.get<std::string>()));
    out["components"] = comps;
    out["statuses"] = parsed.value("statuses", nlohmann::json::array());
    out["analyzer_types"] = parsed.value("analyzer_types", nlohmann::json::array());
    out["protocols"] = parsed.value("protocols", nlohmann::json::array());
    return out;
}

nlohmann::json to_hit(const nlohmann::json &profile, double score,
                      const std::vector<std::string> &matched_in) {
    nlohmann::json h;
    h["id"] = profile.value("id", nlohmann::json(nullptr));
    h["device_code"] = profile.value("device_code", nlohmann::json(nullptr));
    h["name"] = profile.value("name", nlohmann::json(nullptr));
    h["status"] = profile.contains("status") && !profile["status"].is_null()
                      ? profile["status"].get<std::string>()
                      : "offline";
    double health = 0;
    if (profile.contains("health_score") && !profile["health_score"].is_null())
        health = profile["health_score"].get<double>();
    h["health_score"] = health;
    h["protocol"] = profile.value("protocol", nlohmann::json(nullptr));
    h["location"] = profile.value("location", nlohmann::json(nullptr));
    h["ip_address"] = profile.value("ip_address", nlohmann::json(nullptr));
    h["model_name"] = profile.value("model_name", nlohmann::json(nullptr));
    h["manufacturer"] = profile.value("manufacturer", nlohmann::json(nullptr));
    h["analyzer_type"] = profile.value("analyzer_type", nlohmann::json(nullptr));
    h["components"] = comp_names(profile);
    std::vector<std::string> gws;
    if (profile.contains("gateways") && profile["gateways"].is_array())
        for (const auto &g : profile["gateways"])
            if (g.is_string()) gws.push_back(g.get<std::string>());
    h["gateways"] = gws;
    h["asset_code"] = profile.value("asset_code", nlohmann::json(nullptr));
    h["active_alarms"] = profile.value("active_alarms", 0);
    h["open_work_orders"] = profile.value("open_work_orders", 0);
    h["points_24h"] = profile.value("points_24h", 0);
    h["lab_samples"] = profile.value("lab_samples", 0);
    h["score"] = tsprof::py_round(score, 1);
    h["matched_in"] = matched_in;
    return h;
}

std::optional<std::pair<double, std::vector<std::string>>> search_score(
    const nlohmann::json &profile, const nlohmann::json &parsed) {
    auto keys = comp_keys(profile);
    std::vector<std::string> req_comps, statuses, types, protos, terms;
    if (parsed.contains("components"))
        for (const auto &v : parsed["components"])
            if (v.is_string()) req_comps.push_back(v.get<std::string>());
    if (parsed.contains("statuses"))
        for (const auto &v : parsed["statuses"])
            if (v.is_string()) statuses.push_back(v.get<std::string>());
    if (parsed.contains("analyzer_types"))
        for (const auto &v : parsed["analyzer_types"])
            if (v.is_string()) types.push_back(v.get<std::string>());
    if (parsed.contains("protocols"))
        for (const auto &v : parsed["protocols"])
            if (v.is_string()) protos.push_back(v.get<std::string>());
    if (parsed.contains("terms"))
        for (const auto &v : parsed["terms"])
            if (v.is_string()) terms.push_back(v.get<std::string>());

    for (const auto &req : req_comps)
        if (!keys.count(req)) return std::nullopt;
    if (!statuses.empty() &&
        std::find(statuses.begin(), statuses.end(), low(profile.value("status", nlohmann::json(nullptr)))) ==
            statuses.end())
        return std::nullopt;
    if (!types.empty() && !type_matches(profile, types)) return std::nullopt;
    if (!protos.empty() && !protocol_matches(profile, protos)) return std::nullopt;

    double score = 10.0 * req_comps.size() + 5.0 * statuses.size() + 8.0 * types.size() +
                   5.0 * protos.size();
    std::vector<std::string> matched;
    if (!req_comps.empty()) matched.push_back("component");
    if (!statuses.empty()) matched.push_back("status");
    if (!types.empty()) matched.push_back("type");
    if (!protos.empty()) matched.push_back("protocol");

    auto fields = searchable(profile);
    for (const auto &term : terms) {
        int best = 0;
        std::optional<std::string> best_field;
        const std::string &code = fields["device_code"];
        if (code == term) {
            best = 100;
            best_field = "device_code";
        } else if (!code.empty() && code.rfind(term, 0) == 0) {
            best = 70;
            best_field = "device_code";
        } else if (code.find(term) != std::string::npos) {
            best = 50;
            best_field = "device_code";
        }
        for (const auto &fw : kFieldWeights) {
            if (fw.second > best && term_in(term, fields[fw.first])) {
                best = fw.second;
                best_field = fw.first;
            }
        }
        if (!best_field) return std::nullopt;
        score += best;
        if (std::find(matched.begin(), matched.end(), *best_field) == matched.end())
            matched.push_back(*best_field);
    }
    return std::make_pair(score, matched);
}

std::pair<int, nlohmann::json> search(const nlohmann::json &profiles,
                                      const nlohmann::json &parsed, int limit) {
    std::vector<std::tuple<double, nlohmann::json, std::vector<std::string>>> scored;
    if (profiles.is_array()) {
        for (const auto &p : profiles) {
            auto r = search_score(p, parsed);
            if (r) scored.emplace_back(r->first, p, r->second);
        }
    }
    std::stable_sort(scored.begin(), scored.end(),
                     [](const auto &a, const auto &b) {
                         if (std::get<0>(a) != std::get<0>(b)) return std::get<0>(a) > std::get<0>(b);
                         std::string ca = std::get<1>(a).value("device_code", "");
                         std::string cb = std::get<1>(b).value("device_code", "");
                         return ca < cb;
                     });
    nlohmann::json hits = nlohmann::json::array();
    int lim = std::max(0, limit);
    for (int i = 0; i < static_cast<int>(scored.size()) && i < lim; ++i)
        hits.push_back(to_hit(std::get<1>(scored[i]), std::get<0>(scored[i]), std::get<2>(scored[i])));
    return {static_cast<int>(scored.size()), hits};
}

nlohmann::json build_requirement(const std::optional<std::string> &query,
                                 const nlohmann::json &components,
                                 const nlohmann::json &analyzer_type,
                                 const nlohmann::json &protocol, bool online_only,
                                 double min_health,
                                 const std::optional<std::string> &location) {
    auto parsed = merge_filters(parse_query(query), nullptr, analyzer_type, components, protocol);
    bool online = online_only;
    if (parsed.contains("statuses"))
        for (const auto &s : parsed["statuses"])
            if (s.is_string() && s.get<std::string>() == "online") online = true;
    nlohmann::json out;
    out["components"] = parsed["components"];
    out["analyzer_types"] = parsed["analyzer_types"];
    out["protocols"] = parsed["protocols"];
    out["online_only"] = online;
    out["min_health"] = std::max(0.0, std::min(100.0, min_health));
    out["location"] = normalize(location.value_or(""));
    out["keywords"] = parsed["terms"];
    return out;
}

nlohmann::json describe_requirement(const nlohmann::json &req) {
    nlohmann::json out;
    std::vector<std::string> comps;
    if (req.contains("components"))
        for (const auto &k : req["components"])
            if (k.is_string()) comps.push_back(component_display(k.get<std::string>()));
    out["components"] = comps;
    out["analyzer_types"] = req.value("analyzer_types", nlohmann::json::array());
    out["protocols"] = req.value("protocols", nlohmann::json::array());
    out["online_only"] = req.value("online_only", false);
    out["min_health"] = req.contains("min_health") && !req["min_health"].is_null()
                            ? req["min_health"].get<double>()
                            : 0.0;
    out["location"] = req.contains("location") && !req["location"].is_null() &&
                              !req["location"].get<std::string>().empty()
                          ? req["location"]
                          : nlohmann::json(nullptr);
    out["keywords"] = req.value("keywords", nlohmann::json::array());
    return out;
}

std::optional<nlohmann::json> score_device(const nlohmann::json &profile,
                                           const nlohmann::json &req, int min_points) {
    std::string status = low(profile.value("status", nlohmann::json(nullptr)));
    if (status.empty()) status = "offline";
    double health = 0;
    if (profile.contains("health_score") && !profile["health_score"].is_null())
        health = profile["health_score"].get<double>();
    if (req.value("online_only", false) && status != "online") return std::nullopt;
    if (health < (req.contains("min_health") && !req["min_health"].is_null()
                      ? req["min_health"].get<double>()
                      : 0.0))
        return std::nullopt;

    std::vector<nlohmann::json> reasons;
    double earned = 0, possible = 0;

    std::vector<std::string> required;
    if (req.contains("components"))
        for (const auto &v : req["components"])
            if (v.is_string()) required.push_back(v.get<std::string>());
    auto keys = comp_keys(profile);
    auto dkeys = data_keys(profile);
    std::vector<std::string> covered, missing;
    for (const auto &k : required) (keys.count(k) ? covered : missing).push_back(k);
    if (!required.empty()) {
        possible += 35;
        earned += 35.0 * covered.size() / required.size();
        if (missing.empty()) {
            std::vector<std::string> disp;
            for (const auto &k : covered) disp.push_back(component_display(k));
            reasons.push_back(reason("coverage", true, "覆盖全部所需组分：" + join_str(disp),
                                    "Covers all required components: " + join_str(disp)));
        } else {
            std::vector<std::string> disp;
            for (const auto &k : missing) disp.push_back(component_display(k));
            reasons.push_back(reason("coverage", false, "缺少组分：" + join_str(disp),
                                    "Missing components: " + join_str(disp)));
        }
    }

    possible += 20;
    earned += 20 * std::max(0.0, std::min(100.0, health)) / 100;
    {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.0f", health);
        reasons.push_back(reason("health", health >= 80, std::string("健康分 ") + buf,
                                std::string("Health score ") + buf));
    }

    possible += 15;
    static const std::map<std::string, double> status_points = {
        {"online", 15}, {"warning", 8}, {"offline", 3}, {"fault", 0}};
    earned += status_points.count(status) ? status_points.at(status) : 3;
    {
        static const std::map<std::string, std::string> zh_status = {
            {"online", "在线"}, {"offline", "离线"}, {"warning", "告警"}, {"fault", "故障"}};
        std::string zhs = zh_status.count(status) ? zh_status.at(status) : status;
        reasons.push_back(reason("status", status == "online", "当前状态：" + zhs,
                                "Status: " + status));
    }

    possible += 10;
    int points = profile.value("points_24h", 0);
    if (!required.empty()) {
        std::vector<std::string> ready;
        for (const auto &k : covered)
            if (dkeys.count(k)) ready.push_back(k);
        earned += 10.0 * ready.size() / required.size();
        bool data_ok = ready.size() == required.size();
        reasons.push_back(reason("data", data_ok,
                                data_ok ? "所需组分近24小时均有数据，可直接做AI分析"
                                        : "部分所需组分近24小时无数据，AI分析前需先导入数据",
                                data_ok ? "Recent data exists for every required component"
                                        : "Some required components have no data in the last 24h — import data before AI analysis"));
    } else {
        bool data_ok = points >= min_points;
        earned += data_ok ? 10 : (points > 0 ? 5 : 0);
        reasons.push_back(reason("data", data_ok,
                                points ? "近24小时有 " + std::to_string(points) + " 个数据点"
                                       : "近24小时无数据，AI分析前需先导入数据",
                                points ? std::to_string(points) + " data points in the last 24h"
                                       : "No data in the last 24h — import data before AI analysis"));
    }

    possible += 5;
    std::vector<nlohmann::json> comps;
    if (profile.contains("components") && profile["components"].is_array())
        for (const auto &c : profile["components"])
            if (c.is_object()) comps.push_back(c);
    if (!comps.empty()) {
        int bound = 0;
        for (const auto &c : comps)
            if (c.contains("gateway") && !c["gateway"].is_null() &&
                !c["gateway"].get<std::string>().empty())
                ++bound;
        earned += 5.0 * bound / comps.size();
        reasons.push_back(reason("comms", bound == static_cast<int>(comps.size()),
                                bound == static_cast<int>(comps.size())
                                    ? "TAG 均已绑定通讯网关"
                                    : std::to_string(comps.size() - bound) + " 个 TAG 未绑定网关",
                                bound == static_cast<int>(comps.size())
                                    ? "All TAGs bound to a gateway"
                                    : std::to_string(comps.size() - bound) +
                                          " TAG(s) not bound to a gateway"));
    }

    std::vector<std::string> types;
    if (req.contains("analyzer_types"))
        for (const auto &v : req["analyzer_types"])
            if (v.is_string()) types.push_back(v.get<std::string>());
    std::optional<bool> type_ok;
    if (!types.empty()) {
        possible += 15;
        type_ok = type_matches(profile, types);
        bool ok = *type_ok;
        earned += ok ? 15 : 0;
        reasons.push_back(reason("type", ok, (ok ? "分析仪类型匹配：" : "类型不匹配，需要：") + join_str(types),
                                (ok ? "Analyzer type matches: " : "Type mismatch, wanted: ") + join_str(types)));
    }
    std::vector<std::string> protos;
    if (req.contains("protocols"))
        for (const auto &v : req["protocols"])
            if (v.is_string()) protos.push_back(v.get<std::string>());
    if (!protos.empty()) {
        possible += 5;
        bool ok = protocol_matches(profile, protos);
        earned += ok ? 5 : 0;
        reasons.push_back(reason("protocol", ok, (ok ? "通讯协议匹配：" : "协议不匹配，需要：") + join_str(protos),
                                (ok ? "Protocol matches: " : "Protocol mismatch, wanted: ") + join_str(protos)));
    }
    std::string loc = req.contains("location") && !req["location"].is_null()
                          ? req["location"].get<std::string>()
                          : "";
    if (!loc.empty()) {
        possible += 5;
        bool ok = low(profile.value("location", nlohmann::json(nullptr))).find(loc) != std::string::npos;
        earned += ok ? 5 : 0;
        reasons.push_back(reason("location", ok, (ok ? "位置匹配：" : "位置不匹配：") + loc,
                                (ok ? "Location matches: " : "Location mismatch: ") + loc));
    }
    std::vector<std::string> kws;
    if (req.contains("keywords"))
        for (const auto &v : req["keywords"])
            if (v.is_string()) kws.push_back(v.get<std::string>());
    if (!kws.empty()) {
        possible += 5;
        double share = keyword_hit(profile, kws);
        earned += 5 * share;
        if (share < 1)
            reasons.push_back(reason("keywords", false, "未匹配关键词：" + join_str(kws),
                                    "Keywords not matched: " + join_str(kws)));
    }

    for (const auto &sig : {cert_signal(profile, covered), cost_signal(profile)}) {
        possible += sig.possible;
        earned += sig.earned;
        for (const auto &r : sig.reasons) reasons.push_back(r);
    }

    int alarms = profile.value("active_alarms", 0);
    int wos = profile.value("open_work_orders", 0);
    double penalty = std::min(15.0, 5.0 * alarms) + std::min(10.0, 3.0 * wos);
    if (alarms)
        reasons.push_back(reason("alarms", false, "有 " + std::to_string(alarms) + " 条活动报警",
                                std::to_string(alarms) + " active alarm(s)"));
    if (wos)
        reasons.push_back(reason("work_orders", false, "有 " + std::to_string(wos) + " 个未关闭工单",
                                std::to_string(wos) + " open work order(s)"));

    double score = std::max(0.0, std::min(100.0, 100.0 * earned / possible - penalty));
    nlohmann::json out;
    out["profile"] = profile;
    out["score"] = tsprof::py_round(score, 1);
    out["fit"] = fit_of(required, covered);
    out["type_ok"] = type_ok ? nlohmann::json(*type_ok) : nlohmann::json(nullptr);
    std::vector<std::string> miss_disp;
    for (const auto &k : missing) miss_disp.push_back(component_display(k));
    out["missing_components"] = miss_disp;
    out["reasons"] = reasons;
    return out;
}

std::pair<int, nlohmann::json> rank_devices(const nlohmann::json &profiles,
                                            const nlohmann::json &req, int limit, int min_points) {
    std::vector<nlohmann::json> results;
    if (profiles.is_array())
        for (const auto &p : profiles) {
            auto r = score_device(p, req, min_points);
            if (r) results.push_back(*r);
        }
    std::stable_sort(results.begin(), results.end(), [](const nlohmann::json &a, const nlohmann::json &b) {
        auto ta = tier_of(a), tb = tier_of(b);
        if (ta != tb) return ta < tb;
        if (a["score"].get<double>() != b["score"].get<double>())
            return a["score"].get<double>() > b["score"].get<double>();
        return a["profile"].value("device_code", "") < b["profile"].value("device_code", "");
    });
    nlohmann::json out = nlohmann::json::array();
    int lim = std::max(0, limit);
    for (int i = 0; i < static_cast<int>(results.size()) && i < lim; ++i) out.push_back(results[i]);
    return {static_cast<int>(results.size()), out};
}

nlohmann::json rank_models(const nlohmann::json &profiles, const nlohmann::json &req, int limit) {
    std::map<std::string, std::vector<nlohmann::json>> groups;
    if (profiles.is_array()) {
        for (const auto &p : profiles) {
            std::string name = p.contains("model_name") && !p["model_name"].is_null()
                                   ? trim(p["model_name"].get<std::string>())
                                   : "";
            if (!name.empty()) groups[name].push_back(p);
        }
    }
    std::vector<std::string> required, types, protos;
    if (req.contains("components"))
        for (const auto &v : req["components"])
            if (v.is_string()) required.push_back(v.get<std::string>());
    if (req.contains("analyzer_types"))
        for (const auto &v : req["analyzer_types"])
            if (v.is_string()) types.push_back(v.get<std::string>());
    if (req.contains("protocols"))
        for (const auto &v : req["protocols"])
            if (v.is_string()) protos.push_back(v.get<std::string>());

    nlohmann::json out = nlohmann::json::array();
    for (auto &[name, units] : groups) {
        int n = static_cast<int>(units.size());
        double avg_health = 0, avg_alarms = 0, avg_wos = 0, online_rate = 0;
        for (const auto &u : units) {
            avg_health += u.contains("health_score") && !u["health_score"].is_null()
                              ? u["health_score"].get<double>()
                              : 0;
            if (low(u.value("status", nlohmann::json(nullptr))) == "online") online_rate += 1;
            avg_alarms += u.value("active_alarms", 0);
            avg_wos += u.value("open_work_orders", 0);
        }
        avg_health /= n;
        online_rate /= n;
        avg_alarms /= n;
        avg_wos /= n;
        std::set<std::string> union_keys;
        for (const auto &u : units) {
            auto ks = comp_keys(u);
            union_keys.insert(ks.begin(), ks.end());
        }
        std::vector<std::string> covered, missing;
        for (const auto &k : required) (union_keys.count(k) ? covered : missing).push_back(k);
        const auto &first = units[0];
        std::set<std::string> proto_set;
        for (const auto &u : units)
            if (u.contains("protocol") && !u["protocol"].is_null())
                proto_set.insert(u["protocol"].get<std::string>());

        double earned = 0, possible = 0;
        std::vector<nlohmann::json> reasons;
        if (!required.empty()) {
            possible += 35;
            earned += 35.0 * covered.size() / required.size();
            std::vector<std::string> disp;
            if (missing.empty()) {
                for (const auto &k : covered) disp.push_back(component_display(k));
                reasons.push_back(reason("coverage", true,
                                        "该型号设备可覆盖所需组分：" + join_str(disp),
                                        "Units of this model cover: " + join_str(disp)));
            } else {
                for (const auto &k : missing) disp.push_back(component_display(k));
                reasons.push_back(reason("coverage", false,
                                        "该型号设备未覆盖：" + join_str(disp),
                                        "Not covered by any unit: " + join_str(disp)));
            }
        }
        possible += 20;
        earned += 20 * avg_health / 100;
        {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.0f", avg_health);
            reasons.push_back(reason("health", avg_health >= 80, std::string("平均健康分 ") + buf,
                                    std::string("Average health ") + buf));
        }
        possible += 20;
        earned += 20 * online_rate;
        {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.0f", online_rate * 100);
            reasons.push_back(reason("uptime", online_rate >= 0.8, std::string("在线率 ") + buf + "%",
                                    std::string("Online rate ") + buf + "%"));
        }
        possible += 10;
        double stability = std::max(0.0, 1.0 - (avg_alarms * 0.5 + avg_wos * 0.3));
        earned += 10 * stability;
        {
            char b1[32], b2[32];
            std::snprintf(b1, sizeof(b1), "%.1f", avg_alarms);
            std::snprintf(b2, sizeof(b2), "%.1f", avg_wos);
            reasons.push_back(reason("stability", stability >= 0.7,
                                    std::string("平均每台 ") + b1 + " 条活动报警、" + b2 + " 个未关闭工单",
                                    std::string("Avg ") + b1 + " active alarm(s) and " + b2 +
                                        " open work order(s) per unit"));
        }
        possible += 10;
        earned += 10 * std::min(n, 5) / 5;
        reasons.push_back(reason("fleet", n >= 3, "本平台已部署 " + std::to_string(n) + " 台",
                                std::to_string(n) + " unit(s) deployed on this platform"));

        std::map<std::string, nlohmann::json> best_certs;
        static const std::map<std::string, int> rank = {
            {"certified", 2}, {"conditional", 1}, {"failed", 0}};
        for (const auto &u : units) {
            if (!u.contains("certifications") || !u["certifications"].is_object()) continue;
            for (auto it = u["certifications"].begin(); it != u["certifications"].end(); ++it) {
                if (std::find(covered.begin(), covered.end(), it.key()) == covered.end()) continue;
                const auto &c = it.value();
                std::string st = c.value("status", "");
                double cand = (rank.count(st) ? rank.at(st) : -1) -
                              (c.value("expired", false) ? 0.5 : 0);
                double cur = -99;
                if (best_certs.count(it.key())) {
                    const auto &cur_c = best_certs[it.key()];
                    std::string cs = cur_c.value("status", "");
                    cur = (rank.count(cs) ? rank.at(cs) : -1) -
                          (cur_c.value("expired", false) ? 0.5 : 0);
                }
                if (cand > cur) best_certs[it.key()] = c;
            }
        }
        nlohmann::json cert_profile = {{"certifications", best_certs}};
        auto cert_sig = cert_signal(cert_profile, covered);
        std::map<std::string, int> flag_counts;
        for (const auto &u : units)
            if (u.contains("roi_flags") && u["roi_flags"].is_array())
                for (const auto &f : u["roi_flags"])
                    if (f.is_string()) flag_counts[f.get<std::string>()]++;
        std::vector<std::string> fleet_flags;
        for (const auto &kv : flag_counts)
            if (kv.second > n / 2) fleet_flags.push_back(kv.first);
        nlohmann::json cost_profile = {{"roi_flags", fleet_flags}};
        auto cost_sig = cost_signal(cost_profile);
        for (const auto &sig : {cert_sig, cost_sig}) {
            possible += sig.possible;
            earned += sig.earned;
            for (const auto &r : sig.reasons) reasons.push_back(r);
        }

        std::optional<bool> type_ok;
        if (!types.empty()) {
            possible += 15;
            type_ok = type_matches(first, types);
            bool ok = *type_ok;
            earned += ok ? 15 : 0;
            reasons.push_back(reason("type", ok, (ok ? "类型匹配：" : "类型不匹配：") + join_str(types),
                                    (ok ? "Type matches: " : "Type mismatch: ") + join_str(types)));
        }
        if (!protos.empty()) {
            possible += 5;
            bool ok = false;
            for (const auto &u : units)
                if (protocol_matches(u, protos)) ok = true;
            earned += ok ? 5 : 0;
            reasons.push_back(reason("protocol", ok, (ok ? "协议匹配：" : "协议不匹配：") + join_str(protos),
                                    (ok ? "Protocol matches: " : "Protocol mismatch: ") + join_str(protos)));
        }

        double score = std::max(0.0, std::min(100.0, 100.0 * earned / possible));
        std::vector<std::string> comp_disp, codes;
        for (const auto &k : union_keys) comp_disp.push_back(component_display(k));
        std::sort(comp_disp.begin(), comp_disp.end());
        for (const auto &u : units)
            codes.push_back(u.value("device_code", ""));
        std::sort(codes.begin(), codes.end());
        std::vector<std::string> miss_disp;
        for (const auto &k : missing) miss_disp.push_back(component_display(k));
        nlohmann::json item;
        item["model_name"] = name;
        item["manufacturer"] = first.value("manufacturer", nlohmann::json(nullptr));
        item["analyzer_type"] = first.value("analyzer_type", nlohmann::json(nullptr));
        item["units"] = n;
        item["avg_health"] = tsprof::py_round(avg_health, 1);
        item["online_rate"] = tsprof::py_round(online_rate, 3);
        item["avg_active_alarms"] = tsprof::py_round(avg_alarms, 2);
        item["avg_open_work_orders"] = tsprof::py_round(avg_wos, 2);
        item["protocols"] = std::vector<std::string>(proto_set.begin(), proto_set.end());
        item["components"] = comp_disp;
        item["device_codes"] = codes;
        item["score"] = tsprof::py_round(score, 1);
        item["fit"] = fit_of(required, covered);
        item["type_ok"] = type_ok ? nlohmann::json(*type_ok) : nlohmann::json(nullptr);
        item["missing_components"] = miss_disp;
        item["reasons"] = reasons;
        out.push_back(item);
    }
    std::stable_sort(out.begin(), out.end(), [](const nlohmann::json &a, const nlohmann::json &b) {
        auto ta = tier_of(a), tb = tier_of(b);
        if (ta != tb) return ta < tb;
        if (a["score"].get<double>() != b["score"].get<double>())
            return a["score"].get<double>() > b["score"].get<double>();
        return a["model_name"].get<std::string>() < b["model_name"].get<std::string>();
    });
    if (static_cast<int>(out.size()) > std::max(0, limit))
        out = nlohmann::json(out.begin(), out.begin() + std::max(0, limit));
    return out;
}

nlohmann::json build_links(const nlohmann::json &profile) {
    int n_tags = static_cast<int>(comp_names(profile).size());
    std::vector<std::string> gws;
    if (profile.contains("gateways") && profile["gateways"].is_array())
        for (const auto &g : profile["gateways"])
            if (g.is_string()) gws.push_back(g.get<std::string>());
    std::string gw_detail = join_str(gws);
    auto link = [](const std::string &menu, const std::string &zh, const std::string &en,
                   const nlohmann::json &count, const std::optional<std::string> &detail) {
        nlohmann::json l;
        l["menu"] = menu;
        l["label_zh"] = zh;
        l["label_en"] = en;
        l["count"] = count;
        l["detail"] = detail ? nlohmann::json(*detail) : nlohmann::json(nullptr);
        return l;
    };
    nlohmann::json out = nlohmann::json::array();
    out.push_back(link("dev", "设备管理", "Devices", nullptr, std::nullopt));
    out.push_back(link("comm", "通讯（TAG/网关）", "Comm (TAGs / gateways)", n_tags,
                       gw_detail.empty() ? std::nullopt : std::optional<std::string>(gw_detail)));
    out.push_back(link("danal", "数据（近24h点数）", "Data (24h points)",
                       profile.value("points_24h", 0), std::nullopt));
    out.push_back(link("dash", "活动报警", "Active alarms", profile.value("active_alarms", 0),
                       std::nullopt));
    out.push_back(link("maint", "未关闭工单", "Open work orders",
                       profile.value("open_work_orders", 0), std::nullopt));
    out.push_back(link("asset", "资产", "Asset",
                       profile.contains("asset_code") && !profile["asset_code"].is_null() ? 1 : 0,
                       profile.contains("asset_code") && profile["asset_code"].is_string()
                           ? std::optional<std::string>(profile["asset_code"].get<std::string>())
                           : std::nullopt));
    out.push_back(link("lab", "实验室样本", "Lab samples", profile.value("lab_samples", 0),
                       std::nullopt));
    auto cert_detail = cert_link_detail(profile);
    out.push_back(link("cert", "化验认证", "Lab certification", cert_link_count(profile),
                       cert_detail));
    std::vector<std::string> flags;
    if (profile.contains("roi_flags") && profile["roi_flags"].is_array())
        for (const auto &f : profile["roi_flags"])
            if (f.is_string()) flags.push_back(f.get<std::string>());
    std::string flag_detail = join_str(flags);
    out.push_back(link("roi", "ROI / 维护成本健康度", "ROI / cost health",
                       static_cast<int>(flags.size()),
                       flag_detail.empty() ? std::nullopt : std::optional<std::string>(flag_detail)));
    return out;
}

nlohmann::json build_facets(const nlohmann::json &profiles) {
    std::map<std::string, std::string> comps;
    std::set<std::string> types, protos, statuses, models;
    if (profiles.is_array()) {
        for (const auto &p : profiles) {
            for (const auto &n : comp_names(p)) {
                std::string k = canon_component(nlohmann::json(n));
                if (!comps.count(k))
                    comps[k] = [&] {
                        for (const auto &c : kComponents)
                            if (c.first == k) return c.second.first;
                        return n;
                    }();
            }
            if (p.contains("analyzer_type") && !p["analyzer_type"].is_null())
                types.insert(p["analyzer_type"].get<std::string>());
            if (p.contains("protocol") && !p["protocol"].is_null())
                protos.insert(p["protocol"].get<std::string>());
            statuses.insert(p.contains("status") && !p["status"].is_null()
                                ? p["status"].get<std::string>()
                                : "offline");
            if (p.contains("model_name") && !p["model_name"].is_null())
                models.insert(p["model_name"].get<std::string>());
        }
    }
    std::vector<std::string> comp_vals;
    for (const auto &kv : comps) comp_vals.push_back(kv.second);
    std::sort(comp_vals.begin(), comp_vals.end(), [](const std::string &a, const std::string &b) {
        return lower_ascii(a) < lower_ascii(b);
    });
    nlohmann::json out;
    out["components"] = comp_vals;
    out["analyzer_types"] = std::vector<std::string>(types.begin(), types.end());
    out["protocols"] = std::vector<std::string>(protos.begin(), protos.end());
    out["statuses"] = std::vector<std::string>(statuses.begin(), statuses.end());
    out["models"] = std::vector<std::string>(models.begin(), models.end());
    return out;
}

bool has_selection_intent(const std::string &question) {
    static const std::vector<std::string> hints = {
        "选型", "推荐", "哪台", "哪个设备", "哪些设备", "选一台", "选择设备", "适合",
        "能测", "可以测", "可测", "recommend", "which device", "which analyzer",
        "select a device", "selection", "suitable"};
    std::string q = normalize(question);
    for (const auto &h : hints)
        if (q.find(h) != std::string::npos) return true;
    return false;
}

bool has_search_intent(const std::string &question) {
    static const std::vector<std::string> hints = {
        "搜索", "查找", "检索", "找出", "找一下", "找设备", "列出", "有哪些", "有没有",
        "search", "find", "look for", "list all", "show me"};
    std::string q = normalize(question);
    for (const auto &h : hints)
        if (q.find(h) != std::string::npos) return true;
    return false;
}

std::string render_search_text(const nlohmann::json &parsed, int total,
                               const nlohmann::json &hits, int limit) {
    auto d = describe_parsed(parsed);
    std::vector<std::string> conds;
    if (!d["components"].empty()) {
        std::vector<std::string> v;
        for (const auto &x : d["components"]) v.push_back(x.get<std::string>());
        conds.push_back("组分=" + join_str(v, "/"));
    }
    if (!d["statuses"].empty()) {
        std::vector<std::string> v;
        for (const auto &x : d["statuses"]) v.push_back(x.get<std::string>());
        conds.push_back("状态=" + join_str(v, "/"));
    }
    if (!d["analyzer_types"].empty()) {
        std::vector<std::string> v;
        for (const auto &x : d["analyzer_types"]) v.push_back(x.get<std::string>());
        conds.push_back("类型=" + join_str(v, "/"));
    }
    if (!d["protocols"].empty()) {
        std::vector<std::string> v;
        for (const auto &x : d["protocols"]) v.push_back(x.get<std::string>());
        conds.push_back("协议=" + join_str(v, "/"));
    }
    if (!d["terms"].empty()) {
        std::vector<std::string> v;
        for (const auto &x : d["terms"]) v.push_back(x.get<std::string>());
        conds.push_back("关键词=" + join_str(v, " "));
    }
    std::string head = "设备检索结果（条件：" + (conds.empty() ? "无" : join_str(conds, "；")) +
                       "）：共 " + std::to_string(total) + " 台匹配";
    std::vector<std::string> lines;
    int n = 0;
    if (hits.is_array()) {
        for (const auto &h : hits) {
            if (n++ >= limit) break;
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.0f", h.value("health_score", 0.0));
            lines.push_back("- " + h.value("device_code", "") + " " + h.value("name", "") + "：" +
                           h.value("status", "") + "，健康分" + buf + "，型号=" +
                           (h.contains("model_name") && !h["model_name"].is_null()
                                ? h["model_name"].get<std::string>()
                                : "未登记") +
                           "，活动报警" + std::to_string(h.value("active_alarms", 0)) +
                           "，未关闭工单" + std::to_string(h.value("open_work_orders", 0)));
        }
    }
    if (!lines.empty()) head += "\n" + join_str(lines, "\n");
    return head;
}

std::string render_selection_text(const nlohmann::json &req, int considered,
                                  const nlohmann::json &devices,
                                  const nlohmann::json &models) {
    auto d = describe_requirement(req);
    std::vector<std::string> conds;
    if (!d["components"].empty()) {
        std::vector<std::string> v;
        for (const auto &x : d["components"]) v.push_back(x.get<std::string>());
        conds.push_back("需测组分=" + join_str(v, "/"));
    }
    if (!d["analyzer_types"].empty()) {
        std::vector<std::string> v;
        for (const auto &x : d["analyzer_types"]) v.push_back(x.get<std::string>());
        conds.push_back("类型=" + join_str(v, "/"));
    }
    if (!d["protocols"].empty()) {
        std::vector<std::string> v;
        for (const auto &x : d["protocols"]) v.push_back(x.get<std::string>());
        conds.push_back("协议=" + join_str(v, "/"));
    }
    if (d.value("online_only", false)) conds.push_back("仅在线");
    if (!d["keywords"].empty()) {
        std::vector<std::string> v;
        for (const auto &x : d["keywords"]) v.push_back(x.get<std::string>());
        conds.push_back("关键词=" + join_str(v, " "));
    }
    std::vector<std::string> lines;
    lines.push_back("设备选型结果（条件：" + (conds.empty() ? "无特别要求" : join_str(conds, "；")) +
                    "；参与评估 " + std::to_string(considered) + " 台）：");
    static const std::map<std::string, std::string> fit_zh = {
        {"full", "完全满足"}, {"partial", "部分满足"}, {"none", "不满足"}, {"n/a", ""}};
    int i = 0;
    if (devices.is_array()) {
        for (const auto &r : devices) {
            const auto &p = r["profile"];
            std::string miss;
            if (r.contains("missing_components") && !r["missing_components"].empty()) {
                std::vector<std::string> v;
                for (const auto &x : r["missing_components"]) v.push_back(x.get<std::string>());
                miss = "，缺少" + join_str(v, "/");
            }
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.0f",
                          p.contains("health_score") && !p["health_score"].is_null()
                              ? p["health_score"].get<double>()
                              : 0.0);
            std::string fit = r.value("fit", "");
            lines.push_back(std::to_string(++i) + ". " + p.value("device_code", "") + " " +
                            p.value("name", "") + "：综合得分" +
                            tsprof::py_float_str(r.value("score", 0.0)) + "，" +
                            (fit_zh.count(fit) ? fit_zh.at(fit) : fit) + miss + "，状态=" +
                            p.value("status", "") + "，健康分" + buf);
        }
    }
    if (devices.empty()) lines.push_back("（没有满足硬性条件的设备）");
    if (models.is_array() && !models.empty()) {
        lines.push_back("型号推荐（基于本平台已部署设备的运行数据）：");
        int m = 0;
        for (const auto &r : models) {
            if (m++ >= 3) break;
            char b1[32], b2[32];
            std::snprintf(b1, sizeof(b1), "%.0f", r.value("avg_health", 0.0));
            std::snprintf(b2, sizeof(b2), "%.0f", r.value("online_rate", 0.0) * 100);
            lines.push_back("- " + r.value("model_name", "") + "：得分" +
                            tsprof::py_float_str(r.value("score", 0.0)) + "，已部署" +
                            std::to_string(r.value("units", 0)) + "台，平均健康分" + b1 +
                            "，在线率" + b2 + "%");
        }
    }
    return join_str(lines, "\n");
}

}  // namespace aims::devsel
