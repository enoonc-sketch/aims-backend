// AIMS C++ backend — Stage 1 (core: auth, devices, measurements, alarms).
//
// Startup: load aims.env + environment (config), open the database, run
// migrations, seed roles/permissions/bootstrap admin, then serve Drogon on
// HOST:PORT (AIMS_CPP_PORT overrides the port, so the C++ server never has to
// collide with a Python backend on 8000 during comparison runs).
//   GET  /health            -> {"status":"ok","version":"0.1.0-stage1"}
//   /api/v1/auth/*          -> AuthController
//   /api/v1/devices/*       -> DevicesController
//   /api/v1/measurements/*  -> MeasurementsController
//   /api/v1/alarms/*        -> AlarmsController
#include <cstdlib>
#include <filesystem>
#include <iostream>

#include <drogon/drogon.h>

#include "config.h"
#include "controllers/alarms_controller.h"
#include "controllers/auth_controller.h"
#include "controllers/controller_common.h"
#include "controllers/devices_controller.h"
#include "controllers/measurements_controller.h"
#include "db.h"
#include "health.h"
#include "logger.h"
#include "migrate.h"
#include "seeds.h"

int main(int argc, char **argv) {
    std::string exe_dir;
    if (argc > 0) {
        std::error_code ec;
        std::filesystem::path p(argv[0]);
        if (p.has_parent_path()) exe_dir = p.parent_path().string();
    }

    aims::Settings settings;
    try {
        settings = aims::load_settings(exe_dir);
    } catch (const std::exception &e) {
        std::cerr << "configuration error: " << e.what() << std::endl;
        return 1;
    }

    auto db = aims::db::Db::open(settings.database_url);
    if (!db) {
        std::cerr << "cannot open database: " << settings.database_url << std::endl;
        return 1;
    }
    if (settings.auto_init_db) {
        if (!aims::migrate::ensure_schema(*db)) return 1;
        try {
            aims::seeds::init_all(*db, settings);
        } catch (const std::exception &e) {
            std::cerr << "seeding failed: " << e.what() << std::endl;
            return 1;
        }
    }

    aims::http::app_context().settings = settings;
    aims::http::app_context().db = db.get();

    int port = settings.port;
    const char *port_env = std::getenv("AIMS_CPP_PORT");
    if (port_env != nullptr && *port_env != '\0') port = std::atoi(port_env);

    drogon::app().registerHandler(
        "/health",
        [](const drogon::HttpRequestPtr &,
           std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
            auto resp = drogon::HttpResponse::newHttpResponse();
            resp->setContentTypeCode(drogon::CT_APPLICATION_JSON);
            resp->setBody(aims::healthStatusJson());
            callback(resp);
        },
        {drogon::Get});

    // Controllers self-register on construction (Drogon DrObject); their
    // translation units are part of this executable target, so the linker
    // always keeps them.

    aims::log::info("main", "aims-cpp backend (stage 1) listening on " + settings.host +
                                ":" + std::to_string(port));
    drogon::app().addListener(settings.host, port).run();
    return 0;
}
