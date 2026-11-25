// AnalysisController — mirrors app/api/v1/analysis.py.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class AnalysisController : public drogon::HttpController<AnalysisController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(AnalysisController::computeCores, "/api/v1/analysis/cores", drogon::Post);
    ADD_METHOD_TO(AnalysisController::multiTrend, "/api/v1/analysis/multi-trend", drogon::Post);
    ADD_METHOD_TO(AnalysisController::listComponents, "/api/v1/analysis/components/{device_id}",
                  drogon::Get);
    ADD_METHOD_TO(AnalysisController::downloadImportTemplate, "/api/v1/analysis/import/template",
                  drogon::Get);
    ADD_METHOD_TO(AnalysisController::importFile, "/api/v1/analysis/import", drogon::Post);
    ADD_METHOD_TO(AnalysisController::listDatasets, "/api/v1/analysis/datasets", drogon::Get);
    ADD_METHOD_TO(AnalysisController::createDataset, "/api/v1/analysis/datasets", drogon::Post);
    ADD_METHOD_TO(AnalysisController::getDataset, "/api/v1/analysis/datasets/{dataset_id}",
                  drogon::Get);
    ADD_METHOD_TO(AnalysisController::deleteDataset, "/api/v1/analysis/datasets/{dataset_id}",
                  drogon::Delete);
    ADD_METHOD_TO(AnalysisController::coresInfo, "/api/v1/analysis/cores-info", drogon::Get);
    METHOD_LIST_END

    void computeCores(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void multiTrend(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listComponents(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &device_id);
    void downloadImportTemplate(const drogon::HttpRequestPtr &req,
                                std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importFile(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listDatasets(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createDataset(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getDataset(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                    const std::string &dataset_id);
    void deleteDataset(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                       const std::string &dataset_id);
    void coresInfo(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
