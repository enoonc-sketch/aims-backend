// Shared controller helpers — mirrors FastAPI's wire behaviour:
//   * 422 validation errors in Pydantic v2 shape:
//     {"detail":[{"type":...,"loc":["body",...],"msg":...,"input":...}]}
//   * 401 {"detail":"Not authenticated"} + WWW-Authenticate: Bearer
//   * 403 {"detail":"password_change_required"} for the forced-change gate
//   * RateLimitMiddleware (M-7): 429 + Retry-After + X-RateLimit-* headers,
//     auth paths (login/refresh/change-password) at the strict limit.
//   * Non-ASCII: JSON bodies are emitted with \u escapes (ensure_ascii),
//     matching the Python service's wire bytes.
#pragma once

#include <drogon/drogon.h>
#include <nlohmann/json.hpp>

#include <functional>
#include <optional>
#include <string>

#include "auth_service.h"
#include "config.h"
#include "db.h"
#include "table_import.h"

namespace aims::http {

// Application context shared by all controllers (set once in main()).
struct AppContext {
    Settings settings;
    db::Db *db = nullptr;
    // In-memory UI login snapshot (access.report_login/report_logout).
    struct UiState {
        bool logged_in = false;
        std::string username;
        std::string full_name;
        bool is_superuser = false;
        std::string permission;
        double expires_at = 0;  // epoch seconds
    };
    UiState ui_state;
    std::mutex ui_mutex;
};
AppContext &app_context();

// --- responses ---
drogon::HttpResponsePtr json_response(int status, const nlohmann::json &body);
drogon::HttpResponsePtr json_response(int status, const std::string &body_json);
drogon::HttpResponsePtr error_response(int status, const std::string &detail);
drogon::HttpResponsePtr no_content_response();

// FastAPI 422 shape for one validation problem.
nlohmann::json validation_error(const std::string &type, const nlohmann::json &loc,
                                const std::string &msg, const nlohmann::json &input,
                                const std::optional<nlohmann::json> &ctx = std::nullopt);

// Parse the request JSON body. On failure returns a 422 response (FastAPI
// json_invalid shape) and nullopt.
std::optional<nlohmann::json> parse_body(const drogon::HttpRequestPtr &req,
                                         drogon::HttpResponsePtr &err_out);

// Field validators (Pydantic string rules). Each appends a 422 problem to
// `problems` and returns false on failure.
bool require_string(const nlohmann::json &body, const std::string &field, size_t min_len,
                    size_t max_len, std::string &value_out, nlohmann::json &problems);
bool optional_string(const nlohmann::json &body, const std::string &field, size_t max_len,
                     std::optional<std::string> &value_out, nlohmann::json &problems);

// --- auth helpers ---
// Bearer token from the Authorization header ("" when absent/malformed).
std::string bearer_token(const drogon::HttpRequestPtr &req);
std::string client_ip(const drogon::HttpRequestPtr &req);
std::string user_agent(const drogon::HttpRequestPtr &req);

// Authenticate (optional). Returns nullopt when no valid token is present.
std::optional<auth::Authenticated> authenticate_optional(const drogon::HttpRequestPtr &req);

// Require a valid user (get_current_user). On failure returns the 401/403
// response and nullopt. Also enforces the forced-password-change gate for the
// request path.
std::optional<auth::Authenticated> require_user(const drogon::HttpRequestPtr &req,
                                                drogon::HttpResponsePtr &err_out);

// Require a permission code (deps.require_permission). Superusers pass.
std::optional<auth::Authenticated> require_permission(const drogon::HttpRequestPtr &req,
                                                      const std::string &code,
                                                      drogon::HttpResponsePtr &err_out);

// Require read access to a UI page's data ("page.<page_id>", e.g. "dev").
// Superusers pass. A user with no roles at all is denied (secure default).
std::optional<auth::Authenticated> require_page(const drogon::HttpRequestPtr &req,
                                                const std::string &page_id,
                                                drogon::HttpResponsePtr &err_out);

// General rate limit (RateLimitMiddleware). Returns a 429 response when the
// caller is over the limit, else nullptr. Only for /api/v1 paths.
drogon::HttpResponsePtr rate_limit_check(const drogon::HttpRequestPtr &req);

// Serialize with \u escapes for non-ASCII (matches Python's wire bytes).
std::string dump_json(const nlohmann::json &j);

// Binary (non-JSON) response: file download / export.
inline drogon::HttpResponsePtr binary_response(int status, const std::string &bytes,
                                               const std::string &content_type,
                                               const std::string &content_disposition = "") {
    auto resp = drogon::HttpResponse::newHttpResponse();
    resp->setStatusCode(static_cast<drogon::HttpStatusCode>(status));
    resp->setBody(bytes);
    resp->setContentTypeCode(drogon::CT_CUSTOM);
    resp->setContentTypeString(content_type);
    if (!content_disposition.empty())
        resp->addHeader("Content-Disposition", content_disposition);
    return resp;
}

// Content-Disposition for a template download (RFC 6266 filename*,
// ASCII fallback filename): mirrors table_import.template_headers.
inline std::string template_disposition(const std::string &filename) {
    return "attachment; filename=\"import_template.xlsx\"; filename*=UTF-8''" +
           tbl::percent_encode_utf8(filename);
}

}  // namespace aims::http
