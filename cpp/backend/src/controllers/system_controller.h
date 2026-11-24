// SystemController — mirrors app/api/v1/system.py (32 routes) and the
// services/system/* services it delegates to.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class SystemController : public drogon::HttpController<SystemController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(SystemController::readModules, "/api/v1/system/modules", drogon::Get);
    ADD_METHOD_TO(SystemController::listUsers, "/api/v1/system/users", drogon::Get);
    ADD_METHOD_TO(SystemController::createUser, "/api/v1/system/users", drogon::Post);
    ADD_METHOD_TO(SystemController::updateUser, "/api/v1/system/users/{user_id}", drogon::Patch);
    ADD_METHOD_TO(SystemController::setUserRoles, "/api/v1/system/users/{user_id}/roles",
                  drogon::Put);
    ADD_METHOD_TO(SystemController::deleteUser, "/api/v1/system/users/{user_id}",
                  drogon::Delete);
    ADD_METHOD_TO(SystemController::listRoles, "/api/v1/system/roles", drogon::Get);
    ADD_METHOD_TO(SystemController::listPermissions, "/api/v1/system/permissions", drogon::Get);
    ADD_METHOD_TO(SystemController::listRolePermissions, "/api/v1/system/role-permissions",
                  drogon::Get);
    ADD_METHOD_TO(SystemController::setRolePermissions,
                  "/api/v1/system/roles/{role_id}/permissions", drogon::Put);
    ADD_METHOD_TO(SystemController::createRole, "/api/v1/system/roles", drogon::Post);
    ADD_METHOD_TO(SystemController::deleteRole, "/api/v1/system/roles/{role_id}",
                  drogon::Delete);
    ADD_METHOD_TO(SystemController::listSettings, "/api/v1/system/settings", drogon::Get);
    ADD_METHOD_TO(SystemController::getSetting, "/api/v1/system/settings/{key}", drogon::Get);
    ADD_METHOD_TO(SystemController::upsertSetting, "/api/v1/system/settings/{key}", drogon::Put);
    ADD_METHOD_TO(SystemController::getAdvanced, "/api/v1/system/advanced", drogon::Get);
    ADD_METHOD_TO(SystemController::putAdvanced, "/api/v1/system/advanced", drogon::Put);
    ADD_METHOD_TO(SystemController::resetAdvanced, "/api/v1/system/advanced/reset", drogon::Post);
    ADD_METHOD_TO(SystemController::exportAdvanced, "/api/v1/system/advanced/export",
                  drogon::Get);
    ADD_METHOD_TO(SystemController::importAdvanced, "/api/v1/system/advanced/import",
                  drogon::Post);
    ADD_METHOD_TO(SystemController::retentionPreview,
                  "/api/v1/system/advanced/retention/preview", drogon::Post);
    ADD_METHOD_TO(SystemController::retentionRun, "/api/v1/system/advanced/retention/run",
                  drogon::Post);
    ADD_METHOD_TO(SystemController::securityCheck, "/api/v1/system/security-check",
                  drogon::Post);
    ADD_METHOD_TO(SystemController::getNetwork, "/api/v1/system/network", drogon::Get);
    ADD_METHOD_TO(SystemController::putNetwork, "/api/v1/system/network", drogon::Put);
    ADD_METHOD_TO(SystemController::testNetwork, "/api/v1/system/network/test", drogon::Post);
    ADD_METHOD_TO(SystemController::networkDns, "/api/v1/system/network/dns", drogon::Post);
    ADD_METHOD_TO(SystemController::networkGateways, "/api/v1/system/network/gateways",
                  drogon::Post);
    ADD_METHOD_TO(SystemController::listAuditLogs, "/api/v1/system/audit-logs", drogon::Get);
    ADD_METHOD_TO(SystemController::exportAudit, "/api/v1/system/audit/export", drogon::Get);
    ADD_METHOD_TO(SystemController::listComponents, "/api/v1/system/components", drogon::Get);
    ADD_METHOD_TO(SystemController::runtimeMetrics, "/api/v1/system/metrics", drogon::Get);
    METHOD_LIST_END

    void readModules(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listUsers(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createUser(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void updateUser(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                    const std::string &user_id);
    void setUserRoles(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                      const std::string &user_id);
    void deleteUser(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                    const std::string &user_id);
    void listRoles(const drogon::HttpRequestPtr &req,
                   std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listPermissions(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listRolePermissions(const drogon::HttpRequestPtr &req,
                             std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void setRolePermissions(const drogon::HttpRequestPtr &req,
                            std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                            const std::string &role_id);
    void createRole(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void deleteRole(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                    const std::string &role_id);
    void listSettings(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getSetting(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                    const std::string &key);
    void upsertSetting(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                       const std::string &key);
    void getAdvanced(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void putAdvanced(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void resetAdvanced(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void exportAdvanced(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importAdvanced(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void retentionPreview(const drogon::HttpRequestPtr &req,
                          std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void retentionRun(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void securityCheck(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getNetwork(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void putNetwork(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void testNetwork(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void networkDns(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void networkGateways(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listAuditLogs(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void exportAudit(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listComponents(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void runtimeMetrics(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
