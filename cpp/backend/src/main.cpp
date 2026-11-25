// AIMS C++ backend — Stage 6 (thin wrapper over server::init/register/run;
// the startup sequence itself lives in backend/src/server.{h,cpp} so the
// single-process Qt app (`aims`) can share it verbatim — plan §3.2).
//
//   GET  /health            -> {"status":"ok","version":"0.1.0-stage6"}
//   /api/v1/*               -> controllers (self-registering, unchanged)
//   --init-only [--report <path>] -> init DB, write install report, exit
//     (installer provision step; also supported by the `aims` binary).
#include <filesystem>
#include <iostream>

#include "server.h"

int main(int argc, char **argv) {
    std::string exe_dir;
    if (argc > 0) {
        std::error_code ec;
        std::filesystem::path p(argv[0]);
        if (p.has_parent_path()) exe_dir = p.parent_path().string();
    }

    // Installer provision mode: no HTTP, no GUI — init the DB and exit.
    const int init_rc = aims::server::init_only_main(argc, argv, exe_dir);
    if (init_rc >= 0) return init_rc;

    aims::Settings settings;
    std::unique_ptr<aims::db::Db> db;
    if (!aims::server::init(exe_dir, settings, db)) return 1;

    aims::server::register_http(settings, db.get());
    // Controllers self-register on construction (Drogon DrObject); their
    // translation units are part of this executable target, so the linker
    // always keeps them.
    aims::server::run_http();
    return 0;
}
