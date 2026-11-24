// AuditMiddleware parity: one audit_logs row per mutating API request
// (POST/PUT/PATCH/DELETE under /api/v1), action API_<METHOD>, entity=path,
// detail={method,path,status,outcome,duration_ms,user_agent}.
// Audit failure never fails the request (mirrors the middleware's try/except).
#pragma once

#include <chrono>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "audit.h"
#include "controllers/controller_common.h"
#include "sql_util.h"

namespace aims::http {

inline void audit_api_request(const drogon::HttpRequestPtr &req,
                              std::optional<int64_t> user_id, int status,
                              std::chrono::steady_clock::time_point started) {
    AppContext &ctx = app_context();
    if (!ctx.settings.audit_enabled || ctx.db == nullptr) return;
    try {
        double elapsed_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started)
                .count();
        std::string path = req->getPath();
        nlohmann::ordered_json detail;
        detail["method"] = req->getMethodString();
        detail["path"] = path.substr(0, 300);
        detail["status"] = status;
        detail["outcome"] =
            status < 400 ? "success" : (status == 401 || status == 403 ? "denied" : "failed");
        detail["duration_ms"] = sql::round1(elapsed_ms);
        std::string ua = req->getHeader("User-Agent");
        detail["user_agent"] = ua.substr(0, 200);
        audit::record(*ctx.db, user_id, std::string("API_") + req->getMethodString(), path, "",
                      detail.dump(-1, ' ', true), client_ip(req));
    } catch (...) {
        // Audit write failure must not turn a completed operation into a 500.
    }
}

}  // namespace aims::http
