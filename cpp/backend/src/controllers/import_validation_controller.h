#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class ImportValidationController
    : public drogon::HttpController<ImportValidationController> {
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ImportValidationController::preview, "/api/v1/import-validation/preview",
                  drogon::Post);
    METHOD_LIST_END

    void preview(const drogon::HttpRequestPtr &req,
                 std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
