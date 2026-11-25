// Maintenance windows — mirrors app/services/maintenance_window.py
// (WindowSet.load_windows / match, active_window).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "db.h"
#include "util_time.h"

namespace aims::mwin {

struct MaintWindow {
    int64_t id = 0;
    std::optional<int64_t> device_id;
    std::optional<std::string> component_name;
    util::TimePoint starts_at{};
    util::TimePoint ends_at{};
    std::optional<util::TimePoint> ended_at;  // early end; null = ends_at applies
    std::optional<std::string> reason;
    int64_t suppressed_breaches = 0;
};

// Effective end: an early end (ended_at) cuts the window short.
inline util::TimePoint effective_end(const MaintWindow &w) {
    if (w.ended_at && *w.ended_at < w.ends_at) return *w.ended_at;
    return w.ends_at;
}

struct WindowSet {
    std::vector<MaintWindow> windows;
    // First window covering ts for this component (component match when set).
    std::optional<MaintWindow> match(const std::string &component,
                                     util::TimePoint ts) const;
};

// Windows for one device overlapping [start, end] (one query per batch).
WindowSet load_windows(db::Db &db, int64_t device_id, util::TimePoint start,
                       util::TimePoint end);

std::optional<MaintWindow> active_window(db::Db &db, int64_t device_id,
                                         const std::string &component,
                                         util::TimePoint at);

}  // namespace aims::mwin
