// MaintenanceController — mirrors app/api/v1/maintenance.py
// (work orders, records, SOP library, spare parts, fault-PDF analysis).
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class MaintenanceController : public drogon::HttpController<MaintenanceController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(MaintenanceController::listWorkOrders, "/api/v1/maintenance/work-orders",
                  drogon::Get);
    ADD_METHOD_TO(MaintenanceController::getWorkOrder, "/api/v1/maintenance/work-orders/{id}",
                  drogon::Get);
    ADD_METHOD_TO(MaintenanceController::createWorkOrder, "/api/v1/maintenance/work-orders",
                  drogon::Post);
    ADD_METHOD_TO(MaintenanceController::updateWorkOrder,
                  "/api/v1/maintenance/work-orders/{id}", drogon::Patch);
    ADD_METHOD_TO(MaintenanceController::closeWorkOrder,
                  "/api/v1/maintenance/work-orders/{id}/close", drogon::Post);
    ADD_METHOD_TO(MaintenanceController::completeWorkOrder,
                  "/api/v1/maintenance/work-orders/{id}/complete", drogon::Post);
    ADD_METHOD_TO(MaintenanceController::downloadWorkOrderTemplate,
                  "/api/v1/maintenance/work-orders/import/template", drogon::Get);
    ADD_METHOD_TO(MaintenanceController::importWorkOrders,
                  "/api/v1/maintenance/work-orders/import", drogon::Post);
    ADD_METHOD_TO(MaintenanceController::listRecords, "/api/v1/maintenance/records",
                  drogon::Get);
    ADD_METHOD_TO(MaintenanceController::createRecord, "/api/v1/maintenance/records",
                  drogon::Post);
    ADD_METHOD_TO(MaintenanceController::listSop, "/api/v1/maintenance/sop", drogon::Get);
    ADD_METHOD_TO(MaintenanceController::generateSop, "/api/v1/maintenance/sop/generate",
                  drogon::Get);
    ADD_METHOD_TO(MaintenanceController::createSop, "/api/v1/maintenance/sop", drogon::Post);
    ADD_METHOD_TO(MaintenanceController::listSpareParts, "/api/v1/maintenance/spare-parts",
                  drogon::Get);
    ADD_METHOD_TO(MaintenanceController::createSparePart, "/api/v1/maintenance/spare-parts",
                  drogon::Post);
    ADD_METHOD_TO(MaintenanceController::updateSparePart,
                  "/api/v1/maintenance/spare-parts/{id}", drogon::Patch);
    ADD_METHOD_TO(MaintenanceController::adjustStock,
                  "/api/v1/maintenance/spare-parts/{id}/adjust-stock", drogon::Post);
    ADD_METHOD_TO(MaintenanceController::analyzeFaultPdf, "/api/v1/maintenance/fault-pdf/analyze",
                  drogon::Post);
    METHOD_LIST_END

    void listWorkOrders(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getWorkOrder(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &id);
    void createWorkOrder(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void updateWorkOrder(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                         const std::string &id);
    void closeWorkOrder(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &id);
    void completeWorkOrder(const drogon::HttpRequestPtr &req,
                           std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                           const std::string &id);
    void downloadWorkOrderTemplate(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importWorkOrders(const drogon::HttpRequestPtr &req,
                          std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listRecords(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createRecord(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listSop(const drogon::HttpRequestPtr &req,
                 std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void generateSop(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createSop(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listSpareParts(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createSparePart(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void updateSparePart(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                         const std::string &id);
    void adjustStock(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                     const std::string &id);
    void analyzeFaultPdf(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
