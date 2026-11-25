// Ingest spool — mirrors app/services/ingest_spool.py.
#include "ingest_spool.h"

#include <cstdlib>
#include <filesystem>
#include <map>
#include <stdexcept>

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include "util_time.h"

namespace aims::spool {

namespace {

constexpr const char *kTableSql =
    "CREATE TABLE IF NOT EXISTS spool_batches ("
    "id INTEGER PRIMARY KEY AUTOINCREMENT,"
    "gateway_code TEXT NOT NULL,"
    "rows_json TEXT NOT NULL,"
    "backfill INTEGER NOT NULL DEFAULT 0,"
    "created_at TEXT NOT NULL,"
    "attempts INTEGER NOT NULL DEFAULT 0,"
    "last_error TEXT)";

// Open (creating) the spool file and ensure the table exists. Throws on failure.
struct SpoolConn {
    sqlite3 *db = nullptr;
    explicit SpoolConn(const std::string &path) {
        std::filesystem::path p(path);
        std::error_code ec;
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
        if (sqlite3_open(path.c_str(), &db) != SQLITE_OK)
            throw std::runtime_error(std::string("cannot open spool db: ") +
                                     (db ? sqlite3_errmsg(db) : "?"));
        char *err = nullptr;
        sqlite3_exec(db, "PRAGMA journal_mode=WAL", nullptr, nullptr, &err);
        if (err) sqlite3_free(err);
        if (sqlite3_exec(db, kTableSql, nullptr, nullptr, &err) != SQLITE_OK) {
            std::string msg = err ? err : "cannot create spool table";
            if (err) sqlite3_free(err);
            sqlite3_close(db);
            throw std::runtime_error(msg);
        }
    }
    ~SpoolConn() {
        if (db) sqlite3_close(db);
    }
    SpoolConn(const SpoolConn &) = delete;
    SpoolConn &operator=(const SpoolConn &) = delete;
};

// Strip a trailing "Z" or "+HH:MM"/"-HH:MM" offset; Python stores aware
// datetimes as isoformat() with "+00:00".
std::string strip_tz(const std::string &s) {
    if (!s.empty() && (s.back() == 'Z' || s.back() == 'z')) return s.substr(0, s.size() - 1);
    if (s.size() > 6) {
        char c = s[s.size() - 6];
        if ((c == '+' || c == '-') && s[s.size() - 3] == ':')
            return s.substr(0, s.size() - 6);
    }
    return s;
}

std::string iso_now() {
    return util::format_iso(util::now_utc()) + "+00:00";
}

}  // namespace

std::string spool_path(const std::string &sqlite_db_path) {
    const char *env = std::getenv("AIMS_INGEST_SPOOL_PATH");
    if (env != nullptr && *env != '\0') return env;
    std::filesystem::path p(sqlite_db_path);
    if (sqlite_db_path.empty() || sqlite_db_path == ":memory:" || !p.has_parent_path())
        return "ingest_spool.db";
    return (p.parent_path() / "ingest_spool.db").string();
}

int spool_rows(const std::string &sqlite_db_path, const std::string &gateway_code,
               const std::vector<SpoolReading> &rows, bool backfill) {
    if (rows.empty()) return 0;
    nlohmann::json payload = nlohmann::json::array();
    for (const auto &r : rows) {
        payload.push_back({{"device_id", r.device_id},
                           {"component_name", r.component_name},
                           {"time", r.time_iso},
                           {"value", r.value},
                           {"quality", r.quality}});
    }
    std::string path = spool_path(sqlite_db_path);
    SpoolConn conn(path);
    const char *sql =
        "INSERT INTO spool_batches (gateway_code, rows_json, backfill, created_at) "
        "VALUES (?, ?, ?, ?)";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(conn.db, sql, -1, &stmt, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(conn.db));
    std::string json_str = payload.dump();
    sqlite3_bind_text(stmt, 1, gateway_code.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, json_str.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, backfill ? 1 : 0);
    std::string now = iso_now();
    sqlite3_bind_text(stmt, 4, now.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE)
        throw std::runtime_error(sqlite3_errmsg(conn.db));
    return static_cast<int>(rows.size());
}

int pending_count(const std::string &sqlite_db_path) {
    std::string path = spool_path(sqlite_db_path);
    if (!std::filesystem::exists(path)) return 0;
    SpoolConn conn(path);
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(conn.db, "SELECT COUNT(*) FROM spool_batches", -1,
                           &stmt, nullptr) != SQLITE_OK)
        return 0;
    int count = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) count = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return count;
}

ReplayResult replay_spool(db::Db &db, const std::string &sqlite_db_path, int limit) {
    ReplayResult result;
    std::string path = spool_path(sqlite_db_path);
    if (!std::filesystem::exists(path)) return result;
    struct Batch {
        int64_t id;
        std::string rows_json;
    };
    std::vector<Batch> batches;
    {
        SpoolConn conn(path);
        sqlite3_stmt *stmt = nullptr;
        sqlite3_prepare_v2(conn.db,
                           "SELECT id, rows_json FROM spool_batches ORDER BY id LIMIT ?",
                           -1, &stmt, nullptr);
        sqlite3_bind_int(stmt, 1, limit);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            Batch b;
            b.id = sqlite3_column_int64(stmt, 0);
            const unsigned char *t = sqlite3_column_text(stmt, 1);
            b.rows_json = t ? reinterpret_cast<const char *>(t) : "";
            batches.push_back(b);
        }
        sqlite3_finalize(stmt);
    }
    if (batches.empty()) return result;

    for (const auto &batch : batches) {
        bool ok = false;
        std::string error;
        try {
            auto raw = nlohmann::json::parse(batch.rows_json);
            std::map<int64_t, std::vector<chain::Reading>> by_device;
            size_t total_rows = 0;
            for (const auto &r : raw) {
                chain::Reading row;
                row.component_name = r.value("component_name", "");
                row.value = r.value("value", 0.0);
                row.quality = r.value("quality", "good");
                std::string t = r.value("time", "");
                auto tp = util::parse_datetime(strip_tz(t));
                row.time = tp ? *tp : util::now_utc();
                int64_t dev = r.value("device_id", 0);
                by_device[dev].push_back(row);
                ++total_rows;
            }
            db::Transaction tx(db);
            for (auto &[dev_id, rows] : by_device) {
                auto device = chain::load_device(db, dev_id);
                if (!device) continue;  // device gone: skip, like Python
                chain::process_readings(db, *device, rows, false);
            }
            if (!tx.commit())
                throw std::runtime_error(db.last_error());
            result.replayed_batches += 1;
            result.replayed_rows += static_cast<int>(total_rows);
            ok = true;
        } catch (const std::exception &e) {
            error = e.what();
        }
        if (ok) {
            SpoolConn conn(path);
            sqlite3_stmt *stmt = nullptr;
            sqlite3_prepare_v2(conn.db, "DELETE FROM spool_batches WHERE id = ?",
                               -1, &stmt, nullptr);
            sqlite3_bind_int64(stmt, 1, batch.id);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        } else {
            result.failed_batches += 1;
            SpoolConn conn(path);
            sqlite3_stmt *stmt = nullptr;
            sqlite3_prepare_v2(conn.db,
                               "UPDATE spool_batches SET attempts = attempts + 1, "
                               "last_error = ? WHERE id = ?",
                               -1, &stmt, nullptr);
            std::string short_err = error.substr(0, 500);
            sqlite3_bind_text(stmt, 1, short_err.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(stmt, 2, batch.id);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    }
    result.remaining = pending_count(sqlite_db_path);
    return result;
}

}  // namespace aims::spool
