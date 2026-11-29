// Database seeding — mirrors app/db/init_db.py (_seed_roles,
// _seed_permissions, _bootstrap_admin, _disable_legacy_demo_accounts) and
// app/services/test_admin.py (ensure_test_admin).
#pragma once

#include <string>

#include "config.h"
#include "db.h"

namespace aims::seeds {

// Idempotent: roles, permissions (26 ops + 13 page.*), role mappings, admin
// gets every permission.
void seed_roles_permissions(db::Db &db);

// Disable accounts still using well-known demo passwords (except the allowed
// dev admin). Returns the number disabled.
int disable_legacy_demo_accounts(db::Db &db, const Settings &settings);

// Create the first administrator when the users table is empty. Returns the
// generated one-time password ("" when no account was created). Throws
// std::runtime_error when an injected BOOTSTRAP_ADMIN_PASSWORD is too weak.
std::string bootstrap_admin(db::Db &db, const Settings &settings);

// Ensure admin/admin superuser when TEST_ADMIN_DEFAULT is active (loopback,
// non-production only). No-op otherwise.
void ensure_test_admin(db::Db &db, const Settings &settings);

// Full startup seeding: roles/permissions, legacy cleanup, bootstrap, test admin.
void init_all(db::Db &db, const Settings &settings);

// Where first-login.txt is written for these settings (see write_first_login
// in seeds.cpp): <db dir>/Config, except when the database lives in a
// `Database` subdir (installed layout) — then <data root>/Config, matching
// the Python installer's Config/first-login.txt. "" when the database is not
// a local SQLite file.
std::string first_login_path(const Settings &settings);

// Securely erase first-login.txt (zero-overwrite then delete) after the
// first password change succeeds. No-op when the file does not exist.
void remove_first_login_credentials(const Settings &settings);

}  // namespace aims::seeds
