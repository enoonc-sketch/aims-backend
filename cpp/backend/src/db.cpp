// Database layer — thread-safe SQLite (WAL + busy_timeout + online backup) and PostgreSQL.
#include "db.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>

#include <sqlite3.h>

#include <pqxx/pqxx>

namespace aims::db {
namespace {

bool diag_enabled() {
    const char *v = std::getenv("AIMS_DIAG");
    return v != nullptr && std::string(v) == "1";
}

void diag(const char *stage) {
    if (!diag_enabled()) return;
    std::fprintf(stderr, "[db.cpp Db::open] >>> %s\n", stage);
    std::fflush(stderr);
}

// ---------------------------------------------------------------- SQLite ---
class SqliteDb : public Db {
public:
    explicit SqliteDb(sqlite3 *handle, std::string path)
        : handle_(handle), path_(std::move(path)) {}
    ~SqliteDb() override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (handle_) {
            if (!path_.empty() && path_ != ":memory:") {
                // Flush WAL cleanly on shutdown so no stale -wal file lingers.
                sqlite3_wal_checkpoint_v2(handle_, nullptr, SQLITE_CHECKPOINT_TRUNCATE,
                                          nullptr, nullptr);
            }
            sqlite3_close(handle_);
            handle_ = nullptr;
        }
    }

    bool is_sqlite() const override { return true; }
    std::string sqlite_path() const override { return path_; }

    bool exec(const std::string &sql) override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        char *err = nullptr;
        int rc = sqlite3_exec(handle_, sql.c_str(), nullptr, nullptr, &err);
        if (rc != SQLITE_OK) {
            last_error_ = err ? err : sqlite3_errmsg(handle_);
            if (err) sqlite3_free(err);
            return false;
        }
        return true;
    }

    bool exec_params(const std::string &sql, const Params &params) override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(handle_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
            last_error_ = sqlite3_errmsg(handle_);
            return false;
        }
        bind_all(stmt, params);
        int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        if (rc != SQLITE_DONE && rc != SQLITE_ROW) {
            last_error_ = sqlite3_errmsg(handle_);
            return false;
        }
        return true;
    }

    std::vector<Row> query(const std::string &sql, const Params &params = {}) override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        std::vector<Row> out;
        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(handle_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
            last_error_ = sqlite3_errmsg(handle_);
            return out;
        }
        bind_all(stmt, params);
        int ncol = sqlite3_column_count(stmt);
        while (true) {
            int rc = sqlite3_step(stmt);
            if (rc == SQLITE_ROW) {
                Row row;
                row.reserve(static_cast<size_t>(ncol));
                for (int i = 0; i < ncol; ++i) {
                    if (sqlite3_column_type(stmt, i) == SQLITE_NULL) {
                        row.push_back(std::nullopt);
                    } else {
                        const unsigned char *t = sqlite3_column_text(stmt, i);
                        row.push_back(t ? std::string(reinterpret_cast<const char *>(t)) : "");
                    }
                }
                out.push_back(std::move(row));
            } else if (rc == SQLITE_DONE) {
                break;
            } else {
                last_error_ = sqlite3_errmsg(handle_);
                break;
            }
        }
        sqlite3_finalize(stmt);
        return out;
    }

    int64_t last_insert_rowid() override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        return sqlite3_last_insert_rowid(handle_);
    }
    int64_t changes() override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        return sqlite3_changes(handle_);
    }
    bool begin() override { return exec("BEGIN IMMEDIATE"); }
    bool commit() override { return exec("COMMIT"); }
    bool rollback() override { return exec("ROLLBACK"); }
    std::string last_error() const override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        return last_error_;
    }

    bool backup_to(const std::string &dest_path) override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (!handle_ || dest_path.empty()) return false;
        std::error_code ec;
        auto parent = std::filesystem::path(dest_path).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, ec);

        sqlite3 *dest = nullptr;
        if (sqlite3_open(dest_path.c_str(), &dest) != SQLITE_OK) {
            last_error_ = dest ? sqlite3_errmsg(dest) : "cannot open backup destination";
            if (dest) sqlite3_close(dest);
            return false;
        }
        sqlite3_backup *bk = sqlite3_backup_init(dest, "main", handle_, "main");
        if (!bk) {
            last_error_ = sqlite3_errmsg(dest);
            sqlite3_close(dest);
            return false;
        }
        int rc = sqlite3_backup_step(bk, -1);
        int fin_rc = sqlite3_backup_finish(bk);
        if (rc != SQLITE_DONE || fin_rc != SQLITE_OK) {
            last_error_ = sqlite3_errmsg(dest);
            sqlite3_close(dest);
            return false;
        }
        sqlite3_close(dest);
        return true;
    }

private:
    void bind_all(sqlite3_stmt *stmt, const Params &params) {
        for (size_t i = 0; i < params.size(); ++i) {
            int idx = static_cast<int>(i) + 1;
            if (!params[i].has_value()) {
                sqlite3_bind_null(stmt, idx);
            } else {
                sqlite3_bind_text(stmt, idx, params[i]->data(),
                                  static_cast<int>(params[i]->size()), SQLITE_TRANSIENT);
            }
        }
    }

    mutable std::recursive_mutex mu_;
    sqlite3 *handle_;
    std::string path_;
    std::string last_error_;
};

// -------------------------------------------------------------- Postgres ---
class PgDb : public Db {
public:
    explicit PgDb(pqxx::connection conn) : conn_(std::move(conn)) {}

    bool is_sqlite() const override { return false; }

    bool exec(const std::string &sql) override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        try {
            with_tx([&](pqxx::work &tx) {
                pqxx::result r = tx.exec(sql);
                last_changes_ = r.affected_rows();
            });
            return true;
        } catch (const std::exception &e) {
            last_error_ = e.what();
            return false;
        }
    }

    bool exec_params(const std::string &sql, const Params &params) override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        try {
            with_tx([&](pqxx::work &tx) {
                pqxx::result r = tx.exec(rewrite(sql), to_pqxx(params));
                last_changes_ = r.affected_rows();
            });
            return true;
        } catch (const std::exception &e) {
            last_error_ = e.what();
            return false;
        }
    }

    std::vector<Row> query(const std::string &sql, const Params &params = {}) override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        std::vector<Row> out;
        try {
            with_tx([&](pqxx::work &tx) {
                pqxx::result r = tx.exec(rewrite(sql), to_pqxx(params));
                for (const auto &row : r) {
                    Row out_row;
                    for (const auto &field : row) {
                        if (field.is_null()) {
                            out_row.push_back(std::nullopt);
                        } else {
                            out_row.push_back(field.as<std::string>());
                        }
                    }
                    out.push_back(std::move(out_row));
                }
            });
        } catch (const std::exception &e) {
            last_error_ = e.what();
        }
        return out;
    }

    int64_t last_insert_rowid() override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        auto rows = query("SELECT lastval()");
        if (rows.empty() || rows[0].empty() || !rows[0][0]) return 0;
        try {
            return std::stoll(*rows[0][0]);
        } catch (...) {
            return 0;
        }
    }
    int64_t changes() override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        return last_changes_;
    }
    bool begin() override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (tx_) return false;
        try {
            tx_ = std::make_unique<pqxx::work>(conn_);
            return true;
        } catch (const std::exception &e) {
            last_error_ = e.what();
            return false;
        }
    }
    bool commit() override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (!tx_) return false;
        try {
            tx_->commit();
        } catch (const std::exception &e) {
            last_error_ = e.what();
            tx_.reset();
            return false;
        }
        tx_.reset();
        return true;
    }
    bool rollback() override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (!tx_) return false;
        tx_->abort();
        tx_.reset();
        return true;
    }
    std::string last_error() const override {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        return last_error_;
    }

private:
    template <typename F>
    void with_tx(F &&f) {
        if (tx_) {
            f(*tx_);
            return;
        }
        pqxx::work local(conn_);
        f(local);
        local.commit();
    }

    static std::string rewrite(const std::string &sql) {
        std::string out;
        int n = 0;
        for (char c : sql) {
            if (c == '?') {
                out += "$" + std::to_string(++n);
            } else {
                out += c;
            }
        }
        return out;
    }
    static pqxx::params to_pqxx(const Params &params) {
        pqxx::params out;
        for (const auto &p : params) out.append(p.value_or(""));
        return out;
    }

    mutable std::recursive_mutex mu_;
    pqxx::connection conn_;
    std::unique_ptr<pqxx::work> tx_;
    std::string last_error_;
    int64_t last_changes_ = 0;
};

std::string sqlite_path_from_url(const std::string &url) {
    if (url.rfind("sqlite:///", 0) != 0) return "";
    return url.substr(10);
}

}  // namespace

std::optional<Row> Db::query_one(const std::string &sql, const Params &params) {
    auto rows = query(sql, params);
    if (rows.empty()) return std::nullopt;
    return rows[0];
}

std::optional<std::string> Db::query_scalar(const std::string &sql, const Params &params) {
    auto row = query_one(sql, params);
    if (!row || row->empty() || !(*row)[0]) return std::nullopt;
    return (*row)[0];
}

std::unique_ptr<Db> Db::open(const std::string &database_url) {
    diag("entered");
    if (database_url.rfind("sqlite", 0) == 0) {
        std::string path = sqlite_path_from_url(database_url);
        if (path.empty() && database_url == "sqlite://") path = ":memory:";
        if (path.empty() && database_url.rfind("sqlite:///:memory:", 0) == 0) path = ":memory:";
        const bool is_file = !path.empty() && path != ":memory:";
        if (is_file) {
            std::error_code ec;
            auto parent = std::filesystem::path(path).parent_path();
            diag("create_directories() enter");
            if (!parent.empty()) std::filesystem::create_directories(parent, ec);
            diag("create_directories() ok");
        }
        sqlite3 *handle = nullptr;
        diag("sqlite3_open() enter");
        int rc = sqlite3_open(path.empty() ? ":memory:" : path.c_str(), &handle);
        diag(rc == SQLITE_OK ? "sqlite3_open() ok" : "sqlite3_open() failed");
        if (rc != SQLITE_OK) {
            if (handle) sqlite3_close(handle);
            return nullptr;
        }
        // Industrial durability & concurrency PRAGMAs:
        // - busy_timeout=5000 prevents SQLITE_BUSY under concurrent UI + Modbus ingest
        // - foreign_keys=ON enforces relational integrity
        // - WAL + synchronous=NORMAL gives crash safety with high write throughput
        sqlite3_busy_timeout(handle, 5000);
        sqlite3_exec(handle, "PRAGMA foreign_keys=ON;", nullptr, nullptr, nullptr);
        sqlite3_exec(handle, "PRAGMA temp_store=MEMORY;", nullptr, nullptr, nullptr);
        sqlite3_exec(handle, "PRAGMA cache_size=-16000;", nullptr, nullptr, nullptr);
        if (is_file) {
            sqlite3_exec(handle, "PRAGMA journal_mode=WAL;", nullptr, nullptr, nullptr);
            sqlite3_exec(handle, "PRAGMA synchronous=NORMAL;", nullptr, nullptr, nullptr);
            // Quick integrity check on startup; log if corruption is detected.
            sqlite3_stmt *chk = nullptr;
            if (sqlite3_prepare_v2(handle, "PRAGMA quick_check(1);", -1, &chk, nullptr) == SQLITE_OK) {
                if (sqlite3_step(chk) == SQLITE_ROW) {
                    const unsigned char *res = sqlite3_column_text(chk, 0);
                    if (res && std::string(reinterpret_cast<const char *>(res)) != "ok") {
                        std::fprintf(stderr,
                                     "[db.cpp] WARNING: SQLite quick_check reported: %s\n",
                                     reinterpret_cast<const char *>(res));
                        std::fflush(stderr);
                    }
                }
                sqlite3_finalize(chk);
            }
        }
        diag("leaving (sqlite path, success)");
        return std::make_unique<SqliteDb>(handle, path);
    }
    if (database_url.rfind("postgres", 0) == 0) {
        try {
            pqxx::connection conn(database_url);
            if (!conn.is_open()) return nullptr;
            return std::make_unique<PgDb>(std::move(conn));
        } catch (...) {
            return nullptr;
        }
    }
    return nullptr;
}

}  // namespace aims::db
