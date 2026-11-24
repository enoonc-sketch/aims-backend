// AI cores / model packs — mirrors app/services/ai_cores.py.
//
// Manifest entries (cores/manifest.json) merged with what's already stored
// in ai_core_packs. Small JSON/JS packs are upserted whole into the DB;
// real binary models (kind llm/embedding, download_type binary) are
// streamed straight to disk under <models dir> and only their path / size /
// sha256 are stored in the DB row.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "config.h"
#include "db.h"

namespace aims::ai_cores {

// One manifest entry (cores/manifest.json). All fields optional except id.
struct ManifestEntry {
    std::string id;
    std::string name;
    std::string kind;  // "llm" | "embedding" | "" (derived from filename)
    std::string license;
    std::string homepage;
    std::string url;
    std::vector<std::string> mirrors;
    std::string filename;
    std::string purpose;
    std::string download_type;  // "binary" | ""
    std::string engine;
    std::string params;
    std::string quant;
    std::string family;
    std::string origin;
    double zh_score = 0;
    bool has_zh_score = false;
    int64_t size_bytes_hint = 0;
    bool has_size_hint = false;
    std::string min_llama_cpp;
};

// Hardcoded copy of cores/manifest.json's content, used only if the
// manifest file itself can't be found anywhere (Python _FALLBACK_MANIFEST).
std::vector<ManifestEntry> fallback_manifest();

// Every place manifest.json could plausibly live.
std::vector<ManifestEntry> load_manifest(const std::string &models_dir);
std::optional<ManifestEntry> get_manifest_entry(const std::string &models_dir,
                                                const std::string &core_id);

// "llm" | "embedding" when the entry says so; else "ai" when the filename
// starts with "ai/", else "data".
std::string entry_kind(const ManifestEntry &entry);

// Manifest entries merged with the DB rows — powers the Models tab.
nlohmann::json list_core_packs_from_db(db::Db &db, const std::string &models_dir);

// Download (or read the bundled local copy of) one manifest core.
// Throws std::runtime_error("unknown core") for an unknown id,
// std::runtime_error("local core missing: ...") / download errors otherwise.
// Returns the CorePackOut-shaped object.
nlohmann::json download_core_to_db(db::Db &db, const std::string &models_dir,
                                   const std::string &core_id);

// Resolve the on-disk path of a downloaded binary model (LLM / embedding).
std::optional<std::string> get_model_path(db::Db &db, const std::string &models_dir,
                                          const std::string &core_id);

// A downloaded core's content straight from the database (nullopt when the
// row is missing).
std::optional<nlohmann::json> get_core_pack_content(db::Db &db, const std::string &core_id);

// The four open-source core packs (diagnosis rules, health weights,
// prompts, prediction) with availability + path.
nlohmann::json list_ai_cores(const std::string &models_dir);

// Load one of the bundled JSON core packs from disk (diagnosis_rules.json
// / health_weights.json / rag_prompts.json / prediction_baseline.json).
// Returns {} when missing or unreadable (Python's load_json_core).
nlohmann::json load_json_core(const std::string &models_dir, const std::string &name);

// The RAG/chat prompt pack (rag_prompts.json), {} when missing.
nlohmann::json prompts(const std::string &models_dir);

// Find a bundled core file (cores/ai/<name> etc.) under the working
// directory / models dir / exe dir search paths.
std::optional<std::string> find_core_file(const std::string &models_dir,
                                          const std::string &name);

// ---- model lifecycle (unload / delete / scan) ---------------------------
class ModelDeleteError : public std::runtime_error {
public:
    explicit ModelDeleteError(const std::string &msg) : std::runtime_error(msg) {}
};

// Release the llama.cpp handle(s) of this core's kind; returns
// {id, kind, unloaded, active, status}. Throws std::runtime_error("unknown
// core") / ModelDeleteError for non llm/embedding kinds.
nlohmann::json unload_model(db::Db &db, const std::string &models_dir,
                            const std::string &core_id, const Settings &settings);

// Delete a downloaded binary model file + reset its DB row. Returns
// {id, kind, deleted, freed_bytes, file_removed, status} (CoreDeleteResult
// is the same object minus "status").
nlohmann::json delete_model(db::Db &db, const std::string &models_dir,
                            const std::string &core_id, const Settings &settings);

// Scan <models dir> for GGUF files not yet registered (GGUF magic check +
// SHA-256) and register them. Returns {scanned_dir, registered[], skipped[]}.
nlohmann::json scan_local_models(db::Db &db, const std::string &models_dir);

}  // namespace aims::ai_cores
