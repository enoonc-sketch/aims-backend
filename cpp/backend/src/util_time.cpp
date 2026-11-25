// Time helpers — see util_time.h for the format contract.
#include "util_time.h"

#include <cctype>
#include <cstdio>
#include <ctime>

namespace aims::util {
namespace {

std::tm to_tm_utc(TimePoint tp) {
    std::time_t t = std::chrono::system_clock::to_time_t(tp);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    return tm;
}

std::string format_impl(TimePoint tp, char sep) {
    std::tm tm = to_tm_utc(tp);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d%c%02d:%02d:%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, sep,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    std::string out(buf);
    int us = microseconds_of_second(tp);
    if (us != 0) {
        char frac[16];
        std::snprintf(frac, sizeof(frac), ".%06d", us);
        out += frac;
    }
    return out;
}

}  // namespace

TimePoint now_utc() { return std::chrono::system_clock::now(); }

int64_t to_epoch_seconds(TimePoint tp) {
    return std::chrono::duration_cast<std::chrono::seconds>(tp.time_since_epoch()).count();
}

TimePoint from_epoch_seconds(int64_t seconds) {
    return TimePoint(std::chrono::seconds(seconds));
}

int microseconds_of_second(TimePoint tp) {
    auto us = std::chrono::duration_cast<std::chrono::microseconds>(tp.time_since_epoch()).count();
    int rem = static_cast<int>(us % 1000000);
    if (rem < 0) rem += 1000000;
    return rem;
}

std::string format_db(TimePoint tp) { return format_impl(tp, ' '); }
std::string format_iso(TimePoint tp) { return format_impl(tp, 'T'); }

std::optional<TimePoint> parse_datetime(const std::string &s) {
    // "YYYY-MM-DD HH:MM:SS[.ffffff]" or with 'T'.
    if (s.size() < 19) return std::nullopt;
    auto num = [&](size_t pos, size_t len) -> int {
        int v = 0;
        for (size_t i = 0; i < len; ++i) {
            char c = s[pos + i];
            if (c < '0' || c > '9') return -1;
            v = v * 10 + (c - '0');
        }
        return v;
    };
    if (s[4] != '-' || s[7] != '-' || (s[10] != ' ' && s[10] != 'T') ||
        s[13] != ':' || s[16] != ':') {
        return std::nullopt;
    }
    int year = num(0, 4), mon = num(5, 2), day = num(8, 2);
    int hour = num(11, 2), min = num(14, 2), sec = num(17, 2);
    if (year < 0 || mon < 1 || mon > 12 || day < 1 || day > 31 || hour < 0 ||
        hour > 23 || min < 0 || min > 59 || sec < 0 || sec > 60) {
        return std::nullopt;
    }
    int us = 0;
    if (s.size() > 19) {
        size_t pos = 19;
        if (s[pos] == '.') {
            size_t start = pos + 1;
            size_t end = start;
            while (end < s.size() && s[end] >= '0' && s[end] <= '9') ++end;
            std::string frac = s.substr(start, end - start);
            if (frac.empty() || frac.size() > 6) return std::nullopt;
            while (frac.size() < 6) frac += '0';
            us = std::stoi(frac);
            pos = end;
        }
        // Trailing timezone suffix ("Z", "+HH:MM", "-HH:MM", "+HHMM"):
        // treated as UTC, matching this codebase's naive=UTC convention.
        if (pos < s.size()) {
            std::string tz = s.substr(pos);
            bool ok_tz = false;
            if (tz == "Z" || tz == "z") ok_tz = true;
            if (tz.size() == 6 && (tz[0] == '+' || tz[0] == '-') && tz[3] == ':' &&
                std::isdigit(static_cast<unsigned char>(tz[1])) &&
                std::isdigit(static_cast<unsigned char>(tz[2])) &&
                std::isdigit(static_cast<unsigned char>(tz[4])) &&
                std::isdigit(static_cast<unsigned char>(tz[5])))
                ok_tz = true;
            if (tz.size() == 5 && (tz[0] == '+' || tz[0] == '-') &&
                std::isdigit(static_cast<unsigned char>(tz[1])) &&
                std::isdigit(static_cast<unsigned char>(tz[2])) &&
                std::isdigit(static_cast<unsigned char>(tz[3])) &&
                std::isdigit(static_cast<unsigned char>(tz[4])))
                ok_tz = true;
            if (!ok_tz) return std::nullopt;
        }
    }
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = mon - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = min;
    tm.tm_sec = sec;
#ifdef _WIN32
    std::time_t t = _mkgmtime(&tm);
#else
    std::time_t t = timegm(&tm);
#endif
    if (t == static_cast<std::time_t>(-1)) return std::nullopt;
    return TimePoint(std::chrono::seconds(t) + std::chrono::microseconds(us));
}

TimePoint add_seconds(TimePoint tp, int64_t seconds) {
    return tp + std::chrono::seconds(seconds);
}
TimePoint add_minutes(TimePoint tp, int64_t minutes) {
    return tp + std::chrono::minutes(minutes);
}
TimePoint add_days(TimePoint tp, int64_t days) {
    return tp + std::chrono::hours(24 * days);
}

}  // namespace aims::util
