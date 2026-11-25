// Tray summary — see tray_summary.h.
#include "tray_summary.h"

#include "sql_util.h"

namespace aims::tray {

nlohmann::json alarm_summary(db::Db &db, int limit) {
    auto active = db.query_scalar(
        "SELECT COUNT(*) FROM alarms WHERE status = 'active'");
    auto critical = db.query_scalar(
        "SELECT COUNT(*) FROM alarms WHERE status = 'active' AND severity = 'critical'");
    auto max_id = db.query_scalar("SELECT MAX(id) FROM alarms");
    nlohmann::json latest = nlohmann::json::array();
    for (const auto &r : db.query(
             "SELECT id, severity, message FROM alarms WHERE status = 'active' "
             "ORDER BY id DESC LIMIT ?",
             {std::to_string(limit)})) {
        std::string msg = sql::cell_str(r, 2).value_or("");
        latest.push_back({{"id", sql::cell_int(r, 0).value_or(0)},
                          {"severity", sql::cell_str(r, 1).value_or("")},
                          {"message", sql::truncate_chars(msg, 120)}});
    }
    return {{"active", active ? std::stoi(*active) : 0},
            {"critical", critical ? std::stoi(*critical) : 0},
            {"max_id", max_id ? std::stoi(*max_id) : 0},
            {"latest", latest}};
}

}  // namespace aims::tray
