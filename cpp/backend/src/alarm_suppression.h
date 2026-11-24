// Alarm suppression — mirrors app/services/alarm_suppression.py.
// A shelf (alarm_shelves) or maintenance window suppresses NEW alarms; the
// caller records the returned reason instead of dropping silently.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "db.h"
#include "maintenance_window.h"
#include "util_time.h"

namespace aims::supp {

struct Shelf {
    int64_t id = 0;
    std::optional<int64_t> rule_id;
    std::optional<std::string> component_name;
    std::optional<std::string> reason;
    std::optional<util::TimePoint> expires_at;
};

// Unexpired shelf matching this rule or this component (first in DB order).
std::optional<Shelf> active_shelf(db::Db &db, std::optional<int64_t> rule_id,
                                  const std::string &component_name,
                                  util::TimePoint now);

// Maintenance window covering `now` for this device (and component, if set).
// A window with neither device nor component never matches.
std::optional<mwin::MaintWindow> active_maintenance_window(db::Db &db, int64_t device_id,
                                                           const std::string &component_name,
                                                           util::TimePoint now);

// Suppression reason, or nullopt when nothing suppresses. Shelf wins over
// maintenance window.
std::optional<std::string> check_suppression(db::Db &db, int64_t device_id,
                                             const std::string &component_name,
                                             std::optional<int64_t> rule_id,
                                             util::TimePoint now);

}  // namespace aims::supp
