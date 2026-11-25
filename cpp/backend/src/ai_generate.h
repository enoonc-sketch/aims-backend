// AI text generation + number grounding — mirrors app/services/ai_generate.py
// (function signatures, strings and template layout are one-to-one).
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aims::ai_gen {

// Numbers in generated text that are NOT backed by the facts are rejected.
// A plain small integer (<= 20) is ignored; a small integer WITH a unit or %
// must appear in the facts with that same unit class; other numbers must
// appear in the facts (however formatted).
std::vector<std::string> ungrounded_numbers(const std::string &text,
                                            const std::string &facts_text);

// "calibration" | "replacement" | "maintenance" (case-insensitive) ->
// "Calibration" | "Replacement" | "Maintenance"; nullopt otherwise.
std::optional<std::string> normalize_sop_type(const std::string &value);

std::string strict_system(const std::string &lang);  // "zh" | "en"

// (title, markdown) assembled from platform facts. ctx: {device: {code,
// name, model, manufacturer, analyzer_type, location}, sop_type,
// component?, open_alarms?, open_work_orders?, last_diagnosis?,
// correlation?, spare_parts?, base_sop?, kb?}.
std::pair<std::string, std::string> sop_template(const nlohmann::json &ctx,
                                                 const std::string &lang = "zh");
std::string sop_prompt(const nlohmann::json &ctx, const std::string &template_text,
                       const std::string &lang = "zh");

// res: {metrics: {...}, flags: [{zh, en}], data_gaps: [{zh, en}]}.
std::string roi_template(const nlohmann::json &res, const std::string &lang = "zh");
std::string roi_prompt(const nlohmann::json &res, const std::string &template_text,
                       const std::string &lang = "zh");

// res: {series: [...], findings: [{severity, zh, en}]}.
std::string reading_template(const nlohmann::json &res, const std::string &lang = "zh");
std::string reading_prompt(const nlohmann::json &res, const std::string &template_text,
                           const std::string &lang = "zh");

std::string status_text(const std::string &status, const std::string &lang);

// stats: compare_stats result; cert: {status, score, checks: [{ok, zh,
// en}], disclaimer: {zh, en}}; window: pairing window in minutes.
std::string cert_template(const std::string &dev, const std::string &comp,
                          const nlohmann::json &stats, const nlohmann::json &cert,
                          double window, int unmatched, const std::string &lang = "zh");
std::string cert_prompt(const std::string &template_text, const std::string &lang = "zh");

}  // namespace aims::ai_gen
