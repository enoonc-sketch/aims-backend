// Device search & selection — mirrors app/services/device_selection.py.
// Pure logic over plain profile dicts (assembled by device_search).
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aims::devsel {

std::string normalize(const std::string &text);  // NFKC approx + lower + collapse ws
std::string canon_component(const nlohmann::json &name);
std::string component_display(const std::string &key);

// {terms, components, statuses, analyzer_types, protocols}
nlohmann::json parse_query(const std::optional<std::string> &q);
bool has_facets(const nlohmann::json &parsed);
nlohmann::json merge_filters(const nlohmann::json &parsed,
                             const nlohmann::json &status = nullptr,
                             const nlohmann::json &analyzer_type = nullptr,
                             const nlohmann::json &component = nullptr,
                             const nlohmann::json &protocol = nullptr);
nlohmann::json describe_parsed(const nlohmann::json &parsed);

nlohmann::json to_hit(const nlohmann::json &profile, double score = 0.0,
                      const std::vector<std::string> &matched_in = {});
// nullopt = excluded by a hard facet / unmatched term.
std::optional<std::pair<double, std::vector<std::string>>> search_score(
    const nlohmann::json &profile, const nlohmann::json &parsed);
std::pair<int, nlohmann::json> search(const nlohmann::json &profiles,
                                      const nlohmann::json &parsed, int limit = 20);

nlohmann::json build_requirement(
    const std::optional<std::string> &query, const nlohmann::json &components = nullptr,
    const nlohmann::json &analyzer_type = nullptr, const nlohmann::json &protocol = nullptr,
    bool online_only = false, double min_health = 0.0,
    const std::optional<std::string> &location = std::nullopt);
nlohmann::json describe_requirement(const nlohmann::json &req);

// nullopt = excluded by a hard constraint (online-only / min health).
std::optional<nlohmann::json> score_device(const nlohmann::json &profile,
                                           const nlohmann::json &req, int min_points = 4);
std::pair<int, nlohmann::json> rank_devices(const nlohmann::json &profiles,
                                            const nlohmann::json &req, int limit = 5,
                                            int min_points = 4);
nlohmann::json rank_models(const nlohmann::json &profiles, const nlohmann::json &req,
                           int limit = 5);

nlohmann::json build_links(const nlohmann::json &profile);
nlohmann::json build_facets(const nlohmann::json &profiles);

bool has_selection_intent(const std::string &question);
bool has_search_intent(const std::string &question);
std::string render_search_text(const nlohmann::json &parsed, int total,
                               const nlohmann::json &hits, int limit = 10);
std::string render_selection_text(const nlohmann::json &req, int considered,
                                  const nlohmann::json &devices,
                                  const nlohmann::json &models);

}  // namespace aims::devsel
