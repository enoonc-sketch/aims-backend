// AiFeedbackController — mirrors app/api/v1/ai_feedback.py:
//   GET  /api/v1/ai/diagnoses
//   GET  /api/v1/ai/diagnoses/{diagnosis_id}
//   POST /api/v1/ai/diagnoses/{diagnosis_id}/feedback
//   GET  /api/v1/ai/diagnoses/{diagnosis_id}/result
//   POST /api/v1/ai/diagnoses/{diagnosis_id}/confirm
//   GET  /api/v1/ai/feedback/pending
//   GET  /api/v1/ai/feedback/stats
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class AiFeedbackController : public drogon::HttpController<AiFeedbackController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(AiFeedbackController::listDiagnoses, "/api/v1/ai/diagnoses",
                  drogon::Get);
    ADD_METHOD_TO(AiFeedbackController::getDiagnosis, "/api/v1/ai/diagnoses/{diagnosis_id}",
                  drogon::Get);
    ADD_METHOD_TO(AiFeedbackController::rateDiagnosis,
                  "/api/v1/ai/diagnoses/{diagnosis_id}/feedback", drogon::Post);
    ADD_METHOD_TO(AiFeedbackController::getDiagnosisResult,
                  "/api/v1/ai/diagnoses/{diagnosis_id}/result", drogon::Get);
    ADD_METHOD_TO(AiFeedbackController::confirmDiagnosis,
                  "/api/v1/ai/diagnoses/{diagnosis_id}/confirm", drogon::Post);
    ADD_METHOD_TO(AiFeedbackController::pendingFeedback, "/api/v1/ai/feedback/pending",
                  drogon::Get);
    ADD_METHOD_TO(AiFeedbackController::feedbackStats, "/api/v1/ai/feedback/stats",
                  drogon::Get);
    METHOD_LIST_END

    void listDiagnoses(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getDiagnosis(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &diagnosis_id);
    void rateDiagnosis(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                       const std::string &diagnosis_id);
    void getDiagnosisResult(const drogon::HttpRequestPtr &req,
                            std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                            const std::string &diagnosis_id);
    void confirmDiagnosis(const drogon::HttpRequestPtr &req,
                          std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                          const std::string &diagnosis_id);
    void pendingFeedback(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void feedbackStats(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
