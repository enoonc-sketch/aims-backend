// Repair feedback loop — mirrors app/services/repair_feedback.py.
#pragma once

#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "db.h"

namespace aims::feedback {

inline constexpr int kMinRated = 3;
inline constexpr double kBlend = 0.5;

extern const char *kVerdicts[3];
extern const char *kOutcomes[4];

// Idempotent per (diagnosis_id, work_order_id). Returns the feedback row id.
int64_t record_feedback(db::Db &db, int64_t diagnosis_id,
                        std::optional<int64_t> work_order_id,
                        std::optional<int64_t> maintenance_record_id,
                        const std::optional<std::string> &verdict,
                        const std::optional<std::string> &outcome,
                        const std::optional<std::string> &root_cause,
                        const std::optional<std::string> &action_taken);

nlohmann::json accuracy_stats(db::Db &db, const std::string &component_name,
                              const std::optional<std::string> &family = std::nullopt);

// (calibrated confidence, note or nullopt).
std::pair<double, std::optional<std::string>> calibrate_confidence(
    db::Db &db, const std::string &component_name, const std::string &family, double base);

// Write a fixed / no-fault-found case back to the knowledge base.
// Returns the knowledge document id, or nullopt when nothing was written.
std::optional<int64_t> write_case_to_kb(db::Db &db, int64_t feedback_id,
                                        std::optional<int64_t> user_id = std::nullopt);

}  // namespace aims::feedback
