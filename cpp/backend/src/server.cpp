// Shared backend startup — see server.h.
#include "server.h"
#include <cstdio>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

#include <drogon/drogon.h>

#include "controllers/controller_common.h"
#include "diagnosis.h"
#include "health.h"
#include "logger.h"
#include "metrics.h"
#include "migrate.h"
#include "seeds.h"

namespace aims::server {
namespace {
// R14 diagnostic (T2): app_init_only (ctest) times out with zero stdout
// and zero stderr (R13's wrapper confirmed the capture itself works —
// it is aims.exe that prints nothing in 100 s). init() is the only place
// that can silently block before write_install_report's first byte, and
// it was silent even on failure paths that do print, because none of the
// four steps below have any print of their own. fprintf+fflush(stderr)
// (unbuffered) survives a SIGKILL/timeout kill the same way the T1
// probes do. What this proves: which of the four steps was the last one
// to *start* and whether it *finished* before the timeout. What it does
// NOT prove: the reason a step blocks (e.g. a file lock inside
// Db::open) — only that it did.
void diag(const char *stage) {
    std::fprintf(stderr, "[init_only] >>> %s\n", stage);
    std::fflush(stderr);
}
}  // namespace


bool init(const std::string &exe_dir, Settings &settings,
          std::unique_ptr<db::Db> &db) {
    diag("init() entered");
    try {
        diag("load_settings() enter");
        settings = aims::load_settings(exe_dir);
        diag("load_settings() ok");
    } catch (const std::exception &e) {
        std::cerr << "configuration error: " << e.what() << std::endl;
        return false;
    }
    diag("Db::open() enter");
    db = aims::db::Db::open(settings.database_url);
    diag(db ? "Db::open() ok" : "Db::open() returned null");
    if (!db) {
        std::cerr << "cannot open database: " << settings.database_url << std::endl;
        return false;
    }
    if (settings.auto_init_db) {
        diag("ensure_schema() enter");
        if (!aims::migrate::ensure_schema(*db)) return false;
        diag("ensure_schema() ok");
        try {
            diag("seeds::init_all() enter");
            aims::seeds::init_all(*db, settings);
            diag("seeds::init_all() ok");
        } catch (const std::exception &e) {
            std::cerr << "seeding failed: " << e.what() << std::endl;
            return false;
        }
    }
    diag("init() leaving (success)");
    return true;
}

int effective_port(const Settings &settings) {
    int port = settings.port;
    const char *port_env = std::getenv("AIMS_CPP_PORT");
    if (port_env != nullptr && *port_env != '\0') port = std::atoi(port_env);
    return port;
}

void register_http(const Settings &settings, db::Db *db) {
    aims::http::app_context().settings = settings;
    aims::http::app_context().db = db;

    // Trained anomaly models live under <models dir>/diagnosis/*.onnx
    // (Python: settings.MODELS_DIR = "cores/models", relative to the cwd).
    // AIMS_MODELS_DIR overrides it; unset means the Python default.
    const char *models_env = std::getenv("AIMS_MODELS_DIR");
    aims::diag::set_anomaly_models_dir(models_env && *models_env ? models_env
                                                                  : "cores/models");

    const int port = effective_port(settings);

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
    // translation units are part of the executable target, so the linker
    // always keeps them.

    // Process metrics (app/core/metrics.py): count every request like the
    // Python MetricsMiddleware does, so /system/metrics has real numbers.
    drogon::app().registerPreHandlingAdvice(
        [](const drogon::HttpRequestPtr &req) {
            aims::metrics::request_started();
            req->attributes()->insert(
                "aims_metrics_start", std::chrono::steady_clock::now());
        });
    drogon::app().registerPostHandlingAdvice(
        [](const drogon::HttpRequestPtr &req, const drogon::HttpResponsePtr &resp) {
            auto start = req->attributes()->get<std::chrono::steady_clock::time_point>(
                "aims_metrics_start");
            double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                          start)
                    .count();
            aims::metrics::observe(req->methodString(), req->path(), resp->statusCode(),
                                   ms);
        });

    aims::log::info("server", "aims-cpp backend listening on " + settings.host + ":" +
                                  std::to_string(port));
    drogon::app().addListener(settings.host, port);
}

void run_http() {
    drogon::app().run();
}

void stop_http() {
    drogon::app().quit();
}

namespace {

// Minimal JSON string escaping (report values are local paths / versions;
// keep the writer dependency-free).
std::string json_escape(const std::string &s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

}  // namespace

bool write_install_report(const Settings &settings, const std::string &path) {
    if (path.empty()) return true;
    const std::string db_path = settings.sqlite_path();
    const std::string first_login = aims::seeds::first_login_path(settings);
    std::error_code ec;
    const bool db_exists = !db_path.empty() && std::filesystem::is_regular_file(db_path, ec);
    const bool first_login_exists =
        !first_login.empty() && std::filesystem::is_regular_file(first_login, ec);
    std::string body = std::string("{\n  \"status\": \"") +
                       (db_exists ? "ok" : "error") + "\",\n" +
                       "  \"version\": \"" + json_escape(aims::kCppVersion) + "\",\n" +
                       "  \"port\": " + std::to_string(effective_port(settings)) + ",\n" +
                       "  \"database\": \"" + json_escape(db_path) + "\",\n" +
                       "  \"database_exists\": " + (db_exists ? "true" : "false") + ",\n" +
                       "  \"first_login_file\": \"" + json_escape(first_login) + "\",\n" +
                       "  \"first_login_exists\": " + (first_login_exists ? "true" : "false") +
                       "\n}\n";
    std::filesystem::path p(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(path, std::ios::trunc | std::ios::binary);
    if (!out) {
        std::cerr << "cannot write install report: " << path << std::endl;
        return false;
    }
    out << body;
    out.close();
    std::cout << body;
    return db_exists;
}

int init_only_main(int argc, char **argv, const std::string &exe_dir) {
    diag("init_only_main() entered");
    std::string report_path;
    bool init_only = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--init-only") {
            init_only = true;
        } else if (a == "--report" && i + 1 < argc) {
            report_path = argv[++i];
        } else if (a.rfind("--report=", 0) == 0) {
            report_path = a.substr(std::string("--report=").size());
        }
    }
    if (!init_only) return -1;
    diag("init_only_main() calling init()");
    Settings settings;
    std::unique_ptr<db::Db> db;
    if (!init(exe_dir, settings, db)) return 1;
    diag("init_only_main() init() returned true; writing report");
    return write_install_report(settings, report_path) ? 0 : 1;
}

}  // namespace aims::server
