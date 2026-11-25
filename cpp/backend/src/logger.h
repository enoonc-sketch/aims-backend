// Minimal structured logging (stderr, UTC timestamp, level, module).
// Drogon's LOG_* macros are available once the app runs, but the DB/migration
// code runs before Drogon starts and in unit tests, so this stays standalone.
#pragma once

#include <cstdio>
#include <string>

#include "util_time.h"

namespace aims::log {

inline void write(const char *level, const std::string &module, const std::string &msg) {
    std::fprintf(stderr, "%s [%s] %s: %s\n", util::format_iso(util::now_utc()).c_str(),
                 level, module.c_str(), msg.c_str());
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
