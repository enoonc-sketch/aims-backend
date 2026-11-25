// DashboardController — mirrors app/api/v1/dashboard.py.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class DashboardController : public drogon::HttpController<DashboardController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(DashboardController::getStats, "/api/v1/dashboard/stats", drogon::Get);
    ADD_METHOD_TO(DashboardController::getHealthOverview, "/api/v1/dashboard/health-overview",
                  drogon::Get);
    METHOD_LIST_END

    void getStats(const drogon::HttpRequestPtr &req,
                  std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getHealthOverview(const drogon::HttpRequestPtr &req,
                           std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
