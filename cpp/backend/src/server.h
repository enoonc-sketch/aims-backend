// Shared backend startup — Stage 6 (single-process merge).
//
// The Drogon HTTP setup used to live only in backend/src/main.cpp (the
// standalone `aims_backend` process). Stage 6 runs the same HTTP service
// inside the Qt application process (plan §3.2: Qt app -> init DB -> start
// HTTP in an in-process thread -> open the login window), so the startup
// sequence is factored out here and shared by both binaries:
//
//   * server::init()        — load aims.env, open the DB, run migrations,
//                             seed roles/permissions/bootstrap admin.
//   * server::register_http() — app context, /health, metrics advices,
//                             addListener(HOST:PORT). Does NOT block.
//   * server::run_http()    — drogon::app().run(), blocking; call it on a
//                             worker thread in the single-process app.
//   * server::stop_http()   — drogon::app().quit(), thread-safe; call it
//                             from the UI thread before joining the worker.
//
// `aims_backend` keeps its old behaviour (init -> register -> run on the
// main thread); `aims` (the single-process app) runs run_http() on a
// std::thread and quits it when the Qt event loop exits. No controller,
// route, or DB code changed for this refactor.
#pragma once

#include <memory>
#include <string>

#include "config.h"
#include "db.h"

namespace aims::server {

// Load settings (from `exe_dir`), open the database, run migrations and
// seed. Prints the failure to stderr and returns false on any hard error.
bool init(const std::string &exe_dir, Settings &settings,
          std::unique_ptr<db::Db> &db);

// Register /health, the metrics advices and the HTTP listener. Must be
// called after init(), before run_http(). Does not start serving yet.
void register_http(const Settings &settings, db::Db *db);

// Blocking: serve HTTP until stop_http() is called.
void run_http();

// Thread-safe: stop the event loop started by run_http().
void stop_http();

// Effective listen port: AIMS_CPP_PORT wins over settings.port (same rule
// the old backend main() used, so comparison harnesses keep working).
int effective_port(const Settings &settings);

// `--init-only` CLI mode (installer provision step): init the database and
// write a JSON install report ({"status":"ok",...}) to `report_path`
// ("" = no file, stdout only), then exit. Returns the process exit code.
// Call it from main() before creating any GUI object; returns -1 when
// `--init-only` was NOT requested, meaning "continue normal startup".
int init_only_main(int argc, char **argv, const std::string &exe_dir);

// Write the install report JSON for an already-initialised database.
// Returns false when the report file cannot be written.
bool write_install_report(const Settings &settings, const std::string &path);

}  // namespace aims::server
