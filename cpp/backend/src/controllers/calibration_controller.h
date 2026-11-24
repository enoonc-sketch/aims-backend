// CalibrationController — mirrors app/api/v1/calibration.py.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class CalibrationController : public drogon::HttpController<CalibrationController> {
public:
    METHOD_LIST_BEGIN
    // Python defines POST/GET /calibration/ (trailing slash); Drogon does
    // not match slash variants, so both spellings are registered.
    ADD_METHOD_TO(CalibrationController::createRecord, "/api/v1/calibration", drogon::Post);
    ADD_METHOD_TO(CalibrationController::createRecord, "/api/v1/calibration/",
                  drogon::Post);
    ADD_METHOD_TO(CalibrationController::listDue, "/api/v1/calibration/due", drogon::Get);
    ADD_METHOD_TO(CalibrationController::getTrend, "/api/v1/calibration/{device_id}/trend",
                  drogon::Get);
    ADD_METHOD_TO(CalibrationController::listRecords, "/api/v1/calibration", drogon::Get);
    ADD_METHOD_TO(CalibrationController::listRecords, "/api/v1/calibration/", drogon::Get);
    ADD_METHOD_TO(CalibrationController::getRecord, "/api/v1/calibration/{record_id}",
                  drogon::Get);
    ADD_METHOD_TO(CalibrationController::updateRecord, "/api/v1/calibration/{record_id}",
                  drogon::Patch);
    ADD_METHOD_TO(CalibrationController::deleteRecord, "/api/v1/calibration/{record_id}",
                  drogon::Delete);
    METHOD_LIST_END

    void createRecord(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listDue(const drogon::HttpRequestPtr &req,
                 std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getTrend(const drogon::HttpRequestPtr &req,
                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                  const std::string &device_id);
    void listRecords(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getRecord(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                   const std::string &record_id);
    void updateRecord(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &record_id);
    void deleteRecord(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &record_id);
};

}  // namespace aims::http
