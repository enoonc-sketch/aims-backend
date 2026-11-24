// Maintenance windows — see maintenance_window.h.
#include "maintenance_window.h"

#include "sql_util.h"

namespace aims::mwin {

std::optional<MaintWindow> WindowSet::match(const std::string &component,
                                            util::TimePoint ts) const {
    for (const auto &w : windows) {
        if (w.component_name && *w.component_name != component) continue;
        if (w.starts_at <= ts && ts < effective_end(w)) return w;
    }
    return std::nullopt;
}

WindowSet load_windows(db::Db &db, int64_t device_id, util::TimePoint start,
                       util::TimePoint end) {
    WindowSet out;
    auto rows = db.query(
        "SELECT id, device_id, component_name, starts_at, ends_at, ended_at, "
        "suppressed_breaches, reason FROM maintenance_windows "
        "WHERE device_id = ? AND starts_at <= ? AND "
        "COALESCE(ended_at, ends_at) > ?",
        {std::to_string(device_id), util::format_db(end), util::format_db(start)});
    for (const auto &r : rows) {
        MaintWindow w;
        w.id = sql::cell_int(r, 0).value_or(0);
        w.device_id = sql::cell_int(r, 1);
        w.component_name = sql::cell_str(r, 2);
        auto s = sql::cell_str(r, 3), e = sql::cell_str(r, 4);
        if (!s || !e) continue;
        auto st = util::parse_datetime(*s), en = util::parse_datetime(*e);
        if (!st || !en) continue;
        w.starts_at = *st;
        w.ends_at = *en;
        auto ended = sql::cell_str(r, 5);
        if (ended) w.ended_at = util::parse_datetime(*ended);
        w.suppressed_breaches = sql::cell_int(r, 6).value_or(0);
        w.reason = sql::cell_str(r, 7);
        out.windows.push_back(std::move(w));
    }
    return out;
}

std::optional<MaintWindow> active_window(db::Db &db, int64_t device_id,
                                         const std::string &component,
                                         util::TimePoint at) {
    return load_windows(db, device_id, at, at).match(component, at);
}

}  // namespace aims::mwin
