// AssetsController — mirrors app/api/v1/assets.py.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class AssetsController : public drogon::HttpController<AssetsController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(AssetsController::listAssets, "/api/v1/assets", drogon::Get);
    ADD_METHOD_TO(AssetsController::getAsset, "/api/v1/assets/{asset_id}", drogon::Get);
    ADD_METHOD_TO(AssetsController::createAsset, "/api/v1/assets", drogon::Post);
    ADD_METHOD_TO(AssetsController::updateAsset, "/api/v1/assets/{asset_id}", drogon::Patch);
    ADD_METHOD_TO(AssetsController::deleteAsset, "/api/v1/assets/{asset_id}", drogon::Delete);
    ADD_METHOD_TO(AssetsController::getAssetRoi, "/api/v1/assets/{asset_id}/roi", drogon::Get);
    ADD_METHOD_TO(AssetsController::getAssetRoiByDevice, "/api/v1/assets/by-device/{device_id}/roi",
                  drogon::Get);
    ADD_METHOD_TO(AssetsController::listAssetDocuments, "/api/v1/assets/{asset_id}/documents",
                  drogon::Get);
    ADD_METHOD_TO(AssetsController::addAssetDocument, "/api/v1/assets/{asset_id}/documents",
                  drogon::Post);
    ADD_METHOD_TO(AssetsController::downloadImportTemplate, "/api/v1/assets/import/template",
                  drogon::Get);
    ADD_METHOD_TO(AssetsController::importAssets, "/api/v1/assets/import", drogon::Post);
    METHOD_LIST_END

    void listAssets(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getAsset(const drogon::HttpRequestPtr &req,
                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                  const std::string &asset_id);
    void createAsset(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void updateAsset(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                     const std::string &asset_id);
    void deleteAsset(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                     const std::string &asset_id);
    void getAssetRoi(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                     const std::string &asset_id);
    void getAssetRoiByDevice(const drogon::HttpRequestPtr &req,
                             std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                             const std::string &device_id);
    void listAssetDocuments(const drogon::HttpRequestPtr &req,
                            std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                            const std::string &asset_id);
    void addAssetDocument(const drogon::HttpRequestPtr &req,
                          std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                          const std::string &asset_id);
    void downloadImportTemplate(const drogon::HttpRequestPtr &req,
                                std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importAssets(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
