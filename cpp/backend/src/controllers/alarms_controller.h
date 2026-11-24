// AlarmsController — mirrors app/api/v1/alarms.py.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class AlarmsController : public drogon::HttpController<AlarmsController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(AlarmsController::listAlarms, "/api/v1/alarms", drogon::Get);
    ADD_METHOD_TO(AlarmsController::createAlarm, "/api/v1/alarms", drogon::Post);
    ADD_METHOD_TO(AlarmsController::acknowledge, "/api/v1/alarms/{alarm_id}/acknowledge",
                  drogon::Post);
    ADD_METHOD_TO(AlarmsController::resolve, "/api/v1/alarms/{alarm_id}/resolve",
                  drogon::Post);
    ADD_METHOD_TO(AlarmsController::listRules, "/api/v1/alarms/rules", drogon::Get);
    ADD_METHOD_TO(AlarmsController::createRule, "/api/v1/alarms/rules", drogon::Post);
    ADD_METHOD_TO(AlarmsController::alarmStats, "/api/v1/alarms/stats", drogon::Get);
    ADD_METHOD_TO(AlarmsController::listShelves, "/api/v1/alarms/shelves", drogon::Get);
    ADD_METHOD_TO(AlarmsController::createShelf, "/api/v1/alarms/shelves", drogon::Post);
    ADD_METHOD_TO(AlarmsController::deleteShelf, "/api/v1/alarms/shelves/{shelf_id}",
                  drogon::Delete);
    ADD_METHOD_TO(AlarmsController::listWindows, "/api/v1/alarms/maintenance-windows",
                  drogon::Get);
    ADD_METHOD_TO(AlarmsController::createWindow, "/api/v1/alarms/maintenance-windows",
                  drogon::Post);
    ADD_METHOD_TO(AlarmsController::deleteWindow,
                  "/api/v1/alarms/maintenance-windows/{window_id}", drogon::Delete);
    ADD_METHOD_TO(AlarmsController::diagnose, "/api/v1/alarms/{alarm_id}/diagnose",
                  drogon::Post);
    ADD_METHOD_TO(AlarmsController::chain, "/api/v1/alarms/{alarm_id}/chain", drogon::Get);
    METHOD_LIST_END

    void listAlarms(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createAlarm(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void acknowledge(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                     const std::string &alarm_id);
    void resolve(const drogon::HttpRequestPtr &req,
                 std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                 const std::string &alarm_id);
    void listRules(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createRule(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void alarmStats(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listShelves(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createShelf(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void deleteShelf(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                     const std::string &shelf_id);
    void listWindows(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createWindow(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void deleteWindow(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &window_id);
    void diagnose(const drogon::HttpRequestPtr &req,
                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                  const std::string &alarm_id);
    void chain(const drogon::HttpRequestPtr &req,
               std::function<void(const drogon::HttpResponsePtr &)> &&callback,
               const std::string &alarm_id);
};

}  // namespace aims::http
