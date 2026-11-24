// Data-health helpers — mirrors app/services/data_health.py exactly
// (coverage_summary / database_health / lab_sample_coverage /
// scan_stale_tags). The last one is the comm-interruption sweep shared by
// POST /communication/scan-stale and the external scheduler.
#pragma once

#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "db.h"

namespace aims::health {

// coverage_summary(db, device_id, component_name, expected_interval=60,
// hours=168) — external /coverage endpoint.
nlohmann::json coverage_summary(db::Db &db, int64_t device_id,
                                const std::string &component_name,
                                int expected_interval_minutes = 60, int hours = 168);

// database_health(db, database_row, recent=30).
nlohmann::json database_health(db::Db &db, const db::Row &database,
                               int recent = 30);

// lab_sample_coverage(db, device_id, component_name, window_minutes=30.0).
nlohmann::json lab_sample_coverage(db::Db &db, int64_t device_id,
                                   const std::string &component_name,
                                   double window_minutes = 30.0);

// scan_stale_tags(db, stale_minutes=15) -> StaleScanOut JSON. Commits.
nlohmann::json scan_stale_tags(db::Db &db, int stale_minutes = 15);

}  // namespace aims::health
