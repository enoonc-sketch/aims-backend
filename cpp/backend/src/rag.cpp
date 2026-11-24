// RAG 2.0 hybrid retrieval — see rag.h.
#include "rag.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>
#include <set>
#include <sstream>

#include "ai_cores.h"
#include "llm_engine.h"
#include "logger.h"
#include "ts_profiler.h"

namespace aims::rag {
namespace {

constexpr int kRrfRecallMul = 6;
constexpr int kRrfRecallMin = 30;
constexpr int kRrfTop = 15;

// ---- UTF-8 helpers -------------------------------------------------------
// Decode one code point; returns bytes consumed (0 on invalid).
size_t utf8_decode(const std::string &s, size_t i, uint32_t &cp) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { cp = c; return 1; }
    if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
        cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
        return 2;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
        cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
             (static_cast<unsigned char>(s[i + 2]) & 0x3F);
        return 3;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
        cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
             ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
             (static_cast<unsigned char>(s[i + 3]) & 0x3F);
        return 4;
    }
    cp = 0xFFFD;
    return 1;
}

bool is_alnum_cp(uint32_t cp) {
    return (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z');
}
bool is_cjk_cp(uint32_t cp) { return cp >= 0x4E00 && cp <= 0x9FFF; }
bool is_space_cp(uint32_t cp) {
    return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == 0x3000;
}

std::string lower_ascii(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string random_hex(size_t n) {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<int> dist(0, 15);
    static const char hex[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < n; ++i) out.push_back(hex[dist(gen)]);
    return out;
}

bool has_fts_table(db::Db &db) {
    auto row = db.query_one(
        "SELECT 1 FROM sqlite_master WHERE type='table' AND name='knowledge_chunks_fts'");
    return row.has_value();
}

std::string json_escape(const std::string &s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(c);
                }
        }
    }
    return out;
}

std::string join_csv(const std::vector<std::string> &items, const std::string &sep = ", ") {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += sep;
        out += items[i];
    }
    return out;
}

// Column helpers over a db::Row (vector<optional<string>>).
std::optional<std::string> col(const db::Row &r, size_t i) {
    return i < r.size() ? r[i] : std::nullopt;
}
int64_t col_i64(const db::Row &r, size_t i, int64_t def = 0) {
    auto v = col(r, i);
    if (!v) return def;
    try {
        return std::stoll(*v);
    } catch (...) {
        return def;
    }
}
double col_f64(const db::Row &r, size_t i, double def = 1.0) {
    auto v = col(r, i);
    if (!v) return def;
    try {
        return std::stod(*v);
    } catch (...) {
        return def;
    }
}

Chunk row_to_chunk(const db::Row &r) {
    Chunk c;
    c.id = col_i64(r, 0);
    c.document_id = col_i64(r, 1);
    c.chunk_index = static_cast<int>(col_i64(r, 2));
    c.content = col(r, 3).value_or("");
    if (auto emb = col(r, 4); emb && !emb->empty()) {
        try {
            auto j = nlohmann::json::parse(*emb);
            if (j.is_array()) {
                std::vector<float> v;
                for (const auto &x : j) v.push_back(x.get<float>());
                c.embedding = v;
            }
        } catch (...) {
        }
    }
    c.device_family = col(r, 5);
    c.device_model = col(r, 6);
    c.component = col(r, 7);
    c.alarm_code = col(r, 8);
    c.fault_type = col(r, 9);
    c.symptom = col(r, 10);
    c.cause = col(r, 11);
    c.solution = col(r, 12);
    c.document_source = col(r, 13);
    c.document_version = col(r, 14);
    c.applicable_condition = col(r, 15);
    c.authority_weight = col_f64(r, 16, 1.0);
    c.is_active = static_cast<int>(col_i64(r, 17, 1));
    return c;
}

constexpr const char *kChunkSql =
    "SELECT c.id, c.document_id, c.chunk_index, c.content, c.embedding, c.device_family, "
    "c.device_model, c.component, c.alarm_code, c.fault_type, c.symptom, c.cause, c.solution, "
    "c.document_source, c.document_version, c.applicable_condition, c.authority_weight, "
    "c.is_active, d.title FROM knowledge_chunks c "
    "JOIN knowledge_documents d ON d.id = c.document_id WHERE c.is_active = 1 ";

// Optional per-channel rank maps keyed by chunk id (1-based ranks).
using RankMap = std::map<int64_t, int>;

RankMap rank_top(std::vector<std::pair<int64_t, double>> scored, int recall) {
    std::stable_sort(scored.begin(), scored.end(),
                     [](const auto &a, const auto &b) {
                         if (a.second != b.second) return a.second > b.second;
                         return a.first < b.first;
                     });
    RankMap out;
    for (int i = 0; i < static_cast<int>(scored.size()) && i < recall; ++i)
        out[scored[i].first] = i + 1;
    return out;
}

std::string vec_to_pg(const std::vector<float> &v) {
    std::ostringstream ss;
    ss << "[";
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) ss << ",";
        ss << tsprof::py_float_str(v[i]);
    }
    ss << "]";
    return ss.str();
}

std::string system_rag_prompt(const std::string &models_dir) {
    auto path = ai_cores::find_core_file(models_dir, "rag_prompts.json");
    if (!path) return "";
    std::ifstream in(*path);
    if (!in) return "";
    try {
        nlohmann::json j = nlohmann::json::parse(in);
        if (j.contains("system_rag") && j["system_rag"].is_string())
            return j["system_rag"].get<std::string>();
    } catch (...) {
    }
    return "";
}

}  // namespace

// ---- pure helpers ---------------------------------------------------------

std::vector<std::string> tokenize(const std::string &text) {
    // Python regex [a-zA-Z0-9\u4e00-\u9fff]+, lowercased, length > 1.
    // ASCII alnum and CJK are the SAME token class: "2000甲烷" is one token.
    std::vector<std::string> out;
    std::string cur;
    size_t cur_len = 0;  // code-point length of `cur`
    auto flush = [&]() {
        if (!cur.empty()) {
            if (cur_len > 1) out.push_back(lower_ascii(cur));
            cur.clear();
            cur_len = 0;
        }
    };
    size_t i = 0;
    while (i < text.size()) {
        uint32_t cp = 0;
        size_t n = utf8_decode(text, i, cp);
        if (is_alnum_cp(cp) || is_cjk_cp(cp)) {
            cur.append(text.substr(i, n));
            ++cur_len;
        } else {
            flush();
        }
        i += n;
    }
    flush();
    return out;
}

std::map<std::string, double> bow(const std::string &text) {
    std::map<std::string, double> counts;
    for (const auto &t : tokenize(text)) counts[t] += 1.0;
    double norm = 0;
    for (const auto &kv : counts) norm += kv.second * kv.second;
    norm = std::sqrt(norm);
    if (norm == 0) return counts;
    for (auto &kv : counts) kv.second /= norm;
    return counts;
}

double bow_cosine(const std::map<std::string, double> &a,
                  const std::map<std::string, double> &b) {
    double dot = 0;
    for (const auto &kv : a) {
        auto it = b.find(kv.first);
        if (it != b.end()) dot += kv.second * it->second;
    }
    return dot;
}

double vec_cosine(const std::vector<float> &a, const std::vector<float> &b) {
    if (a.size() != b.size() || a.empty()) return 0.0;
    double dot = 0, na = 0, nb = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += static_cast<double>(a[i]) * b[i];
        na += static_cast<double>(a[i]) * a[i];
        nb += static_cast<double>(b[i]) * b[i];
    }
    if (na == 0 || nb == 0) return 0.0;
    return dot / (std::sqrt(na) * std::sqrt(nb));
}

std::optional<std::string> fts_match_expr(const std::string &query, int max_terms) {
    // Whitespace-stripped query, 3-character sliding windows.
    std::vector<uint32_t> cps;
    size_t i = 0;
    while (i < query.size()) {
        uint32_t cp = 0;
        size_t n = utf8_decode(query, i, cp);
        if (!is_space_cp(cp)) cps.push_back(cp);
        i += n;
    }
    std::set<std::string> terms;
    // Re-encode windows as UTF-8.
    auto encode = [](uint32_t cp, std::string &out) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    };
    for (size_t k = 0; k + 3 <= cps.size() && static_cast<int>(terms.size()) < max_terms; ++k) {
        std::string w;
        for (size_t j = 0; j < 3; ++j) encode(cps[k + j], w);
        terms.insert(w);
    }
    // Whole Latin tokens of length >= 3.
    std::string cur;
    auto flush_latin = [&]() {
        if (cur.size() >= 3) terms.insert(lower_ascii(cur));
        cur.clear();
    };
    for (char c : query) {
        bool alnum = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (alnum) {
            cur.push_back(c);
        } else {
            flush_latin();
        }
    }
    flush_latin();
    if (terms.empty()) return std::nullopt;
    std::vector<std::string> parts;
    for (const auto &t : terms) parts.push_back("\"" + t + "\"");
    return join_csv(parts, " OR ");
}

double rrf(std::optional<int> rank, double weight) {
    if (!rank) return 0.0;
    return weight / (kRrfK + static_cast<double>(*rank));
}

// ---- domain reranker ------------------------------------------------------

std::vector<Hit> domain_rerank(std::vector<Hit> hits,
                               const std::optional<std::string> &device_model,
                               const std::optional<std::string> &component,
                               const std::optional<std::string> &alarm_code) {
    for (auto &h : hits) {
        double score = h.rrf_score * 100.0;
        std::vector<std::string> reasons;
        if (device_model && h.chunk.device_model && *h.chunk.device_model == *device_model) {
            score *= 1.35;
            reasons.push_back("model_match");
        } else if (device_model) {
            score *= 0.65;
            reasons.push_back("model_mismatch");
        }
        if (alarm_code && h.chunk.alarm_code && *h.chunk.alarm_code == *alarm_code) {
            score *= 1.40;
            reasons.push_back("alarm_match");
        }
        if (component && h.chunk.component && *h.chunk.component == *component) {
            score *= 1.20;
            reasons.push_back("component_match");
        }
        if (h.chunk.solution && !h.chunk.solution->empty()) {
            score *= 1.15;
            reasons.push_back("has_solution");
        }
        score *= h.chunk.authority_weight;
        h.rerank_score = tsprof::py_round(score, 4);
        h.rerank_reasons = reasons;
    }
    std::stable_sort(hits.begin(), hits.end(),
                     [](const Hit &a, const Hit &b) { return a.rerank_score > b.rerank_score; });
    return hits;
}

// ---- PostgreSQL -----------------------------------------------------------

std::string pg_rrf_sql() {
    return R"SQL(
    WITH vector_search AS (
      SELECT id,
             ROW_NUMBER() OVER (ORDER BY embedding <=> CAST(? AS vector)) AS rn
        FROM knowledge_chunks
       WHERE (? IS NULL OR device_family IS NULL OR device_family = ?)
         AND ? IS NOT NULL
         AND embedding IS NOT NULL
       ORDER BY embedding <=> CAST(? AS vector)
       LIMIT ?
    ),
    lexical_search AS (
      SELECT id,
             ROW_NUMBER() OVER (ORDER BY similarity(plain_text, ? ) DESC, id) AS rn
        FROM knowledge_chunks
       WHERE is_active = 1
         AND (? IS NULL OR device_family IS NULL OR device_family = ?)
         AND (similarity(plain_text, ? ) > 0.05 OR plain_text ILIKE ?)
       ORDER BY similarity(plain_text, ? ) DESC, id
       LIMIT ?
    ),
    meta_search AS (
      SELECT id,
             ROW_NUMBER() OVER (
               ORDER BY (CASE WHEN alarm_code = ? THEN 10 ELSE 0 END
                       + CASE WHEN device_model = ? THEN 5 ELSE 0 END
                       + CASE WHEN component = ? THEN 3 ELSE 0 END) DESC,
                        id
             ) AS rn
        FROM knowledge_chunks
       WHERE is_active = 1
         AND (? IS NULL OR device_family IS NULL OR device_family = ?)
         AND (alarm_code = ? OR device_model = ? OR component = ?)
       ORDER BY (CASE WHEN alarm_code = ? THEN 10 ELSE 0 END
               + CASE WHEN device_model = ? THEN 5 ELSE 0 END
               + CASE WHEN component = ? THEN 3 ELSE 0 END) DESC, id
       LIMIT ?
    )
    SELECT c.id AS chunk_id, c.title, c.content, c.embedding, c.device_family,
           c.device_model, c.component, c.alarm_code, c.fault_type, c.symptom,
           c.cause, c.solution, c.document_source, c.document_version,
           c.applicable_condition, c.authority_weight,
           (COALESCE(1.2 / (60 + v.rn), 0)
          + COALESCE(1.0 / (60 + l.rn), 0)
          + COALESCE(1.5 / (60 + m.rn), 0)) AS rrf_score,
           v.rn AS vector_rank, l.rn AS lexical_rank, m.rn AS meta_rank
      FROM knowledge_chunks c
 LEFT JOIN vector_search v ON v.id = c.id
 LEFT JOIN lexical_search l ON l.id = c.id
 LEFT JOIN meta_search m ON m.id = c.id
     WHERE (v.rn IS NOT NULL OR l.rn IS NOT NULL OR m.rn IS NOT NULL)
       AND c.is_active = 1
  ORDER BY rrf_score DESC, c.id
)SQL";
}

bool pg_embedding_is_vector(db::Db &db) {
    auto row = db.query_one(
        "SELECT udt_name FROM information_schema.columns "
        "WHERE table_name = 'knowledge_chunks' AND column_name = 'embedding'");
    if (!row || !(*row)[0]) return false;
    return *(*row)[0] == "vector";
}

// ---- application-layer hybrid ---------------------------------------------

namespace {

struct AppLayerResult {
    std::vector<Hit> hits;
    nlohmann::json debug;
};

std::optional<std::map<int64_t, double>> sqlite_fts_candidates(db::Db &db,
                                                               const std::string &query,
                                                               int recall) {
    if (!db.is_sqlite()) return std::nullopt;
    auto expr = fts_match_expr(query);
    if (!expr) return std::nullopt;
    if (!has_fts_table(db)) return std::nullopt;
    auto rows = db.query(
        "SELECT rowid FROM knowledge_chunks_fts WHERE knowledge_chunks_fts MATCH ? "
        "ORDER BY bm25(knowledge_chunks_fts) LIMIT ?",
        {*expr, std::to_string(recall)});
    std::map<int64_t, double> out;
    int n = static_cast<int>(rows.size());
    for (int i = 0; i < n; ++i) {
        if (rows[i].empty() || !rows[i][0]) continue;
        try {
            out[std::stoll(*rows[i][0])] = 1.0 - 0.5 * static_cast<double>(i) / n;
        } catch (...) {
        }
    }
    return out;
}

std::map<int64_t, int> meta_channel_ids(db::Db &db, const Filters &f, int recall) {
    if (!f.device_model && !f.component && !f.alarm_code) return {};
    std::string sql =
        "SELECT id FROM knowledge_chunks WHERE is_active = 1 AND "
        "(CASE WHEN alarm_code = ? THEN 10 ELSE 0 END "
        "+ CASE WHEN device_model = ? THEN 5 ELSE 0 END "
        "+ CASE WHEN component = ? THEN 3 ELSE 0 END) > 0 "
        "ORDER BY (CASE WHEN alarm_code = ? THEN 10 ELSE 0 END "
        "+ CASE WHEN device_model = ? THEN 5 ELSE 0 END "
        "+ CASE WHEN component = ? THEN 3 ELSE 0 END) DESC, id LIMIT ?";
    std::string alarm = f.alarm_code.value_or("");
    std::string model = f.device_model.value_or("");
    std::string comp = f.component.value_or("");
    auto rows = db.query(sql, {alarm, model, comp, alarm, model, comp, std::to_string(recall)});
    std::map<int64_t, int> out;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].empty() || !rows[i][0]) continue;
        try {
            out[std::stoll(*rows[i][0])] = static_cast<int>(i) + 1;
        } catch (...) {
        }
    }
    return out;
}

AppLayerResult app_layer_hybrid(db::Db &db, const std::string &query, int limit,
                                const std::optional<std::vector<float>> &query_embedding,
                                const Filters &f) {
    int recall = std::max(limit * kRrfRecallMul, kRrfRecallMin);
    auto fts_scores = sqlite_fts_candidates(db, query, recall);
    RankMap fts_ranks;
    if (fts_scores) {
        std::vector<std::pair<int64_t, double>> scored(fts_scores->begin(), fts_scores->end());
        fts_ranks = rank_top(scored, recall);
    }
    RankMap meta_ranks = meta_channel_ids(db, f, recall);

    std::set<int64_t> pool_ids;
    for (const auto &kv : fts_ranks) pool_ids.insert(kv.first);
    for (const auto &kv : meta_ranks) pool_ids.insert(kv.first);

    std::string fam_cond;
    std::vector<std::string> fam_params;
    if (f.device_family) {
        fam_cond = " AND (c.device_family = ? OR c.device_family IS NULL) ";
        fam_params.push_back(*f.device_family);
    }
    auto load_rows = [&](const std::set<int64_t> *pool) {
        std::string sql = kChunkSql + fam_cond;
        db::Params params;
        for (const auto &p : fam_params) params.push_back(p);
        if (pool) {
            sql += " AND c.id IN (";
            bool first = true;
            for (int64_t id : *pool) {
                if (!first) sql += ",";
                sql += "?";
                first = false;
                params.push_back(std::to_string(id));
            }
            sql += ") ";
        }
        sql += " ORDER BY c.id";
        return db.query(sql, params);
    };

    auto rows = pool_ids.empty() ? std::vector<db::Row>{} : load_rows(&pool_ids);
    if (rows.empty()) rows = load_rows(nullptr);  // full-scan fallback
    if (rows.empty()) return {};

    std::vector<std::pair<Chunk, std::string>> loaded;
    for (const auto &r : rows) {
        Chunk c = row_to_chunk(r);
        std::string title = col(r, 18).value_or("");
        loaded.emplace_back(std::move(c), title);
    }

    RankMap vector_ranks, bow_ranks;
    if (query_embedding) {
        std::vector<std::pair<int64_t, double>> scored;
        for (const auto &p : loaded) {
            if (!p.first.embedding) continue;
            double sim = vec_cosine(*query_embedding, *p.first.embedding);
            if (sim > 0) scored.emplace_back(p.first.id, sim);
        }
        vector_ranks = rank_top(scored, recall);
    }
    {
        auto q_bow = bow(query);
        std::string q_lower = lower_ascii(query);
        std::vector<std::pair<int64_t, double>> scored;
        for (const auto &p : loaded) {
            double s = bow_cosine(q_bow, bow(p.first.content));
            std::string c_lower = lower_ascii(p.first.content);
            if (c_lower.find(q_lower) != std::string::npos) s += 0.25;
            if (s > 0) scored.emplace_back(p.first.id, s);
        }
        bow_ranks = rank_top(scored, recall);
    }

    std::vector<Hit> hits;
    for (const auto &p : loaded) {
        int64_t id = p.first.id;
        auto v = vector_ranks.find(id);
        auto l = fts_ranks.find(id);
        auto b = bow_ranks.find(id);
        auto m = meta_ranks.find(id);
        double score = rrf(v == vector_ranks.end() ? std::nullopt : std::optional<int>(v->second),
                           kWeightVector) +
                       rrf(l == fts_ranks.end() ? std::nullopt : std::optional<int>(l->second),
                           kWeightLexical) +
                       rrf(b == bow_ranks.end() ? std::nullopt : std::optional<int>(b->second),
                           kWeightBow) +
                       rrf(m == meta_ranks.end() ? std::nullopt : std::optional<int>(m->second),
                           kWeightMeta);
        if (score <= 0) continue;
        Hit h;
        h.chunk = p.first;
        h.title = p.second;
        h.rrf_score = tsprof::py_round(score, 6);
        if (v != vector_ranks.end()) h.vector_rank = v->second;
        if (l != fts_ranks.end()) h.lexical_rank = l->second;
        if (b != bow_ranks.end()) h.bow_rank = b->second;
        if (m != meta_ranks.end()) h.meta_rank = m->second;
        hits.push_back(std::move(h));
    }
    std::stable_sort(hits.begin(), hits.end(),
                     [](const Hit &a, const Hit &b) {
                         if (a.rrf_score != b.rrf_score) return a.rrf_score > b.rrf_score;
                         return a.chunk.id < b.chunk.id;
                     });

    AppLayerResult res;
    res.hits = hits;
    nlohmann::json dbg;
    auto rank_list = [](const RankMap &m) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto &kv : m) arr.push_back({{"id", kv.first}, {"rank", kv.second}});
        return arr;
    };
    dbg["vector_hits"] = rank_list(vector_ranks);
    nlohmann::json lex = nlohmann::json::array();
    for (const auto &kv : fts_ranks)
        lex.push_back({{"id", kv.first}, {"rank", kv.second}, {"channel", "fts"}});
    for (const auto &kv : bow_ranks)
        lex.push_back({{"id", kv.first}, {"rank", kv.second}, {"channel", "bow"}});
    dbg["lexical_hits"] = lex;
    dbg["meta_hits"] = rank_list(meta_ranks);
    dbg["pool_size"] = static_cast<int64_t>(pool_ids.size());
    dbg["loaded"] = static_cast<int64_t>(loaded.size());
    res.debug = dbg;
    return res;
}

void persist_trace_impl(db::Db &db, const std::string &trace_id, const std::string &query,
                        const Filters &f, const nlohmann::json &dbg,
                        const std::vector<Hit> &rrf_hits, const std::vector<Hit> &reranked,
                        double latency_ms, std::optional<int64_t> user_id,
                        std::optional<int64_t> device_id) {
    auto top15 = [](const std::vector<Hit> &hits) {
        nlohmann::json arr = nlohmann::json::array();
        for (size_t i = 0; i < hits.size() && i < 15; ++i) {
            const Hit &h = hits[i];
            nlohmann::json item;
            item["chunk_id"] = h.chunk.id;
            item["document_id"] = h.chunk.document_id;
            item["title"] = h.title;
            item["content"] = h.chunk.content.substr(0, 500);
            item["score"] = h.rrf_score;
            item["rerank_score"] = h.rerank_score;
            item["rerank_reasons"] = h.rerank_reasons;
            arr.push_back(item);
        }
        return arr;
    };
    nlohmann::json filter_conditions;
    filter_conditions["device_family"] =
        f.device_family ? nlohmann::json(*f.device_family) : nlohmann::json(nullptr);
    filter_conditions["device_model"] =
        f.device_model ? nlohmann::json(*f.device_model) : nlohmann::json(nullptr);
    filter_conditions["component"] =
        f.component ? nlohmann::json(*f.component) : nlohmann::json(nullptr);
    filter_conditions["alarm_code"] =
        f.alarm_code ? nlohmann::json(*f.alarm_code) : nlohmann::json(nullptr);
    db.exec_params(
        "INSERT INTO rag_retrieval_traces (trace_id, user_id, device_id, query_text, "
        "filter_conditions, vector_candidates, lexical_candidates, rrf_candidates, "
        "reranked_results, latency_ms) VALUES (?,?,?,?,?,?,?,?,?,?)",
        {trace_id, user_id ? std::optional<std::string>(std::to_string(*user_id)) : std::nullopt,
         device_id ? std::optional<std::string>(std::to_string(*device_id)) : std::nullopt, query,
         filter_conditions.dump(), dbg.value("vector_hits", nlohmann::json::array()).dump(),
         dbg.value("lexical_hits", nlohmann::json::array()).dump(), top15(rrf_hits).dump(),
         top15(reranked).dump(), std::to_string(static_cast<int64_t>(std::llround(latency_ms)))});
}

}  // namespace

// ---- public search ----------------------------------------------------------

std::optional<std::vector<std::vector<float>>> embed_texts(
    db::Db &db, const Settings &settings, const std::vector<std::string> &texts) {
    auto out = llm::embed_local(db, settings, texts);
    if (!out) return std::nullopt;
    return out;
}

std::pair<std::vector<std::tuple<Chunk, std::string, double>>, std::string> search_hybrid(
    db::Db &db, const std::string &query, int limit,
    const std::optional<std::vector<float>> &query_embedding, const Filters &filters,
    std::optional<int64_t> user_id, std::optional<int64_t> device_id, bool persist_trace) {
    auto t0 = std::chrono::steady_clock::now();
    std::string trace_id = "rag_" + random_hex(16);
    std::vector<Hit> hits;
    nlohmann::json dbg = nlohmann::json::object();

    bool use_pg = !db.is_sqlite() && pg_embedding_is_vector(db) &&
                  (query_embedding || filters.device_model || filters.component ||
                   filters.alarm_code);
    if (use_pg) {
        // Db::query never throws: a failed query returns {} and sets
        // last_error(). Detect failure by comparing before/after.
        std::string err_before = db.last_error();
        std::string vec = query_embedding ? vec_to_pg(*query_embedding) : "";
            std::string recall = std::to_string(std::max(limit * kRrfRecallMul, kRrfRecallMin));
            std::string like_pat = "%" + query + "%";
            std::string fam = filters.device_family.value_or("");
            std::string alarm = filters.alarm_code.value_or("");
            std::string model = filters.device_model.value_or("");
            std::string comp = filters.component.value_or("");
            // Positional parameter order follows the '?' placeholders in
            // pg_rrf_sql() (named binds in Python repeat the same value):
            // vector: vec, fam, fam, vec, vec, recall
            // lexical: query, fam, fam, query, like_pat, query, recall
            // meta: alarm, model, comp, fam, fam, alarm, model, comp,
            //       alarm, model, comp, recall
            std::optional<std::string> vec_param =
                query_embedding ? std::optional<std::string>(vec) : std::nullopt;
            std::vector<std::optional<std::string>> params = {
                vec_param, fam, fam, vec_param, vec_param, recall,
                query, fam, fam, query, like_pat, query, recall,
                alarm, model, comp, fam, fam, alarm, model, comp, alarm, model, comp, recall,
            };
            auto rows = db.query(pg_rrf_sql(), params);
            if (db.last_error() != err_before) {
                db.rollback();
                log::warn("rag", "PG hybrid SQL failed — falling back to application-layer RRF");
                auto res = app_layer_hybrid(db, query, limit, query_embedding, filters);
                hits = res.hits;
                dbg = res.debug;
            } else {
            for (const auto &r : rows) {
                Chunk c;
                c.id = col_i64(r, 0);
                c.content = col(r, 2).value_or("");
                if (auto emb = col(r, 3); emb && !emb->empty()) {
                    try {
                        auto j = nlohmann::json::parse(*emb);
                        if (j.is_array()) {
                            std::vector<float> v;
                            for (const auto &x : j) v.push_back(x.get<float>());
                            c.embedding = v;
                        }
                    } catch (...) {
                    }
                }
                c.device_family = col(r, 4);
                c.device_model = col(r, 5);
                c.component = col(r, 6);
                c.alarm_code = col(r, 7);
                c.fault_type = col(r, 8);
                c.symptom = col(r, 9);
                c.cause = col(r, 10);
                c.solution = col(r, 11);
                c.document_source = col(r, 12);
                c.document_version = col(r, 13);
                c.applicable_condition = col(r, 14);
                c.authority_weight = col_f64(r, 15, 1.0);
                Hit h;
                h.chunk = c;
                h.title = col(r, 1).value_or("");
                h.rrf_score = col_f64(r, 16, 0.0);
                if (auto v = col(r, 17); v) h.vector_rank = std::stoi(*v);
                if (auto v = col(r, 18); v) h.lexical_rank = std::stoi(*v);
                if (auto v = col(r, 19); v) h.meta_rank = std::stoi(*v);
                hits.push_back(std::move(h));
            }
            dbg["vector_hits"] = nlohmann::json::array();
            dbg["lexical_hits"] = nlohmann::json::array();
            dbg["meta_hits"] = nlohmann::json::array();
            dbg["pg_sql"] = true;
            }
    } else {
        auto res = app_layer_hybrid(db, query, limit, query_embedding, filters);
        hits = res.hits;
        dbg = res.debug;
    }

    auto reranked = domain_rerank(hits, filters.device_model, filters.component,
                                  filters.alarm_code);
    if (static_cast<int>(reranked.size()) > limit)
        reranked.resize(static_cast<size_t>(limit));

    double latency_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                            .count();
    if (persist_trace) {
        try {
            persist_trace_impl(db, trace_id, query, filters, dbg, hits, reranked, latency_ms,
                               user_id, device_id);
        } catch (...) {
            log::warn("rag", "failed to persist RAG retrieval trace " + trace_id);
        }
    }

    std::vector<std::tuple<Chunk, std::string, double>> out;
    for (const auto &h : reranked)
        out.emplace_back(h.chunk, h.title, tsprof::py_round(h.rerank_score / 100.0, 6));
    return {out, trace_id};
}

std::vector<std::tuple<Chunk, std::string, double>> search_chunks(
    db::Db &db, const std::string &query, int limit,
    const std::optional<std::vector<float>> &query_embedding) {
    auto [hits, _] = search_hybrid(db, query, limit, query_embedding);
    return hits;
}

std::string build_rag_context(
    const std::vector<std::tuple<Chunk, std::string, double>> &hits) {
    std::vector<std::string> parts;
    for (size_t i = 0; i < hits.size(); ++i) {
        const auto &[chunk, title, score] = hits[i];
        std::ostringstream ss;
        ss << "[" << (i + 1) << "] (" << title << ", score=" << tsprof::py_float_str(score)
           << ")\n"
           << chunk.content;
        parts.push_back(ss.str());
    }
    return join_csv(parts, "\n\n");
}

std::string excerpt(const std::string &text, size_t n) {
    std::string out = text;
    // Strip whitespace runs to a single space.
    std::string cleaned;
    bool in_ws = false;
    for (char c : out) {
        bool ws = c == ' ' || c == '\n' || c == '\r' || c == '\t';
        if (ws) {
            if (!in_ws) cleaned.push_back(' ');
            in_ws = true;
        } else {
            cleaned.push_back(c);
            in_ws = false;
        }
    }
    if (cleaned.size() > n) cleaned = cleaned.substr(0, n) + "...";
    return cleaned;
}

std::vector<nlohmann::json> kb_search(db::Db &db, const Settings &settings,
                                      const std::string &query, int limit,
                                      std::optional<int64_t> device_id) {
    std::optional<std::vector<float>> embedding;
    try {
        auto vecs = embed_texts(db, settings, {query});
        if (vecs && !vecs->empty()) embedding = (*vecs)[0];
    } catch (...) {
        embedding = std::nullopt;
    }
    // NOTE: no rag_trace_id here — Python's studio_data.kb_search returns
    // {chunk_id, document_id, document_title, excerpt, score} only; the
    // trace lives on search_hybrid's return for callers that need it
    // (diagnosis_flow.kb_lookup builds its own hits with the trace).
    auto [hits, trace_id] = search_hybrid(db, query, limit, embedding, Filters{},
                                          std::nullopt, device_id);
    (void)trace_id;
    std::vector<nlohmann::json> out;
    for (const auto &[chunk, title, score] : hits) {
        if (score <= 0) continue;
        nlohmann::json item;
        item["chunk_id"] = chunk.id;
        item["document_id"] = chunk.document_id;
        item["document_title"] = title;
        item["excerpt"] = excerpt(chunk.content);
        item["score"] = tsprof::py_round(score, 4);
        out.push_back(item);
    }
    return out;
}

std::pair<std::string, std::vector<std::string>> rag_answer(
    db::Db &db, const Settings &settings, const std::string &question, int limit,
    const std::optional<std::string> &live_context) {
    std::optional<std::vector<float>> embedding;
    try {
        auto vecs = embed_texts(db, settings, {question});
        if (vecs && !vecs->empty()) embedding = (*vecs)[0];
    } catch (...) {
    }
    auto [hits, _trace] = search_hybrid(db, question, limit, embedding);
    std::vector<std::string> sources;
    for (const auto &[chunk, title, score] : hits)
        sources.push_back(title + "#chunk" + std::to_string(chunk.id));
    if (hits.empty() && !live_context) {
        return {"No relevant knowledge found in the knowledge base, so I cannot answer this "
                "question based on the knowledge base. Try rephrasing the question, using "
                "different keywords, or upload more relevant documents to the knowledge base.",
                {}};
    }
    std::string kb_context = hits.empty() ? "" : build_rag_context(hits);
    std::string prompt = "Question: " + question;
    if (!kb_context.empty()) prompt += "\n\nKnowledge base context:\n" + kb_context;
    if (live_context) prompt += "\n\nLive system context:\n" + *live_context;

    std::string system = system_rag_prompt(settings.models_dir);
    if (system.empty()) system = "You are a professional instrument maintenance assistant.";
    auto answer = llm::chat_local(db, settings, prompt, system);
    if (answer && !answer->empty()) return {*answer, sources};

    // Offline extractive fallback.
    if (hits.empty()) {
        return {"No relevant knowledge found in the knowledge base, so I cannot answer this "
                "question based on the knowledge base. Try rephrasing the question, using "
                "different keywords, or upload more relevant documents to the knowledge base.",
                {}};
    }
    std::vector<std::string> lines;
    for (const auto &[chunk, title, score] : hits)
        lines.push_back("[" + title + "] " + chunk.content);
    return {"Based on the knowledge base, the most relevant content is:\n\n" +
                join_csv(lines, "\n\n"),
            sources};
}

}  // namespace aims::rag
