// Migration runner — mirrors the Python startup path for a fresh database.
//
// SQLite: when `alembic_version` has no row, apply the DDL snapshot
// (cpp/backend/schema/aims_schema_sqlite.sql, exported from SQLAlchemy
// metadata — 62 tables + alembic_version) in one transaction and stamp the
// Alembic head revision '017_task_executions'. Existing databases are left
// alone (stage 1 adds no 018+ migration). SQLite extras from init_db.py
// (FTS5 knowledge index, measurement_imports columns, audit indexes) are
// applied best-effort.
// PostgreSQL: the schema is owned by Python/Alembic (zero-copy migration,
// plan §6.1); the runner only verifies the version row exists and refuses to
// guess DDL on PG.
#pragma once

#include <string>

#include "db.h"

namespace aims::migrate {

// Run pending migrations. Returns false on hard failure.
bool ensure_schema(db::Db &db);

// Current Alembic version ("017_task_executions" or "" when unversioned).
std::string current_version(db::Db &db);

}  // namespace aims::migrate
