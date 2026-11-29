// Minimal structured logging (stderr, UTC timestamp, level, module).
// Drogon's LOG_* macros are available once the app runs, but the DB/migration
// code runs before Drogon starts and in unit tests, so this stays standalone.
#pragma once

#include <cstdio>
#include <regex>
#include <string>

#include "util_time.h"

namespace aims::log {

inline std::string sanitize_log_line(const std::string &msg) {
    static const std::regex kBearerRe(
        R"((Authorization\s*:\s*Bearer\s+|Bearer\s+)[A-Za-z0-9\-._~+/]+=*)",
        std::regex::icase);
    static const std::regex kFernetRe(R"(gAAAAAB[A-Za-z0-9_\-=]{20,})");
    static const std::regex kKvRe(
        R"(((?:password|passwd|secret_key|secret|access_token|refresh_token|token|api_key)\s*[:=]\s*)(?:"[^"]*"|'[^']*'|[^\s,;&}]+))",
        std::regex::icase);

    std::string out = std::regex_replace(msg, kBearerRe, "$1[REDACTED]");
    out = std::regex_replace(out, kFernetRe, "[REDACTED_FERNET]");
    out = std::regex_replace(out, kKvRe, "$1[REDACTED]");
    return out;
}

inline void write(const char *level, const std::string &module, const std::string &msg) {
    std::string safe = sanitize_log_line(msg);
    std::fprintf(stderr, "%s [%s] %s: %s\n", util::format_iso(util::now_utc()).c_str(),
                 level, module.c_str(), safe.c_str());
    std::fflush(stderr);
}

inline void info(const std::string &module, const std::string &msg) {
    write("INFO", module, msg);
}
inline void warn(const std::string &module, const std::string &msg) {
    write("WARN", module, msg);
}
inline void error(const std::string &module, const std::string &msg) {
    write("ERROR", module, msg);
}

}  // namespace aims::log