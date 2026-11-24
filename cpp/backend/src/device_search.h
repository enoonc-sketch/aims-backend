// DB layer for device search & selection — mirrors
// app/services/device_search.py. One grouped query per table, then the pure
// ranking logic in device_selection.
#pragma once

#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include <nlohmann/json.hpp>

#include "db.h"

namespace aims::devsearch {

inline constexpr int kDataWindowHours = 24;
inline constexpr int kMinPoints24h = 4;
inline constexpr int kRoiWindowMonths = 12;

// One profile dict per device (all devices when device_ids is nullopt).
nlohmann::json load_profiles(db::Db &db,
                             const std::optional<std::vector<int64_t>> &device_ids = std::nullopt);

nlohmann::json search_devices(db::Db &db, const std::optional<std::string> &q,
                              const std::optional<std::string> &status = std::nullopt,
                              const std::optional<std::string> &analyzer_type = std::nullopt,
                              const std::optional<std::string> &component = std::nullopt,
                              const std::optional<std::string> &protocol = std::nullopt,
                              int limit = 20);

nlohmann::json select_devices(db::Db &db, const std::optional<std::string> &query,
                              const nlohmann::json &components = nullptr,
                              const std::optional<std::string> &analyzer_type = std::nullopt,
                              const std::optional<std::string> &protocol = std::nullopt,
                              bool online_only = false, double min_health = 0.0,
                              const std::optional<std::string> &location = std::nullopt,
                              int limit = 5);

// (requirement, considered, ranked, models) — raw profile dicts, for chat.
std::tuple<nlohmann::json, int, nlohmann::json, nlohmann::json> select_devices_raw(
    db::Db &db, const std::string &query, int limit = 5);

std::optional<nlohmann::json> device_context(db::Db &db, int64_t device_id);
nlohmann::json device_facets(db::Db &db);

}  // namespace aims::devsearch
