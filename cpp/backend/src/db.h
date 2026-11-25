// Database layer — one interface, two backends.
//
// SQLite (sqlite3 C API) is the standalone/EXE backend and the one exercised
// by the comparison tests. PostgreSQL (libpqxx) compiles and connects through
// the same interface; the sandbox has no PG server, so PG is only verified to
// fail cleanly on connect (see tests/test_db.cpp).
//
// Values flow as strings: integers are decimal text, datetimes are the
// "YYYY-MM-DD HH:MM:SS[.ffffff]" strings Python stores (see util_time).
// NULL is std::nullopt. Parameters use '?' placeholders on both backends
// (the PG backend rewrites them to $1..$n).
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace aims::db {

using Cell = std::optional<std::string>;
using Row = std::vector<Cell>;
using Params = std::vector<std::optional<std::string>>;

class Db {
public:
    virtual ~Db() = default;
    static std::unique_ptr<Db> open(const std::string &database_url);

    virtual bool is_sqlite() const = 0;
    // SQLite file path ("" for :memory: / Postgres).
    virtual std::string sqlite_path() const { return ""; }

    // Execute SQL (may contain several statements for SQLite DDL). Returns
    // false + sets last_error() on failure.
    virtual bool exec(const std::string &sql) = 0;
    // Execute one statement with '?' parameters.
    virtual bool exec_params(const std::string &sql, const Params &params) = 0;
    // Query with '?' parameters. Empty vector on error (check last_error()).
    virtual std::vector<Row> query(const std::string &sql, const Params &params = {}) = 0;
    virtual int64_t last_insert_rowid() = 0;
    // Rows affected by the most recent exec_params (for conditional UPDATEs).
    virtual int64_t changes() = 0;
    virtual bool begin() = 0;
    virtual bool commit() = 0;
    virtual bool rollback() = 0;
    virtual std::string last_error() const = 0;

    // Convenience: first row / first cell.
    std::optional<Row> query_one(const std::string &sql, const Params &params = {});
    std::optional<std::string> query_scalar(const std::string &sql, const Params &params = {});
};

// RAII transaction: commits on explicit commit(), rolls back on destruction.
class Transaction {
public:
    explicit Transaction(Db &db) : db_(db), active_(db.begin()) {}
    ~Transaction() {
        if (active_) db_.rollback();
    }
    bool active() const { return active_; }
    bool commit() {
        if (!active_) return false;
        active_ = false;
        return db_.commit();
    }

private:
    Db &db_;
    bool active_;
};

}  // namespace aims::db
