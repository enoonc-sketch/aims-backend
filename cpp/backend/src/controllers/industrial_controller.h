#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class IndustrialController : public drogon::HttpController<IndustrialController> {
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(IndustrialController::createConnection, "/api/v1/industrial/connections",
                  drogon::Post);
    ADD_METHOD_TO(IndustrialController::createTag, "/api/v1/industrial/tags", drogon::Post);
    ADD_METHOD_TO(IndustrialController::createMapping, "/api/v1/industrial/tag-mappings",
                  drogon::Post);
    ADD_METHOD_TO(IndustrialController::ingestEvent, "/api/v1/industrial/acquisition-events",
                  drogon::Post);
    ADD_METHOD_TO(IndustrialController::listTags, "/api/v1/industrial/tags/{device_id}",
                  drogon::Get);
    ADD_METHOD_TO(IndustrialController::registerModel, "/api/v1/industrial/models",
                  drogon::Post);
    ADD_METHOD_TO(IndustrialController::createAiFeedback, "/api/v1/industrial/ai-feedback",
                  drogon::Post);
    ADD_METHOD_TO(IndustrialController::listConnections, "/api/v1/industrial/connections",
                  drogon::Get);
    ADD_METHOD_TO(IndustrialController::listMappings, "/api/v1/industrial/tag-mappings",
                  drogon::Get);
    ADD_METHOD_TO(IndustrialController::listAcquisitionEvents,
                  "/api/v1/industrial/acquisition-events", drogon::Get);
    ADD_METHOD_TO(IndustrialController::listQualityEvents,
                  "/api/v1/industrial/quality-events", drogon::Get);
    ADD_METHOD_TO(IndustrialController::listModels, "/api/v1/industrial/models",
                  drogon::Get);
    ADD_METHOD_TO(IndustrialController::listAiFeedback, "/api/v1/industrial/ai-feedback",
                  drogon::Get);
    METHOD_LIST_END

    void createConnection(const drogon::HttpRequestPtr &req,
                          std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createTag(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createMapping(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void ingestEvent(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listTags(const drogon::HttpRequestPtr &req,
                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                  const std::string &device_id);
    void registerModel(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createAiFeedback(const drogon::HttpRequestPtr &req,
                          std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listConnections(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listMappings(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listAcquisitionEvents(
        const drogon::HttpRequestPtr &req,
        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listQualityEvents(const drogon::HttpRequestPtr &req,
                           std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listModels(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listAiFeedback(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
