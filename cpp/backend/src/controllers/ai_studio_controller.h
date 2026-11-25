// AiStudioController — mirrors app/api/v1/ai_studio.py:
//   POST /api/v1/ai/sop/generate
//   POST /api/v1/ai/roi/generate
//   POST /api/v1/ai/analysis/read
//   POST /api/v1/ai/knowledge/ask
//   POST /api/v1/lab/analysis-compare
//   POST /api/v1/lab/certify
//   GET  /api/v1/lab/certifications
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class AiStudioController : public drogon::HttpController<AiStudioController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(AiStudioController::generateSop, "/api/v1/ai/sop/generate",
                  drogon::Post);
    ADD_METHOD_TO(AiStudioController::generateRoi, "/api/v1/ai/roi/generate",
                  drogon::Post);
    ADD_METHOD_TO(AiStudioController::readAnalysis, "/api/v1/ai/analysis/read",
                  drogon::Post);
    ADD_METHOD_TO(AiStudioController::askKnowledge, "/api/v1/ai/knowledge/ask",
                  drogon::Post);
    ADD_METHOD_TO(AiStudioController::analysisCompare,
                  "/api/v1/lab/analysis-compare", drogon::Post);
    ADD_METHOD_TO(AiStudioController::certify, "/api/v1/lab/certify", drogon::Post);
    ADD_METHOD_TO(AiStudioController::listCertifications, "/api/v1/lab/certifications",
                  drogon::Get);
    METHOD_LIST_END

    void generateSop(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void generateRoi(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void readAnalysis(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void askKnowledge(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void analysisCompare(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void certify(const drogon::HttpRequestPtr &req,
                 std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listCertifications(const drogon::HttpRequestPtr &req,
                            std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
