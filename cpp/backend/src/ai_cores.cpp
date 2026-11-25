// AI cores / model packs — see ai_cores.h.
#include "ai_cores.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>

#include "download_mirrors.h"
#include "llm_engine.h"
#include "logger.h"
#include "model_downloader.h"
#include "model_registry.h"
#include "util_time.h"

namespace aims::ai_cores {
namespace fs = std::filesystem;

namespace {

std::string lower_of(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool starts_with(const std::string &s, const std::string &prefix) {
    return s.rfind(prefix, 0) == 0;
}

std::string opt_str(const nlohmann::json &j, const std::string &key) {
    if (!j.contains(key) || j[key].is_null()) return "";
    if (j[key].is_string()) return j[key].get<std::string>();
    return j[key].dump();
}

ManifestEntry entry_from_json(const nlohmann::json &j) {
    ManifestEntry e;
    e.id = opt_str(j, "id");
    e.name = opt_str(j, "name");
    e.kind = opt_str(j, "kind");
    e.license = opt_str(j, "license");
    e.homepage = opt_str(j, "homepage");
    e.url = opt_str(j, "url");
    if (j.contains("mirrors") && j["mirrors"].is_array())
        for (const auto &m : j["mirrors"])
            if (m.is_string()) e.mirrors.push_back(m.get<std::string>());
    e.filename = opt_str(j, "filename");
    e.purpose = opt_str(j, "purpose");
    e.download_type = opt_str(j, "download_type");
    e.engine = opt_str(j, "engine");
    e.params = opt_str(j, "params");
    e.quant = opt_str(j, "quant");
    e.family = opt_str(j, "family");
    e.origin = opt_str(j, "origin");
    if (j.contains("zh_score") && j["zh_score"].is_number()) {
        e.zh_score = j["zh_score"].get<double>();
        e.has_zh_score = true;
    }
    if (j.contains("size_bytes_hint") && j["size_bytes_hint"].is_number()) {
        e.size_bytes_hint = j["size_bytes_hint"].get<int64_t>();
        e.has_size_hint = true;
    }
    e.min_llama_cpp = opt_str(j, "min_llama_cpp");
    return e;
}

nlohmann::json pack_out(const ManifestEntry &entry, bool present,
                        const std::optional<nlohmann::json> &row, bool active,
                        const dl::MirrorConfig &cfg) {
    nlohmann::json out;
    out["id"] = entry.id;
    out["name"] = entry.name.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.name);
    out["kind"] = entry_kind(entry);
    out["license"] = entry.license.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.license);
    out["homepage"] = entry.homepage.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.homepage);
    out["filename"] = entry.filename.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.filename);
    out["purpose"] = entry.purpose.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.purpose);
    out["in_db"] = present;
    if (row && (*row).contains("size_bytes") && !(*row)["size_bytes"].is_null())
        out["size_bytes"] = (*row)["size_bytes"];
    else if (entry.has_size_hint)
        out["size_bytes"] = entry.size_bytes_hint;
    else
        out["size_bytes"] = nullptr;
    if (row && (*row).contains("downloaded_at") && !(*row)["downloaded_at"].is_null()) {
        // DB stores "YYYY-MM-DD HH:MM:SS"; FastAPI emits ISO with +00:00.
        std::string ts = (*row)["downloaded_at"].get<std::string>();
        auto tp = util::parse_datetime(ts);
        out["downloaded_at"] = tp ? nlohmann::json(util::format_iso(*tp) + "+00:00")
                                  : nlohmann::json(nullptr);
    } else {
        out["downloaded_at"] = nullptr;
    }
    out["engine"] = entry.engine.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.engine);
    out["params"] = entry.params.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.params);
    out["quant"] = entry.quant.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.quant);
    out["active"] = active;
    out["download_source"] =
        (row && present && (*row).contains("source_url") && !(*row)["source_url"].is_null())
            ? (*row)["source_url"]
            : nlohmann::json(nullptr);
    nlohmann::json sources = nlohmann::json::array();
    for (const auto &c : dl::candidates(entry.url, entry.mirrors, cfg))
        sources.push_back({{"url", c.url}, {"label", c.label}, {"kind", c.kind}});
    out["download_sources"] = sources;
    return out;
}

std::vector<std::string> manifest_search_paths(const std::string &models_dir) {
    std::vector<std::string> paths;
    const char *env = std::getenv("AIMS_CORES_DIR");
    if (env && *env) paths.push_back(std::string(env) + "/manifest.json");
    paths.push_back("cores/manifest.json");
    paths.push_back(fs::path(models_dir).parent_path().string() + "/manifest.json");
    const char *home = std::getenv("HOME");
    if (home && *home)
        paths.push_back(std::string(home) + "/workspace/aims-merge-final/cores/manifest.json");
    paths.push_back("cores/vendor/manifest.json");
    return paths;
}

std::optional<std::string> read_file(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}  // namespace

std::vector<ManifestEntry> fallback_manifest() {
    auto mk = [](const std::string &id, const std::string &name, const std::string &license,
                 const std::string &homepage, const std::string &url, const std::string &filename,
                 const std::string &purpose) {
        ManifestEntry e;
        e.id = id;
        e.name = name;
        e.license = license;
        e.homepage = homepage;
        e.url = url;
        e.filename = filename;
        e.purpose = purpose;
        return e;
    };
    return {
        mk("xlsx", "SheetJS Community Edition (xlsx)", "Apache-2.0",
           "https://github.com/SheetJS/sheetjs",
           "https://cdn.sheetjs.com/xlsx-0.20.3/package/dist/xlsx.full.min.js",
           "xlsx.full.min.js", "Parse .xlsx/.xls for Data Analysis import"),
        mk("chartjs", "Chart.js", "MIT", "https://www.chartjs.org/",
           "https://cdn.jsdelivr.net/npm/chart.js@4.4.1/dist/chart.umd.min.js",
           "chart.umd.min.js", "Trend / curve charts on Data Analysis page"),
        mk("chartjs-adapter-date", "chartjs-adapter-date-fns", "MIT",
           "https://github.com/chartjs/chartjs-adapter-date-fns",
           "https://cdn.jsdelivr.net/npm/chartjs-adapter-date-fns@3.0.0/dist/chartjs-adapter-date-fns.bundle.min.js",
           "chartjs-adapter-date-fns.bundle.min.js", "Time axis for Chart.js"),
        mk("ai-diagnosis-rules", "Analyzer Diagnosis Rule Pack", "MIT",
           "local://cores/ai/diagnosis_rules.json", "local://cores/ai/diagnosis_rules.json",
           "ai/diagnosis_rules.json", "Offline fault diagnosis rules for AI Center"),
        mk("ai-health-weights", "Health Score Weight Pack", "MIT",
           "local://cores/ai/health_weights.json", "local://cores/ai/health_weights.json",
           "ai/health_weights.json", "Configurable penalties for device health scoring"),
        mk("ai-rag-prompts", "RAG / Chat Prompt Pack", "MIT",
           "local://cores/ai/rag_prompts.json", "local://cores/ai/rag_prompts.json",
           "ai/rag_prompts.json", "System prompts for RAG and offline chat"),
        mk("ai-prediction-baseline", "Linear Baseline Prediction Core", "MIT",
           "local://cores/ai/prediction_baseline.json", "local://cores/ai/prediction_baseline.json",
           "ai/prediction_baseline.json", "Open baseline time-series extrapolation config"),
    };
}

std::vector<ManifestEntry> load_manifest(const std::string &models_dir) {
    for (const auto &path : manifest_search_paths(models_dir)) {
        auto content = read_file(path);
        if (!content) continue;
        try {
            auto j = nlohmann::json::parse(*content);
            if (j.contains("cores") && j["cores"].is_array() && !j["cores"].empty()) {
                std::vector<ManifestEntry> out;
                for (const auto &c : j["cores"]) out.push_back(entry_from_json(c));
                return out;
            }
        } catch (...) {
            log::warn("ai_cores", "failed to read cores manifest: " + path);
        }
    }
    log::warn("ai_cores", "cores/manifest.json not found — using built-in fallback list");
    return fallback_manifest();
}

std::optional<ManifestEntry> get_manifest_entry(const std::string &models_dir,
                                                const std::string &core_id) {
    for (const auto &e : load_manifest(models_dir))
        if (e.id == core_id) return e;
    return std::nullopt;
}

std::string entry_kind(const ManifestEntry &entry) {
    if (entry.kind == "llm" || entry.kind == "embedding") return entry.kind;
    return starts_with(entry.filename, "ai/") ? "ai" : "data";
}

std::optional<std::string> find_core_file(const std::string &models_dir,
                                          const std::string &name) {
    std::vector<std::string> bases;
    const char *env = std::getenv("AIMS_CORES_DIR");
    if (env && *env) bases.push_back(env);
    bases.push_back("cores/vendor");
    bases.push_back("cores/ai");
    bases.push_back("cores");
    bases.push_back(fs::path(models_dir).parent_path().string());
    const char *home = std::getenv("HOME");
    if (home && *home) {
        bases.push_back(std::string(home) + "/workspace/aims-merge-final/cores/vendor");
        bases.push_back(std::string(home) + "/workspace/aims-merge-final/cores/ai");
    }
    for (const auto &base : bases) {
        for (const auto &cand : {base + "/" + name, base + "/ai/" + name}) {
            std::error_code ec;
            if (fs::is_regular_file(cand, ec)) return cand;
        }
        // `name` may itself be a relative path like "ai/diagnosis_rules.json".
        std::string direct = base + "/" + name;
        std::error_code ec;
        if (fs::is_regular_file(direct, ec)) return direct;
    }
    return std::nullopt;
}

nlohmann::json load_json_core(const std::string &models_dir, const std::string &name) {
    auto path = find_core_file(models_dir, std::string("ai/") + name);
    if (!path) path = find_core_file(models_dir, name);
    if (!path) {
        log::warn("ai_cores", "AI core not found: " + name);
        return nlohmann::json::object();
    }
    try {
        std::ifstream in(*path);
        nlohmann::json data = nlohmann::json::parse(in);
        return data.is_object() ? data : nlohmann::json::object();
    } catch (const std::exception &e) {
        log::error("ai_cores", "Failed loading AI core " + name + ": " + e.what());
        return nlohmann::json::object();
    }
}

nlohmann::json prompts(const std::string &models_dir) {
    return load_json_core(models_dir, "rag_prompts.json");
}

nlohmann::json list_ai_cores(const std::string &models_dir) {
    nlohmann::json out = nlohmann::json::array();
    for (const char *name : {"diagnosis_rules.json", "health_weights.json", "rag_prompts.json",
                             "prediction_baseline.json"}) {
        auto path = find_core_file(models_dir, std::string("ai/") + name);
        if (!path) path = find_core_file(models_dir, name);
        nlohmann::json item;
        item["id"] = name;
        item["available"] = path.has_value();
        item["path"] = path ? nlohmann::json(fs::absolute(*path).string())
                            : nlohmann::json(nullptr);
        out.push_back(item);
    }
    return out;
}

nlohmann::json list_core_packs_from_db(db::Db &db, const std::string &models_dir) {
    auto rows = db.query(
        "SELECT core_id, size_bytes, downloaded_at, source_url, storage, file_path "
        "FROM ai_core_packs");
    std::map<std::string, nlohmann::json> by_id;
    for (const auto &r : rows) {
        if (!r[0]) continue;
        nlohmann::json row;
        row["core_id"] = *r[0];
        row["size_bytes"] = r[1] ? nlohmann::json(std::stoll(*r[1])) : nlohmann::json(nullptr);
        row["downloaded_at"] = r[2] ? nlohmann::json(*r[2]) : nlohmann::json(nullptr);
        row["source_url"] = r[3] ? nlohmann::json(*r[3]) : nlohmann::json(nullptr);
        row["storage"] = r[4] ? nlohmann::json(*r[4]) : nlohmann::json(nullptr);
        row["file_path"] = r[5] ? nlohmann::json(*r[5]) : nlohmann::json(nullptr);
        by_id[*r[0]] = row;
    }
    std::string active_llm = registry::get_active(models_dir, "llm");
    std::string active_emb = registry::get_active(models_dir, "embedding");
    dl::MirrorConfig cfg = dl::get_config(&db);
    nlohmann::json out = nlohmann::json::array();
    for (const auto &entry : load_manifest(models_dir)) {
        auto it = by_id.find(entry.id);
        std::string kind = entry_kind(entry);
        bool present = false;
        std::optional<nlohmann::json> row;
        if (it != by_id.end()) {
            row = it->second;
            std::string storage = (*row)["storage"].is_string() ? (*row)["storage"].get<std::string>() : "";
            std::string file_path = (*row)["file_path"].is_string() ? (*row)["file_path"].get<std::string>() : "";
            std::error_code ec;
            present = storage != "disk" || (!file_path.empty() && fs::is_regular_file(file_path, ec));
        }
        bool active = (kind == "llm" && entry.id == active_llm) ||
                      (kind == "embedding" && entry.id == active_emb);
        out.push_back(pack_out(entry, present, row, active, cfg));
    }
    return out;
}

namespace {
// Upsert one ai_core_packs row from a pack_out-shaped object + storage fields.
void upsert_pack_row(db::Db &db, const nlohmann::json &pack, const std::string &storage,
                     const std::optional<std::string> &file_path,
                     const std::optional<std::string> &sha256,
                     const std::optional<nlohmann::json> &content_json,
                     const std::optional<std::string> &content_text) {
    std::string core_id = pack["id"].get<std::string>();
    std::string name = pack["name"].is_string() ? pack["name"].get<std::string>() : "";
    std::string kind = pack["kind"].is_string() ? pack["kind"].get<std::string>() : "";
    std::string license = pack["license"].is_string() ? pack["license"].get<std::string>() : "";
    std::string homepage = pack["homepage"].is_string() ? pack["homepage"].get<std::string>() : "";
    std::string filename = pack["filename"].is_string() ? pack["filename"].get<std::string>() : "";
    std::string purpose = pack["purpose"].is_string() ? pack["purpose"].get<std::string>() : "";
    std::string source_url =
        pack["download_source"].is_string() ? pack["download_source"].get<std::string>() : "";
    std::optional<std::string> size_bytes;
    if (pack.contains("size_bytes") && pack["size_bytes"].is_number())
        size_bytes = std::to_string(pack["size_bytes"].get<int64_t>());
    std::string now = util::format_db(util::now_utc());
    auto existing = db.query_scalar("SELECT id FROM ai_core_packs WHERE core_id = ?", {core_id});
    std::optional<std::string> content_json_str;
    if (content_json) content_json_str = content_json->dump();
    if (existing) {
        db.exec_params(
            "UPDATE ai_core_packs SET name=?, kind=?, license=?, homepage=?, filename=?, "
            "purpose=?, source_url=?, content_json=?, content_text=?, size_bytes=?, "
            "downloaded_at=?, storage=?, file_path=?, sha256=? WHERE core_id=?",
            {name, kind, license, homepage, filename, purpose, source_url, content_json_str,
             content_text, size_bytes, now, storage, file_path, sha256, core_id});
    } else {
        db.exec_params(
            "INSERT INTO ai_core_packs (core_id, name, kind, license, homepage, filename, "
            "purpose, source_url, content_json, content_text, size_bytes, downloaded_at, "
            "storage, file_path, sha256) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
            {core_id, name, kind, license, homepage, filename, purpose, source_url,
             content_json_str, content_text, size_bytes, now, storage, file_path, sha256});
    }
}
}  // namespace

nlohmann::json download_core_to_db(db::Db &db, const std::string &models_dir,
                                   const std::string &core_id) {
    auto entry_opt = get_manifest_entry(models_dir, core_id);
    if (!entry_opt) throw std::runtime_error("unknown core id: " + core_id);
    ManifestEntry entry = *entry_opt;
    std::string kind = entry_kind(entry);
    bool is_binary = entry.download_type == "binary";
    dl::MirrorConfig cfg = dl::get_config(&db);

    nlohmann::json pack;
    pack["id"] = entry.id;
    pack["name"] = entry.name.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.name);
    pack["kind"] = kind;
    pack["license"] = entry.license.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.license);
    pack["homepage"] = entry.homepage.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.homepage);
    pack["filename"] = entry.filename;
    pack["purpose"] = entry.purpose.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.purpose);
    pack["download_source"] = entry.url;
    pack["engine"] = entry.engine.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.engine);
    pack["params"] = entry.params.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.params);
    pack["quant"] = entry.quant.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.quant);

    if (is_binary) {
        std::string dest = (fs::path(models_dir) / entry.filename).string();
        auto res = dl::download_binary(entry.url, entry.mirrors, dest, cfg);
        pack["download_source"] = res.used_url;
        pack["size_bytes"] = res.size_bytes;
        db::Transaction tx(db);
        upsert_pack_row(db, pack, "disk", dest, res.sha256, std::nullopt, std::nullopt);
        tx.commit();
    } else {
        std::string raw, used_url;
        if (starts_with(entry.url, "local://")) {
            std::string rel = entry.url.substr(std::string("local://").size());
            auto found = find_core_file(models_dir, rel);
            if (!found) {
                // Try the repo-relative path directly.
                std::error_code ec;
                if (fs::is_regular_file(rel, ec)) found = rel;
            }
            if (!found) throw std::runtime_error("local core missing: " + rel);
            auto content = read_file(*found);
            if (!content) throw std::runtime_error("local core missing: " + rel);
            raw = *content;
            used_url = entry.url;
        } else {
            auto fetched = dl::fetch_bytes(entry.url, cfg);
            raw = fetched.first;
            used_url = fetched.second;
        }
        pack["download_source"] = used_url;
        pack["size_bytes"] = static_cast<int64_t>(raw.size());
        std::optional<nlohmann::json> content_json;
        std::optional<std::string> content_text;
        if (entry.filename.size() >= 5 &&
            entry.filename.compare(entry.filename.size() - 5, 5, ".json") == 0) {
            try {
                content_json = nlohmann::json::parse(raw);
            } catch (...) {
                content_text = raw;
            }
        } else {
            content_text = raw;
        }
        db::Transaction tx(db);
        upsert_pack_row(db, pack, "db", std::nullopt, std::nullopt, content_json, content_text);
        tx.commit();
        // Best-effort: also drop a copy on disk so the offline/EXE file-based
        // loaders keep working.
        try {
            std::string mirror = "cores/vendor/" + entry.filename;
            std::error_code ec;
            fs::create_directories(fs::path(mirror).parent_path(), ec);
            std::ofstream out(mirror, std::ios::binary | std::ios::trunc);
            out << raw;
        } catch (...) {
            log::warn("ai_cores", "could not mirror " + entry.filename + " to cores/vendor/ on disk");
        }
    }
    // Return the pack as list_core_packs_from_db would (fresh row).
    auto packs = list_core_packs_from_db(db, models_dir);
    for (const auto &p : packs)
        if (p["id"].get<std::string>() == core_id) return p;
    return pack;
}

std::optional<std::string> get_model_path(db::Db &db, const std::string &models_dir,
                                          const std::string &core_id) {
    auto row = db.query_one("SELECT file_path FROM ai_core_packs WHERE core_id = ?", {core_id});
    if (row && (*row)[0] && !(*row)[0]->empty()) {
        std::error_code ec;
        if (fs::is_regular_file(*(*row)[0], ec)) return *(*row)[0];
    }
    auto entry_opt = get_manifest_entry(models_dir, core_id);
    if (entry_opt && entry_opt->download_type == "binary") {
        std::string cand = (fs::path(models_dir) / entry_opt->filename).string();
        std::error_code ec;
        if (fs::is_regular_file(cand, ec)) return cand;
    }
    return std::nullopt;
}

std::optional<nlohmann::json> get_core_pack_content(db::Db &db, const std::string &core_id) {
    auto row = db.query_one(
        "SELECT core_id, filename, kind, content_json, content_text FROM ai_core_packs "
        "WHERE core_id = ?",
        {core_id});
    if (!row) return std::nullopt;
    nlohmann::json out;
    out["id"] = (*row)[0].value_or("");
    out["filename"] = (*row)[1] ? nlohmann::json(*(*row)[1]) : nlohmann::json(nullptr);
    out["kind"] = (*row)[2] ? nlohmann::json(*(*row)[2]) : nlohmann::json(nullptr);
    if ((*row)[3] && !(*row)[3]->empty()) {
        try {
            out["content_json"] = nlohmann::json::parse(*(*row)[3]);
        } catch (...) {
            out["content_json"] = nullptr;
        }
    } else {
        out["content_json"] = nullptr;
    }
    out["content_text"] = (*row)[4] ? nlohmann::json(*(*row)[4]) : nlohmann::json(nullptr);
    return out;
}

nlohmann::json unload_model(db::Db &db, const std::string &models_dir,
                            const std::string &core_id, const Settings &settings) {
    auto entry_opt = get_manifest_entry(models_dir, core_id);
    if (!entry_opt) throw std::runtime_error("unknown core id: " + core_id);
    std::string kind = entry_kind(*entry_opt);
    if (kind != "llm" && kind != "embedding")
        throw ModelDeleteError("该模型不是本地推理模型（llm/embedding），无需卸载");
    llm::unload(kind);
    nlohmann::json out;
    out["id"] = core_id;
    out["kind"] = kind;
    out["unloaded"] = true;
    std::string active = registry::get_active(models_dir, kind);
    out["active"] = active.empty() ? nlohmann::json(nullptr) : nlohmann::json(active);
    out["status"] = llm::status_json(db, settings);
    return out;
}

nlohmann::json delete_model(db::Db &db, const std::string &models_dir,
                            const std::string &core_id, const Settings &settings) {
    auto entry_opt = get_manifest_entry(models_dir, core_id);
    if (!entry_opt) throw std::runtime_error("unknown core id: " + core_id);
    ManifestEntry entry = *entry_opt;
    std::string kind = entry_kind(entry);
    if (kind != "llm" && kind != "embedding")
        throw ModelDeleteError("内置规则包/知识包与业务功能绑定，不允许通过模型管理删除");
    if (registry::get_active(models_dir, kind) == core_id)
        throw ModelDeleteError("该模型是当前激活的 " + kind + " 模型，请先切换到其它模型后再删除");

    std::optional<std::string> file_path;
    auto row = db.query_one("SELECT file_path FROM ai_core_packs WHERE core_id = ?", {core_id});
    if (row && (*row)[0] && !(*row)[0]->empty()) file_path = *(*row)[0];
    if (!file_path && entry.download_type == "binary") {
        std::string cand = (fs::path(models_dir) / entry.filename).string();
        std::error_code ec;
        if (fs::is_regular_file(cand, ec)) file_path = cand;
    }
    int64_t deleted_bytes = 0;
    bool file_removed = false;
    if (file_path) {
        std::error_code ec;
        if (fs::is_regular_file(*file_path, ec)) {
            fs::path root = fs::canonical(fs::path(models_dir), ec);
            fs::path target = fs::canonical(fs::path(*file_path), ec);
            bool inside = !ec && target.string().rfind(root.string(), 0) == 0;
            if (!inside)
                throw ModelDeleteError("模型文件不在模型目录内（" + *file_path + "），拒绝删除以保护任意文件安全");
            std::string ext = lower_of(fs::path(*file_path).extension().string());
            if (ext != ".gguf" && ext != ".bin" && ext != ".onnx")
                throw ModelDeleteError("非模型文件类型（" + ext + "），拒绝删除");
            deleted_bytes = static_cast<int64_t>(fs::file_size(*file_path, ec));
            llm::unload(kind);
            fs::remove(*file_path, ec);
            file_removed = !ec;
        }
    }
    auto existing = db.query_one(
        "SELECT content_json, content_text FROM ai_core_packs WHERE core_id = ?", {core_id});
    if (existing) {
        bool has_content = ((*existing)[0] && !(*existing)[0]->empty()) ||
                           ((*existing)[1] && !(*existing)[1]->empty());
        db::Transaction tx(db);
        if (has_content) {
            db.exec_params(
                "UPDATE ai_core_packs SET file_path=NULL, sha256=NULL, size_bytes=NULL, "
                "storage='db' WHERE core_id=?",
                {core_id});
        } else {
            db.exec_params(
                "UPDATE ai_core_packs SET file_path=NULL, sha256=NULL, size_bytes=NULL "
                "WHERE core_id=?",
                {core_id});
        }
        tx.commit();
    }
    nlohmann::json out;
    out["id"] = core_id;
    out["kind"] = kind;
    out["deleted"] = true;
    out["freed_bytes"] = deleted_bytes;
    out["file_removed"] = file_removed;
    out["status"] = llm::status_json(db, settings);
    return out;
}

nlohmann::json scan_local_models(db::Db &db, const std::string &models_dir) {
    fs::path root(models_dir);
    std::set<std::string> known_files;
    for (const auto &e : load_manifest(models_dir)) known_files.insert(e.filename);
    auto rows = db.query("SELECT filename FROM ai_core_packs");
    for (const auto &r : rows)
        if (r[0]) known_files.insert(*r[0]);

    nlohmann::json registered = nlohmann::json::array();
    nlohmann::json skipped = nlohmann::json::array();
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        nlohmann::json out;
        out["scanned_dir"] = root.string();
        out["registered"] = registered;
        out["skipped"] = skipped;
        return out;
    }
    std::vector<fs::path> files;
    for (const auto &de : fs::recursive_directory_iterator(root, ec)) {
        if (de.is_regular_file() && lower_of(de.path().extension().string()) == ".gguf")
            files.push_back(de.path());
    }
    std::sort(files.begin(), files.end());
    for (const auto &f : files) {
        std::string rel = fs::relative(f, root, ec).generic_string();
        if (known_files.count(rel) || known_files.count(f.filename().string())) {
            skipped.push_back(rel);
            continue;
        }
        std::ifstream in(f, std::ios::binary);
        char magic[4] = {0};
        in.read(magic, 4);
        if (!in || std::string(magic, 4) != "GGUF") {
            skipped.push_back(rel + " (非GGUF)");
            continue;
        }
        int64_t size = static_cast<int64_t>(fs::file_size(f, ec));
        auto sha = dl::sha256_file(f.string());
        if (!sha) {
            skipped.push_back(rel + " (无法读取)");
            continue;
        }
        std::string core_id = "local-" + f.stem().string();
        if (core_id.size() > 100) core_id = core_id.substr(0, 100);
        auto existing = db.query_scalar("SELECT id FROM ai_core_packs WHERE core_id = ?", {core_id});
        std::string now = util::format_db(util::now_utc());
        db::Transaction tx(db);
        if (!existing) {
            db.exec_params(
                "INSERT INTO ai_core_packs (core_id, name, kind, license, filename, purpose, "
                "source_url, storage, file_path, sha256, size_bytes, downloaded_at) "
                "VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
                {core_id, f.stem().string(), "ai", std::nullopt, rel, "本地导入的模型文件",
                 "local-import", "disk", f.string(), *sha, std::to_string(size), now});
        }
        tx.commit();
        registered.push_back({{"id", core_id}, {"filename", rel}, {"size_bytes", size}, {"sha256", *sha}});
    }
    nlohmann::json out;
    out["scanned_dir"] = root.string();
    out["registered"] = registered;
    out["skipped"] = skipped;
    return out;
}

}  // namespace aims::ai_cores
