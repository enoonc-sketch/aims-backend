// Data quality assessment — mirrors app/services/data_quality.py.
//
// Every reading gets a real quality grade before it is stored:
//   good / uncertain (still alarms, flagged) / bad (never alarms)
//   calibrating / maintenance / comm_lost (never alarms)
// Only *certainly untrustworthy* data is bad (non-finite, future timestamp,
// device-reported bad). Statistical judgements (spike, flatline, out of TAG
// range, stale) are only uncertain, so a real process excursion is never
// swallowed as "bad data".
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "db.h"
#include "util_time.h"

namespace aims::dq {

inline const char *GOOD = "good";
inline const char *UNCERTAIN = "uncertain";
inline const char *BAD = "bad";
inline const char *CALIBRATING = "calibrating";
inline const char *MAINTENANCE = "maintenance";
inline const char *COMM_LOST = "comm_lost";

// Qualities that never take part in threshold alarming or AI evidence.
bool excluded_from_alarms(const std::string &quality);

// Worse of two qualities (bad worst, then comm_lost, calibrating/maintenance,
// uncertain, good).
std::string worse(const std::string &a, const std::string &b);

// Human-readable reason list, joined with "、" (REASON_TEXT order preserved).
std::string describe(const std::vector<std::string> &reasons);

// Whole-device quality override from Device.status ("calibrating" /
// "maintenance"); comm_lost is never derived here (offline is the default).
std::optional<std::string> device_quality_override(const std::string &device_status);

struct Assessment {
    std::string quality = GOOD;
    std::vector<std::string> reasons;
    std::optional<int64_t> window_id;  // maintenance window hit, if any
};

// Stateful per-(device, component) assessor; feed readings in time order.
class ComponentAssessor {
public:
    ComponentAssessor(std::optional<double> low, std::optional<double> high,
                      std::vector<double> tail, bool realtime, util::TimePoint now);
    Assessment assess(double value, std::optional<util::TimePoint> ts,
                      const std::string &client_quality);

private:
    std::optional<double> low_, high_;
    bool realtime_;
    util::TimePoint now_;
    std::vector<double> recent_;  // last TAIL_KEEP usable values
};

// One reading to grade (quality is the client-reported quality on entry and
// the assessed quality on exit).
struct RowInput {
    util::TimePoint time{};
    std::string component_name;
    double value = 0;
    std::string quality = GOOD;  // in: client-reported; out: assessed
    std::optional<int64_t> import_id;
};

struct QualityReport {
    std::map<std::string, int> counts;              // quality -> n (summary fills all six)
    std::map<size_t, Assessment> by_row;            // row index -> assessment
    std::map<std::string, int> trailing_bad;        // component -> trailing bad run
    std::map<std::string, bool> all_bad;            // component -> batch all bad
    std::map<std::string, std::vector<std::string>> reasons;  // component -> reason keys in order
    std::map<std::string, int> summary() const;    // all six keys, zero-filled
};

// Grade rows in place (must run BEFORE they are written: the baseline tail
// is read from the DB). device_status is Device.status (for the override).
QualityReport assess_rows(db::Db &db, int64_t device_id, const std::string &device_status,
                          std::vector<RowInput> &rows, bool realtime);

// Consecutive bad rows before `before` for one component (cap 10).
int prior_bad_run(db::Db &db, int64_t device_id, const std::string &component,
                  std::optional<util::TimePoint> before, int cap = 10);

// Batch pre-validation intercept statistics (P0 unified batch entry).
struct BatchQualityStats {
    int received = 0;
    int accepted = 0;
    int abnormal = 0;  // accepted rows later graded worse than good
    int blocked = 0;
    int duplicates = 0;
    std::map<std::string, int> block_reasons;
};

struct BatchValidationResult {
    BatchQualityStats stats;
    std::vector<RowInput> accepted_rows;
};

// Unified batch pre-intercept: rejects empty component names, non-finite
// values and future timestamps, dedups within the batch and against the DB
// (single batched lookup, chunked by 400). Returns accepted rows + stats;
// must run BEFORE assess_rows / bulk upsert.
BatchValidationResult validate_batch_readings(db::Db &db, int64_t device_id,
                                              const std::vector<RowInput> &rows);

// Acquisition-event rule check (POST /industrial/acquisition-events helper).
// Returns issue dicts; empty = clean.
std::vector<std::map<std::string, std::string>> validate_measurement(
    const std::optional<double> &value, const std::string &quality,
    const std::optional<double> &low, const std::optional<double> &high,
    std::optional<util::TimePoint> source_timestamp,
    std::optional<util::TimePoint> received_at);

}  // namespace aims::dq
