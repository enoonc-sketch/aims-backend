// Template centre — mirrors app/services/template_center.py:
// categories, built-in template seeding, .aimstpl package parse/export,
// manifest validation. The HTTP layer lives in templates_controller.cpp.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "db.h"

namespace aims::tpl {

// The 20 categories, in Python's CATEGORIES order.
extern const std::vector<std::string> kCategories;
bool valid_category(const std::string &c);

// Current AIMS version used for min_aims_version checks and export manifests.
extern const char *kCurrentVersion;

// New template uid: "tpl-" + 16 hex chars (mirrors template_center.new_uid).
std::string new_uid();

// Built-in templates embedded from cores/builtin_templates.json:
// [{uid, name, category, description, content}].
const nlohmann::json &builtin_templates();

// uid must match ^[A-Za-z0-9._-]{4,64}$.
bool valid_uid(const std::string &uid);

// SHA-256 hex of a string (used for content_hash).
std::string sha256_hex(const std::string &s);

// Parsed .aimstpl package (ZIP with manifest.json + template.json).
struct ParsedPackage {
    nlohmann::json manifest;   // manifest.json
    nlohmann::json templ;      // template.json
    std::optional<nlohmann::json> schema;
    std::string readme;
    bool has_preview = false;
    std::vector<std::pair<std::string, std::string>> assets;
    std::vector<std::pair<std::string, std::string>> scripts;
};

// Parse + validate a .aimstpl package (size limits, path traversal,
// manifest fields, min_aims_version). Returns false + err on failure.
bool parse_package(const std::string &raw, ParsedPackage &out, std::string &err);

// Build a .aimstpl ZIP for one template registry entry (mirrors
// template_package.build_package: manifest.json + template.json + README.md).
std::string build_package(const nlohmann::json &manifest, const nlohmann::json &templ,
                          const std::optional<std::string> &readme);

// Batch bundle: list (inner name, package bytes) for every .aimstpl member.
// Returns false + err on failure (not a zip / no .aimstpl inside).
bool iter_bundle(const std::string &raw,
                 std::vector<std::pair<std::string, std::string>> &out, std::string &err);

// Seed the 20 built-in templates (idempotent, by template_uid). Returns the
// number of rows created. Mirrors template_center.seed_builtin_templates.
int seed_builtin_templates(db::Db &db);

}  // namespace aims::tpl
