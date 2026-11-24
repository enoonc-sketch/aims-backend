// Model registry — see model_registry.h.
#include "model_registry.h"

#include <filesystem>
#include <fstream>
#include <mutex>

#include <nlohmann/json.hpp>

#include "logger.h"

namespace aims::registry {
namespace fs = std::filesystem;

std::string registry_path(const std::string &models_dir) {
    return (fs::path(models_dir) / "active.json").string();
}

namespace {
std::mutex g_mutex;

nlohmann::json read_all(const std::string &models_dir) {
    nlohmann::json merged;
    merged["active_llm"] = kDefaultActiveLlm;
    merged["active_embedding"] = kDefaultActiveEmbedding;
    std::string path = registry_path(models_dir);
    std::ifstream in(path);
    if (!in) return merged;
    try {
        nlohmann::json data = nlohmann::json::parse(in);
        if (data.is_object()) merged.update(data);
    } catch (...) {
        log::warn("registry", "could not read model registry at " + path + ", using defaults");
    }
    return merged;
}
}  // namespace

std::string get_active(const std::string &models_dir, const std::string &kind) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto data = read_all(models_dir);
    std::string key = kind == "llm" ? "active_llm" : "active_embedding";
    if (!data.contains(key) || !data[key].is_string()) return "";
    return data[key].get<std::string>();
}

void set_active(const std::string &models_dir, const std::string &kind,
                const std::string &core_id) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto data = read_all(models_dir);
    data[kind == "llm" ? "active_llm" : "active_embedding"] = core_id;
    std::string path = registry_path(models_dir);
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        out << data.dump(2);
    }
    fs::rename(tmp, path, ec);
    // Invalidate any cached llama.cpp handle for this kind so the next call
    // actually loads the newly-selected model (Python: llm_local.unload).
    // The unload lives in llm_engine; to avoid a link cycle the caller
    // (ai_cores::set_active_model path / controller) unloads explicitly.
}

}  // namespace aims::registry
