// CommunicationController — mirrors app/api/v1/communication.py
// (test / ingest / sync-status / scan-stale). Note: /ingest deliberately
// has NO user auth — it authenticates per-gateway via X-Gateway-Key
// (security report H-03); the router-level _auth must not run first.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class CommunicationController : public drogon::HttpController<CommunicationController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(CommunicationController::testConnection, "/api/v1/communication/test",
                  drogon::Post);
    ADD_METHOD_TO(CommunicationController::gatewayIngest, "/api/v1/communication/ingest",
                  drogon::Post);
    ADD_METHOD_TO(CommunicationController::gatewaySyncStatus,
                  "/api/v1/communication/sync-status", drogon::Get);
    ADD_METHOD_TO(CommunicationController::scanStale, "/api/v1/communication/scan-stale",
                  drogon::Post);
    METHOD_LIST_END

    void testConnection(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void gatewayIngest(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void gatewaySyncStatus(const drogon::HttpRequestPtr &req,
                           std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void scanStale(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
