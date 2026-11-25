// MeasurementsController — mirrors app/api/v1/measurements.py.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class MeasurementsController : public drogon::HttpController<MeasurementsController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(MeasurementsController::ingest, "/api/v1/measurements", drogon::Post);
    ADD_METHOD_TO(MeasurementsController::ingestBatch, "/api/v1/measurements/batch",
                  drogon::Post);
    ADD_METHOD_TO(MeasurementsController::importMeasurements,
                  "/api/v1/measurements/import", drogon::Post);
    ADD_METHOD_TO(MeasurementsController::deleteImport,
                  "/api/v1/measurements/imports/{import_id}", drogon::Delete);
    ADD_METHOD_TO(MeasurementsController::query, "/api/v1/measurements", drogon::Get);
    ADD_METHOD_TO(MeasurementsController::trend, "/api/v1/measurements/trend", drogon::Get);
    ADD_METHOD_TO(MeasurementsController::listComponents, "/api/v1/measurements/components",
                  drogon::Get);
    ADD_METHOD_TO(MeasurementsController::history, "/api/v1/measurements/history",
                  drogon::Get);
    ADD_METHOD_TO(MeasurementsController::listImports, "/api/v1/measurements/imports",
                  drogon::Get);
    METHOD_LIST_END

    void ingest(const drogon::HttpRequestPtr &req,
                std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void ingestBatch(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importMeasurements(const drogon::HttpRequestPtr &req,
                            std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void deleteImport(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &import_id);
    void query(const drogon::HttpRequestPtr &req,
               std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void trend(const drogon::HttpRequestPtr &req,
               std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listComponents(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void history(const drogon::HttpRequestPtr &req,
                 std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listImports(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
