// AIMS C++ backend — Stage 0 skeleton.
// Drogon HTTP service with a single endpoint:
//   GET /health  ->  {"status":"ok","version":"0.1.0-stage0"}
// Port: $AIMS_CPP_PORT (default 18080; deliberately NOT 8000 so the
// skeleton never collides with a running Python版 on its default port).
// Auth / DB / business routes are Stages 1+ and do not exist yet.
#include <cstdlib>
#include <iostream>

#include <drogon/drogon.h>
#include <json/value.h>

#include "health.h"

int main() {
    const char *portEnv = std::getenv("AIMS_CPP_PORT");
    const int port = portEnv != nullptr ? std::atoi(portEnv) : 18080;

    drogon::app().registerHandler(
        "/health",
        [](const drogon::HttpRequestPtr &,
           std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
            Json::Value body;
            body["status"] = "ok";
            body["version"] = aims::kCppVersion;
            auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
            callback(resp);
        },
        {drogon::Get});

    std::cout << "aims-cpp backend (stage 0) listening on 127.0.0.1:" << port
              << std::endl;
    drogon::app().addListener("127.0.0.1", port).run();
    return 0;
}
