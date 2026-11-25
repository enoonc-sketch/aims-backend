// RAG 2.0 hybrid retrieval — mirrors app/services/rag.py.
//
// Channels (SQLite / JSON-embedding deployments): FTS5 trigram (SQLite
// only) + bag-of-words + vector cosine (stored JSON embeddings are reused
// as-is — never recomputed) + metadata exact-match, fused by rank with
// Reciprocal Rank Fusion (k=60, weights vector 1.2 / lexical 1.0 /
// bow 0.8 / meta 1.5), then a domain reranker (model / alarm-code /
// component consistency, solution presence, authority weight). Every
// search persists a RagRetrievalTrace row.
//
// PostgreSQL + pgvector deployments run the same three-channel RRF in SQL
// (the exact SQL from _build_pg_rrf_sql, with <=> distance) and fall back
// to the application layer on any SQL problem. PG is not live-tested in
// this sandbox (see the stage-3 report).
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "config.h"
#include "db.h"

namespace aims::rag {

inline constexpr double kRrfK = 60.0;
inline constexpr double kWeightVector = 1.2;
inline constexpr double kWeightLexical = 1.0;
inline constexpr double kWeightBow = 0.8;
inline constexpr double kWeightMeta = 1.5;

struct Chunk {
    int64_t id = 0;
    int64_t document_id = 0;
    int chunk_index = 0;
    std::string content;
    std::optional<std::vector<float>> embedding;
    std::optional<std::string> device_family;
    std::optional<std::string> device_model;
    std::optional<std::string> component;
    std::optional<std::string> alarm_code;
    std::optional<std::string> fault_type;
    std::optional<std::string> symptom;
    std::optional<std::string> cause;
    std::optional<std::string> solution;
    std::optional<std::string> document_source;
    std::optional<std::string> document_version;
    std::optional<std::string> applicable_condition;
    double authority_weight = 1.0;
    int is_active = 1;
};

struct Hit {
    Chunk chunk;
    std::string title;
    double rrf_score = 0.0;
    double rerank_score = 0.0;
    std::vector<std::string> rerank_reasons;
    std::optional<int> vector_rank;
    std::optional<int> lexical_rank;
    std::optional<int> bow_rank;
    std::optional<int> meta_rank;
};

struct Filters {
    std::optional<std::string> device_family;
    std::optional<std::string> device_model;
    std::optional<std::string> component;
    std::optional<std::string> alarm_code;
};

// --- pure helpers (unit-testable) ---
std::vector<std::string> tokenize(const std::string &text);
std::map<std::string, double> bow(const std::string &text);
double bow_cosine(const std::map<std::string, double> &a,
                  const std::map<std::string, double> &b);
double vec_cosine(const std::vector<float> &a, const std::vector<float> &b);
std::optional<std::string> fts_match_expr(const std::string &query, int max_terms = 24);
double rrf(std::optional<int> rank, double weight);

// Domain reranker (mutates rerank_score / rerank_reasons, sorts desc).
std::vector<Hit> domain_rerank(std::vector<Hit> hits,
                               const std::optional<std::string> &device_model,
                               const std::optional<std::string> &component,
                               const std::optional<std::string> &alarm_code);

// The PostgreSQL three-channel RRF SQL (exact logic of
// _build_pg_rrf_sql, with '?' placeholders in place of the named binds).
std::string pg_rrf_sql();
// True when running on PostgreSQL AND knowledge_chunks.embedding is a real
// pgvector `vector` column (not JSON storage).
bool pg_embedding_is_vector(db::Db &db);

// Real embedding vectors: local GGUF embedding model first, then the
// OpenAI-compatible API, else nullopt (caller falls back to bag-of-words).
std::optional<std::vector<std::vector<float>>> embed_texts(
    db::Db &db, const Settings &settings, const std::vector<std::string> &texts);

// Hybrid search. Returns (hits, trace_id) where each hit keeps the legacy
// (chunk, document_title, score) shape; score is the rerank score scaled
// back to the RRF magnitude (rerank_score / 100).
std::pair<std::vector<std::tuple<Chunk, std::string, double>>, std::string> search_hybrid(
    db::Db &db, const std::string &query, int limit = 5,
    const std::optional<std::vector<float>> &query_embedding = std::nullopt,
    const Filters &filters = Filters{}, std::optional<int64_t> user_id = std::nullopt,
    std::optional<int64_t> device_id = std::nullopt, bool persist_trace = true);

// Legacy entry point — delegates to search_hybrid without metadata filters.
std::vector<std::tuple<Chunk, std::string, double>> search_chunks(
    db::Db &db, const std::string &query, int limit = 5,
    const std::optional<std::vector<float>> &query_embedding = std::nullopt);

std::string build_rag_context(
    const std::vector<std::tuple<Chunk, std::string, double>> &hits);

// Top knowledge-base chunks for `query` (never throws). Each item:
// {chunk_id, document_id, document_title, excerpt, score} (no trace —
// Python's studio_data.kb_search has the same shape).
std::vector<nlohmann::json> kb_search(db::Db &db, const Settings &settings,
                                      const std::string &query, int limit = 3,
                                      std::optional<int64_t> device_id = std::nullopt);

// Retrieve relevant chunks and produce an answer (real local LLM first,
// then the external API, else an offline extractive summary).
// Returns (answer, sources).
std::pair<std::string, std::vector<std::string>> rag_answer(
    db::Db &db, const Settings &settings, const std::string &question, int limit = 5,
    const std::optional<std::string> &live_context = std::nullopt);

std::string excerpt(const std::string &text, size_t n = 240);

}  // namespace aims::rag
