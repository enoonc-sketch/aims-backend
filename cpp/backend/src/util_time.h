// Time helpers — UTC only. Python stores datetimes in SQLite as
// "YYYY-MM-DD HH:MM:SS[.ffffff]" (SQLAlchemy DATETIME storage: space
// separator, microseconds omitted when zero) and serialises them to JSON as
// ISO-8601 with 'T' ("2026-11-24T07:45:58.140167", ".000000" omitted too).
// This file mirrors both shapes so a C++-written row is byte-identical to a
// Python-written one and vice versa.
#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace aims::util {

using TimePoint = std::chrono::system_clock::time_point;

// Current UTC time.
TimePoint now_utc();

// Whole seconds since the Unix epoch.
int64_t to_epoch_seconds(TimePoint tp);
TimePoint from_epoch_seconds(int64_t seconds);

// Microseconds within the current second [0, 999999].
int microseconds_of_second(TimePoint tp);

// "YYYY-MM-DD HH:MM:SS" (+ ".ffffff" when microseconds != 0) — SQLite storage.
std::string format_db(TimePoint tp);
// "YYYY-MM-DDTHH:MM:SS" (+ ".ffffff" when microseconds != 0) — JSON output.
std::string format_iso(TimePoint tp);

// Parse "YYYY-MM-DD[ T]HH:MM:SS[.ffffff]" (naive, treated as UTC).
// Returns nullopt on malformed input.
std::optional<TimePoint> parse_datetime(const std::string &s);

// Add whole seconds / minutes / days.
TimePoint add_seconds(TimePoint tp, int64_t seconds);
TimePoint add_minutes(TimePoint tp, int64_t minutes);
TimePoint add_days(TimePoint tp, int64_t days);

}  // namespace aims::util
