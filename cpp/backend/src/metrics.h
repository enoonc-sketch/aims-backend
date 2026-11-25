// Process metrics — mirrors app/core/metrics.py (MetricsRegistry).
//
// In-process counters + latency histogram, reset on restart. The Drogon
// advices in main.cpp feed observe(); /system/metrics reads the snapshot.
#pragma once

#include <string>

#include <nlohmann/json.hpp>

namespace aims::metrics {

// "5xx"/"4xx"/... status class, like Python _status_class.
std::string status_class(int status);
// Normalize a path for labels: numeric segments -> {id}, UUIDs -> {uuid}.
std::string normalize_path(const std::string &path);

// Record one finished request.
void observe(const std::string &method, const std::string &path, int status,
             double duration_ms);
// Record a request start (in-flight counting).
void request_started();

// REGISTRY.snapshot() shape (without the database key — the controller adds
// it, since only it knows the dialect/pool).
nlohmann::json snapshot_json();
// REGISTRY.prometheus() text.
std::string prometheus_text();

}  // namespace aims::metrics
