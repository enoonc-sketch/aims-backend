// Model / core / engine downloader — mirrors the download half of
// app/services/ai_cores.py (_download_binary_to_disk, _fetch_core_bytes)
// and app/services/engine_installer.py (_stream_asset_once).
//
// Behaviour, one-to-one with Python:
//  * every candidate URL from the mirror policy is tried in order;
//  * within one URL, transient errors are retried (2 attempts) with
//    backoff, resuming from the on-disk .part file via HTTP Range;
//  * a 416 (partial file already complete) restarts clean once;
//  * a server that ignores Range restarts from scratch;
//  * the running SHA-256 is seeded from the existing partial file so the
//    final digest covers the whole file, not just the new tail;
//  * when every candidate fails the error lists each tried source with its
//    own failure reason.
// libcurl is used for the transfer (CURL::libcurl in vcpkg; system
// libcurl4-openssl-dev locally). No other HTTP client is linked.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "download_mirrors.h"

namespace aims::dl {

// SHA-256 of a file (lowercase hex), or nullopt on read failure.
std::optional<std::string> sha256_file(const std::string &path);
// SHA-256 of in-memory bytes.
std::string sha256_bytes(const std::string &data);

// Result of a binary download: (size_bytes, sha256_hex, used_url).
struct DownloadResult {
    int64_t size_bytes = 0;
    std::string sha256;
    std::string used_url;
};

// Stream a large file (GGUF etc.) straight to disk in chunks, never
// holding the whole thing in memory. Throws std::runtime_error with the
// per-source error list when every candidate fails.
// When expected_sha256 is set and non-empty, a mismatch is a failure
// (the partial file is kept for the next resume attempt).
DownloadResult download_binary(const std::string &primary_url,
                               const std::vector<std::string> &manifest_mirrors,
                               const std::string &dest_path,
                               const MirrorConfig &config,
                               const std::optional<std::string> &expected_sha256 = std::nullopt,
                               int attempts_per_url = 2);

// Fetch a small file (JSON/JS core pack) fully into memory, trying the
// mirror candidates in order. Returns (content, used_url).
// Throws std::runtime_error with the per-source error list on failure.
std::pair<std::string, std::string> fetch_bytes(const std::string &url,
                                                const MirrorConfig &config);

// Plain HTTP GET of a URL into memory (single attempt, follows redirects).
// Used for the GitHub Releases API. Throws std::runtime_error on failure.
std::string http_get(const std::string &url, const std::string &user_agent,
                     long timeout_seconds = 30);

}  // namespace aims::dl
