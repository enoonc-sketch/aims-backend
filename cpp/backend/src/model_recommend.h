// Model recommendation — mirrors app/services/model_recommend.py.
#pragma once

#include <string>

#include <nlohmann/json.hpp>

#include "config.h"
#include "db.h"

namespace aims::recommend {

inline constexpr double kRamOverheadFactor = 1.35;
inline constexpr double kComfortableHeadroom = 0.6;
inline constexpr double kTightHeadroom = 0.85;
inline constexpr double kDefaultSmallMaxB = 4.0;
inline constexpr double kZhWeight = 0.8;
inline constexpr int kSmallTopN = 3;

// Full recommendation response (ModelRecommendResponse shape):
// {system, llm_recommendations, embedding_recommendations,
//  recommended_llm_id, recommended_embedding_id, prefer, small_llm_ids,
//  llama_cpp_version}.
nlohmann::json recommend_models(db::Db &db, const std::string &models_dir,
                                const std::string &prefer = "small",
                                const std::string &lang = "zh",
                                double max_small_params_b = kDefaultSmallMaxB,
                                bool diversify = true, bool overseas_first = false);

}  // namespace aims::recommend
