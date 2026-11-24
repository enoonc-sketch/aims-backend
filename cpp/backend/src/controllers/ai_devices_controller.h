// AiDevicesController — mirrors app/api/v1/ai_devices.py:
//   GET  /api/v1/ai/devices/search
//   POST /api/v1/ai/devices/select
//   GET  /api/v1/ai/devices/facets
//   GET  /api/v1/ai/devices/{device_id}/context
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class AiDevicesController : public drogon::HttpController<AiDevicesController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(AiDevicesController::searchDevices, "/api/v1/ai/devices/search",
                  drogon::Get);
    ADD_METHOD_TO(AiDevicesController::selectDevices, "/api/v1/ai/devices/select",
                  drogon::Post);
    ADD_METHOD_TO(AiDevicesController::deviceFacets, "/api/v1/ai/devices/facets",
                  drogon::Get);
    ADD_METHOD_TO(AiDevicesController::deviceContext,
                  "/api/v1/ai/devices/{device_id}/context", drogon::Get);
    METHOD_LIST_END

    void searchDevices(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void selectDevices(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void deviceFacets(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void deviceContext(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                       const std::string &device_id);
};

}  // namespace aims::http
