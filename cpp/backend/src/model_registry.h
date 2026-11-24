// Active-model registry — mirrors app/services/model_registry.py.
//
// A tiny JSON side-file (<models dir>/active.json, not a DB table) so
// switching the active model at runtime needs no migration and works
// identically in SQLite-standalone/EXE mode and in Docker/Postgres.
#pragma once

#include <string>

namespace aims::registry {

// Defaults: the lightest LLM (~400MB) so a fresh install's first download
// is fast; once any model is actually downloaded, users can switch.
inline constexpr const char *kDefaultActiveLlm = "llm-qwen2.5-0.5b-instruct-q4";
inline constexpr const char *kDefaultActiveEmbedding = "embedding-bge-small-zh";

std::string registry_path(const std::string &models_dir);
std::string get_active(const std::string &models_dir, const std::string &kind);  // "llm" | "embedding"
void set_active(const std::string &models_dir, const std::string &kind,
                const std::string &core_id);

}  // namespace aims::registry
