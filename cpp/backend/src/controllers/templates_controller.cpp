// TemplatesController — mirrors app/api/v1/templates.py +
// app/services/template_center.py + app/services/template_package.py.
#include "controllers/templates_controller.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "audit.h"
#include "controllers/audit_api.h"
#include "controllers/stage4_common.h"
#include "db.h"
#include "sql_util.h"
#include "table_import.h"
#include "template_center.h"
#include "util_time.h"

namespace aims::http {
namespace {

using json = nlohmann::json;
using Ordered = nlohmann::ordered_json;

// template_registry columns (17)
const char *kTplCols =
    "id, template_uid, name, category, source, description, author, tags, "
    "is_public, is_default, is_favorite, scripts_enabled, current_version, "
    "created_by, created_at, updated_at, last_used_at";

struct Tpl {
    int64_t id = 0;
    std::string uid;
    std::string name;
    std::string category;
    std::string source;
    std::optional<std::string> description;
    std::optional<std::string> author;
    json tags = json::array();
    bool is_public = true;
    bool is_default = false;
    bool is_favorite = false;
    int64_t current_version = 1;
    std::optional<int64_t> created_by;
    std::string created_at;
    std::string updated_at;
    std::optional<std::string> last_used_at;
};

Tpl row_to_tpl(const db::Row &r) {
    Tpl t;
    t.id = sql::cell_int(r, 0).value_or(0);
    t.uid = sql::cell_str(r, 1).value_or("");
    t.name = sql::cell_str(r, 2).value_or("");
    t.category = sql::cell_str(r, 3).value_or("");
    t.source = sql::cell_str(r, 4).value_or("");
    t.description = sql::cell_str(r, 5);
    t.author = sql::cell_str(r, 6);
    if (auto s = sql::cell_str(r, 7)) {
        try {
            t.tags = json::parse(*s);
        } catch (...) {
            t.tags = json::array();
        }
    }
    t.is_public = sql::cell_bool(r, 8);
    t.is_default = sql::cell_bool(r, 9);
    t.is_favorite = sql::cell_bool(r, 10);
    t.current_version = sql::cell_int(r, 12).value_or(1);
    t.created_by = sql::cell_int(r, 13);
    t.created_at = sql::cell_str(r, 14).value_or("");
    t.updated_at = sql::cell_str(r, 15).value_or("");
    t.last_used_at = sql::cell_str(r, 16);
    return t;
}

std::optional<Tpl> load_tpl(db::Db &db, int64_t id) {
    auto r = db.query_one(std::string("SELECT ") + kTplCols +
                              " FROM template_registry WHERE id = ?",
                          {std::to_string(id)});
    if (!r) return std::nullopt;
    return row_to_tpl(*r);
}

json tpl_json(const Tpl &t) {
    json j;
    j["id"] = t.id;
    j["template_uid"] = t.uid;
    j["name"] = t.name;
    j["category"] = t.category;
    j["source"] = t.source;
    j["description"] = t.description ? json(*t.description) : json(nullptr);
    j["author"] = t.author ? json(*t.author) : json(nullptr);
    j["tags"] = t.tags;
    j["is_public"] = t.is_public;
    j["is_default"] = t.is_default;
    j["is_favorite"] = t.is_favorite;
    j["scripts_enabled"] = false;
    j["current_version"] = t.current_version;
    // TemplateOut (app/schemas/template.py) has no created_by.
    j["created_at"] = sql::iso_from_db(t.created_at);
    j["updated_at"] = sql::iso_from_db(t.updated_at);
    j["last_used_at"] = t.last_used_at ? json(sql::iso_from_db(*t.last_used_at))
                                       : json(nullptr);
    return j;
}

void tpl_audit(db::Db &db, int64_t user_id, const std::string &action, int64_t tpl_id,
               const std::string &summary) {
    try {
        audit::record(db, user_id, action, "templates", std::to_string(tpl_id),
                      json{{"summary", summary}}.dump(), "");
    } catch (...) {
    }
}

void log_usage(db::Db &db, int64_t tpl_id, std::optional<int64_t> version,
               const std::string &action, const std::string &target,
               std::optional<int64_t> user_id) {
    auto now = util::format_db(util::now_utc());
    db.exec_params(
        "INSERT INTO template_usage_logs (template_id, version, action, target_summary, "
        "created_by, created_at) VALUES (?,?,?,?,?,?)",
        {std::to_string(tpl_id),
         version ? std::optional<std::string>(std::to_string(*version)) : std::nullopt,
         action, target, user_id ? std::optional<std::string>(std::to_string(*user_id))
                                 : std::nullopt,
         now});
}

// Load one version's content. Returns false + msg on missing version.
bool version_content(db::Db &db, const Tpl &t, int64_t version, json &content,
                     std::string &msg) {
    auto r = db.query_one(
        "SELECT content FROM template_versions WHERE template_id = ? AND version = ?",
        {std::to_string(t.id), std::to_string(version)});
    if (!r) {
        msg = "版本 v" + std::to_string(version) + " 不存在（模板 " + t.name + "）。";
        return false;
    }
    try {
        content = json::parse(sql::cell_str(*r, 0).value_or("{}"));
    } catch (...) {
        content = json::object();
    }
    return true;
}

int64_t add_version(db::Db &db, const Tpl &t, const json &content,
                    const std::optional<json> &manifest,
                    const std::optional<std::string> &changelog,
                    std::optional<int64_t> user_id) {
    int64_t nv = t.current_version + 1;
    auto now = util::format_db(util::now_utc());
    std::string man;
    if (manifest) {
        man = manifest->dump();
    } else {
        json m;
        m["uid"] = t.uid;
        m["name"] = t.name;
        m["category"] = t.category;
        m["version"] = "1." + std::to_string(nv) + ".0";
        m["min_aims_version"] = tpl::kCurrentVersion;
        m["author"] = t.author ? *t.author : "";
        man = m.dump();
    }
    db.exec_params(
        "INSERT INTO template_versions (template_id, version, content, manifest, "
        "changelog, created_by, created_at) VALUES (?,?,?,?,?,?,?)",
        {std::to_string(t.id), std::to_string(nv), content.dump(), man,
         changelog ? std::optional<std::string>(*changelog) : std::nullopt,
         user_id ? std::optional<std::string>(std::to_string(*user_id)) : std::nullopt,
         now});
    db.exec_params(
        "UPDATE template_registry SET current_version = ?, updated_at = ? WHERE id = ?",
        {std::to_string(nv), now, std::to_string(t.id)});
    return nv;
}

// Python _content_summary (app/services/template_center.py): every key
// always present; knowledge is 1 iff truthy; other keys listed sorted.
json content_summary(const json &content) {
    json s;
    static const char *kKeys[] = {"devices", "tags", "gateways", "alarm_rules",
                                  "assets",  "sops"};
    for (const char *k : kKeys) {
        int64_t n = 0;
        if (content.contains(k) && !content[k].is_null()) {
            if (content[k].is_array() || content[k].is_object()) n = (int64_t)content[k].size();
            else if (content[k].is_string()) n = (int64_t)sql::char_count(content[k].get<std::string>());
        }
        s[k] = n;
    }
    bool knowledge = content.contains("knowledge") && !content["knowledge"].is_null() &&
                     !(content["knowledge"].is_boolean() && !content["knowledge"].get<bool>()) &&
                     !(content["knowledge"].is_number() && content["knowledge"].get<double>() == 0.0) &&
                     !(content["knowledge"].is_string() && content["knowledge"].get<std::string>().empty()) &&
                     !(content["knowledge"].is_array() && content["knowledge"].empty()) &&
                     !(content["knowledge"].is_object() && content["knowledge"].empty());
    s["knowledge"] = knowledge ? 1 : 0;
    std::vector<std::string> other;
    for (auto it = content.begin(); it != content.end(); ++it) {
        if (std::find(std::begin(kKeys), std::end(kKeys), it.key()) == std::end(kKeys) &&
            it.key() != "knowledge")
            other.push_back(it.key());
    }
    std::sort(other.begin(), other.end());
    s["其他键"] = other;
    return s;
}

std::string py_str(const std::string &s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "\\'";
        else out += c;
    }
    return out + "'";
}

std::string py_list(const std::vector<std::string> &items) {
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += ", ";
        out += py_str(items[i]);
    }
    return out + "]";
}

// Python-style repr of an ordered {"key": value, ...} mapping (insertion order
// preserved, like str(dict) in Python).
std::string py_dict_str(const std::vector<std::pair<std::string, json>> &pairs) {
    std::string out = "{";
    bool first = true;
    for (const auto &[k, v] : pairs) {
        if (!first) out += ", ";
        first = false;
        out += py_str(k) + ": ";
        if (v.is_array()) {
            std::vector<std::string> items;
            for (const auto &x : v)
                items.push_back(x.is_string() ? x.get<std::string>() : x.dump());
            out += py_list(items);
        } else if (v.is_number_integer()) {
            out += std::to_string(v.get<int64_t>());
        } else if (v.is_string()) {
            out += py_str(v.get<std::string>());
        } else {
            out += v.dump();
        }
    }
    return out + "}";
}

void diff_json(const json &a, const json &b, const std::string &prefix,
               std::vector<json> &changes) {
    if (a.is_object() && b.is_object()) {
        std::set<std::string> keys;
        for (auto it = a.begin(); it != a.end(); ++it) keys.insert(it.key());
        for (auto it = b.begin(); it != b.end(); ++it) keys.insert(it.key());
        for (const auto &k : keys) {
            std::string path = prefix.empty() ? k : prefix + "." + k;
            bool has_a = a.contains(k);
            bool has_b = b.contains(k);
            if (!has_a) {
                changes.push_back(json{{"path", path}, {"old", "<无>"}, {"new", b[k]}});
            } else if (!has_b) {
                changes.push_back(json{{"path", path}, {"old", a[k]}, {"new", "<无>"}});
            } else if (a[k] != b[k]) {
                diff_json(a[k], b[k], path, changes);
            }
        }
    } else if (a != b) {
        changes.push_back(json{{"path", prefix}, {"old", a}, {"new", b}});
    }
}

void ensure_can_modify(const Tpl &t, const auth::UserRow &user) {
    if (user.is_superuser) return;
    if (t.source == "system")
        throw std::runtime_error("系统内置模板只有管理员可以修改。");
    if (t.created_by && *t.created_by != user.id)
        throw std::runtime_error(
            "只有模板创建者或管理员可以修改/删除该模板。如需使用，可先「复制」出自己的副本。");
}

// ---- import helpers ----

struct ImportOutcome {
    json result;
    bool ok = false;
    int64_t tpl_id = 0;
    int64_t version = 0;
    std::string name;
};

void record_import_failure(db::Db &db, const std::string &filename,
                           const std::string &reason, int64_t file_size,
                           const std::string &sha, std::optional<int64_t> user_id) {
    try {
        auto now = util::format_db(util::now_utc());
        db.exec_params(
            "INSERT INTO template_import_logs (filename, status, reason, file_size, "
            "file_sha256, created_by, created_at) VALUES (?,?,?,?,?,?,?)",
            {sql::truncate_chars(filename, 255), "failed", sql::truncate_chars(reason, 900),
             std::to_string(file_size), sha,
             user_id ? std::optional<std::string>(std::to_string(*user_id))
                     : std::nullopt,
             now});
        db.commit();
    } catch (...) {
    }
}

void record_import_success(db::Db &db, const std::string &filename,
                           const std::string &template_name, int64_t tpl_id,
                           int64_t file_size, const std::string &sha,
                           std::optional<int64_t> user_id) {
    try {
        auto now = util::format_db(util::now_utc());
        db.exec_params(
            "INSERT INTO template_import_logs (filename, template_name, template_id, "
            "status, file_size, file_sha256, created_by, created_at) "
            "VALUES (?,?,?,?,?,?,?,?)",
            {sql::truncate_chars(filename, 255), template_name, std::to_string(tpl_id),
             "success", std::to_string(file_size), sha,
             user_id ? std::optional<std::string>(std::to_string(*user_id))
                     : std::nullopt,
             now});
        db.commit();
    } catch (...) {
    }
}

// Preview a parsed package against the registry (no write).
void preview_import(db::Db &db, const tpl::ParsedPackage &pkg, const std::string &sha,
                    int64_t size, json &preview) {
    const json &man = pkg.manifest;
    std::string uid = man.value("uid", "");
    std::string name = man.value("name", "");
    // Python preview_import (template_center.py): conflict types are
    // uid_exists / name_exists; name_exists only when no uid conflict.
    json conflicts = json::array();
    auto by_uid = db.query_one("SELECT id, name, current_version FROM template_registry "
                               "WHERE template_uid = ?",
                               {uid});
    if (by_uid) {
        std::string ename = sql::cell_str(*by_uid, 1).value_or("");
        int64_t cur = sql::cell_int(*by_uid, 2).value_or(1);
        conflicts.push_back(json{{"type", "uid_exists"},
                                {"detail", "已存在同 UID 模板「" + ename + "」（v" +
                                               std::to_string(cur) + "），导入将追加为新版本 v" +
                                               std::to_string(cur + 1) + "，旧版本保留。"}});
    } else {
        auto same_name = db.query_one(
            "SELECT id FROM template_registry WHERE name = ? AND source = 'imported'",
            {name});
        if (same_name)
            conflicts.push_back(json{{"type", "name_exists"},
                                    {"detail", "已存在同名导入模板「" + name + "」，导入后两者并存。"}});
    }
    // Python missing_dependencies is a list of dependency KEY strings,
    // checked against template_registry only; empty keys are skipped.
    json missing = json::array();
    auto deps = man.contains("dependencies") && man["dependencies"].is_array()
                    ? man["dependencies"]
                    : json::array();
    for (const auto &dep : deps) {
        std::string dkey;
        if (dep.is_string()) dkey = dep.get<std::string>();
        else if (dep.is_object()) dkey = dep.value("key", "");
        if (dkey.empty()) continue;
        bool ok = db.query_one("SELECT id FROM template_registry WHERE template_uid = ?",
                               {dkey})
                      .has_value();
        if (!ok) missing.push_back(dkey);
    }
    json scripts;
    scripts["count"] = (int64_t)pkg.scripts.size();
    scripts["enabled"] = false;
    scripts["note"] = "脚本文件已随包保存但默认禁用，系统内无任何执行入口（12.9-2）";
    preview["ok"] = true;
    preview["manifest"] = man;
    preview["summary"] = content_summary(pkg.templ);
    preview["conflicts"] = conflicts;
    preview["missing_dependencies"] = missing;
    preview["scripts"] = scripts;
    preview["sha256"] = sha;
    preview["size"] = size;
}

// Confirm-import one parsed package. Returns false + err on error.
bool confirm_import(db::Db &db, const tpl::ParsedPackage &pkg, const auth::UserRow &user,
                    int64_t &out_id, int64_t &out_version, std::string &err) {
    const json &man = pkg.manifest;
    std::string uid = man.value("uid", "");
    std::string name = sql::truncate_chars(man.value("name", ""), 150);
    std::string category = sql::truncate_chars(man.value("category", ""), 50);
    std::string version = man.value("version", "");
    auto now = util::format_db(util::now_utc());
    // Python confirm_import: new template takes manifest description/author
    // as-is (None -> NULL); an existing template only takes truthy values.
    std::optional<std::string> desc, author;
    if (man.contains("description") && man["description"].is_string())
        desc = man["description"].get<std::string>();
    if (man.contains("author") && man["author"].is_string())
        author = man["author"].get<std::string>();
    json tags = man.contains("tags") && man["tags"].is_array() ? man["tags"] : json::array();
    bool is_public = man.value("is_public", true);
    auto existing = db.query_one(
        "SELECT " + std::string(kTplCols) + " FROM template_registry WHERE template_uid = ?",
        {uid});
    try {
        if (existing) {
            Tpl t = row_to_tpl(*existing);
            int64_t nv = add_version(db, t, pkg.templ, std::optional<json>(man),
                                     std::string("导入覆盖：包版本 ") + version, user.id);
            // Python: tpl.description = manifest.get("description") or tpl.description
            if (desc && !desc->empty())
                db.exec_params("UPDATE template_registry SET description = ? WHERE id = ?",
                               {*desc, std::to_string(t.id)});
            if (author && !author->empty())
                db.exec_params("UPDATE template_registry SET author = ? WHERE id = ?",
                               {*author, std::to_string(t.id)});
            db.exec_params("UPDATE template_registry SET updated_at = ? WHERE id = ?",
                           {now, std::to_string(t.id)});
            out_id = t.id;
            out_version = nv;
        } else {
            db.exec_params(
                "INSERT INTO template_registry (template_uid, name, category, source, "
                "description, author, tags, is_public, is_default, is_favorite, "
                "scripts_enabled, current_version, created_by, created_at, updated_at) "
                "VALUES (?,?,?,?,?,?,?,?,0,0,0,1,?,?,?)",
                {uid, name, category, "imported", desc, author, tags.dump(),
                 is_public ? "1" : "0", std::to_string(user.id), now, now});
            int64_t id = db.last_insert_rowid();
            db.exec_params(
                "INSERT INTO template_versions (template_id, version, content, manifest, "
                "created_by, created_at) VALUES (?,?,?,?,?,?)",
                {std::to_string(id), "1", pkg.templ.dump(), man.dump(),
                 std::to_string(user.id), now});
            out_id = id;
            out_version = 1;
        }
        auto deps = man.contains("dependencies") && man["dependencies"].is_array()
                        ? man["dependencies"]
                        : json::array();
        for (const auto &dep : deps) {
            std::string dtype = "template", dkey;
            if (dep.is_string()) {
                dkey = dep.get<std::string>();
            } else if (dep.is_object()) {
                dtype = dep.value("type", "template");
                dkey = dep.value("key", "");
            }
            if (dkey.empty()) continue;  // Python: only deps with a key
            std::optional<std::string> dver;
            if (dep.is_object() && dep.contains("version") && !dep["version"].is_null())
                dver = dep["version"].is_string() ? dep["version"].get<std::string>()
                                                  : dep["version"].dump();
            db.exec_params(
                "INSERT INTO template_dependencies (template_id, dep_type, dep_key, "
                "dep_version) VALUES (?,?,?,?)",
                {std::to_string(out_id), sql::truncate_chars(dtype, 30),
                 sql::truncate_chars(dkey, 150), dver});
        }
        tpl_audit(db, user.id, "TEMPLATE_IMPORT", out_id,
                  "导入模板 " + name + " v" + std::to_string(out_version));
        db.commit();
    } catch (const std::exception &e) {
        try {
            db.rollback();
        } catch (...) {
        }
        err = e.what();
        return false;
    }
    return true;
}

// Failed ImportPreviewOut: all fields present, the rest null.
json import_fail_result(const std::string &filename, const std::string &err) {
    return json{{"ok", false},
                {"filename", filename},
                {"manifest", nullptr},
                {"summary", nullptr},
                {"conflicts", nullptr},
                {"missing_dependencies", nullptr},
                {"scripts", nullptr},
                {"sha256", nullptr},
                {"size", nullptr},
                {"error", err}};
}

// One parsed package through the import flow (confirm or preview).
ImportOutcome import_one(db::Db &db, const tpl::ParsedPackage &pkg,
                         const std::string &filename, const std::string &sha, int64_t size,
                         bool confirm, const auth::UserRow &user) {
    ImportOutcome oc;
    json result;
    result["filename"] = filename;
    auto null_keys = [&](json &r) {
        // ImportPreviewOut.model_dump() always emits every field.
        for (const char *k : {"manifest", "summary", "conflicts",
                              "missing_dependencies", "scripts", "sha256", "size", "error"})
            if (!r.contains(k)) r[k] = nullptr;
    };
    if (!confirm) {
        json preview;
        preview_import(db, pkg, sha, size, preview);
        result["ok"] = true;
        result["manifest"] = preview["manifest"];
        result["summary"] = preview["summary"];
        result["conflicts"] = preview["conflicts"];
        result["missing_dependencies"] = preview["missing_dependencies"];
        result["scripts"] = preview["scripts"];
        result["sha256"] = preview["sha256"];
        result["size"] = preview["size"];
        null_keys(result);
        oc.ok = true;
        oc.result = result;
        return oc;
    }
    int64_t tid = 0, ver = 0;
    std::string err;
    if (!confirm_import(db, pkg, user, tid, ver, err)) {
        result["ok"] = false;
        result["error"] = err;
        null_keys(result);
        record_import_failure(db, filename, err, size, sha, user.id);
        oc.result = result;
        return oc;
    }
    oc.ok = true;
    oc.tpl_id = tid;
    oc.version = ver;
    oc.name = pkg.manifest.value("name", "");
    record_import_success(db, filename, oc.name, tid, size, sha, user.id);
    result["ok"] = true;
    result["manifest"] = pkg.manifest;
    result["summary"] = json{{"template_id", tid}, {"name", oc.name}, {"version", ver}};
    null_keys(result);
    oc.result = result;
    return oc;
}

// ---- apply helpers ----
// Ordered (key, value) pairs, mirroring Python's summary["created"] insertion
// order. Returns nullopt + err on TemplateError.

using Created = std::vector<std::pair<std::string, json>>;

std::string substitute_n(const std::string &s, int64_t n) {
    std::string out = s;
    std::string num = std::to_string(n);
    size_t pos = 0;
    while ((pos = out.find("{n}", pos)) != std::string::npos) {
        out.replace(pos, 3, num);
        pos += num.size();
    }
    return out;
}

struct DevRef {
    int64_t id = 0;
    std::string code;
};

std::optional<DevRef> pick_device(db::Db &db, const json &params, std::string &err) {
    if (params.contains("device_id") && !params["device_id"].is_null()) {
        int64_t did = 0;
        if (params["device_id"].is_number_integer()) {
            did = params["device_id"].get<int64_t>();
        } else if (params["device_id"].is_string()) {
            try {
                did = std::stoll(params["device_id"].get<std::string>());
            } catch (...) {
                did = 0;
            }
        }
        if (did) {
            auto r = db.query_one("SELECT id, device_code FROM devices WHERE id = ?",
                                  {std::to_string(did)});
            if (r)
                return DevRef{sql::cell_int(*r, 0).value_or(0),
                              sql::cell_str(*r, 1).value_or("")};
        }
    }
    if (params.contains("device_code") && params["device_code"].is_string() &&
        !params["device_code"].get<std::string>().empty()) {
        std::string code = params["device_code"].get<std::string>();
        auto r = db.query_one("SELECT id, device_code FROM devices WHERE device_code = ?",
                              {code});
        if (r)
            return DevRef{sql::cell_int(*r, 0).value_or(0),
                          sql::cell_str(*r, 1).value_or("")};
    }
    auto r = db.query_one("SELECT id, device_code FROM devices ORDER BY id LIMIT 1", {});
    if (!r) {
        err = "系统中没有任何设备：请先创建设备，或在应用参数中指定 device_id。";
        return std::nullopt;
    }
    return DevRef{sql::cell_int(*r, 0).value_or(0), sql::cell_str(*r, 1).value_or("")};
}

std::optional<std::string> json_num_param(const json &v) {
    if (v.is_null()) return std::nullopt;
    if (v.is_number()) return sql::fmt_double(v.get<double>());
    if (v.is_string()) {
        try {
            return sql::fmt_double(std::stod(v.get<std::string>()));
        } catch (...) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

std::optional<Created> apply_devices(db::Db &db, const json &content, const json &params,
                                     std::string &err) {
    json specs = content.contains("devices") && content["devices"].is_array()
                     ? content["devices"]
                     : json::array();
    int64_t start = 1;
    if (params.contains("start_index") && params["start_index"].is_number_integer())
        start = params["start_index"].get<int64_t>();
    if (start < 1) start = 1;
    int64_t count = 1;
    if (params.contains("count") && params["count"].is_number_integer() &&
        params["count"].get<int64_t>() != 0)
        count = params["count"].get<int64_t>();
    else if (content.contains("count") && content["count"].is_number_integer() &&
             content["count"].get<int64_t>() != 0)
        count = content["count"].get<int64_t>();
    if (count < 1) count = 1;
    json created = json::array();
    int64_t comps = 0;
    auto now = util::format_db(util::now_utc());
    for (const auto &spec : specs) {
        if (!spec.is_object()) continue;
        std::string spec_code = spec.value("device_code", "");
        std::string spec_name = spec.value("name", "");
        std::string protocol = sql::truncate_chars(spec.value("protocol", "Modbus TCP"), 30);
        std::string location = spec.value("location", "");
        std::string ip = spec.value("ip_address", "");
        std::optional<int64_t> model_id;
        if (spec.contains("model_name") && spec["model_name"].is_string() &&
            !spec["model_name"].get<std::string>().empty()) {
            std::string mname =
                sql::truncate_chars(spec["model_name"].get<std::string>(), 100);
            std::string manu = spec.value("manufacturer", "");
            auto mr = db.query_one("SELECT id FROM device_models WHERE model_name = ?",
                                   {mname});
            if (mr) {
                model_id = sql::cell_int(*mr, 0);
            } else {
                db.exec_params(
                    "INSERT INTO device_models (model_name, manufacturer) VALUES (?,?)",
                    {mname, manu});
                model_id = db.last_insert_rowid();
            }
        }
        for (int64_t n = start; n < start + count; ++n) {
            std::string code = substitute_n(spec_code, n);
            std::string name = substitute_n(spec_name.empty() ? code : spec_name, n);
            if (code.empty()) {
                err = "设备定义缺少 device_code。";
                return std::nullopt;
            }
            auto exists = db.query_one("SELECT id FROM devices WHERE device_code = ?",
                                       {code});
            if (exists) continue;
            db.exec_params(
                "INSERT INTO devices (device_code, name, model_id, protocol, location, "
                "status, health_score, ip_address, created_at, updated_at) "
                "VALUES (?,?,?,?,?,'offline',100,?,?,?)",
                {sql::truncate_chars(code, 50), sql::truncate_chars(name, 150),
                 model_id ? std::optional<std::string>(std::to_string(*model_id))
                          : std::nullopt,
                 protocol, location, ip, now, now});
            int64_t did = db.last_insert_rowid();
            created.push_back(sql::truncate_chars(code, 50));
            if (spec.contains("components") && spec["components"].is_array()) {
                for (const auto &comp : spec["components"]) {
                    if (!comp.is_object() || !comp.contains("component_name") ||
                        !comp["component_name"].is_string() ||
                        comp["component_name"].get<std::string>().empty())
                        continue;
                    std::string cname = sql::truncate_chars(
                        comp["component_name"].get<std::string>(), 100);
                    std::string unit = sql::truncate_chars(comp.value("unit", "%"), 20);
                    std::string tag_addr = comp.value("tag_address", "");
                    db.exec_params(
                        "INSERT INTO device_components (device_id, component_name, unit, "
                        "is_major, low_limit, high_limit, tag_address) VALUES (?,?,?,?,?,?,?)",
                        {std::to_string(did), cname, unit,
                         comp.value("is_major", true) ? "1" : "0",
                         comp.contains("low_limit") ? json_num_param(comp["low_limit"])
                                                    : std::nullopt,
                         comp.contains("high_limit") ? json_num_param(comp["high_limit"])
                                                     : std::nullopt,
                         tag_addr});
                    ++comps;
                }
            }
        }
    }
    return Created{{"devices", created}, {"components", comps}};
}

std::optional<Created> apply_tags(db::Db &db, const json &content, const json &params,
                                  std::string &err) {
    auto dev = pick_device(db, params, err);
    if (!dev) return std::nullopt;
    json specs = content.contains("tags") && content["tags"].is_array()
                     ? content["tags"]
                     : json::array();
    json created = json::array();
    for (const auto &spec : specs) {
        if (!spec.is_object()) continue;
        std::string code = substitute_n(spec.value("tag_code", ""), dev->id);
        if (code.empty()) {
            err = "TAG 定义缺少 tag_code。";
            return std::nullopt;
        }
        std::string name = substitute_n(spec.value("name", code), dev->id);
        auto exists = db.query_one(
            "SELECT id FROM device_tags WHERE device_id = ? AND tag_code = ?",
            {std::to_string(dev->id), code});
        if (exists) continue;
        std::string dtype = sql::truncate_chars(spec.value("data_type", "float"), 30);
        std::string unit = spec.value("unit", "");
        std::string desc = spec.value("description", "");
        db.exec_params(
            "INSERT INTO device_tags (device_id, tag_code, name, data_type, unit, "
            "description, min_value, max_value, enabled) VALUES (?,?,?,?,?,?,?,?,1)",
            {std::to_string(dev->id), sql::truncate_chars(code, 100),
             sql::truncate_chars(name, 150), dtype, unit, desc,
             spec.contains("min_value") ? json_num_param(spec["min_value"])
                                        : std::nullopt,
             spec.contains("max_value") ? json_num_param(spec["max_value"])
                                        : std::nullopt});
        created.push_back(dev->code + "/" + code);
    }
    return Created{{"device_tags", created}};
}

std::optional<Created> apply_gateways(db::Db &db, const json &content,
                                      std::string &err) {
    json specs = content.contains("gateways") && content["gateways"].is_array()
                     ? content["gateways"]
                     : json::array();
    json created = json::array();
    for (const auto &spec : specs) {
        if (!spec.is_object()) continue;
        std::string code = sql::trim_ascii(spec.value("gateway_code", ""));
        if (code.empty()) {
            err = "网关定义缺少 gateway_code。";
            return std::nullopt;
        }
        auto exists = db.query_one("SELECT id FROM gateways WHERE gateway_code = ?",
                                   {code});
        if (exists) continue;
        std::string name = sql::truncate_chars(spec.value("name", code), 150);
        std::string ip = spec.value("ip_address", "");
        std::optional<std::string> port;
        if (spec.contains("port") && !spec["port"].is_null()) {
            if (spec["port"].is_number_integer())
                port = std::to_string(spec["port"].get<int64_t>());
            else if (spec["port"].is_string())
                port = spec["port"].get<std::string>();
        }
        std::string protocol = sql::truncate_chars(spec.value("protocol", "MQTT"), 30);
        db.exec_params(
            "INSERT INTO gateways (gateway_code, name, ip_address, port, protocol, "
            "status) VALUES (?,?,?,?,?, 'offline')",
            {sql::truncate_chars(code, 50), name, ip, port, protocol});
        created.push_back(code);
    }
    return Created{{"gateways", created}};
}

std::optional<Created> apply_alarm_rules(db::Db &db, const json &content,
                                         const json &params, std::string &err) {
    auto dev = pick_device(db, params, err);
    if (!dev) return std::nullopt;
    json specs = content.contains("alarm_rules") && content["alarm_rules"].is_array()
                     ? content["alarm_rules"]
                     : json::array();
    auto comps = db.query(
        "SELECT component_name, low_limit, high_limit FROM device_components WHERE "
        "device_id = ? ORDER BY component_name",
        {std::to_string(dev->id)});
    json created = json::array();
    for (const auto &rule : specs) {
        if (!rule.is_object()) continue;
        std::string match = rule.contains("match_component") && rule["match_component"].is_string()
                                ? rule["match_component"].get<std::string>()
                                : "";
        std::string rtype = sql::truncate_chars(rule.value("rule_type", "threshold"), 30);
        std::string severity = sql::truncate_chars(rule.value("severity", "warning"), 20);
        std::string severity_raw =
            rule.contains("severity") && !rule["severity"].is_null()
                ? (rule["severity"].is_string() ? rule["severity"].get<std::string>()
                                                : rule["severity"].dump())
                : "None";
        double delta = 0.0;
        if (rule.contains("high_limit_delta") && rule["high_limit_delta"].is_number())
            delta = rule["high_limit_delta"].get<double>();
        for (const auto &comp : comps) {
            std::string cname = sql::cell_str(comp, 0).value_or("");
            if (!match.empty() && match != "*" && match != cname) continue;
            std::optional<double> base = sql::cell_double(comp, 2);
            std::optional<double> high;
            if (rule.contains("high_limit") && !rule["high_limit"].is_null()) {
                if (rule["high_limit"].is_number())
                    high = rule["high_limit"].get<double>();
                else if (rule["high_limit"].is_string()) {
                    try {
                        high = std::stod(rule["high_limit"].get<std::string>());
                    } catch (...) {
                    }
                }
            } else if (base) {
                high = *base + delta;
            }
            if (!high) continue;
            auto exists = db.query_one(
                "SELECT id FROM alarm_rules WHERE device_id = ? AND component_name = ? "
                "AND severity = ?",
                {std::to_string(dev->id), cname, severity});
            if (exists) continue;
            db.exec_params(
                "INSERT INTO alarm_rules (device_id, component_name, rule_type, "
                "low_limit, high_limit, severity, is_enabled, deadband, delay_seconds, "
                "chatter_window_seconds, chatter_limit) "
                "VALUES (?,?,?,?,?,?,1,0,0,60,0)",
                {std::to_string(dev->id), cname, rtype,
                 rule.contains("low_limit") ? json_num_param(rule["low_limit"])
                                            : std::nullopt,
                 sql::fmt_double(*high), severity});
            created.push_back(dev->code + "/" + cname + "/" + severity_raw);
        }
    }
    return Created{{"alarm_rules", created}};
}

std::optional<Created> apply_assets(db::Db &db, const json &content, std::string &err) {
    json specs = content.contains("assets") && content["assets"].is_array()
                     ? content["assets"]
                     : json::array();
    json created = json::array();
    for (const auto &spec : specs) {
        if (!spec.is_object()) continue;
        std::string code = sql::trim_ascii(spec.value("asset_code", ""));
        if (code.empty()) {
            err = "资产定义缺少 asset_code。";
            return std::nullopt;
        }
        auto exists = db.query_one("SELECT id FROM assets WHERE asset_code = ?", {code});
        if (exists) continue;
        std::string name = sql::truncate_chars(spec.value("name", code), 150);
        std::string category = spec.value("category", "");
        std::string status = sql::truncate_chars(spec.value("status", "in_use"), 20);
        int64_t years = 10;
        if (spec.contains("depreciation_years") &&
            spec["depreciation_years"].is_number_integer())
            years = spec["depreciation_years"].get<int64_t>();
        db.exec_params(
            "INSERT INTO assets (asset_code, name, category, status, depreciation_years) "
            "VALUES (?,?,?,?,?)",
            {sql::truncate_chars(code, 50), name, category, status, std::to_string(years)});
        created.push_back(code);
    }
    return Created{{"assets", created}};
}

std::optional<Created> apply_sops(db::Db &db, const json &content, std::string &err) {
    json specs = content.contains("sops") && content["sops"].is_array()
                     ? content["sops"]
                     : json::array();
    json created = json::array();
    for (const auto &spec : specs) {
        if (!spec.is_object()) continue;
        std::string title = sql::trim_ascii(spec.value("title", ""));
        std::string body = sql::trim_ascii(spec.value("content", ""));
        if (title.empty() || body.empty()) {
            err = "SOP 定义缺少 title 或 content。";
            return std::nullopt;
        }
        auto exists = db.query_one("SELECT id FROM sops WHERE title = ?", {title});
        if (exists) continue;
        std::string stype = sql::truncate_chars(spec.value("sop_type", "daily"), 30);
        std::string model = spec.value("model_name", "");
        std::optional<int64_t> model_id;
        if (!model.empty()) {
            auto mr = db.query_one("SELECT id FROM device_models WHERE model_name = ?",
                                   {model});
            if (mr) model_id = sql::cell_int(*mr, 0);
        }
        db.exec_params(
            "INSERT INTO sops (sop_type, title, content, model_id) VALUES (?,?,?,?)",
            {stype, sql::truncate_chars(title, 200), body,
             model_id ? std::optional<std::string>(std::to_string(*model_id))
                      : std::nullopt});
        created.push_back(title);
    }
    return Created{{"sops", created}};
}

std::vector<std::string> split_paras(const std::string &body) {
    std::vector<std::string> paras;
    std::string cur;
    size_t i = 0;
    while (i < body.size()) {
        if (body[i] == '\n') {
            size_t j = i + 1;
            while (j < body.size() &&
                   (body[j] == ' ' || body[j] == '\t' || body[j] == '\r'))
                ++j;
            if (j < body.size() && body[j] == '\n') {
                // Blank-line separator (\n\s*\n): flush the paragraph.
                if (!sql::trim_ascii(cur).empty()) paras.push_back(cur);
                cur.clear();
                i = j + 1;
            } else {
                cur += '\n';
                ++i;
            }
        } else {
            cur += body[i];
            ++i;
        }
    }
    if (!sql::trim_ascii(cur).empty()) paras.push_back(cur);
    return paras;
}

std::optional<Created> apply_knowledge(db::Db &db, const json &content, const Tpl &t,
                                       const auth::UserRow &user) {
    json spec = content.contains("knowledge") && content["knowledge"].is_object()
                    ? content["knowledge"]
                    : json::object();
    std::string title = sql::truncate_chars(spec.value("title", t.name + " 生成文档"), 255);
    auto exists = db.query_one("SELECT id FROM knowledge_documents WHERE title = ?",
                               {title});
    if (exists) return Created{{"knowledge_documents", json::array()}};
    std::string dtype = sql::truncate_chars(spec.value("doc_type", "manual"), 30);
    std::string body = spec.value("content", "");
    db.exec_params(
        "INSERT INTO knowledge_documents (title, doc_type, uploaded_by, status) "
        "VALUES (?,?,?, 'ready')",
        {title, dtype, std::to_string(user.id)});
    int64_t doc_id = db.last_insert_rowid();
    auto paras = split_paras(body);
    size_t n = 0;
    for (const auto &para : paras) {
        if (n >= 20) break;
        std::string chunk = sql::trim_ascii(para);
        if (chunk.empty()) continue;
        db.exec_params(
            "INSERT INTO knowledge_chunks (document_id, chunk_index, content) "
            "VALUES (?,?,?)",
            {std::to_string(doc_id), std::to_string(n),
             sql::truncate_chars(chunk, 1000)});
        ++n;
    }
    return Created{{"knowledge_documents", json::array({title})}};
}

// ---- export helpers ----

// Decode one UTF-8 code point; returns bytes consumed (0 on invalid).
size_t utf8_decode(const std::string &s, size_t i, uint32_t &cp) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { cp = c; return 1; }
    int n = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 0;
    if (n == 0 || i + (size_t)n > s.size()) return 0;
    cp = c & (0x7F >> n);
    for (int k = 1; k < n; ++k) {
        unsigned char cc = static_cast<unsigned char>(s[i + k]);
        if ((cc & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (cc & 0x3F);
    }
    return (size_t)n;
}

// Python re \w on str: letters/digits/underscore in any script.
// Punctuation/symbol/separator code points are NOT word chars, so they
// are replaced — including fullwidth （） U+FF08/U+FF09 and CJK punctuation.
// Approximation: keep a code point unless it falls in a punctuation /
// symbol / separator block (ASCII punct handled by the caller rule).
bool utf8_is_word_char(uint32_t cp) {
    if (cp < 0x80) return false;  // ASCII handled separately
    if (cp == 0x00B5 || cp == 0x00AA || cp == 0x00BA) return true;
    if (cp == 0x00A1 || cp == 0x00AB || cp == 0x00BB || cp == 0x00BF ||
        cp == 0x00D7 || cp == 0x00F7) return false;
    if (cp >= 0x00A2 && cp <= 0x00A5) return false;  // currency signs
    if (cp >= 0x2000 && cp <= 0x206F) return false;  // general punctuation
    if (cp >= 0x20A0 && cp <= 0x20CF) return false;  // currency symbols
    if (cp >= 0x3000 && cp <= 0x303F) return false;  // CJK symbols/punct
    if (cp >= 0xFE00 && cp <= 0xFE0F) return false;  // variation selectors
    if (cp >= 0xFE10 && cp <= 0xFE1F) return false;  // vertical forms
    if (cp >= 0xFE20 && cp <= 0xFE2F) return false;  // combining marks
    if (cp >= 0xFE30 && cp <= 0xFE6F) return false;  // CJK compat forms
    if (cp >= 0xFF00 && cp <= 0xFF0F) return false;  // fullwidth punct !-/
    if (cp >= 0xFF1A && cp <= 0xFF20) return false;  // fullwidth punct :-@
    if (cp >= 0xFF3B && cp <= 0xFF40) return false;  // fullwidth punct [-`
    if (cp >= 0xFF5B && cp <= 0xFF65) return false;  // fullwidth punct {-~
    if (cp >= 0xFFF0) return false;                  // specials
    return true;  // letters/digits (incl. CJK, kana, hangul) and the rest
}

std::string safe_export_name(const std::string &name) {
    // Python: re.sub(r"[^\w.-]+", "_", name)[:60] or "template"
    std::string out;
    size_t i = 0;
    while (i < name.size()) {
        uint32_t cp = 0;
        size_t n = utf8_decode(name, i, cp);
        if (n == 0) {  // invalid byte: treat as punctuation
            if (out.empty() || out.back() != '_') out += '_';
            ++i;
            continue;
        }
        bool word = false;
        if (cp < 0x80) {
            word = (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
                   (cp >= '0' && cp <= '9') || cp == '_' || cp == '.' || cp == '-';
        } else {
            word = utf8_is_word_char(cp);
        }
        if (word) {
            out.append(name, i, n);
        } else if (out.empty() || out.back() != '_') {
            out += '_';
        }
        i += n;
    }
    std::string t = sql::truncate_chars(out, 60);
    if (t.empty()) return "template";
    return t;
}

std::string percent_quote(const std::string &s) {
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (ok) {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

std::string ascii_strip(const std::string &s) {
    std::string out;
    for (unsigned char c : s) {
        if (c < 0x80) out += static_cast<char>(c);
    }
    return out;
}

std::string export_package_bytes(db::Db &db, const Tpl &t, std::string &filename) {
    json content;
    std::string err;
    if (!version_content(db, t, t.current_version, content, err))
        throw std::runtime_error(err);
    json manifest;
    manifest["uid"] = t.uid;
    manifest["name"] = t.name;
    manifest["category"] = t.category;
    manifest["version"] = "1." + std::to_string(t.current_version) + ".0";
    manifest["min_aims_version"] = tpl::kCurrentVersion;
    manifest["author"] = t.author ? *t.author : "AIMS";
    manifest["description"] = t.description ? json(*t.description) : json(nullptr);
    manifest["tags"] = t.tags;
    manifest["is_public"] = t.is_public;
    manifest["exported_from_version"] = t.current_version;
    auto rows = db.query(
        "SELECT version FROM template_versions WHERE template_id = ? ORDER BY version",
        {std::to_string(t.id)});
    json history = json::array();
    for (const auto &r : rows) history.push_back(sql::cell_int(r, 0).value_or(0));
    manifest["history_versions"] = history;
    json deps = json::array();
    auto drows = db.query(
        "SELECT dep_type, dep_key, dep_version FROM template_dependencies "
        "WHERE template_id = ? ORDER BY dep_type, dep_key",
        {std::to_string(t.id)});
    for (const auto &r : drows) {
        json d;
        d["type"] = sql::cell_str(r, 0).value_or("");
        d["key"] = sql::cell_str(r, 1).value_or("");
        d["version"] = j_str(sql::cell_str(r, 2));
        deps.push_back(d);
    }
    manifest["dependencies"] = deps;
    filename = safe_export_name(t.name) + ".aimstpl";
    std::optional<std::string> rd;
    if (t.description && !t.description->empty()) rd = *t.description;
    return tpl::build_package(manifest, content, rd);
}

json detail_json(db::Db &db, const Tpl &t) {
    json j = tpl_json(t);
    json content;
    std::string err;
    if (version_content(db, t, t.current_version, content, err)) {
        j["content"] = content;
    } else {
        j["content"] = json::object();
    }
    json versions = json::array();
    auto rows = db.query(
        "SELECT version FROM template_versions WHERE template_id = ? ORDER BY version",
        {std::to_string(t.id)});
    for (const auto &r : rows) versions.push_back(sql::cell_int(r, 0).value_or(0));
    j["versions"] = versions;
    auto mr = db.query_one(
        "SELECT manifest FROM template_versions WHERE template_id = ? ORDER BY version "
        "DESC LIMIT 1",
        {std::to_string(t.id)});
    std::string readme;
    if (mr) {
        try {
            json m = json::parse(sql::cell_str(*mr, 0).value_or("{}"));
            if (m.contains("description") && m["description"].is_string())
                readme = m["description"].get<std::string>();
        } catch (...) {
        }
    }
    j["readme"] = readme.empty() ? json(nullptr) : json(readme);
    return j;
}

drogon::HttpResponsePtr zip_response(const std::string &bytes,
                                     const std::string &filename,
                                     const std::optional<std::string> &tpl_uid) {
    std::string ascii = ascii_strip(filename);
    if (ascii.empty()) ascii = "template.aimstpl";
    std::string disp = "attachment; filename=\"" + ascii + "\"; filename*=UTF-8''" +
                       percent_quote(filename);
    auto resp = binary_response(200, bytes, "application/zip", disp);
    if (tpl_uid) resp->addHeader("X-Template-Uid", *tpl_uid);
    return resp;
}

}  // namespace

// ---- handlers ----

void TemplatesController::listCategories(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "tpl", err)) return callback(err);
    json out;
    out["categories"] = tpl::kCategories;
    callback(json_response(200, out));
}

void TemplatesController::listTemplates(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "tpl", err)) return callback(err);
    AppContext &ctx = app_context();
    db::Db &db = *ctx.db;
    try {
        tpl::seed_builtin_templates(db);
        json problems = json::array();
        int64_t skip = 0, limit = 200;
        if (!query_page(req, 200, skip, limit, problems))
            return callback(problems_response(problems));
        std::string q = req->getParameter("q");
        if (sql::char_count(q) > 100) {
            val::add_problem(problems, "string_too_long", val::loc("query", "q"),
                             "String should have at most 100 characters", q);
            return callback(problems_response(problems));
        }
        bool favorite = false, recent = false;
        if (!query_bool_param(req, "favorite", false, favorite, problems) ||
            !query_bool_param(req, "recent", false, recent, problems))
            return callback(problems_response(problems));
        std::string where = "1=1";
        db::Params params;
        std::string cat = req->getParameter("category");
        if (!cat.empty()) {
            where += " AND category = ?";
            params.push_back(cat);
        }
        std::string src = req->getParameter("source");
        if (!src.empty()) {
            where += " AND source = ?";
            params.push_back(src);
        }
        if (favorite) where += " AND is_favorite = 1";
        if (!q.empty()) {
            where += " AND (name LIKE ? OR description LIKE ?)";
            std::string pat = "%" + q + "%";
            params.push_back(pat);
            params.push_back(pat);
        }
        std::string order = recent ? "last_used_at DESC, updated_at DESC"
                                   : "source ASC, name ASC";
        std::string sql = "SELECT " + std::string(kTplCols) +
                          " FROM template_registry WHERE " + where + " ORDER BY " + order +
                          " LIMIT ? OFFSET ?";
        params.push_back(std::to_string(limit));
        params.push_back(std::to_string(skip));
        json out = json::array();
        for (const auto &r : db.query(sql, params)) out.push_back(tpl_json(row_to_tpl(r)));
        callback(json_response(200, out));
    } catch (const std::exception &e) {
        callback(error_response(500, e.what()));
    }
}

void TemplatesController::createTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "template.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        json problems = json::array();
        std::string name, category;
        std::optional<std::string> author, desc;
        bool ok = val::req_string(*body, "name", name, problems);
        ok = val::req_string(*body, "category", category, problems) && ok;
        if (ok) {
            if (sql::char_count(name) > 150) {
                val::add_problem(problems, "string_too_long", val::loc("body", "name"),
                                 "String should have at most 150 characters", name);
                ok = false;
            }
            if (sql::char_count(category) > 50) {
                val::add_problem(problems, "string_too_long", val::loc("body", "category"),
                                 "String should have at most 50 characters", category);
                ok = false;
            }
        }
        ok = val::optional_string(*body, "author", 100, author, problems) && ok;
        ok = val::optional_string(*body, "description", std::string::npos, desc, problems) &&
             ok;
        if (!body->contains("content")) {
            val::missing(problems, "body", "content", *body);
            ok = false;
        } else if (!(*body)["content"].is_object()) {
            val::add_problem(problems, "dict_type", val::loc("body", "content"),
                             "Input should be a valid dictionary", (*body)["content"]);
            ok = false;
        }
        json tags = json::array();
        if (body->contains("tags") && !(*body)["tags"].is_null()) {
            if (!(*body)["tags"].is_array()) {
                val::add_problem(problems, "list_type", val::loc("body", "tags"),
                                 "Input should be a valid list", (*body)["tags"]);
                ok = false;
            } else {
                for (const auto &x : (*body)["tags"]) {
                    if (!x.is_string()) {
                        val::add_problem(problems, "string_type",
                                         val::loc("body", "tags"),
                                         "Input should be a valid string", x);
                        ok = false;
                        break;
                    }
                }
                if (ok) tags = (*body)["tags"];
            }
        }
        bool is_public = true, is_default = false;
        ok = val::def_bool(*body, "is_public", true, is_public, problems) && ok;
        ok = val::def_bool(*body, "is_default", false, is_default, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        tpl::seed_builtin_templates(db);
        if (!tpl::valid_category(category)) {
            std::string opts;
            for (size_t i = 0; i < tpl::kCategories.size(); ++i) {
                if (i) opts += "、";
                opts += tpl::kCategories[i];
            }
            return error_response(400, "未知分类「" + category + "」，可选：" + opts);
        }
        auto dup = db.query_one(
            "SELECT id FROM template_registry WHERE name = ? AND source = 'custom'",
            {name});
        if (dup) return error_response(409, "已存在同名自定义模板「" + name + "」。");
        auto now = util::format_db(util::now_utc());
        std::string new_uid = tpl::new_uid();
        db.exec_params(
            "INSERT INTO template_registry (template_uid, name, category, source, "
            "description, author, tags, is_public, is_default, is_favorite, "
            "scripts_enabled, current_version, created_by, created_at, updated_at) "
            "VALUES (?,?,?,?,?,?,?,?,?,0,0,1,?,?,?)",
            {new_uid, name, category, "custom",
             desc ? std::optional<std::string>(*desc) : std::nullopt,
             author ? *author : authed->user.username, tags.dump(),
             is_public ? "1" : "0", is_default ? "1" : "0",
             std::to_string(authed->user.id), now, now});
        int64_t id = db.last_insert_rowid();
        json manifest;
        manifest["uid"] = new_uid;
        manifest["name"] = name;
        manifest["category"] = category;
        manifest["version"] = "1.0.0";
        manifest["min_aims_version"] = tpl::kCurrentVersion;
        manifest["author"] = author ? *author : authed->user.username;
        db.exec_params(
            "INSERT INTO template_versions (template_id, version, content, manifest, "
            "created_by, created_at) VALUES (?,?,?,?,?,?)",
            {std::to_string(id), "1", (*body)["content"].dump(), manifest.dump(),
             std::to_string(authed->user.id), now});
        tpl_audit(db, authed->user.id, "TEMPLATE_CREATE", id, "创建模板「" + name + "」");
        db.commit();
        auto t = load_tpl(db, id);
        // create returns TemplateOut (summary), like Python.
        auto resp = json_response(201, t ? tpl_json(*t) : json::object());
        return resp;
    });
}

void TemplatesController::getTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "tpl", err)) return callback(err);
    json problems = json::array();
    int64_t id = 0;
    if (!path_id(template_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto t = load_tpl(*ctx.db, id);
    if (!t) return callback(error_response(404, "模板不存在。"));
    callback(json_response(200, detail_json(*ctx.db, *t)));
}

void TemplatesController::updateTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "template.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        json problems = json::array();
        std::optional<std::optional<std::string>> name, category, description, author,
            changelog;
        std::optional<json> tags;
        std::optional<bool> is_public, is_default;
        std::optional<json> content;
        bool ok = patch_opt_string(*body, "name", name, problems);
        ok = patch_opt_string(*body, "category", category, problems) && ok;
        ok = patch_opt_string(*body, "description", description, problems) && ok;
        ok = patch_opt_string(*body, "author", author, problems) && ok;
        ok = patch_opt_string(*body, "changelog", changelog, problems) && ok;
        if (body->contains("tags") && !(*body)["tags"].is_null()) tags = (*body)["tags"];
        // TemplateUpdate uses exclude_unset: absent fields keep their value
        // (val::opt_bool defaults absent to false, which clobbered is_public).
        if (body->contains("is_public") && !(*body)["is_public"].is_null()) {
            bool v = false;
            ok = val::req_bool(*body, "is_public", v, problems) && ok;
            if (ok) is_public = v;
        }
        if (body->contains("is_default") && !(*body)["is_default"].is_null()) {
            bool v = false;
            ok = val::req_bool(*body, "is_default", v, problems) && ok;
            if (ok) is_default = v;
        }
        if (body->contains("content") && !(*body)["content"].is_null())
            content = (*body)["content"];
        if (!ok) return problems_response(problems);
        if (name && name->has_value() && sql::char_count(**name) > 150) {
            val::add_problem(problems, "string_too_long", val::loc("body", "name"),
                             "String should have at most 150 characters", **name);
            return problems_response(problems);
        }
        if (category && category->has_value() && sql::char_count(**category) > 50) {
            val::add_problem(problems, "string_too_long", val::loc("body", "category"),
                             "String should have at most 50 characters", **category);
            return problems_response(problems);
        }
        if (author && author->has_value() && sql::char_count(**author) > 100) {
            val::add_problem(problems, "string_too_long", val::loc("body", "author"),
                             "String should have at most 100 characters", **author);
            return problems_response(problems);
        }
        if (changelog && changelog->has_value() && sql::char_count(**changelog) > 300) {
            val::add_problem(problems, "string_too_long", val::loc("body", "changelog"),
                             "String should have at most 300 characters", **changelog);
            return problems_response(problems);
        }
        if (content && !content->is_object())
            return error_response(400, "模板正文（content）必须是 JSON 对象。");
        json problems2 = json::array();
        int64_t id = 0;
        if (!path_id(template_id, id, problems2)) return problems_response(problems2);
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        auto t = load_tpl(db, id);
        if (!t) return error_response(404, "模板不存在。");
        if (t->source == "system" &&
            ((name && name->has_value()) || (category && category->has_value())))
            return error_response(403, "系统内置模板不允许改名或改分类。");
        try {
            ensure_can_modify(*t, authed->user);
        } catch (const std::runtime_error &e) {
            return error_response(403, e.what());
        }
        auto now = util::format_db(util::now_utc());
        auto set_col = [&](const std::string &col, const std::string &val) {
            db.exec_params("UPDATE template_registry SET " + col + " = ? WHERE id = ?",
                           {val, std::to_string(t->id)});
        };
        if (name && name->has_value()) set_col("name", **name);
        if (category && category->has_value()) set_col("category", **category);
        auto set_col_null = [&](const std::string &col) {
            db.exec_params("UPDATE template_registry SET " + col + " = NULL WHERE id = ?",
                           {std::to_string(t->id)});
        };
        if (description) {
            if (description->has_value()) set_col("description", **description);
            else set_col_null("description");
        }
        if (author) {
            if (author->has_value()) set_col("author", **author);
            else set_col_null("author");
        }
        if (tags) set_col("tags", tags->dump());
        if (is_public) set_col("is_public", *is_public ? "1" : "0");
        if (is_default) set_col("is_default", *is_default ? "1" : "0");
        set_col("updated_at", now);
        Tpl nt = *t;
        if (name && name->has_value()) nt.name = **name;
        if (category && category->has_value()) nt.category = **category;
        if (content) {
            // Python records TEMPLATE_UPDATE only when content changed:
            // "修改模板「{name}」→ v{new_version}".
            int64_t nv = add_version(db, nt, *content, std::nullopt,
                                     changelog && changelog->has_value()
                                         ? **changelog
                                         : std::optional<std::string>{},
                                     authed->user.id);
            nt.current_version = nv;
            tpl_audit(db, authed->user.id, "TEMPLATE_UPDATE", t->id,
                      "修改模板「" + nt.name + "」→ v" + std::to_string(nv));
        }
        db.commit();
        auto nt2 = load_tpl(db, t->id);
        // update returns TemplateOut (summary), like Python.
        return json_response(200, nt2 ? tpl_json(*nt2) : json::object());
    });
}

void TemplatesController::deleteTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "template.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        json problems = json::array();
        int64_t id = 0;
        if (!path_id(template_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        auto t = load_tpl(db, id);
        if (!t) return error_response(404, "模板不存在。");
        if (t->source == "system")
            return error_response(403, "系统内置模板不允许删除。");
        try {
            ensure_can_modify(*t, authed->user);
        } catch (const std::runtime_error &e) {
            return error_response(403, e.what());
        }
        std::string name = t->name;
        db.exec_params("DELETE FROM template_registry WHERE id = ?",
                       {std::to_string(t->id)});
        tpl_audit(db, authed->user.id, "TEMPLATE_DELETE", t->id,
                  "删除模板「" + name + "」");
        db.commit();
        return no_content_response();
    });
}

void TemplatesController::duplicateTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "template.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        json problems = json::array();
        int64_t id = 0;
        if (!path_id(template_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        auto t = load_tpl(db, id);
        if (!t) return error_response(404, "模板不存在。");
        json content;
        std::string cerr;
        if (!version_content(db, *t, t->current_version, content, cerr))
            return error_response(404, cerr);
        auto now = util::format_db(util::now_utc());
        std::string copy_uid = tpl::new_uid();
        std::string copy_name = sql::truncate_chars(t->name + "（副本）", 150);
        db.exec_params(
            "INSERT INTO template_registry (template_uid, name, category, source, "
            "description, author, tags, is_public, is_default, is_favorite, "
            "scripts_enabled, current_version, created_by, created_at, updated_at) "
            "VALUES (?,?,?,?,?,?,?,1,0,0,0,1,?,?,?)",
            {copy_uid, copy_name, t->category, "custom",
             t->description ? std::optional<std::string>(*t->description) : std::nullopt,
             authed->user.username, t->tags.dump(),
             std::to_string(authed->user.id), now, now});
        int64_t cid = db.last_insert_rowid();
        json manifest;
        manifest["uid"] = copy_uid;
        manifest["name"] = copy_name;
        manifest["category"] = t->category;
        manifest["version"] = "1.0.0";
        manifest["min_aims_version"] = tpl::kCurrentVersion;
        manifest["author"] = authed->user.username;
        db.exec_params(
            "INSERT INTO template_versions (template_id, version, content, manifest, "
            "changelog, created_by, created_at) VALUES (?,?,?,?,'复制自模板 #" +
                std::to_string(t->id) + "',?,?)",
            {std::to_string(cid), "1", content.dump(), manifest.dump(),
             std::to_string(authed->user.id), now});
        log_usage(db, t->id, std::nullopt, "duplicate",
                  "复制为 #" + std::to_string(cid), authed->user.id);
        db.commit();
        auto ct = load_tpl(db, cid);
        return json_response(201, ct ? tpl_json(*ct) : json::object());
    });
}

void TemplatesController::favoriteTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "template.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        json problems = json::array();
        int64_t id = 0;
        if (!path_id(template_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        auto t = load_tpl(db, id);
        if (!t) return error_response(404, "模板不存在。");
        bool nv = !t->is_favorite;
        db.exec_params("UPDATE template_registry SET is_favorite = ?, updated_at = ? "
                       "WHERE id = ?",
                       {nv ? "1" : "0", util::format_db(util::now_utc()),
                        std::to_string(t->id)});
        db.commit();
        auto nt = load_tpl(db, t->id);
        return json_response(200, nt ? tpl_json(*nt) : json::object());
    });
}

void TemplatesController::defaultTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "template.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        json problems = json::array();
        int64_t id = 0;
        if (!path_id(template_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        auto t = load_tpl(db, id);
        if (!t) return error_response(404, "模板不存在。");
        db.exec_params(
            "UPDATE template_registry SET is_default = 0 WHERE category = ? AND id != ?",
            {t->category, std::to_string(t->id)});
        db.exec_params("UPDATE template_registry SET is_default = 1, updated_at = ? "
                       "WHERE id = ?",
                       {util::format_db(util::now_utc()), std::to_string(t->id)});
        db.commit();
        auto nt = load_tpl(db, t->id);
        return json_response(200, nt ? tpl_json(*nt) : json::object());
    });
}

void TemplatesController::importTemplates(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "template.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        json problems = json::array();
        bool confirm = false;
        if (!query_bool_param(req, "confirm", false, confirm, problems))
            return problems_response(problems);
        drogon::MultiPartParser parser;
        if (parser.parse(req) != 0)
            return error_response(400, "Could not parse multipart upload");
        auto files = parser.getFiles();
        if (files.empty()) return error_response(400, "请上传模板包文件。");
        if (files.size() > 50) return error_response(400, "一次最多导入 50 个模板包。");
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        json results = json::array();
        int64_t ok_count = 0;
        for (const auto &f : files) {
            std::string filename = f.getFileName();
            std::string data(f.fileContent());
            if (data.empty()) return error_response(400, "上传文件为空。");
            std::string sha = sha256_hex(data);
            std::string low = sql::lower_ascii(filename);
            bool is_aimstpl = low.size() >= 8 && low.substr(low.size() - 8) == ".aimstpl";
            if (is_aimstpl) {
                tpl::ParsedPackage pkg;
                std::string perr;
                if (!tpl::parse_package(data, pkg, perr)) {
                    if (confirm)
                        record_import_failure(db, filename, perr, (int64_t)data.size(),
                                              sha, authed->user.id);
                    results.push_back(import_fail_result(filename, perr));
                    continue;
                }
                auto oc = import_one(db, pkg, filename, sha, (int64_t)data.size(),
                                     confirm, authed->user);
                if (oc.ok) ++ok_count;
                results.push_back(oc.result);
            } else {
                std::vector<std::pair<std::string, std::string>> members;
                std::string berr;
                if (!tpl::iter_bundle(data, members, berr)) {
                    record_import_failure(db, filename, berr, (int64_t)data.size(), sha,
                                          authed->user.id);
                    results.push_back(import_fail_result(filename, berr));
                    continue;
                }
                for (const auto &[inner, inner_bytes] : members) {
                    std::string isha = sha256_hex(inner_bytes);
                    tpl::ParsedPackage pkg;
                    std::string perr;
                    if (!tpl::parse_package(inner_bytes, pkg, perr)) {
                        if (confirm)
                            record_import_failure(db, inner, perr,
                                                  (int64_t)inner_bytes.size(), isha,
                                                  authed->user.id);
                        results.push_back(import_fail_result(inner, perr));
                        continue;
                    }
                    auto oc = import_one(db, pkg, inner, isha, (int64_t)inner_bytes.size(),
                                         confirm, authed->user);
                    if (oc.ok) ++ok_count;
                    results.push_back(oc.result);
                }
            }
        }
        json out;
        out["results"] = results;
        out["total"] = (int64_t)results.size();
        out["ok_count"] = ok_count;
        return json_response(200, out);
    });
}

void TemplatesController::importLogs(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "tpl", err)) return callback(err);
    json problems = json::array();
    int64_t skip = 0, limit = 100;
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto rows = ctx.db->query(
        "SELECT id, filename, template_name, template_id, status, reason, file_size, "
        "file_sha256, created_at FROM template_import_logs ORDER BY id DESC LIMIT ? "
        "OFFSET ?",
        {std::to_string(limit), std::to_string(skip)});
    json out = json::array();
    for (const auto &r : rows) {
        json j;
        j["id"] = sql::cell_int(r, 0).value_or(0);
        j["filename"] = sql::cell_str(r, 1).value_or("");
        j["template_name"] = j_str(sql::cell_str(r, 2));
        j["template_id"] = sql::cell_int(r, 3) ? json(*sql::cell_int(r, 3)) : json(nullptr);
        j["status"] = sql::cell_str(r, 4).value_or("");
        j["reason"] = j_str(sql::cell_str(r, 5));
        j["file_size"] = sql::cell_int(r, 6) ? json(*sql::cell_int(r, 6)) : json(nullptr);
        j["file_sha256"] = j_str(sql::cell_str(r, 7));
        j["created_at"] = sql::iso_from_db(sql::cell_str(r, 8).value_or(""));
        out.push_back(j);
    }
    callback(json_response(200, out));
}

void TemplatesController::exportTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    auto authed = require_page(req, "tpl", err);
    if (!authed) return callback(err);
    json problems = json::array();
    int64_t id = 0;
    if (!path_id(template_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    db::Db &db = *ctx.db;
    try {
        auto t = load_tpl(db, id);
        if (!t) return callback(error_response(404, "模板不存在。"));
        std::string filename;
        std::string bytes = export_package_bytes(db, *t, filename);
        log_usage(db, t->id, t->current_version, "export", filename, authed->user.id);
        db.commit();
        callback(zip_response(bytes, filename, t->uid));
    } catch (const std::exception &e) {
        callback(error_response(500, e.what()));
    }
}

void TemplatesController::exportBatch(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_page(req, "tpl", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        std::vector<int64_t> ids;
        std::optional<std::string> category;
        bool all_custom = false;
        if (body->contains("ids") && (*body)["ids"].is_array()) {
            for (const auto &x : (*body)["ids"])
                if (x.is_number_integer()) ids.push_back(x.get<int64_t>());
        }
        if (body->contains("category") && (*body)["category"].is_string())
            category = (*body)["category"].get<std::string>();
        if (body->contains("all_custom") && (*body)["all_custom"].is_boolean())
            all_custom = (*body)["all_custom"].get<bool>();
        if (ids.empty() && !category && !all_custom)
            return error_response(400, "请提供 ids、category 或 all_custom 之一。");
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        std::vector<Tpl> targets;
        if (!ids.empty()) {
            for (int64_t tid : ids) {
                auto t = load_tpl(db, tid);
                if (t) targets.push_back(*t);
            }
        } else if (category) {
            auto rows = db.query("SELECT " + std::string(kTplCols) +
                                     " FROM template_registry WHERE category = ?",
                                 {*category});
            for (const auto &r : rows) targets.push_back(row_to_tpl(r));
        } else {
            auto rows = db.query("SELECT " + std::string(kTplCols) +
                                     " FROM template_registry WHERE source = 'custom'",
                                 {});
            for (const auto &r : rows) targets.push_back(row_to_tpl(r));
        }
        if (targets.empty()) return error_response(404, "没有匹配的模板可导出。");
        std::vector<std::pair<std::string, std::string>> entries;
        for (const auto &t : targets) {
            std::string filename;
            std::string bytes = export_package_bytes(db, t, filename);
            entries.emplace_back(filename, bytes);
            log_usage(db, t.id, t.current_version, "export",
                      "batch:aims-templates-export.zip", authed->user.id);
        }
        db.commit();
        return zip_response(tbl::build_zip(entries), "aims-templates-export.zip",
                            std::nullopt);
    });
}

void TemplatesController::listVersions(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "tpl", err)) return callback(err);
    json problems = json::array();
    int64_t id = 0;
    if (!path_id(template_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto t = load_tpl(*ctx.db, id);
    if (!t) return callback(error_response(404, "模板不存在。"));
    auto rows = ctx.db->query(
        "SELECT version, changelog, created_at, created_by, content FROM "
        "template_versions WHERE template_id = ? ORDER BY version",
        {std::to_string(t->id)});
    json out = json::array();
    for (const auto &r : rows) {
        json v;
        v["version"] = sql::cell_int(r, 0).value_or(0);
        v["changelog"] = j_str(sql::cell_str(r, 1));
        v["created_at"] = sql::iso_from_db(sql::cell_str(r, 2).value_or(""));
        v["created_by"] = sql::cell_int(r, 3) ? json(*sql::cell_int(r, 3)) : json(nullptr);
        json content;
        try {
            content = json::parse(sql::cell_str(r, 4).value_or("{}"));
        } catch (...) {
            content = json::object();
        }
        v["summary"] = content_summary(content);
        out.push_back(v);
    }
    callback(json_response(200, out));
}

void TemplatesController::diffVersions(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "tpl", err)) return callback(err);
    json problems = json::array();
    int64_t from = 0, to = 0;
    bool ok = val::query_int(req, "from", std::nullopt, std::nullopt, std::nullopt, from,
                             problems, true);
    ok = val::query_int(req, "to", std::nullopt, std::nullopt, std::nullopt, to, problems,
                        true) &&
         ok;
    if (!ok) return callback(problems_response(problems));
    int64_t id = 0;
    if (!path_id(template_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto t = load_tpl(*ctx.db, id);
    if (!t) return callback(error_response(404, "模板不存在。"));
    json a, b;
    std::string verr;
    if (!version_content(*ctx.db, *t, from, a, verr))
        return callback(error_response(404, verr));
    if (!version_content(*ctx.db, *t, to, b, verr))
        return callback(error_response(404, verr));
    std::vector<json> changes;
    diff_json(a, b, "", changes);
    json out;
    out["from"] = from;
    out["to"] = to;
    out["changes"] = changes;
    callback(json_response(200, out));
}

void TemplatesController::restoreVersion(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id, const std::string &version) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "template.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        json problems = json::array();
        int64_t id = 0, ver = 0;
        if (!path_id(template_id, id, problems)) return problems_response(problems);
        if (!path_id(version, ver, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        auto t = load_tpl(db, id);
        if (!t) return error_response(404, "模板不存在。");
        try {
            ensure_can_modify(*t, authed->user);
        } catch (const std::runtime_error &e) {
            return error_response(403, e.what());
        }
        json content;
        std::string cerr;
        if (!version_content(db, *t, ver, content, cerr))
            return error_response(404, cerr);
        int64_t nv = add_version(db, *t, content, std::nullopt,
                                 "回退自 v" + std::to_string(ver), authed->user.id);
        log_usage(db, t->id, nv, "restore", "回退到 v" + std::to_string(ver),
                  authed->user.id);
        tpl_audit(db, authed->user.id, "TEMPLATE_RESTORE", t->id,
                  "模板「" + t->name + "」回退 v" + std::to_string(ver) + " → v" +
                      std::to_string(nv));
        db.commit();
        auto nt = load_tpl(db, t->id);
        // restore returns TemplateOut (summary), like Python.
        return json_response(200, nt ? tpl_json(*nt) : json::object());
    });
}

void TemplatesController::applyTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "template.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        json problems = json::array();
        std::optional<int64_t> count, start_index;
        bool ok = val::opt_int(*body, "count", count, problems, 1, 200);
        ok = val::opt_int(*body, "start_index", start_index, problems, 1,
                          std::nullopt) &&
             ok;
        if (!ok) return problems_response(problems);
        json problems2 = json::array();
        int64_t id = 0;
        if (!path_id(template_id, id, problems2)) return problems_response(problems2);
        AppContext &ctx = app_context();
        db::Db &db = *ctx.db;
        auto t = load_tpl(db, id);
        if (!t) return error_response(404, "模板不存在。");
        json content;
        std::string cerr;
        if (!version_content(db, *t, t->current_version, content, cerr))
            return error_response(404, cerr);
        static const std::map<std::string, std::string> kApplicable = {
            {"仪表管理", "devices"}, {"在线分析仪", "devices"}, {"气相色谱仪", "devices"},
            {"设备台账", "devices"}, {"TAG 点位", "tags"},     {"通信配置", "gateways"},
            {"报警配置", "alarm_rules"}, {"资产管理", "assets"}, {"维护管理", "sop"},
            {"RAG 知识库", "knowledge"},
        };
        auto kit = kApplicable.find(t->category);
        if (kit == kApplicable.end())
            return error_response(
                400, "「" + t->category +
                         "」类模板暂不支持自动应用。该模板可作为配置/结构定义导出使用；如需扩"
                         "展应用能力，请在需求评审后按计划书 12.6 增加对应处理器。");
        const std::string &kind = kit->second;
        std::string aerr;
        std::optional<Created> created;
        if (kind == "devices")
            created = apply_devices(db, content, *body, aerr);
        else if (kind == "tags")
            created = apply_tags(db, content, *body, aerr);
        else if (kind == "gateways")
            created = apply_gateways(db, content, aerr);
        else if (kind == "alarm_rules")
            created = apply_alarm_rules(db, content, *body, aerr);
        else if (kind == "assets")
            created = apply_assets(db, content, aerr);
        else if (kind == "sop")
            created = apply_sops(db, content, aerr);
        else
            created = apply_knowledge(db, content, *t, authed->user);
        if (!created) return error_response(400, aerr);
        std::string created_repr = py_dict_str(*created);
        auto now = util::format_db(util::now_utc());
        db.exec_params("UPDATE template_registry SET last_used_at = ? WHERE id = ?",
                       {now, std::to_string(t->id)});
        log_usage(db, t->id, t->current_version, "apply",
                  created_repr.substr(0, 900), authed->user.id);
        tpl_audit(db, authed->user.id, "TEMPLATE_APPLY", t->id,
                  "应用模板「" + t->name + "」：" + created_repr);
        db.commit();
        Ordered created_obj;
        for (const auto &[k, v] : *created) created_obj[k] = v;
        Ordered summary;
        summary["category"] = t->category;
        summary["created"] = created_obj;
        json out;
        out["ok"] = true;
        json tplinfo;
        tplinfo["id"] = t->id;
        tplinfo["name"] = t->name;
        tplinfo["version"] = t->current_version;
        out["template"] = tplinfo;
        out["result"] = summary;
        return json_response(200, out);
    });
}

void TemplatesController::usageLogs(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &template_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "tpl", err)) return callback(err);
    json problems = json::array();
    int64_t id = 0;
    if (!path_id(template_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto t = load_tpl(*ctx.db, id);
    if (!t) return callback(error_response(404, "模板不存在。"));
    int64_t skip = 0, limit = 50;
    if (!query_page(req, 50, skip, limit, problems))
        return callback(problems_response(problems));
    auto rows = ctx.db->query(
        "SELECT id, action, version, target_summary, created_by, created_at FROM "
        "template_usage_logs WHERE template_id = ? ORDER BY id DESC LIMIT ?",
        {std::to_string(t->id), std::to_string(limit)});
    json out = json::array();
    for (const auto &r : rows) {
        json j;
        j["id"] = sql::cell_int(r, 0).value_or(0);
        j["action"] = sql::cell_str(r, 1).value_or("");
        j["version"] = sql::cell_int(r, 2) ? json(*sql::cell_int(r, 2)) : json(nullptr);
        j["target_summary"] = j_str(sql::cell_str(r, 3));
        j["created_by"] = sql::cell_int(r, 4) ? json(*sql::cell_int(r, 4)) : json(nullptr);
        j["created_at"] = sql::iso_from_db(sql::cell_str(r, 5).value_or(""));
        out.push_back(j);
    }
    callback(json_response(200, out));
}

}  // namespace aims::http
