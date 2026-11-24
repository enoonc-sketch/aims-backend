// DevicesController — mirrors app/api/v1/devices.py.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class DevicesController : public drogon::HttpController<DevicesController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(DevicesController::listDevices, "/api/v1/devices", drogon::Get);
    ADD_METHOD_TO(DevicesController::downloadDevicesImportTemplate,
                  "/api/v1/devices/import/template", drogon::Get);
    ADD_METHOD_TO(DevicesController::importDevices, "/api/v1/devices/import",
                  drogon::Post);
    ADD_METHOD_TO(DevicesController::downloadTagsImportTemplate,
                  "/api/v1/devices/tags/import/template", drogon::Get);
    ADD_METHOD_TO(DevicesController::importTags, "/api/v1/devices/tags/import",
                  drogon::Post);
    ADD_METHOD_TO(DevicesController::getDevice, "/api/v1/devices/{device_id}", drogon::Get);
    ADD_METHOD_TO(DevicesController::createDevice, "/api/v1/devices", drogon::Post);
    ADD_METHOD_TO(DevicesController::updateDevice, "/api/v1/devices/{device_id}", drogon::Patch);
    ADD_METHOD_TO(DevicesController::deleteDevice, "/api/v1/devices/{device_id}", drogon::Delete);
    ADD_METHOD_TO(DevicesController::listComponents, "/api/v1/devices/{device_id}/components",
                  drogon::Get);
    ADD_METHOD_TO(DevicesController::configureComponent,
                  "/api/v1/devices/{device_id}/components", drogon::Post);
    ADD_METHOD_TO(DevicesController::testConnection,
                  "/api/v1/devices/{device_id}/test-connection", drogon::Post);
    METHOD_LIST_END

    void listDevices(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void downloadDevicesImportTemplate(
        const drogon::HttpRequestPtr &req,
        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importDevices(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void downloadTagsImportTemplate(
        const drogon::HttpRequestPtr &req,
        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importTags(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getDevice(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                   const std::string &device_id);
    void createDevice(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void updateDevice(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &device_id);
    void deleteDevice(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &device_id);
    void listComponents(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &device_id);
    void configureComponent(const drogon::HttpRequestPtr &req,
                            std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                            const std::string &device_id);
    void testConnection(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &device_id);
};

}  // namespace aims::http
