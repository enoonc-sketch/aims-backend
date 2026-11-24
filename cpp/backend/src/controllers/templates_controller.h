#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class TemplatesController : public drogon::HttpController<TemplatesController> {
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(TemplatesController::listCategories, "/api/v1/templates/categories", drogon::Get);
    ADD_METHOD_TO(TemplatesController::listTemplates, "/api/v1/templates", drogon::Get);
    ADD_METHOD_TO(TemplatesController::createTemplate, "/api/v1/templates", drogon::Post);
    ADD_METHOD_TO(TemplatesController::importTemplates, "/api/v1/templates/import", drogon::Post);
    ADD_METHOD_TO(TemplatesController::importLogs, "/api/v1/templates/import/logs", drogon::Get);
    ADD_METHOD_TO(TemplatesController::exportBatch, "/api/v1/templates/export/batch", drogon::Post);
    ADD_METHOD_TO(TemplatesController::getTemplate, "/api/v1/templates/{template_id}", drogon::Get);
    ADD_METHOD_TO(TemplatesController::updateTemplate, "/api/v1/templates/{template_id}",
                  drogon::Put);
    ADD_METHOD_TO(TemplatesController::deleteTemplate, "/api/v1/templates/{template_id}",
                  drogon::Delete);
    ADD_METHOD_TO(TemplatesController::duplicateTemplate, "/api/v1/templates/{template_id}/duplicate",
                  drogon::Post);
    ADD_METHOD_TO(TemplatesController::favoriteTemplate, "/api/v1/templates/{template_id}/favorite",
                  drogon::Post);
    ADD_METHOD_TO(TemplatesController::defaultTemplate, "/api/v1/templates/{template_id}/default",
                  drogon::Post);
    ADD_METHOD_TO(TemplatesController::exportTemplate, "/api/v1/templates/{template_id}/export",
                  drogon::Get);
    ADD_METHOD_TO(TemplatesController::listVersions, "/api/v1/templates/{template_id}/versions",
                  drogon::Get);
    ADD_METHOD_TO(TemplatesController::diffVersions, "/api/v1/templates/{template_id}/diff",
                  drogon::Get);
    ADD_METHOD_TO(TemplatesController::restoreVersion,
                  "/api/v1/templates/{template_id}/versions/{version}/restore", drogon::Post);
    ADD_METHOD_TO(TemplatesController::applyTemplate, "/api/v1/templates/{template_id}/apply",
                  drogon::Post);
    ADD_METHOD_TO(TemplatesController::usageLogs, "/api/v1/templates/{template_id}/usage",
                  drogon::Get);
    METHOD_LIST_END

    void listCategories(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listTemplates(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createTemplate(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importTemplates(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importLogs(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void exportBatch(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getTemplate(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                     const std::string &template_id);
    void updateTemplate(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &template_id);
    void deleteTemplate(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &template_id);
    void duplicateTemplate(const drogon::HttpRequestPtr &req,
                           std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                           const std::string &template_id);
    void favoriteTemplate(const drogon::HttpRequestPtr &req,
                          std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                          const std::string &template_id);
    void defaultTemplate(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                         const std::string &template_id);
    void exportTemplate(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &template_id);
    void listVersions(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &template_id);
    void diffVersions(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &template_id);
    void restoreVersion(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &template_id, const std::string &version);
    void applyTemplate(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                       const std::string &template_id);
    void usageLogs(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                   const std::string &template_id);
};

}  // namespace aims::http
