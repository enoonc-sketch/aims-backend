// ExternalController — mirrors app/api/v1/external_data.py (18 routes).
//
// NOTE: the real vendor-site scrape runs through a headless browser
// (Playwright) in Python. The C++ build has no browser engine, so
// test-login / refresh do the same job over plain HTTP with libcurl:
// fetch the login page, POST the credentials from the configured
// selectors, check the login-success selector, then look for a download
// link on the list page. Sites that need JavaScript to render the login
// form or trigger the download cannot be driven this way; those syncs
// fail with a ScraperError-shaped message and a failed log, exactly like
// a Playwright failure in Python (only the message text differs).
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class ExternalController : public drogon::HttpController<ExternalController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ExternalController::listSources, "/api/v1/external/sources", drogon::Get);
    ADD_METHOD_TO(ExternalController::createSource, "/api/v1/external/sources", drogon::Post);
    ADD_METHOD_TO(ExternalController::getSource, "/api/v1/external/sources/{source_id}",
                  drogon::Get);
    ADD_METHOD_TO(ExternalController::updateSource, "/api/v1/external/sources/{source_id}",
                  drogon::Put);
    ADD_METHOD_TO(ExternalController::deleteSource, "/api/v1/external/sources/{source_id}",
                  drogon::Delete);
    ADD_METHOD_TO(ExternalController::testLogin, "/api/v1/external/sources/{source_id}/test-login",
                  drogon::Post);
    ADD_METHOD_TO(ExternalController::listDatabases, "/api/v1/external/databases", drogon::Get);
    ADD_METHOD_TO(ExternalController::createDatabase, "/api/v1/external/databases", drogon::Post);
    ADD_METHOD_TO(ExternalController::getDatabase, "/api/v1/external/databases/{database_id}",
                  drogon::Get);
    ADD_METHOD_TO(ExternalController::updateDatabase,
                  "/api/v1/external/databases/{database_id}", drogon::Put);
    ADD_METHOD_TO(ExternalController::deleteDatabase,
                  "/api/v1/external/databases/{database_id}", drogon::Delete);
    ADD_METHOD_TO(ExternalController::refreshDatabase,
                  "/api/v1/external/databases/{database_id}/refresh", drogon::Post);
    ADD_METHOD_TO(ExternalController::listLogs, "/api/v1/external/databases/{database_id}/logs",
                  drogon::Get);
    ADD_METHOD_TO(ExternalController::listContinuity,
                  "/api/v1/external/databases/{database_id}/continuity", drogon::Get);
    ADD_METHOD_TO(ExternalController::listGaps, "/api/v1/external/gaps", drogon::Get);
    ADD_METHOD_TO(ExternalController::resolveGap, "/api/v1/external/gaps/{gap_id}/resolve",
                  drogon::Post);
    ADD_METHOD_TO(ExternalController::databaseHealth,
                  "/api/v1/external/databases/{database_id}/health", drogon::Get);
    ADD_METHOD_TO(ExternalController::dataCoverage, "/api/v1/external/coverage", drogon::Get);
    METHOD_LIST_END

    void listSources(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createSource(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getSource(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                   const std::string &source_id);
    void updateSource(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &source_id);
    void deleteSource(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &source_id);
    void testLogin(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                   const std::string &source_id);
    void listDatabases(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createDatabase(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getDatabase(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                     const std::string &database_id);
    void updateDatabase(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &database_id);
    void deleteDatabase(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &database_id);
    void refreshDatabase(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                         const std::string &database_id);
    void listLogs(const drogon::HttpRequestPtr &req,
                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                  const std::string &database_id);
    void listContinuity(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &database_id);
    void listGaps(const drogon::HttpRequestPtr &req,
                  std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void resolveGap(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                    const std::string &gap_id);
    void databaseHealth(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &database_id);
    void dataCoverage(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
