// WindowsController — mirrors app/api/v1/maintenance_windows.py
// (the /maintenance/windows API; distinct from /alarms/maintenance-windows
// done in stage 1 — different WindowOut contract).
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class WindowsController : public drogon::HttpController<WindowsController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(WindowsController::createWindow, "/api/v1/maintenance/windows",
                  drogon::Post);
    ADD_METHOD_TO(WindowsController::listWindows, "/api/v1/maintenance/windows", drogon::Get);
    ADD_METHOD_TO(WindowsController::endWindow, "/api/v1/maintenance/windows/{window_id}/end",
                  drogon::Post);
    METHOD_LIST_END

    void createWindow(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listWindows(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void endWindow(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                   const std::string &window_id);
};

}  // namespace aims::http
