// Audit trail — mirrors app/services/audit.py record_audit.
// detail is a JSON object string (already serialised by the caller); values
// are clipped to 500 chars by the caller when built with audit_detail().
#pragma once

#include <optional>
#include <string>

#include "db.h"

namespace aims::audit {

// Insert one audit_logs row (caller commits). detail_json must be a JSON
// object string or empty.
void record(db::Db &db, std::optional<int64_t> user_id, const std::string &action,
            const std::string &entity, const std::string &entity_id,
            const std::string &detail_json, const std::string &ip_address);

// Build a small {"k": v} JSON object from string pairs (values clipped at 500
// chars, like _clip in audit.py). Numbers/bools pass through as raw JSON via
// the raw() overload below.
std::string detail(std::initializer_list<std::pair<std::string, std::string>> kv);

}  // namespace aims::audit
