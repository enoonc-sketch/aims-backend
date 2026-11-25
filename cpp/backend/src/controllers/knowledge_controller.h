// KnowledgeController — mirrors app/api/v1/knowledge.py:
//   GET  /api/v1/knowledge/documents
//   POST /api/v1/knowledge/documents
//   GET  /api/v1/knowledge/documents/{doc_id}
//   DELETE /api/v1/knowledge/documents/{doc_id}
//   GET  /api/v1/knowledge/documents/import/template
//   POST /api/v1/knowledge/documents/import
//   POST /api/v1/knowledge/chunks
//   GET  /api/v1/knowledge/documents/{doc_id}/chunks
//   GET  /api/v1/knowledge/search
//
// CSV import is fully implemented (utf-8-sig / GBK / utf-8, column
// auto-detection, embedding). .xlsx/.xls import is deferred to Stage 4
// file-import work: the endpoint returns a clear 400 telling the caller to
// save as .csv instead.
#pragma once

#include <drogon/HttpController.h>

namespace aims::http {

class KnowledgeController : public drogon::HttpController<KnowledgeController> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(KnowledgeController::listDocuments, "/api/v1/knowledge/documents",
                  drogon::Get);
    ADD_METHOD_TO(KnowledgeController::createDocument, "/api/v1/knowledge/documents",
                  drogon::Post);
    ADD_METHOD_TO(KnowledgeController::getDocument,
                  "/api/v1/knowledge/documents/{doc_id}", drogon::Get);
    ADD_METHOD_TO(KnowledgeController::deleteDocument,
                  "/api/v1/knowledge/documents/{doc_id}", drogon::Delete);
    ADD_METHOD_TO(KnowledgeController::importTemplate,
                  "/api/v1/knowledge/documents/import/template", drogon::Get);
    ADD_METHOD_TO(KnowledgeController::importDocuments,
                  "/api/v1/knowledge/documents/import", drogon::Post);
    ADD_METHOD_TO(KnowledgeController::createChunk, "/api/v1/knowledge/chunks",
                  drogon::Post);
    ADD_METHOD_TO(KnowledgeController::listChunks,
                  "/api/v1/knowledge/documents/{doc_id}/chunks", drogon::Get);
    ADD_METHOD_TO(KnowledgeController::searchKnowledge, "/api/v1/knowledge/search",
                  drogon::Get);
    METHOD_LIST_END

    void listDocuments(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createDocument(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void getDocument(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                     const std::string &doc_id);
    void deleteDocument(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                        const std::string &doc_id);
    void importTemplate(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void importDocuments(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void createChunk(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);
    void listChunks(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                    const std::string &doc_id);
    void searchKnowledge(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace aims::http
