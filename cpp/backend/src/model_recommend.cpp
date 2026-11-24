// model_recommend — see model_recommend.h.
#include "model_recommend.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>

#include "ai_cores.h"
#include "llm_engine.h"
#include "system_info.h"
#include "ts_profiler.h"

namespace aims::recommend {
namespace {

std::vector<int> ver_tuple(const std::optional<std::string> &v) {
    std::vector<int> out;
    if (!v) return out;
    std::string cur;
    auto flush = [&] {
        if (!cur.empty()) {
            out.push_back(std::stoi(cur));
            cur.clear();
        }
    };
    for (char c : *v) {
        if (std::isdigit(static_cast<unsigned char>(c)))
            cur += c;
        else
            flush();
        if (out.size() >= 3) break;
    }
    flush();
    while (out.size() < 3) out.push_back(0);
    return out;
}

std::optional<bool> engine_ok(const std::string &min_version,
                              const std::optional<std::string> &installed) {
    if (min_version.empty()) return true;
    if (!installed) return std::nullopt;
    return ver_tuple(installed) >= ver_tuple(min_version);
}

double params_to_billions(const std::optional<std::string> &params) {
    if (!params || params->empty()) return 0.0;
    std::string s = *params;
    for (char &c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    while (!s.empty() && s.back() == 'B') s.pop_back();
    try {
        return std::stod(s);
    } catch (...) {
        return 0.0;
    }
}

std::string ram_fit(double required_gb, double available_gb) {
    if (available_gb <= 0) return "unknown";
    if (required_gb <= available_gb * kComfortableHeadroom) return "comfortable";
    if (required_gb <= available_gb * kTightHeadroom) return "tight";
    return "insufficient";
}

std::string speed_label(const std::optional<std::string> &params, int cpu_cores,
                        bool gpu_detected) {
    if (gpu_detected) return "fast";
    double b = params_to_billions(params);
    if (b <= 0) return "fast";
    if (b <= 2) return "fast";
    if (b <= 4) return cpu_cores >= 4 ? "fast" : "medium";
    if (cpu_cores >= 8) return "medium";
    return "slow";
}

nlohmann::json evaluate_entry(const ai_cores::ManifestEntry &entry, bool row_present,
                              bool active, const nlohmann::json &sys_info,
                              const std::string &lang,
                              const std::optional<std::string> &installed_llama_cpp) {
    int64_t size_bytes = entry.has_size_hint ? entry.size_bytes_hint : 0;
    double size_gb = size_bytes / 1e9;
    double required_gb = tsprof::py_round(size_gb * kRamOverheadFactor, 2);
    std::string fit = ram_fit(required_gb, sys_info.value("available_ram_gb", 0.0));
    std::string speed =
        speed_label(entry.params.empty() ? std::nullopt : std::optional<std::string>(entry.params),
                    sys_info.value("cpu_cores", 4), sys_info.value("gpu_detected", false));
    auto ok = engine_ok(entry.min_llama_cpp, installed_llama_cpp);
    double score = params_to_billions(entry.params.empty()
                                          ? std::nullopt
                                          : std::optional<std::string>(entry.params));
    if (lang == "zh") score += (entry.has_zh_score ? entry.zh_score : 0.0) * kZhWeight;
    bool qualifies = (fit == "comfortable" || fit == "tight") &&
                     (speed == "fast" || speed == "medium") && ok != false;
    nlohmann::json item;
    item["id"] = entry.id;
    item["name"] = entry.name.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.name);
    item["kind"] = entry.kind.empty() ? nlohmann::json(ai_cores::entry_kind(entry))
                                      : nlohmann::json(entry.kind);
    item["params"] = entry.params.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.params);
    item["quant"] = entry.quant.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.quant);
    item["size_bytes"] = size_bytes;
    item["required_ram_gb"] = required_gb;
    item["ram_fit"] = fit;
    item["speed_label"] = speed;
    item["family"] = entry.family.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.family);
    item["origin"] = entry.origin.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.origin);
    item["score"] = tsprof::py_round(score, 2);
    item["engine_ok"] = ok ? nlohmann::json(*ok) : nlohmann::json(nullptr);
    item["min_llama_cpp"] =
        entry.min_llama_cpp.empty() ? nlohmann::json(nullptr) : nlohmann::json(entry.min_llama_cpp);
    item["qualifies"] = qualifies;
    item["in_db"] = row_present;
    item["active"] = active;
    item["recommended"] = false;
    return item;
}

int fit_rank(const std::string &fit) {
    if (fit == "comfortable") return 2;
    if (fit == "tight") return 1;
    if (fit == "unknown") return 0;
    return -1;
}

std::optional<std::string> pick_best(const std::vector<nlohmann::json> &evaluated) {
    if (evaluated.empty()) return std::nullopt;
    std::vector<const nlohmann::json *> pool;
    for (const auto &e : evaluated)
        if (e.value("qualifies", false)) pool.push_back(&e);
    if (pool.empty())
        for (const auto &e : evaluated) pool.push_back(&e);
    const nlohmann::json *best = pool[0];
    auto better = [](const nlohmann::json *a, const nlohmann::json *b) {
        double pa = params_to_billions(a->contains("params") && (*a)["params"].is_string()
                                           ? std::optional<std::string>((*a)["params"].get<std::string>())
                                           : std::nullopt);
        double pb = params_to_billions(b->contains("params") && (*b)["params"].is_string()
                                           ? std::optional<std::string>((*b)["params"].get<std::string>())
                                           : std::nullopt);
        if (pa != pb) return pa > pb;
        int fa = fit_rank(a->value("ram_fit", ""));
        int fb = fit_rank(b->value("ram_fit", ""));
        if (fa != fb) return fa > fb;
        return a->value("in_db", false) && !b->value("in_db", false);
    };
    for (size_t i = 1; i < pool.size(); ++i)
        if (better(pool[i], best)) best = pool[i];
    return best->value("id", "");
}

std::vector<std::string> rank_small(const std::vector<nlohmann::json> &evaluated, double max_b,
                                    bool diversify, bool overseas_first) {
    auto pb = [](const nlohmann::json &e) {
        return params_to_billions(e.contains("params") && e["params"].is_string()
                                      ? std::optional<std::string>(e["params"].get<std::string>())
                                      : std::nullopt);
    };
    std::vector<const nlohmann::json *> small;
    for (const auto &e : evaluated) {
        double b = pb(e);
        if (b > 0 && b <= max_b) small.push_back(&e);
    }
    std::vector<const nlohmann::json *> cands;
    for (const auto *e : small)
        if (e->value("qualifies", false)) cands.push_back(e);
    std::vector<const nlohmann::json *> comfortable;
    for (const auto *e : cands)
        if (e->value("ram_fit", "") == "comfortable") comfortable.push_back(e);
    std::vector<const nlohmann::json *> pool = comfortable.empty() ? cands : comfortable;
    if (!pool.empty()) {
        auto key = [&](const nlohmann::json *e) {
            return std::tuple<bool, double, bool>(
                overseas_first && e->value("origin", std::string("")) != "cn",
                e->value("score", 0.0), e->value("in_db", false));
        };
        std::stable_sort(pool.begin(), pool.end(),
                         [&](const nlohmann::json *a, const nlohmann::json *b) {
                             return key(a) > key(b);
                         });
        if (diversify) {
            std::set<std::string> seen;
            std::vector<const nlohmann::json *> firsts;
            for (const auto *e : pool) {
                std::string fam = e->value("family", std::string(""));
                if (fam.empty()) fam = e->value("id", std::string(""));
                if (!seen.count(fam)) {
                    seen.insert(fam);
                    firsts.push_back(e);
                }
            }
            if (!comfortable.empty() && static_cast<int>(firsts.size()) < kSmallTopN) {
                std::vector<const nlohmann::json *> sorted_cands = cands;
                std::stable_sort(sorted_cands.begin(), sorted_cands.end(),
                                 [&](const nlohmann::json *a, const nlohmann::json *b) {
                                     return key(a) > key(b);
                                 });
                for (const auto *e : sorted_cands) {
                    std::string fam = e->value("family", std::string(""));
                    if (fam.empty()) fam = e->value("id", std::string(""));
                    if (!seen.count(fam)) {
                        seen.insert(fam);
                        firsts.push_back(e);
                    }
                }
            }
            pool = firsts;
        }
        std::vector<std::string> out;
        for (size_t i = 0; i < pool.size() && static_cast<int>(i) < kSmallTopN; ++i)
            out.push_back(pool[i]->value("id", std::string("")));
        return out;
    }
    std::vector<const nlohmann::json *> loadable;
    for (const auto &e : evaluated) {
        bool engine_bad = e.contains("engine_ok") && e["engine_ok"].is_boolean() &&
                          !e["engine_ok"].get<bool>();
        if (!engine_bad && pb(e) > 0) loadable.push_back(&e);
    }
    if (!loadable.empty()) {
        const nlohmann::json *smallest = loadable[0];
        for (const auto *e : loadable)
            if (pb(*e) < pb(*smallest)) smallest = e;
        return {smallest->value("id", std::string(""))};
    }
    return {};
}

}  // namespace

nlohmann::json recommend_models(db::Db &db, const std::string &models_dir,
                                const std::string &prefer, const std::string &lang,
                                double max_small_params_b, bool diversify,
                                bool overseas_first) {
    nlohmann::json sys_info = sysinfo::get_system_info();
    std::optional<std::string> installed_llama_cpp;
    if (llm::llama_backend_available()) installed_llama_cpp = llm::kLlamaCppPythonVersion;
    auto packs = ai_cores::list_core_packs_from_db(db, models_dir);
    std::map<std::string, nlohmann::json> by_id;
    for (const auto &p : packs) by_id[p.value("id", "")] = p;

    std::vector<nlohmann::json> llm_eval, emb_eval;
    for (const auto &entry : ai_cores::load_manifest(models_dir)) {
        std::string kind = entry.kind.empty() ? ai_cores::entry_kind(entry) : entry.kind;
        if (kind != "llm" && kind != "embedding") continue;
        auto it = by_id.find(entry.id);
        bool in_db = it != by_id.end() && it->second.value("in_db", false);
        bool active = it != by_id.end() && it->second.value("active", false);
        auto item = evaluate_entry(entry, in_db, active, sys_info, lang, installed_llama_cpp);
        (kind == "llm" ? llm_eval : emb_eval).push_back(item);
    }

    auto small_ids = rank_small(llm_eval, max_small_params_b, diversify, overseas_first);
    std::optional<std::string> recommended_llm;
    if (prefer == "quality") {
        recommended_llm = pick_best(llm_eval);
    } else {
        recommended_llm = !small_ids.empty() ? std::optional<std::string>(small_ids[0])
                                             : pick_best(llm_eval);
    }
    auto recommended_embedding = pick_best(emb_eval);
    for (auto &item : llm_eval)
        item["recommended"] = recommended_llm && item.value("id", "") == *recommended_llm;
    for (auto &item : emb_eval)
        item["recommended"] = recommended_embedding && item.value("id", "") == *recommended_embedding;

    auto pb = [](const nlohmann::json &e) {
        return params_to_billions(e.contains("params") && e["params"].is_string()
                                      ? std::optional<std::string>(e["params"].get<std::string>())
                                      : std::nullopt);
    };
    std::stable_sort(llm_eval.begin(), llm_eval.end(),
                     [&](const nlohmann::json &a, const nlohmann::json &b) { return pb(a) < pb(b); });

    nlohmann::json out;
    out["system"] = sys_info;
    out["llm_recommendations"] = llm_eval;
    out["embedding_recommendations"] = emb_eval;
    out["recommended_llm_id"] =
        recommended_llm ? nlohmann::json(*recommended_llm) : nlohmann::json(nullptr);
    out["recommended_embedding_id"] =
        recommended_embedding ? nlohmann::json(*recommended_embedding) : nlohmann::json(nullptr);
    out["prefer"] = prefer;
    out["small_llm_ids"] = small_ids;
    out["llama_cpp_version"] =
        installed_llama_cpp ? nlohmann::json(*installed_llama_cpp) : nlohmann::json(nullptr);
    return out;
}

}  // namespace aims::recommend
