// SSRF guard — mirrors app/services/ssrf_guard.py (validate_public_url,
// check_probe_target, validate_probe_target, resolve_public_url).
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "db.h"

namespace aims::ssrf {

// Throws std::invalid_argument with the Python SSRFError message on failure
// (field-prefixed, e.g. "base_url 指向内网/保留地址（…）。…").
std::string validate_public_url(const std::string &url,
                                const std::string &field = "url");

// Returns the list of (url, host, ip) after resolving; same validation.
struct ResolvedUrl {
    std::string url;
    std::string host;
    std::vector<std::string> ips;
};
ResolvedUrl resolve_public_url(const std::string &url,
                                 const std::string &field = "url");

// Validate a redirect target URL (each hop of a manual redirect loop):
// same public-URL validation as resolve_public_url.
std::string validate_redirect_url(const std::string &location, const std::string &field);

// Validate a raw hostname/IP probe target (network diagnostics).
std::string validate_probe_target(const std::string &target);
// Registered-gateway/TAG address or loopback is allowed; unregistered
// private addresses are rejected.
bool check_probe_target(db::Db &db, const std::string &target, std::string &err);
std::string parse_hostname(const std::string &target);

}  // namespace aims::ssrf
