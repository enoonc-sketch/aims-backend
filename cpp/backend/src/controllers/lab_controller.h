// LabController — mirrors app/api/v1/lab.py.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class LabController : public drogon::HttpController<LabController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(LabController::listSamples, "/api/v1/lab/samples", drogon::Get);
    ADD_METHOD_TO(LabController::createSample, "/api/v1/lab/samples", drogon::Post);
    ADD_METHOD_TO(LabController::deleteSample, "/api/v1/lab/samples/{sample_id}",
                  drogon::Delete);
    ADD_METHOD_TO(LabController::downloadImportTemplate, "/api/v1/lab/samples/import/template",
                  drogon::Get);
    ADD_METHOD_TO(LabController::importSamples, "/api/v1/lab/samples/import", drogon::Post);
    ADD_METHOD_TO(LabController::listCorrelations, "/api/v1/lab/correlations", drogon::Get);
    ADD_METHOD_TO(LabController::computeCorrelation, "/api/v1/lab/correlations/compute",
                  drogon::Post);
    ADD_METHOD_TO(LabController::dataCoverage, "/api/v1/lab/data-coverage", drogon::Get);
    METHOD_LIST_END

    void listSamples(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createSample(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void deleteSample(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &sample_id);
    void downloadImportTemplate(const drogon::HttpRequestPtr &req,
                                std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importSamples(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listCorrelations(const drogon::HttpRequestPtr &req,
                          std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void computeCorrelation(const drogon::HttpRequestPtr &req,
                            std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void dataCoverage(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
