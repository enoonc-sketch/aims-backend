// Audit trail — see audit.h.
#include "audit.h"

#include <nlohmann/json.hpp>

namespace aims::audit {

void record(db::Db &db, std::optional<int64_t> user_id, const std::string &action,
            const std::string &entity, const std::string &entity_id,
            const std::string &detail_json, const std::string &ip_address) {
    std::string detail = detail_json.empty() ? "{}" : detail_json;
    db.exec_params(
        "INSERT INTO audit_logs (user_id, action, entity, entity_id, detail, ip_address) "
        "VALUES (?, ?, ?, ?, ?, ?)",
        {user_id ? std::optional<std::string>(std::to_string(*user_id)) : std::nullopt,
         action.substr(0, 100),
         entity.empty() ? std::optional<std::string>(std::nullopt)
                        : std::optional<std::string>(entity.substr(0, 100)),
         entity_id.empty() ? std::optional<std::string>(std::nullopt)
                           : std::optional<std::string>(entity_id.substr(0, 50)),
         detail,
         ip_address.empty() ? std::optional<std::string>(std::nullopt)
                            : std::optional<std::string>(ip_address.substr(0, 64))});
}

std::string detail(std::initializer_list<std::pair<std::string, std::string>> kv) {
    nlohmann::json j = nlohmann::json::object();
    for (const auto &p : kv) {
        std::string v = p.second;
        if (v.size() > 500) v = v.substr(0, 500) + "…";
        j[p.first] = v;
    }
    return j.dump();
}

}  // namespace aims::audit
