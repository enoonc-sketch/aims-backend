// GatewaysController — mirrors app/api/v1/gateways.py.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class GatewaysController : public drogon::HttpController<GatewaysController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(GatewaysController::listGateways, "/api/v1/gateways", drogon::Get);
    ADD_METHOD_TO(GatewaysController::getGateway, "/api/v1/gateways/{gateway_id}", drogon::Get);
    ADD_METHOD_TO(GatewaysController::createGateway, "/api/v1/gateways", drogon::Post);
    ADD_METHOD_TO(GatewaysController::rotateIngestKey,
                  "/api/v1/gateways/{gateway_id}/rotate-ingest-key", drogon::Post);
    ADD_METHOD_TO(GatewaysController::updateGateway, "/api/v1/gateways/{gateway_id}",
                  drogon::Patch);
    ADD_METHOD_TO(GatewaysController::deleteGateway, "/api/v1/gateways/{gateway_id}",
                  drogon::Delete);
    ADD_METHOD_TO(GatewaysController::testConnection,
                  "/api/v1/gateways/{gateway_id}/test-connection", drogon::Post);
    ADD_METHOD_TO(GatewaysController::downloadImportTemplate, "/api/v1/gateways/import/template",
                  drogon::Get);
    ADD_METHOD_TO(GatewaysController::importGateways, "/api/v1/gateways/import", drogon::Post);
    METHOD_LIST_END

    void listGateways(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getGateway(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                    const std::string &gateway_id);
    void createGateway(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void rotateIngestKey(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                         const std::string &gateway_id);
    void updateGateway(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                       const std::string &gateway_id);
    void deleteGateway(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                       const std::string &gateway_id);
    void testConnection(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &gateway_id);
    void downloadImportTemplate(const drogon::HttpRequestPtr &req,
                                std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importGateways(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
