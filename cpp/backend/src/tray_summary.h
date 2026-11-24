// Tray alarm summary — mirrors app/services/tray_summary.py.
// max_id covers ALL alarms (even resolved) so the tray can tell whether a
// new alarm appeared; latest lists the newest active ones.
#pragma once

#include <nlohmann/json.hpp>

#include "db.h"

namespace aims::tray {

nlohmann::json alarm_summary(db::Db &db, int limit = 3);

}  // namespace aims::tray
