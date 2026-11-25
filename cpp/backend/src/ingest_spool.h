// Ingest spool — mirrors app/services/ingest_spool.py.
//
// When the main DB write fails, mapped readings are buffered in a separate
// local SQLite file (ingest_spool.db, WAL mode) next to the main database
// (or AIMS_INGEST_SPOOL_PATH). replay_spool() replays batches through
// data_chain.process_readings (idempotent upsert, realtime=false), deletes
// successful batches, and keeps failures with attempts/last_error.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "data_chain.h"
#include "db.h"

namespace aims::spool {

// Spool row (one buffered reading, as stored in rows_json).
struct SpoolReading {
    int64_t device_id = 0;
    std::string component_name;
    std::string time_iso;  // ISO-8601 (as stored)
    double value = 0;
    std::string quality = "good";
};

struct ReplayResult {
    int replayed_batches = 0;
    int replayed_rows = 0;
    int failed_batches = 0;
    int remaining = 0;
};

// Spool file path: AIMS_INGEST_SPOOL_PATH wins, else <db dir>/ingest_spool.db.
std::string spool_path(const std::string &sqlite_db_path);

// Append a batch. Returns the number of rows buffered (0 when rows empty).
// Throws std::runtime_error when the spool itself fails (the caller must
// keep surfacing the original DB error, not pretend the rows were accepted).
int spool_rows(const std::string &sqlite_db_path, const std::string &gateway_code,
               const std::vector<SpoolReading> &rows, bool backfill = false);

// Number of buffered batches (0 when the spool file does not exist).
int pending_count(const std::string &sqlite_db_path);

// Replay up to `limit` batches (default 50) through the data chain.
// Devices that no longer exist are skipped (batch still counts as replayed,
// like Python which `continue`s the device loop and then deletes the batch).
ReplayResult replay_spool(db::Db &db, const std::string &sqlite_db_path,
                          int limit = 50);

}  // namespace aims::spool
