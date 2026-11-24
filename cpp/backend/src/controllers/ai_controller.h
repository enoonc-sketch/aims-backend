// AiController — mirrors app/api/v1/ai.py:
//   POST /api/v1/ai/predict          (VerifiedForecastingEngine + legacy fallback)
//   POST /api/v1/ai/diagnose         (deterministic draft + LLM enrichment + KB)
//   POST /api/v1/ai/diagnosis/train  (validation parity; training itself is offline)
//   GET  /api/v1/ai/health/{device_id}
//   Stage 3: chat, cores, models, download mirrors, engine, packages, engines.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class AiController : public drogon::HttpController<AiController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(AiController::predict, "/api/v1/ai/predict", drogon::Post);
    ADD_METHOD_TO(AiController::diagnose, "/api/v1/ai/diagnose", drogon::Post);
    ADD_METHOD_TO(AiController::trainDiagnosis, "/api/v1/ai/diagnosis/train",
                  drogon::Post);
    ADD_METHOD_TO(AiController::healthScore, "/api/v1/ai/health/{device_id}",
                  drogon::Get);
    ADD_METHOD_TO(AiController::chat, "/api/v1/ai/chat", drogon::Post);
    ADD_METHOD_TO(AiController::coresInfo, "/api/v1/ai/cores-info", drogon::Get);
    ADD_METHOD_TO(AiController::listCores, "/api/v1/ai/cores", drogon::Get);
    ADD_METHOD_TO(AiController::downloadCore, "/api/v1/ai/cores/{core_id}/download",
                  drogon::Post);
    ADD_METHOD_TO(AiController::downloadAllCores, "/api/v1/ai/cores/download-all",
                  drogon::Post);
    ADD_METHOD_TO(AiController::getDownloadMirrors, "/api/v1/ai/download-mirrors",
                  drogon::Get);
    ADD_METHOD_TO(AiController::updateDownloadMirrors, "/api/v1/ai/download-mirrors",
                  drogon::Put);
    ADD_METHOD_TO(AiController::engineInfo, "/api/v1/ai/engine", drogon::Get);
    ADD_METHOD_TO(AiController::modelsStatus, "/api/v1/ai/models", drogon::Get);
    ADD_METHOD_TO(AiController::modelsRecommend, "/api/v1/ai/models/recommend",
                  drogon::Get);
    ADD_METHOD_TO(AiController::setActiveModel, "/api/v1/ai/models/active",
                  drogon::Post);
    ADD_METHOD_TO(AiController::unloadCore, "/api/v1/ai/cores/{core_id}/unload",
                  drogon::Post);
    ADD_METHOD_TO(AiController::deleteCore, "/api/v1/ai/cores/{core_id}",
                  drogon::Delete);
    ADD_METHOD_TO(AiController::scanLocal, "/api/v1/ai/cores/scan-local",
                  drogon::Post);
    ADD_METHOD_TO(AiController::coreContent, "/api/v1/ai/cores/{core_id}/content",
                  drogon::Get);
    ADD_METHOD_TO(AiController::listPackages, "/api/v1/ai/packages", drogon::Get);
    ADD_METHOD_TO(AiController::installPackage,
                  "/api/v1/ai/packages/{package_id}/install", drogon::Post);
    ADD_METHOD_TO(AiController::listEngines, "/api/v1/ai/engines", drogon::Get);
    ADD_METHOD_TO(AiController::installEngine,
                  "/api/v1/ai/engines/{engine_id}/install", drogon::Post);
    ADD_METHOD_TO(AiController::uninstallEngine, "/api/v1/ai/engines/{engine_id}",
                  drogon::Delete);
    METHOD_LIST_END

    void predict(const drogon::HttpRequestPtr &req,
                 std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void diagnose(const drogon::HttpRequestPtr &req,
                  std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void trainDiagnosis(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void healthScore(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                     const std::string &device_id);
    void chat(const drogon::HttpRequestPtr &req,
              std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void coresInfo(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listCores(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void downloadCore(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &core_id);
    void downloadAllCores(const drogon::HttpRequestPtr &req,
                          std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getDownloadMirrors(const drogon::HttpRequestPtr &req,
                            std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void updateDownloadMirrors(const drogon::HttpRequestPtr &req,
                               std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void engineInfo(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void modelsStatus(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void modelsRecommend(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void setActiveModel(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void unloadCore(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                    const std::string &core_id);
    void deleteCore(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                    const std::string &core_id);
    void scanLocal(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void coreContent(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                     const std::string &core_id);
    void listPackages(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void installPackage(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &package_id);
    void listEngines(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void installEngine(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                       const std::string &engine_id);
    void uninstallEngine(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                         const std::string &engine_id);
};

}  // namespace aims::http
