// Standalone native inference-engine installer — mirrors
// app/services/engine_installer.py.
//
// Downloads the official prebuilt llama.cpp Windows binaries from
// ggml-org/llama.cpp GitHub releases and extracts them into
// <MODELS_DIR>/engines/<engine-id>/. Windows x64 only (the API layer never
// sets allow_non_windows, so real installs stay Windows-only); the ZIP
// extraction is implemented in-process with zlib so it works the same on
// every platform for tests.
#pragma once

#include <optional>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

namespace aims::engine {

class EngineInstallError : public std::runtime_error {
public:
    explicit EngineInstallError(const std::string &msg) : std::runtime_error(msg) {}
};

inline constexpr const char *kGithubApiReleases =
    "https://api.github.com/repos/ggml-org/llama.cpp/releases";
inline constexpr int64_t kMaxZipBytes = 1000000000;
inline constexpr int64_t kMaxUncompressedBytes = 2000000000;
inline constexpr int kMaxZipMembers = 5000;

// Catalog merged with on-disk install state — powers the Model Download
// page's engine section.
nlohmann::json list_engines(const std::string &models_dir);
std::optional<nlohmann::json> get_engine(const std::string &engine_id,
                                         const std::string &models_dir);

// Find the newest llama.cpp release carrying the wanted asset (first
// bNNNNN nightly tag that has it; /releases/latest is NOT used).
// Returns {tag, asset, companion|null} with raw GitHub asset dicts.
nlohmann::json resolve_release(const std::string &asset_pattern,
                               const std::optional<std::string> &companion_pattern = std::nullopt,
                               const std::optional<std::string> &tag = std::nullopt,
                               int per_page = 10);

// Download + verify + extract one native engine. Returns the list_engines
// row for it. Throws EngineInstallError.
nlohmann::json install_engine(const std::string &engine_id, const std::string &models_dir,
                              const std::optional<std::string> &tag = std::nullopt,
                              bool allow_non_windows = false);

// Remove one native engine's directory and its state record.
nlohmann::json uninstall_engine(const std::string &engine_id, const std::string &models_dir);

}  // namespace aims::engine
