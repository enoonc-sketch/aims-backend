// Download-mirror policy — mirrors app/services/download_mirrors.py.
//
// Every downloader (model/core packs, engine zips) goes through here so a
// new mirror is added in exactly one place. Config precedence: environment
// variables (AIMS_DOWNLOAD_*) > persisted system_settings >
// built-in defaults. Mode decides the try order:
//   mirror_first (default): mirrors first, primary last;
//   auto: primary first, mirrors as fallback;
//   primary_only: no mirrors at all.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "db.h"

namespace aims::dl {

inline constexpr const char *kModeAuto = "auto";
inline constexpr const char *kModeMirrorFirst = "mirror_first";
inline constexpr const char *kModePrimaryOnly = "primary_only";
inline constexpr const char *kDefaultMode = kModeMirrorFirst;
inline constexpr const char *kDefaultHfMirrorBase = "https://hf-mirror.com";
inline constexpr const char *kDefaultGhproxyBase = "https://ghproxy.cn";

inline constexpr const char *kEnvMode = "AIMS_DOWNLOAD_MIRROR_MODE";
inline constexpr const char *kEnvHfMirror = "AIMS_DOWNLOAD_HF_MIRROR";
inline constexpr const char *kEnvGhproxy = "AIMS_DOWNLOAD_GHPROXY";

inline constexpr const char *kSettingMode = "download.mirror_mode";
inline constexpr const char *kSettingHfMirror = "download.hf_mirror_base";
inline constexpr const char *kSettingGhproxy = "download.ghproxy_base";

struct Candidate {
    std::string url;
    std::string label;
    std::string kind;  // "primary" | "manifest" | "mirror"
};

struct MirrorConfig {
    std::string mode = kDefaultMode;
    std::string hf_mirror_base = kDefaultHfMirrorBase;
    std::string ghproxy_base = kDefaultGhproxyBase;
};

// Unknown / empty mode falls back to the default instead of crashing.
std::string normalize_mode(const std::optional<std::string> &value);

// Effective config: env vars win, then persisted settings, then defaults.
// db may be null (build-time scripts without a database) — then stored
// settings are skipped.
MirrorConfig get_config(db::Db *db = nullptr);

// Short human-readable source label, e.g. "hf-mirror.com 镜像".
std::string label_for(const std::string &url);

// Automatic mirror URLs for `url` (primary itself excluded).
std::vector<std::string> mirror_variants(const std::string &url,
                                         const MirrorConfig &config);

// All URLs worth trying for one download, in try order. Deduplicated.
std::vector<Candidate> candidates(const std::string &url,
                                  const std::vector<std::string> &manifest_mirrors,
                                  const MirrorConfig &config);
std::vector<std::string> candidate_urls(
    const std::string &url, const std::vector<std::string> &manifest_mirrors,
    const MirrorConfig &config);

// Mirror policy summary for the UI / API.
nlohmann::json describe(const MirrorConfig &config);

}  // namespace aims::dl
