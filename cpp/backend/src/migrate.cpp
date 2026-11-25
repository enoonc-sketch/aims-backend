// Migration runner — see migrate.h.
#include "migrate.h"

#include "logger.h"
#include "schema_sql.h"

namespace aims::migrate {
namespace {

bool table_exists(db::Db &db, const std::string &name) {
    auto row = db.query_one(
        "SELECT name FROM sqlite_master WHERE type='table' AND name=?", {name});
    if (row.has_value()) return true;
    // Postgres fallback.
    row = db.query_one(
        "SELECT tablename FROM pg_tables WHERE tablename=?", {name});
    return row.has_value();
}

void sqlite_extras(db::Db &db) {
    // FTS5 knowledge index (init_db._ensure_sqlite_knowledge_fts), best-effort.
    static const char *kFts[] = {
        "CREATE VIRTUAL TABLE IF NOT EXISTS knowledge_chunks_fts USING fts5("
        "content, content='knowledge_chunks', content_rowid='id', tokenize='trigram')",
        "CREATE TRIGGER IF NOT EXISTS knowledge_chunks_ai AFTER INSERT ON knowledge_chunks BEGIN "
        "INSERT INTO knowledge_chunks_fts(rowid, content) VALUES (new.id, new.content); END",
        "CREATE TRIGGER IF NOT EXISTS knowledge_chunks_ad AFTER DELETE ON knowledge_chunks BEGIN "
        "INSERT INTO knowledge_chunks_fts(knowledge_chunks_fts, rowid, content) VALUES ('delete', old.id, old.content); END",
        "CREATE TRIGGER IF NOT EXISTS knowledge_chunks_au AFTER UPDATE ON knowledge_chunks BEGIN "
        "INSERT INTO knowledge_chunks_fts(knowledge_chunks_fts, rowid, content) VALUES ('delete', old.id, old.content); "
        "INSERT INTO knowledge_chunks_fts(rowid, content) VALUES (new.id, new.content); END",
        "INSERT INTO knowledge_chunks_fts(rowid, content) "
        "SELECT id, content FROM knowledge_chunks "
        "WHERE id NOT IN (SELECT rowid FROM knowledge_chunks_fts)",
    };
    for (const char *sql : kFts) {
        if (!db.exec(sql)) {
            log::warn("migrate", std::string("FTS5 setup skipped: ") + db.last_error());
            break;
        }
    }
    // measurement_imports columns for pre-existing databases.
    auto cols = db.query("PRAGMA table_info(measurement_imports)");
    bool have = !cols.empty();
    bool has_source = false, has_ext = false;
    for (const auto &r : cols) {
        if (r.size() > 1 && r[1] == "source") has_source = true;
        if (r.size() > 1 && r[1] == "external_database_id") has_ext = true;
    }
    if (have && !has_source) {
        db.exec("ALTER TABLE measurement_imports ADD COLUMN source VARCHAR(20) NOT NULL DEFAULT 'local'");
    }
    if (have && !has_ext) {
        db.exec("ALTER TABLE measurement_imports ADD COLUMN external_database_id INTEGER");
    }
    db.exec("CREATE INDEX IF NOT EXISTS idx_audit_created ON audit_logs (created_at)");
    db.exec("CREATE INDEX IF NOT EXISTS idx_audit_user_action ON audit_logs (user_id, action)");
}

}  // namespace

std::string current_version(db::Db &db) {
    if (!table_exists(db, "alembic_version")) return "";
    auto v = db.query_scalar("SELECT version_num FROM alembic_version LIMIT 1");
    return v.value_or("");
}

bool ensure_schema(db::Db &db) {
    std::string version = current_version(db);
    if (!version.empty()) {
        log::info("migrate", "schema at alembic version " + version);
        if (db.is_sqlite()) sqlite_extras(db);
        return true;
    }
    if (!db.is_sqlite()) {
        log::error("migrate", "PostgreSQL schema is owned by Python/Alembic; "
                               "refusing to create tables from the SQLite snapshot. "
                               "Run the Python backend once against this database first.");
        return false;
    }
    log::info("migrate", "fresh database: applying DDL snapshot (62 tables)");
    db::Transaction tx(db);
    if (!tx.active()) {
        log::error("migrate", "cannot begin transaction: " + db.last_error());
        return false;
    }
    if (!db.exec(kAimsSchemaSql)) {
        log::error("migrate", "DDL snapshot failed: " + db.last_error());
        return false;
    }
    if (!db.exec_params("INSERT INTO alembic_version (version_num) VALUES (?)",
                        {"017_task_executions"})) {
        log::error("migrate", "cannot stamp alembic version: " + db.last_error());
        return false;
    }
    if (!tx.commit()) {
        log::error("migrate", "cannot commit DDL: " + db.last_error());
        return false;
    }
    sqlite_extras(db);
    log::info("migrate", "schema created at 017_task_executions");
    return true;
}

}  // namespace aims::migrate
