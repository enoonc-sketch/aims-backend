// DB layer for AI-generated SOP / ROI, Data Analysis reading and Lab
// comparison — mirrors app/services/studio_data.py. All maths lives in the
// pure modules; this file only loads their inputs and stores outputs.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "config.h"
#include "db.h"

namespace aims::studio {

inline constexpr const char *kAiDraftVersion = "AI-draft";

// Collapse whitespace; truncate to n-1 chars + "…" when longer.
std::string excerpt(const std::string &text, size_t n = 240);

// Top knowledge-base chunks for `query` (never throws).
std::vector<nlohmann::json> kb_search(db::Db &db, const class Settings &settings,
                                      const std::string &query, int limit = 3);

// Context dict for sop_template: {device, sop_type, component, base_sop,
// open_alarms, open_work_orders, last_diagnosis, spare_parts, correlation, kb}.
nlohmann::json sop_context(db::Db &db, int64_t device_id, const std::string &sop_type,
                           const std::optional<std::string> &component,
                           const std::vector<nlohmann::json> &kb);

// (asset, records, work_orders, alarms) for compute_roi.
std::tuple<std::optional<nlohmann::json>, nlohmann::json, nlohmann::json, int> roi_inputs(
    db::Db &db, int64_t device_id, int period_months);

std::vector<std::string> device_component_names(db::Db &db, int64_t device_id,
                                                int limit = 40);

// Aligned series: one value per distinct timestamp, nullopt where a
// component has no reading. Downsampled to at most max_points timestamps.
std::map<std::string, std::vector<std::optional<double>>> series_from_db(
    db::Db &db, int64_t device_id, const std::vector<std::string> &components, int hours,
    int max_points = 2000);

// {sample_count, pairs, unmatched, stats, calibration_link}.
nlohmann::json lab_compare(db::Db &db, int64_t device_id, const std::string &component,
                           double window_minutes, const std::string &aggregate,
                           const std::optional<std::string> &date_from = std::nullopt,
                           const std::optional<std::string> &date_to = std::nullopt);

// ids of the newest certification per (device_id, component_name).
std::vector<int64_t> latest_certification_ids(
    db::Db &db, std::optional<int64_t> device_id = std::nullopt,
    const std::optional<std::string> &component_name = std::nullopt);

// {device_id: {canonical_component_key: {component_name, status, score,
// valid_until, expired, certified_at}}}.
nlohmann::json latest_certifications_by_device(
    db::Db &db, const std::optional<std::vector<int64_t>> &device_ids = std::nullopt);

// Upsert the LabCorrelationResult row for (device_id, component). Returns
// false when there are too few pairs to store anything.
bool upsert_correlation(db::Db &db, int64_t device_id, const std::string &component,
                        const nlohmann::json &pairs, const nlohmann::json &stats);

}  // namespace aims::studio
