// Alarm suppression — see alarm_suppression.h.
#include "alarm_suppression.h"

#include "maintenance_window.h"
#include "sql_util.h"

namespace aims::supp {

std::optional<Shelf> active_shelf(db::Db &db, std::optional<int64_t> rule_id,
                                  const std::string &component_name,
                                  util::TimePoint now) {
    for (const auto &r : db.query(
             "SELECT id, rule_id, component_name, reason, expires_at FROM alarm_shelves")) {
        Shelf s;
        s.id = sql::cell_int(r, 0).value_or(0);
        s.rule_id = sql::cell_int(r, 1);
        s.component_name = sql::cell_str(r, 2);
        s.reason = sql::cell_str(r, 3);
        auto exp = sql::cell_str(r, 4);
        if (exp) s.expires_at = util::parse_datetime(*exp);
        if (s.expires_at && *s.expires_at <= now) continue;
        if (s.rule_id && rule_id && *s.rule_id == *rule_id) return s;
        if (s.component_name && *s.component_name == component_name) return s;
    }
    return std::nullopt;
}

std::optional<mwin::MaintWindow> active_maintenance_window(db::Db &db, int64_t device_id,
                                                           const std::string &component_name,
                                                           util::TimePoint now) {
    for (const auto &r : db.query(
             "SELECT id, device_id, component_name, starts_at, ends_at, ended_at, "
             "suppressed_breaches, reason FROM maintenance_windows")) {
        mwin::MaintWindow w;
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
        util::TimePoint eff = mwin::effective_end(w);
        if (!(w.starts_at <= now && now <= eff)) continue;
        if (w.device_id && *w.device_id != device_id) continue;
        if (w.component_name && *w.component_name != component_name) continue;
        if (!w.device_id && !w.component_name) continue;
        return w;
    }
    return std::nullopt;
}

std::optional<std::string> check_suppression(db::Db &db, int64_t device_id,
                                             const std::string &component_name,
                                             std::optional<int64_t> rule_id,
                                             util::TimePoint now) {
    auto shelf = active_shelf(db, rule_id, component_name, now);
    if (shelf) {
        return "屏蔽中（#" + std::to_string(shelf->id) + "，" +
               (shelf->reason ? *shelf->reason : "未注明原因") + "）";
    }
    auto window = active_maintenance_window(db, device_id, component_name, now);
    if (window) {
        return "检修窗口内（#" + std::to_string(window->id) + "，" +
               (window->reason ? *window->reason : "未注明原因") + "）";
    }
    return std::nullopt;
}

}  // namespace aims::supp
