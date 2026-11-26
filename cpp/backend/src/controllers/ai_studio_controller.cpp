// AiStudioController — see ai_studio_controller.h.
#include "controllers/ai_studio_controller.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "ai_context.h"
#include "ai_generate.h"
#include "analysis_reading.h"
#include "audit_api.h"
#include "controller_common.h"
#include "controllers/validate.h"
#include "lab_analysis.h"
#include "llm_engine.h"
#include "roi_analysis.h"
#include "sql_util.h"
#include "studio_data.h"
#include "ts_profiler.h"
#include "util_time.h"

namespace aims::http {
namespace {

constexpr int kMaxInlineSeries = 40;
constexpr int kMaxInlinePoints = 5000;

drogon::HttpResponsePtr problems_response(const nlohmann::json &problems) {
    return json_response(422, nlohmann::json{{"detail", problems}});
}

template <typename F>
void mutating(const drogon::HttpRequestPtr &req,
              std::function<void(const drogon::HttpResponsePtr &)> &&callback, F &&impl) {
    auto t0 = std::chrono::steady_clock::now();
    std::optional<int64_t> uid;
    auto resp = impl(uid);
    audit_api_request(req, uid, static_cast<int>(resp->getStatusCode()), t0);
    callback(resp);
}

// First n code points of s (Python slice semantics for [:120] etc.).
std::string first_n_codepoints(const std::string &s, size_t n) {
    size_t i = 0;
    size_t count = 0;
    while (i < s.size() && count < n) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = (c < 0x80) ? 1 : (c < 0xE0) ? 2 : (c < 0xF0) ? 3 : 4;
        if (i + len > s.size()) break;
        i += len;
        ++count;
    }
    return s.substr(0, i);
}

std::string trim_str(const std::string &s) { return sql::trim_ascii(s); }

// LLM text, or nullopt (no model configured / provider error). A provider
// failure must never take down a feature that has an offline template.
std::optional<std::string> llm_call(db::Db &db, const Settings &settings,
                                    const std::string &prompt, const std::string &lang) {
    try {
        auto out = llm::chat_local(db, settings, prompt, ai_gen::strict_system(lang));
        if (out && !trim_str(*out).empty()) return trim_str(*out);
    } catch (...) {
    }
    return std::nullopt;
}

// (text, generated_by, notes). LLM text is accepted only if every figure
// in it is in `facts_text`.
std::tuple<std::string, std::string, std::vector<std::string>> narrate(
    db::Db &db, const Settings &settings, const std::string &lang,
    const std::string &facts_text, const std::string &prompt) {
    auto llm = llm_call(db, settings, prompt, lang);
    if (llm) {
        auto bad = ai_gen::ungrounded_numbers(*llm, facts_text);
        if (bad.empty()) return {*llm, "llm", {}};
        std::string joined;
        for (size_t i = 0; i < bad.size() && i < 5; ++i) {
            if (i) joined += ", ";
            joined += bad[i];
        }
        return {facts_text, "template",
                {"LLM text was discarded because it contained figures not present in the "
                 "data (" +
                 joined +
                 "); the data-derived text is shown instead."}};
    }
    return {facts_text, "template", {}};
}

// Validate a lang field (Literal["zh", "en"], default "zh").
bool opt_lang(const nlohmann::json &body, std::string &out, nlohmann::json &problems) {
    out = "zh";
    if (!body.contains("lang") || body["lang"].is_null()) return true;
    if (!body["lang"].is_string()) {
        val::add_problem(problems, "string_type", val::loc("body", "lang"),
                         "Input should be a valid string", body["lang"]);
        return false;
    }
    std::string v = body["lang"].get<std::string>();
    if (v != "zh" && v != "en") {
        val::add_problem(problems, "literal_error", val::loc("body", "lang"),
                         "Input should be 'zh' or 'en'", body["lang"]);
        return false;
    }
    out = v;
    return true;
}

// Load (device_code, model_id) for a device, or nullopt.
std::optional<std::pair<std::string, std::optional<int64_t>>> load_device_code(
    db::Db &db, int64_t device_id) {
    auto row = db.query_one("SELECT device_code, model_id FROM devices WHERE id = ?",
                            {std::to_string(device_id)});
    if (!row || !(*row)[0]) return std::nullopt;
    std::optional<int64_t> model_id;
    if ((*row)[1]) model_id = std::stoll(*(*row)[1]);
    return std::pair<std::string, std::optional<int64_t>>{*(*row)[0], model_id};
}

drogon::HttpResponsePtr device_404() { return error_response(404, "Device not found"); }

// Python-style sorted list repr: ['a', 'b'].
std::string py_str_list(std::vector<std::string> items) {
    std::sort(items.begin(), items.end());
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += ", ";
        out += "'" + items[i] + "'";
    }
    return out + "]";
}

}  // namespace

void AiStudioController::generateSop(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.run", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        std::string sop_type_raw, lang;
        std::optional<std::string> component_name;
        std::optional<bool> save;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        ok = val::req_string(*body, "sop_type", sop_type_raw, problems) && ok;
        ok = val::optional_string(*body, "component_name", std::string::npos, component_name,
                                  problems) &&
             ok;
        ok = opt_lang(*body, lang, problems) && ok;
        ok = val::opt_bool(*body, "save", save, problems, false) && ok;
        if (!ok) return problems_response(problems);
        auto st = ai_gen::normalize_sop_type(sop_type_raw);
        if (!st)
            return error_response(400, "sop_type must be Calibration, Replacement or "
                                       "Maintenance");
        auto dev = load_device_code(*ctx.db, device_id);
        if (!dev) return device_404();
        std::optional<std::string> model_name;
        if (dev->second) {
            auto row = ctx.db->query_one("SELECT model_name FROM device_models WHERE id = ?",
                                         {std::to_string(*dev->second)});
            if (row && (*row)[0]) model_name = *(*row)[0];
        }
        std::string kb_query;
        for (const auto &part :
             {model_name, std::optional<std::string>(*st), component_name,
              std::optional<std::string>("procedure")}) {
            if (!part || part->empty()) continue;
            if (!kb_query.empty()) kb_query += " ";
            kb_query += *part;
        }
        auto kb = studio::kb_search(*ctx.db, ctx.settings, kb_query, 3);
        auto sop_ctx = studio::sop_context(*ctx.db, device_id, *st, component_name, kb);
        auto [title, template_text] = ai_gen::sop_template(sop_ctx, lang);
        auto [content, by, notes] =
            narrate(*ctx.db, ctx.settings, lang, template_text,
                    ai_gen::sop_prompt(sop_ctx, template_text, lang));
        if (by == "llm" && content.find("DRAFT") == std::string::npos &&
            content.find("草稿") == std::string::npos) {
            content = (lang == "en"
                           ? "> ⚠ DRAFT — generated by AI, must be reviewed before use.\n\n"
                           : "> ⚠ 草稿：由 AI 生成，执行前必须审核。\n\n") +
                      content;
        }
        nlohmann::json sources = nlohmann::json::array();
        if (sop_ctx.contains("base_sop") && sop_ctx["base_sop"].is_object()) {
            nlohmann::json s;
            s["type"] = "sop";
            s["id"] = sop_ctx["base_sop"]["id"];
            s["title"] = sop_ctx["base_sop"]["title"];
            s["document_id"] = nlohmann::json(nullptr);
            s["score"] = nlohmann::json(nullptr);
            s["excerpt"] = nlohmann::json(nullptr);
            sources.push_back(s);
        }
        for (const auto &k : kb) {
            nlohmann::json s;
            s["type"] = "knowledge";
            s["id"] = k.value("chunk_id", nlohmann::json(nullptr));
            s["document_id"] = k.value("document_id", nlohmann::json(nullptr));
            s["title"] = k.value("document_title", nlohmann::json(nullptr));
            s["score"] = k.value("score", nlohmann::json(nullptr));
            s["excerpt"] = k.value("excerpt", nlohmann::json(nullptr));
            sources.push_back(s);
        }
        if (sop_ctx.contains("last_diagnosis") && sop_ctx["last_diagnosis"].is_object()) {
            nlohmann::json s;
            s["type"] = "diagnosis";
            std::string diag_text = sop_ctx["last_diagnosis"].value(
                "diagnosis", std::string(""));
            s["title"] = first_n_codepoints(diag_text, 120);
            s["id"] = nlohmann::json(nullptr);
            s["document_id"] = nlohmann::json(nullptr);
            s["score"] = nlohmann::json(nullptr);
            s["excerpt"] = nlohmann::json(nullptr);
            sources.push_back(s);
        }
        if (sop_ctx.contains("correlation") && sop_ctx["correlation"].is_object()) {
            nlohmann::json s;
            s["type"] = "correlation";
            double r2 = sop_ctx["correlation"].value("r_squared", 0.0);
            // Python: f"R²={r_squared}" — str(float), so 0.0 prints "0.0",
            // not "0" (fmt_double is shortest round-trip without the ".0").
            s["title"] = "R²=" + tsprof::py_float_str(r2);
            s["id"] = nlohmann::json(nullptr);
            s["document_id"] = nlohmann::json(nullptr);
            s["score"] = nlohmann::json(nullptr);
            s["excerpt"] = nlohmann::json(nullptr);
            sources.push_back(s);
        }
        std::optional<int64_t> saved_id;
        db::Transaction tx(*ctx.db);
        if (save.value_or(false)) {
            ctx.db->exec_params(
                "INSERT INTO maintenance_sop (device_model_id, sop_type, title, content, "
                "version) VALUES (?, ?, ?, ?, ?)",
                {dev->second ? std::optional<std::string>(std::to_string(*dev->second))
                             : std::nullopt,
                 *st, first_n_codepoints(title, 200), content, studio::kAiDraftVersion});
            auto row = ctx.db->query_one("SELECT last_insert_rowid()");
            if (row && (*row)[0]) saved_id = std::stoll(*(*row)[0]);
        }
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        nlohmann::json out;
        out["device_id"] = device_id;
        out["device_code"] = dev->first;
        out["device_model_id"] =
            dev->second ? nlohmann::json(*dev->second) : nlohmann::json(nullptr);
        out["sop_type"] = *st;
        out["title"] = title;
        out["content"] = content;
        out["lang"] = lang;
        out["status"] = "draft";
        out["generated_by"] = by;
        out["sources"] = sources;
        nlohmann::json context;
        context["has_vetted_sop"] =
            sop_ctx.contains("base_sop") && sop_ctx["base_sop"].is_object();
        context["open_alarms"] =
            sop_ctx.contains("open_alarms") && sop_ctx["open_alarms"].is_array()
                ? (int)sop_ctx["open_alarms"].size()
                : 0;
        context["open_work_orders"] =
            sop_ctx.contains("open_work_orders") && sop_ctx["open_work_orders"].is_array()
                ? (int)sop_ctx["open_work_orders"].size()
                : 0;
        context["spare_parts"] =
            sop_ctx.contains("spare_parts") && sop_ctx["spare_parts"].is_array()
                ? (int)sop_ctx["spare_parts"].size()
                : 0;
        context["knowledge_hits"] = (int)kb.size();
        out["context"] = context;
        out["notes"] = notes;
        out["saved_sop_id"] =
            saved_id ? nlohmann::json(*saved_id) : nlohmann::json(nullptr);
        return json_response(200, out);
    });
}

void AiStudioController::generateRoi(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.run", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        int64_t period_months = 12;
        std::optional<double> annual_benefit;
        std::string lang;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        if (body->contains("period_months") && !(*body)["period_months"].is_null()) {
            int64_t v = 0;
            if (!val::req_int(*body, "period_months", v, problems)) {
                ok = false;
            } else if (v < 1 || v > 120) {
                val::add_problem(problems, v < 1 ? "greater_than_equal" : "less_than_equal",
                                 val::loc("body", "period_months"),
                                 v < 1 ? "Input should be greater than or equal to 1"
                                       : "Input should be less than or equal to 120",
                                 (*body)["period_months"]);
                ok = false;
            } else {
                period_months = v;
            }
        }
        if (body->contains("annual_benefit") && !(*body)["annual_benefit"].is_null()) {
            double v = 0;
            if (!val::req_double(*body, "annual_benefit", v, problems)) {
                ok = false;
            } else if (v < 0) {
                val::add_problem(problems, "greater_than_equal",
                                 val::loc("body", "annual_benefit"),
                                 "Input should be greater than or equal to 0",
                                 (*body)["annual_benefit"]);
                ok = false;
            } else {
                annual_benefit = v;
            }
        }
        ok = opt_lang(*body, lang, problems) && ok;
        if (!ok) return problems_response(problems);
        auto dev = load_device_code(*ctx.db, device_id);
        if (!dev) return device_404();
        auto [asset, records, wos, alarms] =
            studio::roi_inputs(*ctx.db, device_id, (int)period_months);
        auto res = roi::compute_roi(asset, records, wos, alarms, (int)period_months,
                                    annual_benefit);
        std::string text = ai_gen::roi_template(res, lang);
        auto [narrative, by, notes] =
            narrate(*ctx.db, ctx.settings, lang, text, ai_gen::roi_prompt(res, text, lang));
        nlohmann::json out = res;
        out["device_id"] = device_id;
        out["device_code"] = dev->first;
        out["asset_code"] =
            asset && asset->contains("asset_code") && (*asset)["asset_code"].is_string()
                ? (*asset)["asset_code"]
                : nlohmann::json(nullptr);
        out["narrative"] = narrative;
        out["generated_by"] = by;
        out["notes"] = notes;
        return json_response(200, out);
    });
}

void AiStudioController::readAnalysis(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.run", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::optional<int64_t> device_id;
        std::vector<std::string> components;
        int64_t hours = 24;
        std::optional<nlohmann::json> series;
        std::optional<bool> check_sum;
        std::string lang;
        bool ok = val::opt_int(*body, "device_id", device_id, problems);
        if (body->contains("components") && !(*body)["components"].is_null()) {
            if (!(*body)["components"].is_array()) {
                val::add_problem(problems, "list_type", val::loc("body", "components"),
                                 "Input should be a valid list", (*body)["components"]);
                ok = false;
            } else {
                for (const auto &c : (*body)["components"]) {
                    if (!c.is_string()) {
                        val::add_problem(problems, "string_type",
                                         val::loc("body", "components"),
                                         "Input should be a valid string", c);
                        ok = false;
                    } else {
                        components.push_back(c.get<std::string>());
                    }
                }
            }
        }
        if (body->contains("hours") && !(*body)["hours"].is_null()) {
            int64_t v = 0;
            if (!val::req_int(*body, "hours", v, problems)) {
                ok = false;
            } else if (v < 1 || v > 24 * 90) {
                val::add_problem(problems, v < 1 ? "greater_than_equal" : "less_than_equal",
                                 val::loc("body", "hours"),
                                 v < 1 ? "Input should be greater than or equal to 1"
                                       : "Input should be less than or equal to 2160",
                                 (*body)["hours"]);
                ok = false;
            } else {
                hours = v;
            }
        }
        if (body->contains("series") && !(*body)["series"].is_null()) {
            if (!(*body)["series"].is_object()) {
                val::add_problem(problems, "dict_type", val::loc("body", "series"),
                                 "Input should be a valid dictionary", (*body)["series"]);
                ok = false;
            } else {
                series = (*body)["series"];
            }
        }
        ok = val::opt_bool(*body, "check_sum", check_sum, problems, false) && ok;
        ok = opt_lang(*body, lang, problems) && ok;
        if (!ok) return problems_response(problems);
        nlohmann::json series_json;
        std::string source;
        if (series) {
            if (series->empty() || (int)series->size() > kMaxInlineSeries)
                return error_response(400, "series must contain 1-" +
                                               std::to_string(kMaxInlineSeries) + " entries");
            for (auto &[name, values] : series->items()) {
                if (!values.is_array() || (int)values.size() > kMaxInlinePoints)
                    return error_response(400, "each series may have at most " +
                                                   std::to_string(kMaxInlinePoints) +
                                                   " points");
            }
            series_json = *series;
            source = "inline";
        } else if (device_id) {
            auto dev = load_device_code(*ctx.db, *device_id);
            if (!dev) return device_404();
            auto comps = components.empty()
                             ? studio::device_component_names(*ctx.db, *device_id)
                             : components;
            if (comps.empty())
                return error_response(400, "The device has no components/TAGs to read");
            std::vector<std::string> use_comps(comps.begin(),
                                               comps.begin() + std::min<size_t>(
                                                                   comps.size(), kMaxInlineSeries));
            auto found = studio::series_from_db(*ctx.db, *device_id, use_comps, (int)hours);
            series_json = nlohmann::json::object();
            for (const auto &c : use_comps) {
                nlohmann::json arr = nlohmann::json::array();
                auto it = found.find(c);
                if (it != found.end())
                    for (const auto &v : it->second)
                        arr.push_back(v ? nlohmann::json(*v) : nlohmann::json(nullptr));
                series_json[c] = arr;
            }
            source = "server";
        } else {
            return error_response(400, "Provide device_id or series");
        }
        auto res = reading::read_series(series_json, check_sum.value_or(false));
        std::string text = ai_gen::reading_template(res, lang);
        auto [narrative, by, notes] = narrate(*ctx.db, ctx.settings, lang, text,
                                              ai_gen::reading_prompt(res, text, lang));
        nlohmann::json out = res;
        out["source"] = source;
        out["device_id"] =
            source == "server" ? nlohmann::json(*device_id) : nlohmann::json(nullptr);
        out["hours"] =
            source == "server" ? nlohmann::json(hours) : nlohmann::json(nullptr);
        out["narrative"] = narrative;
        out["generated_by"] = by;
        out["notes"] = notes;
        return json_response(200, out);
    });
}

void AiStudioController::askKnowledge(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "ai.run", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::string question, lang;
        std::optional<int64_t> device_id;
        int64_t limit = 5;
        bool ok = val::req_string(*body, "question", question, problems);
        if (ok && question.empty()) {
            val::add_problem(problems, "string_too_short", val::loc("body", "question"),
                             "String should have at least 1 character", question);
            ok = false;
        }
        if (ok && question.size() > 1000) {
            val::add_problem(problems, "string_too_long", val::loc("body", "question"),
                             "String should have at most 1000 characters", question);
            ok = false;
        }
        ok = val::opt_int(*body, "device_id", device_id, problems) && ok;
        if (body->contains("limit") && !(*body)["limit"].is_null()) {
            int64_t v = 0;
            if (!val::req_int(*body, "limit", v, problems)) {
                ok = false;
            } else if (v < 1 || v > 10) {
                val::add_problem(problems, v < 1 ? "greater_than_equal" : "less_than_equal",
                                 val::loc("body", "limit"),
                                 v < 1 ? "Input should be greater than or equal to 1"
                                       : "Input should be less than or equal to 10",
                                 (*body)["limit"]);
                ok = false;
            } else {
                limit = v;
            }
        }
        ok = opt_lang(*body, lang, problems) && ok;
        if (!ok) return problems_response(problems);
        if (device_id) {
            auto dev = load_device_code(*ctx.db, *device_id);
            if (!dev) return device_404();
        }
        auto hits = studio::kb_search(*ctx.db, ctx.settings, question, (int)limit);
        std::optional<std::string> live;
        if (device_id) live = ctx::gather_live_context(*ctx.db, question, device_id);
        nlohmann::json sources = nlohmann::json::array();
        for (const auto &h : hits) {
            nlohmann::json s;
            s["type"] = "knowledge";
            s["id"] = h.value("chunk_id", nlohmann::json(nullptr));
            s["document_id"] = h.value("document_id", nlohmann::json(nullptr));
            s["title"] = h.value("document_title", nlohmann::json(nullptr));
            s["score"] = h.value("score", nlohmann::json(nullptr));
            s["excerpt"] = h.value("excerpt", nlohmann::json(nullptr));
            sources.push_back(s);
        }
        bool zh = lang == "zh";
        nlohmann::json out;
        if (hits.empty() && !live) {
            out["answer"] = zh ? "知识库中没有找到与该问题相关的内容。请先在 Knowledge → "
                                 "Upload 导入资料，或换个说法再试。"
                               : "Nothing relevant was found in the knowledge base. Upload "
                                 "documents under Knowledge → Upload, or rephrase the question.";
            out["generated_by"] = "none";
            out["grounded"] = false;
            out["sources"] = nlohmann::json::array();
            out["live_context_used"] = false;
            // KnowledgeAskResult always carries `notes` (Pydantic default []);
            // the LLM-accepted branch below must set it too.
            out["notes"] = nlohmann::json::array();
            return json_response(200, out);
        }
        std::string kb_text;
        for (size_t i = 0; i < hits.size(); ++i) {
            if (i) kb_text += "\n";
            kb_text += "[" + std::to_string(i + 1) + "] (" +
                       hits[i].value("document_title", std::string("")) + ") " +
                       hits[i].value("excerpt", std::string(""));
        }
        std::string facts;
        if (live) facts += "PLATFORM DATA:\n" + *live + "\n\n";
        if (!kb_text.empty()) facts += "KNOWLEDGE:\n" + kb_text;
        facts = trim_str(facts);
        std::string prompt = "Answer the question in " + std::string(zh ? "Chinese" : "English") +
                             " using ONLY the material below; cite knowledge as [n]. If the "
                             "material does not answer it, say so plainly.\n\n" +
                             facts + "\n\nQuestion: " + question;
        std::vector<std::string> notes;
        auto llm = llm_call(*ctx.db, ctx.settings, prompt, lang);
        if (llm) {
            auto bad = ai_gen::ungrounded_numbers(*llm, facts + " " + question);
            if (bad.empty()) {
                out["answer"] = *llm;
                out["generated_by"] = "llm";
                out["grounded"] = true;
                out["sources"] = sources;
                out["live_context_used"] = live.has_value();
                out["notes"] = notes;
                return json_response(200, out);
            }
            std::string joined;
            for (size_t i = 0; i < bad.size() && i < 5; ++i) {
                if (i) joined += ", ";
                joined += bad[i];
            }
            notes.push_back("LLM answer was discarded because it contained figures not "
                            "present in the sources (" +
                            joined + "); the source excerpts are shown instead.");
        }
        std::string head = zh ? "以下是知识库中最相关的内容（未启用生成式模型，直接引用原文）："
                              : "Most relevant knowledge-base excerpts (no generative model "
                                "enabled — quoted directly):";
        std::vector<std::string> parts{head};
        for (size_t i = 0; i < hits.size(); ++i)
            parts.push_back("[" + std::to_string(i + 1) + "] " +
                            hits[i].value("document_title", std::string("")) + "：" +
                            hits[i].value("excerpt", std::string("")));
        if (live) {
            parts.push_back("");
            parts.push_back((zh ? "平台实时数据：\n" : "Live platform data:\n") + *live);
        }
        std::string answer;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i) answer += "\n";
            answer += parts[i];
        }
        out["answer"] = answer;
        out["generated_by"] = "extractive";
        out["grounded"] = true;
        out["sources"] = sources;
        out["live_context_used"] = live.has_value();
        out["notes"] = notes;
        return json_response(200, out);
    });
}

void AiStudioController::analysisCompare(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "lab.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        std::string component_name, aggregate = "mean";
        double window_minutes = 30.0;
        std::optional<std::string> date_from, date_to;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        ok = val::req_string(*body, "component_name", component_name, problems) && ok;
        if (body->contains("window_minutes") && !(*body)["window_minutes"].is_null()) {
            double v = 0;
            if (!val::req_double(*body, "window_minutes", v, problems)) {
                ok = false;
            } else if (v <= 0 || v > 1440) {
                val::add_problem(problems, v <= 0 ? "greater_than" : "less_than_equal",
                                 val::loc("body", "window_minutes"),
                                 v <= 0 ? "Input should be greater than 0"
                                        : "Input should be less than or equal to 1440",
                                 (*body)["window_minutes"],
                                 v <= 0 ? nlohmann::json{{"gt", 0.0}}
                                        : nlohmann::json{{"le", 1440.0}});
                ok = false;
            } else {
                window_minutes = v;
            }
        }
        if (body->contains("aggregate") && !(*body)["aggregate"].is_null()) {
            if (!(*body)["aggregate"].is_string()) {
                val::add_problem(problems, "string_type", val::loc("body", "aggregate"),
                                 "Input should be a valid string", (*body)["aggregate"]);
                ok = false;
            } else {
                std::string v = (*body)["aggregate"].get<std::string>();
                if (v != "mean" && v != "median" && v != "nearest") {
                    val::add_problem(problems, "literal_error", val::loc("body", "aggregate"),
                                     "Input should be 'mean', 'median' or 'nearest'",
                                     (*body)["aggregate"]);
                    ok = false;
                } else {
                    aggregate = v;
                }
            }
        }
        ok = val::optional_string(*body, "date_from", std::string::npos, date_from, problems) &&
             ok;
        ok = val::optional_string(*body, "date_to", std::string::npos, date_to, problems) && ok;
        if (!ok) return problems_response(problems);
        auto dev = load_device_code(*ctx.db, device_id);
        if (!dev) return device_404();
        auto r = studio::lab_compare(*ctx.db, device_id, component_name, window_minutes,
                                     aggregate, date_from, date_to);
        nlohmann::json out = r;
        out["device_id"] = device_id;
        out["device_code"] = dev->first;
        out["component_name"] = component_name;
        out["window_minutes"] = window_minutes;
        out["aggregate"] = aggregate;
        out["source"] = "analysis";
        return json_response(200, out);
    });
}

void AiStudioController::certify(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "lab.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t device_id = 0;
        std::string component_name, aggregate = "mean", lang;
        double window_minutes = 30.0;
        std::optional<std::string> date_from, date_to;
        std::optional<nlohmann::json> criteria;
        int64_t valid_days = 30;
        std::optional<bool> persist;
        bool ok = val::req_int(*body, "device_id", device_id, problems);
        ok = val::req_string(*body, "component_name", component_name, problems) && ok;
        if (body->contains("window_minutes") && !(*body)["window_minutes"].is_null()) {
            double v = 0;
            if (!val::req_double(*body, "window_minutes", v, problems)) {
                ok = false;
            } else if (v <= 0 || v > 1440) {
                val::add_problem(problems, v <= 0 ? "greater_than" : "less_than_equal",
                                 val::loc("body", "window_minutes"),
                                 v <= 0 ? "Input should be greater than 0"
                                        : "Input should be less than or equal to 1440",
                                 (*body)["window_minutes"],
                                 v <= 0 ? nlohmann::json{{"gt", 0.0}}
                                        : nlohmann::json{{"le", 1440.0}});
                ok = false;
            } else {
                window_minutes = v;
            }
        }
        if (body->contains("aggregate") && !(*body)["aggregate"].is_null()) {
            if (!(*body)["aggregate"].is_string()) {
                val::add_problem(problems, "string_type", val::loc("body", "aggregate"),
                                 "Input should be a valid string", (*body)["aggregate"]);
                ok = false;
            } else {
                std::string v = (*body)["aggregate"].get<std::string>();
                if (v != "mean" && v != "median" && v != "nearest") {
                    val::add_problem(problems, "literal_error", val::loc("body", "aggregate"),
                                     "Input should be 'mean', 'median' or 'nearest'",
                                     (*body)["aggregate"]);
                    ok = false;
                } else {
                    aggregate = v;
                }
            }
        }
        ok = val::optional_string(*body, "date_from", std::string::npos, date_from, problems) &&
             ok;
        ok = val::optional_string(*body, "date_to", std::string::npos, date_to, problems) && ok;
        if (body->contains("criteria") && !(*body)["criteria"].is_null()) {
            if (!(*body)["criteria"].is_object()) {
                val::add_problem(problems, "dict_type", val::loc("body", "criteria"),
                                 "Input should be a valid dictionary", (*body)["criteria"]);
                ok = false;
            } else {
                criteria = (*body)["criteria"];
            }
        }
        if (body->contains("valid_days") && !(*body)["valid_days"].is_null()) {
            int64_t v = 0;
            if (!val::req_int(*body, "valid_days", v, problems)) {
                ok = false;
            } else if (v < 1 || v > 365) {
                val::add_problem(problems, v < 1 ? "greater_than_equal" : "less_than_equal",
                                 val::loc("body", "valid_days"),
                                 v < 1 ? "Input should be greater than or equal to 1"
                                       : "Input should be less than or equal to 365",
                                 (*body)["valid_days"]);
                ok = false;
            } else {
                valid_days = v;
            }
        }
        ok = opt_lang(*body, lang, problems) && ok;
        ok = val::opt_bool(*body, "persist", persist, problems, true) && ok;
        if (!ok) return problems_response(problems);
        // Unknown criteria keys are rejected before any work.
        static const std::vector<std::string> kAllowedCriteria = {
            "min_pairs", "min_match_rate", "min_r2", "max_mape_pct", "max_abs_bias_pct",
            "bias_not_significant", "no_significant_drift"};
        if (criteria) {
            std::vector<std::string> unknown;
            for (auto &[k, v] : criteria->items())
                if (std::find(kAllowedCriteria.begin(), kAllowedCriteria.end(), k) ==
                    kAllowedCriteria.end())
                    unknown.push_back(k);
            if (!unknown.empty())
                return error_response(400, "Unknown criteria: " + py_str_list(unknown) +
                                               "; allowed: " + py_str_list(kAllowedCriteria));
        }
        auto dev = load_device_code(*ctx.db, device_id);
        if (!dev) return device_404();
        auto r = studio::lab_compare(*ctx.db, device_id, component_name, window_minutes,
                                     aggregate, date_from, date_to);
        auto cert = lab::certify(r["stats"], r.value("sample_count", 0), criteria);
        std::string text = ai_gen::cert_template(dev->first, component_name, r["stats"], cert,
                                                 window_minutes,
                                                 r.contains("unmatched") &&
                                                         r["unmatched"].is_array()
                                                     ? (int)r["unmatched"].size()
                                                     : 0,
                                                 lang);
        auto [narrative, by, notes] =
            narrate(*ctx.db, ctx.settings, lang, text, ai_gen::cert_prompt(text, lang));
        auto now = util::now_utc();
        std::string status = cert.value("status", std::string(""));
        std::optional<util::TimePoint> valid_until;
        if (status == "certified" || status == "conditional")
            valid_until = util::add_seconds(now, valid_days * 86400);
        std::optional<int64_t> cert_id;
        db::Transaction tx(*ctx.db);
        if (persist.value_or(true)) {
            auto stats = r["stats"];
            auto num_or_null = [&](const char *key) -> std::optional<std::string> {
                if (stats.contains(key) && stats[key].is_number())
                    return sql::fmt_double(stats[key].get<double>());
                return std::nullopt;
            };
            int pair_count = stats.contains("pairs") && stats["pairs"].is_number()
                                 ? stats["pairs"].get<int>()
                                 : 0;
            ctx.db->exec_params(
                "INSERT INTO lab_ai_certifications (device_id, component_name, status, "
                "score, window_minutes, sample_count, pair_count, r_squared, slope, "
                "intercept, bias_pct, mape_pct, criteria, checks, stats, narrative, "
                "generated_by, certified_at, valid_until) VALUES (?, ?, ?, ?, ?, ?, ?, ?, "
                "?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                {std::to_string(device_id), component_name, status,
                 sql::fmt_double(cert.value("score", 0.0)),
                 std::to_string(static_cast<int>(std::llround(window_minutes))),
                 std::to_string(r.value("sample_count", 0)), std::to_string(pair_count),
                 num_or_null("r_squared"), num_or_null("slope"), num_or_null("intercept"),
                 num_or_null("bias_pct"), num_or_null("mape_pct"),
                 cert.value("criteria", nlohmann::json::object()).dump(),
                 cert.value("checks", nlohmann::json::array()).dump(), stats.dump(), narrative,
                 by, util::format_db(now),
                 valid_until ? std::optional<std::string>(util::format_db(*valid_until))
                             : std::nullopt});
            auto row = ctx.db->query_one("SELECT last_insert_rowid()");
            if (row && (*row)[0]) cert_id = std::stoll(*(*row)[0]);
            studio::upsert_correlation(*ctx.db, device_id, component_name, r["pairs"],
                                       r["stats"]);
        }
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        nlohmann::json out = r;
        out["device_id"] = device_id;
        out["device_code"] = dev->first;
        out["component_name"] = component_name;
        out["window_minutes"] = window_minutes;
        out["aggregate"] = aggregate;
        out["source"] = "analysis";
        out["status"] = status;
        out["score"] = cert["score"];
        out["checks"] = cert["checks"];
        out["criteria"] = cert["criteria"];
        out["disclaimer"] = cert["disclaimer"];
        out["narrative"] = narrative;
        out["generated_by"] = by;
        out["notes"] = notes;
        out["certification_id"] =
            cert_id ? nlohmann::json(*cert_id) : nlohmann::json(nullptr);
        out["valid_until"] = valid_until
                                 ? nlohmann::json(sql::iso_from_db(util::format_db(*valid_until)) +
                                                  "+00:00")
                                 : nlohmann::json(nullptr);
        return json_response(200, out);
    });
}

void AiStudioController::listCertifications(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "lab", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    std::optional<int64_t> device_id;
    std::optional<std::string> component_name;
    bool latest = false;
    int64_t limit = 100;
    {
        std::string raw = req->getParameter("device_id");
        if (!raw.empty()) {
            int64_t v = 0;
            if (!val::path_int(raw, "device_id", v, problems))
                return callback(problems_response(problems));
            device_id = v;
        }
    }
    std::string raw_comp = req->getParameter("component_name");
    if (!raw_comp.empty()) component_name = raw_comp;
    std::string raw_latest = req->getParameter("latest");
    if (!raw_latest.empty()) {
        std::string s = raw_latest;
        for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        latest = s == "true" || s == "1" || s == "yes" || s == "on";
    }
    if (!val::query_int(req, "limit", 100, 1, 500, limit, problems))
        return callback(problems_response(problems));
    constexpr const char *kCols =
        "id, device_id, component_name, status, score, window_minutes, sample_count, "
        "pair_count, r_squared, bias_pct, mape_pct, generated_by, narrative, checks, "
        "certified_at, valid_until";
    std::vector<db::Row> rows;
    if (latest) {
        auto ids = studio::latest_certification_ids(*ctx.db, device_id, component_name);
        if (!ids.empty()) {
            std::string in_list;
            db::Params params;
            for (size_t i = 0; i < ids.size(); ++i) {
                if (i) in_list += ",";
                in_list += "?";
                params.push_back(std::to_string(ids[i]));
            }
            rows = ctx.db->query("SELECT " + std::string(kCols) +
                                     " FROM lab_ai_certifications WHERE id IN (" + in_list +
                                     ") ORDER BY id DESC",
                                 params);
            if ((int64_t)rows.size() > limit) rows.resize((size_t)limit);
        }
    } else {
        std::string sql = "SELECT " + std::string(kCols) + " FROM lab_ai_certifications WHERE 1=1";
        db::Params params;
        if (device_id) {
            sql += " AND device_id = ?";
            params.push_back(std::to_string(*device_id));
        }
        if (component_name) {
            sql += " AND component_name = ?";
            params.push_back(*component_name);
        }
        sql += " ORDER BY id DESC LIMIT ?";
        params.push_back(std::to_string(limit));
        rows = ctx.db->query(sql, params);
    }
    std::map<int64_t, std::string> codes;
    for (const auto &r : ctx.db->query("SELECT id, device_code FROM devices"))
        if (r[0] && r[1]) codes[std::stoll(*r[0])] = *r[1];
    auto now = util::now_utc();
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : rows) {
        nlohmann::json item;
        auto str_or_null = [&](size_t i) -> nlohmann::json {
            return r[i] ? nlohmann::json(*r[i]) : nlohmann::json(nullptr);
        };
        auto dbl_or_null = [&](size_t i) -> nlohmann::json {
            return r[i] ? nlohmann::json(std::stod(*r[i])) : nlohmann::json(nullptr);
        };
        auto ts_or_null = [&](size_t i) -> nlohmann::json {
            return r[i] ? nlohmann::json(sql::iso_from_db(*r[i]) + "+00:00")
                        : nlohmann::json(nullptr);
        };
        item["id"] = std::stoll(*r[0]);
        int64_t did = std::stoll(*r[1]);
        item["device_id"] = did;
        auto code_it = codes.find(did);
        item["device_code"] =
            code_it != codes.end() ? nlohmann::json(code_it->second) : nlohmann::json(nullptr);
        item["component_name"] = str_or_null(2);
        item["status"] = str_or_null(3);
        item["score"] = dbl_or_null(4);
        item["window_minutes"] = r[5] ? std::stoi(*r[5]) : 0;
        item["sample_count"] = r[6] ? std::stoi(*r[6]) : 0;
        item["pair_count"] = r[7] ? std::stoi(*r[7]) : 0;
        item["r_squared"] = dbl_or_null(8);
        item["bias_pct"] = dbl_or_null(9);
        item["mape_pct"] = dbl_or_null(10);
        item["generated_by"] = str_or_null(11);
        item["narrative"] = str_or_null(12);
        if (r[13]) {
            try {
                item["checks"] = nlohmann::json::parse(*r[13]);
            } catch (...) {
                item["checks"] = nlohmann::json(nullptr);
            }
        } else {
            item["checks"] = nlohmann::json(nullptr);
        }
        item["certified_at"] = ts_or_null(14);
        item["valid_until"] = ts_or_null(15);
        bool expired = false;
        if (r[15]) {
            auto vu = util::parse_datetime(*r[15]);
            if (vu && *vu < now) expired = true;
        }
        item["expired"] = expired;
        item["disclaimer"] = {{"zh", lab::kDisclaimerZh}, {"en", lab::kDisclaimerEn}};
        out.push_back(item);
    }
    return callback(json_response(200, out));
}

}  // namespace aims::http
