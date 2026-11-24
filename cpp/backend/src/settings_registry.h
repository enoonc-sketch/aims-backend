// Settings registry — mirrors app/services/settings_registry.py.
// The 14 registered keys, their groups, types, defaults and bounds. Unknown
// keys are passed through unchanged (validate() is a no-op for them).
#pragma once

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace aims::settings {

struct SettingDef {
    std::string key;
    std::string group;
    std::string label;
    std::string label_en;
    std::string type;  // "int" | "str" | "choice"
    nlohmann::json def;
    std::optional<int64_t> min_v;
    std::optional<int64_t> max_v;
    std::optional<std::vector<std::string>> choices;
    std::string unit;
    std::string help;
    std::string consumer;
    bool restart_required = false;
};

const std::vector<SettingDef> &registry();
const SettingDef *find_def(const std::string &key);

// Validate one stored value; returns an error message or empty on success.
std::string validate_value(const SettingDef &def, const nlohmann::json &value);
// Validate a whole map; returns {errors, ignored} where ignored lists
// unregistered keys (passed through as-is, like Python).
void validate_many(const nlohmann::json &values,
                   std::vector<std::pair<std::string, std::string>> &errors,
                   std::vector<std::string> &ignored);

// effective values for the whole registry (defaults for missing keys).
nlohmann::json effective_values(const nlohmann::json &stored);

// Group metadata for the adv snapshot.
struct GroupInfo {
    std::string key;
    std::string label;
    std::string label_en;
};
std::vector<GroupInfo> groups();

}  // namespace aims::settings
