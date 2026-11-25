// Process metrics — see metrics.h.
#include "metrics.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>  // GetCurrentProcessId (no getpid/unistd.h on MSVC)
#else
#include <unistd.h>
#endif

#include "sql_util.h"
#include "util_time.h"

namespace aims::metrics {
namespace {

const std::vector<double> kBuckets = {5, 10, 25, 50, 100, 250, 500, 1000, 2500, 5000, 10000};

struct Registry {
    std::mutex mu;
    std::chrono::steady_clock::time_point started_mono = std::chrono::steady_clock::now();
    util::TimePoint started_wall = util::now_utc();
    int64_t requests_total = 0;
    std::map<std::string, int64_t> by_status;
    std::map<std::string, int64_t> by_method;
    std::map<std::string, int64_t> by_route;
    int64_t errors_total = 0;
    int64_t in_flight = 0;
    int64_t max_in_flight = 0;
    int64_t latency_count = 0;
    double latency_sum_ms = 0;
    double latency_max_ms = 0;
    std::map<double, int64_t> latency_buckets;
    int64_t latency_overflow = 0;

    Registry() {
        for (double b : kBuckets) latency_buckets[b] = 0;
    }
};

Registry &reg() {
    static Registry r;
    return r;
}

double quantile_locked(const Registry &r, double q) {
    if (r.latency_count == 0) return 0.0;
    double target = q * static_cast<double>(r.latency_count);
    double prev_bound = 0.0;
    int64_t prev_count = 0;
    double estimate = r.latency_max_ms;
    for (double bound : kBuckets) {
        int64_t cumulative = r.latency_buckets.at(bound);
        if (cumulative >= target) {
            int64_t in_bucket = cumulative - prev_count;
            if (in_bucket <= 0) {
                estimate = bound;
            } else {
                double ratio = (target - static_cast<double>(prev_count)) /
                               static_cast<double>(in_bucket);
                estimate = prev_bound + (bound - prev_bound) * ratio;
            }
            break;
        }
        prev_bound = bound;
        prev_count = cumulative;
    }
    double v = std::min(estimate, r.latency_max_ms);
    return std::round(v * 100.0) / 100.0;
}

double round2(double v) { return std::round(v * 100.0) / 100.0; }

nlohmann::json process_stats() {
    nlohmann::json out;
#ifdef _WIN32
    out["pid"] = static_cast<int64_t>(GetCurrentProcessId());
#else
    out["pid"] = static_cast<int64_t>(getpid());
#endif
    int64_t threads = 0, rss = 0;
    std::ifstream f("/proc/self/status");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("Threads:", 0) == 0) {
            try {
                threads = std::stoll(line.substr(8));
            } catch (...) {
            }
        } else if (line.rfind("VmRSS:", 0) == 0) {
            try {
                rss = std::stoll(line.substr(6)) * 1024;
            } catch (...) {
            }
        }
    }
    out["threads"] = threads;
    out["rss_bytes"] = rss;
    return out;
}

}  // namespace

std::string status_class(int status) {
    if (status >= 500) return "5xx";
    if (status >= 400) return "4xx";
    if (status >= 300) return "3xx";
    if (status >= 200) return "2xx";
    return "1xx";
}

std::string normalize_path(const std::string &path) {
    if (path.empty()) return "/";
    std::string clean = path;
    auto q = clean.find('?');
    if (q != std::string::npos) clean = clean.substr(0, q);
    static const std::regex uuid_re(
        R"(/[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}(?=/|$))");
    static const std::regex num_re(R"(/\d+(?=/|$))");
    clean = std::regex_replace(clean, uuid_re, "/{uuid}");
    clean = std::regex_replace(clean, num_re, "/{id}");
    if (clean.size() > 200) clean = clean.substr(0, 200);
    return clean;
}

void observe(const std::string &method, const std::string &path, int status,
             double duration_ms) {
    Registry &r = reg();
    std::lock_guard<std::mutex> lock(r.mu);
    r.in_flight = std::max<int64_t>(0, r.in_flight - 1);
    r.requests_total += 1;
    r.by_status[status_class(status)] += 1;
    std::string m = method;
    for (char &c : m) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    r.by_method[m] += 1;
    r.by_route[normalize_path(path)] += 1;
    if (status >= 500) r.errors_total += 1;
    r.latency_count += 1;
    r.latency_sum_ms += duration_ms;
    if (duration_ms > r.latency_max_ms) r.latency_max_ms = duration_ms;
    for (double bound : kBuckets)
        if (duration_ms <= bound) r.latency_buckets[bound] += 1;
    if (duration_ms > kBuckets.back()) r.latency_overflow += 1;
}

void request_started() {
    Registry &r = reg();
    std::lock_guard<std::mutex> lock(r.mu);
    r.in_flight += 1;
    if (r.in_flight > r.max_in_flight) r.max_in_flight = r.in_flight;
}

nlohmann::json snapshot_json() {
    Registry &r = reg();
    std::lock_guard<std::mutex> lock(r.mu);
    double uptime = std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                                  r.started_mono)
                      .count();
    std::vector<std::pair<std::string, int64_t>> routes(r.by_route.begin(),
                                                        r.by_route.end());
    std::sort(routes.begin(), routes.end(),
              [](const auto &a, const auto &b) { return a.second > b.second; });
    if (routes.size() > 15) routes.resize(15);
    nlohmann::json top = nlohmann::json::array();
    for (const auto &kv : routes) {
        nlohmann::json item;
        item["route"] = kv.first;
        item["count"] = kv.second;
        top.push_back(item);
    }
    nlohmann::json out;
    out["started_at"] = sql::iso_plus00(r.started_wall);
    out["uptime_seconds"] = std::round(uptime * 10.0) / 10.0;
    nlohmann::json req;
    req["total"] = r.requests_total;
    req["errors_5xx"] = r.errors_total;
    req["in_flight"] = r.in_flight;
    req["max_in_flight"] = r.max_in_flight;
    req["by_status"] = r.by_status;
    req["by_method"] = r.by_method;
    req["top_routes"] = top;
    out["requests"] = req;
    nlohmann::json lat;
    lat["count"] = r.latency_count;
    lat["avg"] = r.latency_count ? round2(r.latency_sum_ms / r.latency_count) : 0.0;
    lat["p50"] = quantile_locked(r, 0.50);
    lat["p90"] = quantile_locked(r, 0.90);
    lat["p95"] = quantile_locked(r, 0.95);
    lat["p99"] = quantile_locked(r, 0.99);
    lat["max"] = round2(r.latency_max_ms);
    out["latency_ms"] = lat;
    out["process"] = process_stats();
    return out;
}

std::string prometheus_text() {
    nlohmann::json snap = snapshot_json();
    auto req = snap["requests"];
    auto lat = snap["latency_ms"];
    auto proc = snap["process"];
    std::string out;
    auto line = [&](const std::string &s) { out += s + "\n"; };
    line("# HELP aims_uptime_seconds Seconds since the process started serving.");
    line("# TYPE aims_uptime_seconds gauge");
    line("aims_uptime_seconds " + sql::fmt_double(snap["uptime_seconds"].get<double>()));
    line("# HELP aims_requests_total Total HTTP requests observed.");
    line("# TYPE aims_requests_total counter");
    line("aims_requests_total " + std::to_string(req["total"].get<int64_t>()));
    line("# HELP aims_requests_by_status HTTP requests grouped by status class.");
    line("# TYPE aims_requests_by_status counter");
    for (auto it = req["by_status"].begin(); it != req["by_status"].end(); ++it)
        line("aims_requests_by_status{status=\"" + it.key() + "\"} " +
             std::to_string(it.value().get<int64_t>()));
    line("# HELP aims_requests_by_method HTTP requests grouped by method.");
    line("# TYPE aims_requests_by_method counter");
    for (auto it = req["by_method"].begin(); it != req["by_method"].end(); ++it)
        line("aims_requests_by_method{method=\"" + it.key() + "\"} " +
             std::to_string(it.value().get<int64_t>()));
    line("# HELP aims_http_errors_total Responses with status >= 500.");
    line("# TYPE aims_http_errors_total counter");
    line("aims_http_errors_total " + std::to_string(req["errors_5xx"].get<int64_t>()));
    line("# HELP aims_http_requests_in_flight Requests currently being processed.");
    line("# TYPE aims_http_requests_in_flight gauge");
    line("aims_http_requests_in_flight " + std::to_string(req["in_flight"].get<int64_t>()));
    line("# HELP aims_request_duration_ms Request latency in milliseconds.");
    line("# TYPE aims_request_duration_ms histogram");
    Registry &r = reg();
    std::lock_guard<std::mutex> lock(r.mu);
    for (double bound : kBuckets) {
        std::string label =
            bound == std::floor(bound) ? std::to_string(static_cast<int64_t>(bound))
                                       : sql::fmt_double(bound);
        line("aims_request_duration_ms_bucket{le=\"" + label + "\"} " +
             std::to_string(r.latency_buckets.at(bound)));
    }
    line("aims_request_duration_ms_bucket{le=\"+Inf\"} " +
         std::to_string(lat["count"].get<int64_t>()));
    line("aims_request_duration_ms_sum " +
         sql::fmt_double(std::round(r.latency_sum_ms * 1000.0) / 1000.0));
    line("aims_request_duration_ms_count " + std::to_string(lat["count"].get<int64_t>()));
    line("# HELP aims_process_resident_memory_bytes Resident set size of the API process.");
    line("# TYPE aims_process_resident_memory_bytes gauge");
    line("aims_process_resident_memory_bytes " +
         std::to_string(proc.value("rss_bytes", 0)));
    line("# HELP aims_process_threads Thread count of the API process.");
    line("# TYPE aims_process_threads gauge");
    line("aims_process_threads " + std::to_string(proc.value("threads", 0)));
    return out;
}

}  // namespace aims::metrics
