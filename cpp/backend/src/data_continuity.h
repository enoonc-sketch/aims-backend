// Data continuity — mirrors app/services/data_continuity.py.
//
// Scans recent Measurement history for (device, component) pairs and records
// DataContinuityGap rows for breaks >= 2x the expected sampling interval
// (severity: >=10x critical, >=4x warning, >=2x info). Warning/critical gaps
// also raise an Alarm and a work order (via alarms_hooks). Existing gap
// records for the same span are never duplicated.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "db.h"

namespace aims::cont {

constexpr int kDefaultLookbackHours = 24 * 30;

// One external database (subset of the ExternalDatabase row we need).
struct ExternalDatabaseInfo {
    int64_t id = 0;
    std::string name;
    int expected_interval_minutes = 60;  // 0/null in Python -> 60
};

// Returns the number of NEW gaps found.
int check_continuity_for_database(db::Db &db, const ExternalDatabaseInfo &database,
                                  const std::vector<int64_t> &device_ids,
                                  int lookback_hours = kDefaultLookbackHours);

}  // namespace aims::cont
