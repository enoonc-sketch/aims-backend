// Live-data context for AI Center chat — mirrors app/services/ai_context.py.
#pragma once

#include <optional>
#include <string>

#include "db.h"

namespace aims::ctx {

// Compact text block of live platform data relevant to `question`, meant to
// be prepended to an LLM prompt. Always includes a one-line plant overview.
std::string gather_live_context(db::Db &db, const std::string &question,
                                std::optional<int64_t> device_id = std::nullopt);

}  // namespace aims::ctx
