// Template centre — see template_center.h.
#include "template_center.h"

#include <openssl/sha.h>

#include <cctype>
#include <random>
#include <regex>

#include "builtin_templates.h"  // generated: kBuiltinTemplatesJson
#include "sql_util.h"
#include "table_import.h"
#include "util_time.h"

namespace aims::tpl {

const char *kCurrentVersion = "1.0.14";

std::string new_uid() {
    static const char *hex = "0123456789abcdef";
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::string out = "tpl-";
    for (int i = 0; i < 16; ++i) out += hex[gen() & 0xf];
    return out;
}

namespace {

int version_tuple_cmp(const std::string &a, const std::string &b) {
    auto split = [](const std::string &v) {
        std::vector<int> out;
        size_t pos = 0;
        while (pos <= v.size()) {
            size_t dot = v.find('.', pos);
            std::string part = v.substr(pos, dot == std::string::npos ? std::string::npos
                                                                       : dot - pos);
            try {
                out.push_back(std::stoi(part));
            } catch (...) {
                out.push_back(0);
            }
            if (dot == std::string::npos) break;
            pos = dot + 1;
        }
        return out;
    };
    auto av = split(a), bv = split(b);
    size_t n = std::max(av.size(), bv.size());
    for (size_t i = 0; i < n; ++i) {
        int x = i < av.size() ? av[i] : 0;
        int y = i < bv.size() ? bv[i] : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

std::string py_quote(const std::string &s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "\\'";
        else if (c == '\\') out += "\\\\";
        else out += c;
    }
    return out + "'";
}

bool check_safe_member_path(const std::string &name, std::string &err) {
    if (name.empty()) {
        err = "模板包内包含空路径成员。";
        return false;
    }
    if (name.find('\0') != std::string::npos) {
        err = "模板包内包含非法空字节路径，拒绝导入。";
        return false;
    }
    if (name.find('\\') != std::string::npos) {
        err = "模板包内包含非法路径（反斜杠）：" + py_quote(name) + "，疑似路径穿越攻击。";
        return false;
    }
    if (name.front() == '/' ||
        (name.size() >= 2 && std::isalpha(static_cast<unsigned char>(name[0])) && name[1] == ':')) {
        err = "模板包内包含绝对路径：" + py_quote(name) + "。";
        return false;
    }
    size_t pos = 0;
    while (pos <= name.size()) {
        size_t slash = name.find('/', pos);
        std::string part = name.substr(pos, slash == std::string::npos ? std::string::npos
                                                                       : slash - pos);
        if (part == "..") {
            err = "模板包内包含 .. 上跳路径（路径穿越攻击）：" + py_quote(name) + "，拒绝导入。";
            return false;
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return true;
}

}  // namespace

const std::vector<std::string> kCategories = {
    "仪表管理", "在线分析仪", "气相色谱仪", "设备台账", "TAG 点位",
    "通信配置", "报警配置", "维护管理", "资产管理", "实验室数据",
    "数据导入", "数据导出", "报表", "图表", "AI 分析",
    "RAG 知识库", "设备诊断", "数据库查询", "工作流程", "系统配置",
};

bool valid_category(const std::string &c) {
    for (const auto &x : kCategories)
        if (x == c) return true;
    return false;
}

const nlohmann::json &builtin_templates() {
    static const nlohmann::json kTpl = nlohmann::json::parse(kBuiltinTemplatesJson);
    return kTpl;
}

bool valid_uid(const std::string &uid) {
    static const std::regex kUidRe("^[A-Za-z0-9._-]{4,64}$");
    return std::regex_match(uid, kUidRe);
}

std::string sha256_hex(const std::string &s) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char *>(s.data()), s.size(), digest);
    static const char *hex = "0123456789abcdef";
    std::string out;
    for (unsigned char b : digest) {
        out += hex[b >> 4];
        out += hex[b & 0xF];
    }
    return out;
}

bool parse_package(const std::string &raw, ParsedPackage &out, std::string &err) {
    if (raw.empty()) {
        err = "模板包为空文件。";
        return false;
    }
    if (raw.size() > 20ull * 1024 * 1024) {
        err = "模板包超过 20 MB 上限。";
        return false;
    }
    std::map<std::string, std::string> entries;
    std::string zerr;
    if (!tbl::read_zip(raw, entries, zerr)) {
        err = zerr == "文件不是有效的 ZIP 容器。" ? "文件不是有效的 ZIP/.aimstpl 容器。" : zerr;
        return false;
    }
    for (const auto &[name, _] : entries) {
        if (!check_safe_member_path(name, err)) return false;
    }
    std::vector<std::string> missing;
    if (!entries.count("manifest.json")) missing.push_back("manifest.json");
    if (!entries.count("template.json")) missing.push_back("template.json");
    if (!missing.empty()) {
        std::string joined;
        for (size_t i = 0; i < missing.size(); ++i) {
            if (i) joined += ", ";
            joined += missing[i];
        }
        err = "模板包缺少必需文件：" + joined + "。";
        return false;
    }
    auto load_json = [&](const std::string &text, const std::string &filename,
                         nlohmann::json &obj) {
        std::string t = text;
        if (t.rfind("\xEF\xBB\xBF", 0) == 0) t = t.substr(3);
        try {
            obj = nlohmann::json::parse(t);
        } catch (const std::exception &e) {
            std::string what = e.what();
            std::string line;
            auto lp = what.find("at line ");
            if (lp != std::string::npos) {
                size_t s = lp + 8;
                size_t e2 = what.find(',', s);
                line = "（第 " + what.substr(s, e2 == std::string::npos ? std::string::npos
                                                                        : e2 - s) +
                       " 行）";
            }
            err = filename + " JSON 解析失败" + line + "：" + what;
            return false;
        }
        if (!obj.is_object()) {
            err = filename + " 顶层必须是 JSON 对象。";
            return false;
        }
        return true;
    };
    nlohmann::json manifest, templ;
    if (!load_json(entries["manifest.json"], "manifest.json", manifest)) return false;
    if (!load_json(entries["template.json"], "template.json", templ)) return false;
    static const std::pair<const char *, const char *> kReq[] = {
        {"uid", "模板唯一 ID"}, {"name", "模板名称"}, {"category", "模板分类"},
        {"version", "模板版本"},
    };
    for (const auto &[f, label] : kReq) {
        if (!manifest.contains(f) || !manifest[f].is_string() ||
            sql::trim_ascii(manifest[f].get<std::string>()).empty()) {
            err = std::string("manifest.json 缺少必需字段：") + label + "（" + f + "）。";
            return false;
        }
    }
    std::string uid = manifest["uid"].get<std::string>();
    if (!valid_uid(uid)) {
        err = "模板唯一 ID 只允许字母/数字/点/下划线/连字符（4-64 位）：" + py_quote(uid);
        return false;
    }
    if (manifest.contains("min_aims_version")) {
        std::string minv = manifest["min_aims_version"].is_string()
                               ? manifest["min_aims_version"].get<std::string>()
                               : "";
        static const std::regex ver_re(R"(^\d+\.\d+\.\d+)");
        if (!std::regex_search(minv, ver_re)) {
            err = "manifest.min_aims_version 不是合法版本号：" + py_quote(minv);
            return false;
        }
        if (version_tuple_cmp(minv, kCurrentVersion) > 0) {
            err = "模板要求 AIMS ≥ " + minv + "，当前版本 " +
                  std::string(kCurrentVersion) + " 不满足，已拒绝导入（避免半兼容状态）。";
            return false;
        }
    }
    out.manifest = manifest;
    out.templ = templ;
    auto sit = entries.find("schema.json");
    if (sit != entries.end()) {
        nlohmann::json schema;
        if (!load_json(sit->second, "schema.json", schema)) return false;
        out.schema = schema;
    }
    auto rit = entries.find("README.md");
    if (rit != entries.end()) {
        std::string r = rit->second;
        if (r.rfind("\xEF\xBB\xBF", 0) == 0) r = r.substr(3);
        out.readme = r;
    }
    out.has_preview = entries.count("preview.png") > 0;
    for (const auto &[name, data] : entries) {
        if (name.rfind("assets/", 0) == 0) out.assets.emplace_back(name, data);
        if (name.rfind("scripts/", 0) == 0) out.scripts.emplace_back(name, data);
    }
    return true;
}

std::string build_package(const nlohmann::json &manifest, const nlohmann::json &templ,
                          const std::optional<std::string> &readme) {
    for (const char *key : {"uid", "name", "category", "version"}) {
        if (!manifest.contains(key) || !manifest[key].is_string() ||
            sql::trim_ascii(manifest[key].get<std::string>()).empty())
            throw std::runtime_error(std::string("导出失败：manifest 缺少必需字段 ") + key +
                                     "。");
    }
    std::vector<std::pair<std::string, std::string>> entries;
    entries.emplace_back("manifest.json", manifest.dump(2, ' ', false));
    entries.emplace_back("template.json", templ.dump(2, ' ', false));
    if (readme && !readme->empty()) entries.emplace_back("README.md", *readme);
    return tbl::build_zip(entries);
}

bool iter_bundle(const std::string &raw,
                 std::vector<std::pair<std::string, std::string>> &out, std::string &err) {
    out.clear();
    if (raw.size() > 50ull * 1024 * 1024) {
        err = "批量模板包超过 50 MB 上限。";
        return false;
    }
    std::map<std::string, std::string> entries;
    std::string zerr;
    if (!tbl::read_zip(raw, entries, zerr)) {
        err = zerr;
        return false;
    }
    for (const auto &[name, data] : entries) {
        if (name.empty() || name.back() == '/') continue;
        if (!check_safe_member_path(name, err)) return false;
        std::string low = sql::lower_ascii(name);
        if (low.size() < 8 || low.substr(low.size() - 8) != ".aimstpl") continue;
        out.emplace_back(name, data);
    }
    if (out.empty()) {
        err = "批量包内没有找到任何 .aimstpl 模板文件。";
        return false;
    }
    return true;
}

int seed_builtin_templates(db::Db &db) {
    int created = 0;
    auto now = util::format_db(util::now_utc());
    for (const auto &spec : builtin_templates()) {
        std::string uid = spec.value("uid", "");
        std::string name = spec.value("name", "");
        std::string category = spec.value("category", "");
        if (uid.empty()) continue;
        auto exists = db.query_one("SELECT id FROM template_registry WHERE template_uid = ?",
                                   {uid});
        if (exists) continue;
        nlohmann::json manifest;
        manifest["uid"] = uid;
        manifest["name"] = name;
        manifest["category"] = category;
        manifest["version"] = "1.0.0";
        manifest["min_aims_version"] = kCurrentVersion;
        manifest["author"] = "AIMS 官方";
        std::string desc = spec.value("description", "");
        db.exec_params(
            "INSERT INTO template_registry (template_uid, name, category, source, "
            "description, author, tags, is_public, is_default, is_favorite, "
            "scripts_enabled, current_version, created_at, updated_at) "
            "VALUES (?,?,?,?,?,?,?,?,0,0,0,1,?,?)",
            {uid, name, category, "system", desc, "AIMS 官方", "[\"内置\"]", "1", now, now});
        int64_t id = db.last_insert_rowid();
        db.exec_params(
            "INSERT INTO template_versions (template_id, version, content, manifest, "
            "created_at) VALUES (?,?,?,?,?)",
            {std::to_string(id), "1", spec["content"].dump(), manifest.dump(), now});
        ++created;
    }
    if (created) db.commit();
    return created;
}

}  // namespace aims::tpl