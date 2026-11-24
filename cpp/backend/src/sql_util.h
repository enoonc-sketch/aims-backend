// Shared helpers for the stage-1 chain modules and controllers:
//   * shortest round-trip double formatting (matches Python repr / JSON)
//   * Python "%g" formatting (alarm messages)
//   * DB datetime strings <-> ISO JSON strings
//   * ISO-8601 wall-time parsing (offsets dropped, like SQLAlchemy/SQLite)
//   * row-cell accessors over aims::db::Row
#pragma once

#include <charconv>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "db.h"
#include "util_time.h"

namespace aims::sql {

// Shortest round-trip decimal for a double (Python repr / nlohmann dump).
// Used for SQL parameters so a value stored by C++ reads back identical.
inline std::string fmt_double(double v) {
    if (std::isnan(v)) return "NaN";
    if (std::isinf(v)) return v > 0 ? "Inf" : "-Inf";
    char buf[64];
    auto r = std::to_chars(buf, buf + sizeof(buf), v);
    return std::string(buf, r.ptr);
}

// Python "%g" (6 significant digits, trailing zeros stripped, exponent with
// at least two digits): used in threshold-breach alarm messages.
inline std::string fmt_g(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.6g", v);
    return buf;
}

// Python round-half-even to one decimal (latency_ms).
inline double round1(double v) { return std::nearbyint(v * 10.0) / 10.0; }

// ---- row cell accessors (values flow as strings; NULL is nullopt) --------
inline std::optional<std::string> cell_str(const db::Row &row, size_t i) {
    if (i >= row.size() || !row[i]) return std::nullopt;
    return *row[i];
}
inline std::optional<int64_t> cell_int(const db::Row &row, size_t i) {
    auto s = cell_str(row, i);
    if (!s) return std::nullopt;
    try {
        return std::stoll(*s);
    } catch (...) {
        return std::nullopt;
    }
}
inline std::optional<double> cell_double(const db::Row &row, size_t i) {
    auto s = cell_str(row, i);
    if (!s) return std::nullopt;
    try {
        return std::stod(*s);
    } catch (...) {
        return std::nullopt;
    }
}
inline bool cell_bool(const db::Row &row, size_t i) {
    auto v = cell_int(row, i);
    if (v) return *v != 0;
    auto s = cell_str(row, i);
    return s && (*s == "true" || *s == "True" || *s == "t");
}

// JSON number from a DB cell holding a number, or null when the cell is NULL.
inline nlohmann::json cell_json_number(const db::Row &row, size_t i) {
    auto d = cell_double(row, i);
    if (!d) return nullptr;
    return nlohmann::json(*d);
}
inline nlohmann::json cell_json_int(const db::Row &row, size_t i) {
    auto v = cell_int(row, i);
    if (!v) return nullptr;
    return nlohmann::json(*v);
}

// ---- datetimes ------------------------------------------------------------
// "YYYY-MM-DD HH:MM:SS[.ffffff]" (DB) -> "YYYY-MM-DDTHH:MM:SS[.ffffff]" (JSON).
inline std::string iso_from_db(const std::string &db_time) {
    if (db_time.size() > 10 && db_time[10] == ' ') {
        std::string out = db_time;
        out[10] = 'T';
        return out;
    }
    return db_time;
}
inline std::optional<std::string> iso_from_db_opt(const std::optional<std::string> &db_time) {
    if (!db_time) return std::nullopt;
    return iso_from_db(*db_time);
}
// Same, with an explicit "+00:00" suffix (chain_trace._iso / stats hour buckets:
// Python calls .isoformat() on an aware datetime).
inline std::string iso_utc_from_db(const std::string &db_time) {
    return iso_from_db(db_time) + "+00:00";
}
inline std::optional<std::string> iso_utc_from_db_opt(const std::optional<std::string> &db_time) {
    if (!db_time) return std::nullopt;
    return iso_utc_from_db(*db_time);
}
// Aware ISO output for a TimePoint: "YYYY-MM-DDTHH:MM:SS[.ffffff]Z"
// (Pydantic v2 serialises UTC datetimes with Z).
inline std::string iso_z(util::TimePoint tp) { return util::format_iso(tp) + "Z"; }
// Aware ISO output with "+00:00" (datetime.isoformat() on an aware value).
inline std::string iso_plus00(util::TimePoint tp) { return util::format_iso(tp) + "+00:00"; }

// Parse an ISO-8601 date/datetime, keeping the WALL time and dropping any
// offset — the same thing SQLAlchemy's SQLite DATETIME does on bind (it
// stores the wall clock, tzinfo stripped, no conversion). Accepts:
//   YYYY-MM-DD | YYYY-MM-DD[ T]HH:MM[:SS[.ffffff]] [Z | ±HH:MM | ±HHMM]
// Returns nullopt on malformed input.
inline std::optional<util::TimePoint> parse_iso_wall(const std::string &s) {
    if (s.size() < 10) return std::nullopt;
    auto digits = [&](size_t pos, size_t n) -> std::optional<int> {
        if (pos + n > s.size()) return std::nullopt;
        int v = 0;
        for (size_t i = 0; i < n; ++i) {
            char c = s[pos + i];
            if (c < '0' || c > '9') return std::nullopt;
            v = v * 10 + (c - '0');
        }
        return v;
    };
    if (s[4] != '-' || s[7] != '-') return std::nullopt;
    auto year = digits(0, 4), month = digits(5, 2), day = digits(8, 2);
    if (!year || !month || !day) return std::nullopt;
    if (*month < 1 || *month > 12 || *day < 1 || *day > 31) return std::nullopt;
    int hour = 0, minute = 0, second = 0, micros = 0;
    size_t pos = 10;
    if (pos < s.size() && (s[pos] == 'T' || s[pos] == ' ')) {
        ++pos;
        auto h = digits(pos, 2);
        if (!h || pos + 2 >= s.size() || s[pos + 2] != ':') return std::nullopt;
        hour = *h;
        auto m = digits(pos + 3, 2);
        if (!m) return std::nullopt;
        minute = *m;
        pos += 5;
        if (pos < s.size() && s[pos] == ':') {
            auto sec = digits(pos + 1, 2);
            if (!sec) return std::nullopt;
            second = *sec;
            pos += 3;
        }
        if (pos < s.size() && s[pos] == '.') {
            size_t start = ++pos;
            while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
            size_t n = pos - start;
            if (n == 0 || n > 9) return std::nullopt;
            std::string frac = s.substr(start, n);
            while (frac.size() < 6) frac += '0';
            micros = std::stoi(frac.substr(0, 6));
        }
        if (hour > 23 || minute > 59 || second > 60) return std::nullopt;
        // Trailing zone designator (Z / ±HH:MM / ±HHMM / ±HH) is accepted and
        // dropped; anything else trailing is malformed.
        if (pos < s.size()) {
            if (s[pos] == 'Z' || s[pos] == 'z') {
                ++pos;
            } else if (s[pos] == '+' || s[pos] == '-') {
                ++pos;
                auto zh = digits(pos, 2);
                if (!zh) return std::nullopt;
                pos += 2;
                if (pos < s.size() && s[pos] == ':') ++pos;
                auto zm = digits(pos, 2);
                if (zm) pos += 2;
            }
            if (pos != s.size()) return std::nullopt;
        }
    } else if (pos != s.size()) {
        return std::nullopt;
    }
    std::string db = std::to_string(*year) + "-" + (s.substr(5, 2)) + "-" + s.substr(8, 2) + " " +
                     (hour < 10 ? "0" : "") + std::to_string(hour) + ":" +
                     (minute < 10 ? "0" : "") + std::to_string(minute) + ":" +
                     (second < 10 ? "0" : "") + std::to_string(second);
    if (micros) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), ".%06d", micros);
        db += buf;
    }
    return util::parse_datetime(db);
}

// Full ISO parse keeping the original zone suffix, for echoing a payload
// datetime back the way Pydantic v2 serialises it: naive -> no suffix,
// "Z" -> "Z", "+08:00" -> "+08:00" (normalised with a colon).
struct IsoParsed {
    util::TimePoint wall{};
    std::string suffix;  // "" | "Z" | "+HH:MM" | "-HH:MM"
};
inline std::optional<IsoParsed> parse_iso_full(const std::string &s) {
    auto wall = parse_iso_wall(s);
    if (!wall) return std::nullopt;
    IsoParsed out;
    out.wall = *wall;
    // Find the zone designator: 'Z' or the last '+'/'-' after the date part.
    size_t pos = s.find('Z');
    if (pos == std::string::npos) pos = s.find('z');
    if (pos != std::string::npos) {
        out.suffix = "Z";
        return out;
    }
    size_t plus = s.rfind('+'), minus = s.rfind('-');
    size_t zp = std::string::npos;
    if (plus != std::string::npos && plus > 10) zp = plus;
    if (minus != std::string::npos && minus > 10 && (zp == std::string::npos || minus > zp))
        zp = minus;
    if (zp != std::string::npos) {
        std::string z = s.substr(zp);
        // Normalise "+0800" / "+08" to "+08:00".
        std::string digits;
        for (char c : z) {
            if (c >= '0' && c <= '9') digits += c;
        }
        if (digits.size() == 4) {
            out.suffix = std::string(1, z[0]) + digits.substr(0, 2) + ":" + digits.substr(2, 2);
        } else if (digits.size() == 2) {
            out.suffix = std::string(1, z[0]) + digits + ":00";
        } else {
            out.suffix = z;
        }
    }
    return out;
}

// Parse a date only ("YYYY-MM-DD") -> midnight wall time.
inline std::optional<util::TimePoint> parse_date_only(const std::string &s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return std::nullopt;
    return parse_iso_wall(s);
}

// Truncate a UTF-8 string to at most max_chars Unicode code points.
inline std::string truncate_chars(const std::string &s, size_t max_chars) {
    size_t count = 0, i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = (c < 0x80) ? 1 : (c < 0xE0) ? 2 : (c < 0xF0) ? 3 : 4;
        if (count >= max_chars) return s.substr(0, i);
        i += len;
        ++count;
    }
    return s;
}
inline size_t char_count(const std::string &s) {
    size_t n = 0;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        i += (c < 0x80) ? 1 : (c < 0xE0) ? 2 : (c < 0xF0) ? 3 : 4;
        ++n;
    }
    return n;
}

// Lower-case ASCII (for quality-code / protocol matching).
inline std::string lower_ascii(std::string s) {
    for (char &c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}
inline std::string trim_ascii(const std::string &s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

}  // namespace aims::sql
