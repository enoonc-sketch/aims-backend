// LLM engine — see llm_engine.h.
#include "llm_engine.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>

#include "dlfcn_compat.h"

#include <curl/curl.h>

#include "ai_cores.h"
#include "logger.h"
#include "model_registry.h"

namespace aims::llm {
namespace fs = std::filesystem;

namespace {

// ---- minimal llama.cpp C API (layouts from the 0.2.90 wheel's ctypes) ----
using llama_token = int32_t;
using llama_pos = int32_t;
using llama_seq_id = int32_t;
struct llama_model;
struct llama_context;

struct llama_batch {
    int32_t n_tokens = 0;
    llama_token *token = nullptr;
    float *embd = nullptr;
    llama_pos *pos = nullptr;
    int32_t *n_seq_id = nullptr;
    llama_seq_id **seq_id = nullptr;
    int8_t *logits = nullptr;
    llama_pos all_pos_0 = 0;
    llama_pos all_pos_1 = 0;
    llama_seq_id all_seq_id = 0;
};

struct llama_model_params {
    int32_t n_gpu_layers = 0;
    int split_mode = 0;
    int32_t main_gpu = 0;
    float *tensor_split = nullptr;
    const char *rpc_servers = nullptr;
    void *progress_callback = nullptr;
    void *progress_callback_user_data = nullptr;
    void *kv_overrides = nullptr;
    bool vocab_only = false;
    bool use_mmap = true;
    bool use_mlock = false;
    bool check_tensors = false;
};

struct llama_context_params {
    uint32_t seed = 0;
    uint32_t n_ctx = 0;
    uint32_t n_batch = 0;
    uint32_t n_ubatch = 0;
    uint32_t n_seq_max = 0;
    uint32_t n_threads = 0;
    uint32_t n_threads_batch = 0;
    int rope_scaling_type = 0;
    int pooling_type = 0;
    int attention_type = 0;
    float rope_freq_base = 0;
    float rope_freq_scale = 0;
    float yarn_ext_factor = 0;
    float yarn_attn_factor = 0;
    float yarn_beta_fast = 0;
    float yarn_beta_slow = 0;
    uint32_t yarn_orig_ctx = 0;
    float defrag_thold = 0;
    void *cb_eval = nullptr;
    void *cb_eval_user_data = nullptr;
    int type_k = 0;
    int type_v = 0;
    bool logits_all = false;
    bool embeddings = false;
    bool offload_kqv = false;
    bool flash_attn = false;
    void *abort_callback = nullptr;
    void *abort_callback_data = nullptr;
};

struct llama_chat_message {
    const char *role = nullptr;
    const char *content = nullptr;
};

struct LlamaApi {
    void *lib = nullptr;
    void (*backend_init)() = nullptr;
    llama_model_params (*model_default_params)() = nullptr;
    llama_context_params (*context_default_params)() = nullptr;
    llama_model *(*load_model_from_file)(const char *, llama_model_params) = nullptr;
    void (*free_model)(llama_model *) = nullptr;
    llama_context *(*new_context_with_model)(llama_model *, llama_context_params) = nullptr;
    void (*free)(llama_context *) = nullptr;
    int32_t (*n_vocab)(const llama_model *) = nullptr;
    int32_t (*n_embd)(const llama_model *) = nullptr;
    int32_t (*token_bos)(const llama_model *) = nullptr;
    int32_t (*token_eos)(const llama_model *) = nullptr;
    // Optional (older libllama builds lack it): true for any
    // end-of-generation token, not just token_eos. Falls back to the eos
    // comparison when the symbol is absent.
    bool (*token_is_eog)(const llama_model *, int32_t) = nullptr;
    int32_t (*tokenize)(const llama_model *, const char *, int32_t, llama_token *, int32_t, bool, bool) = nullptr;
    int32_t (*detokenize)(const llama_model *, const llama_token *, int32_t, char *, int32_t, bool, bool) = nullptr;
    llama_batch (*batch_get_one)(llama_token *, int32_t, llama_pos, llama_seq_id) = nullptr;
    llama_batch (*batch_init)(int32_t, int32_t, int32_t) = nullptr;
    void (*batch_free)(llama_batch) = nullptr;
    int (*decode)(llama_context *, llama_batch) = nullptr;
    float *(*get_logits_ith)(llama_context *, int32_t) = nullptr;
    float *(*get_embeddings_seq)(llama_context *, llama_seq_id) = nullptr;
    void (*set_embeddings)(llama_context *, bool) = nullptr;
    void (*kv_cache_clear)(llama_context *) = nullptr;
    int32_t (*chat_apply_template)(const llama_model *, const char *, const llama_chat_message *,
                                   size_t, bool, char *, int32_t) = nullptr;
    int32_t (*model_meta_val_str)(const llama_model *, const char *, char *, size_t) = nullptr;

    bool load(const std::string &path) {
        // libllama links against libggml in the same directory: load it
        // first (RTLD_GLOBAL) so the loader finds it without LD_LIBRARY_PATH.
        // Windows: llama.dll's ggml imports resolve from the application
        // directory automatically; preloading the same names is harmless
        // belt-and-braces (missing files are skipped).
        std::string dir = fs::path(path).parent_path().string();
#ifdef _WIN32
        static const char *kDeps[] = {"ggml.dll", "ggml-base.dll", "ggml-cpu.dll",
                                      "libomp.dll"};
#else
        static const char *kDeps[] = {"libggml.so", "libggml-cpu.so", "libggml-base.so"};
#endif
        for (const char *dep : kDeps) {
            std::string dep_path = dir + "/" + dep;
            std::error_code ec;
            if (fs::is_regular_file(dep_path, ec))
                dlopen(dep_path.c_str(), RTLD_NOW | RTLD_GLOBAL);
        }
        lib = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!lib) return false;
        auto sym = [&](const char *name) { return dlsym(lib, name); };
        backend_init = reinterpret_cast<decltype(backend_init)>(sym("llama_backend_init"));
        model_default_params = reinterpret_cast<decltype(model_default_params)>(sym("llama_model_default_params"));
        context_default_params = reinterpret_cast<decltype(context_default_params)>(sym("llama_context_default_params"));
        load_model_from_file = reinterpret_cast<decltype(load_model_from_file)>(sym("llama_load_model_from_file"));
        free_model = reinterpret_cast<decltype(free_model)>(sym("llama_free_model"));
        new_context_with_model = reinterpret_cast<decltype(new_context_with_model)>(sym("llama_new_context_with_model"));
        free = reinterpret_cast<decltype(free)>(sym("llama_free"));
        n_vocab = reinterpret_cast<decltype(n_vocab)>(sym("llama_n_vocab"));
        n_embd = reinterpret_cast<decltype(n_embd)>(sym("llama_n_embd"));
        token_bos = reinterpret_cast<decltype(token_bos)>(sym("llama_token_bos"));
        token_eos = reinterpret_cast<decltype(token_eos)>(sym("llama_token_eos"));
        token_is_eog = reinterpret_cast<decltype(token_is_eog)>(sym("llama_token_is_eog"));
        tokenize = reinterpret_cast<decltype(tokenize)>(sym("llama_tokenize"));
        detokenize = reinterpret_cast<decltype(detokenize)>(sym("llama_detokenize"));
        batch_get_one = reinterpret_cast<decltype(batch_get_one)>(sym("llama_batch_get_one"));
        batch_init = reinterpret_cast<decltype(batch_init)>(sym("llama_batch_init"));
        batch_free = reinterpret_cast<decltype(batch_free)>(sym("llama_batch_free"));
        decode = reinterpret_cast<decltype(decode)>(sym("llama_decode"));
        get_logits_ith = reinterpret_cast<decltype(get_logits_ith)>(sym("llama_get_logits_ith"));
        get_embeddings_seq = reinterpret_cast<decltype(get_embeddings_seq)>(sym("llama_get_embeddings_seq"));
        set_embeddings = reinterpret_cast<decltype(set_embeddings)>(sym("llama_set_embeddings"));
        kv_cache_clear = reinterpret_cast<decltype(kv_cache_clear)>(sym("llama_kv_cache_clear"));
        chat_apply_template = reinterpret_cast<decltype(chat_apply_template)>(sym("llama_chat_apply_template"));
        model_meta_val_str = reinterpret_cast<decltype(model_meta_val_str)>(sym("llama_model_meta_val_str"));
        return backend_init && model_default_params && context_default_params &&
               load_model_from_file && free_model && new_context_with_model && free &&
               n_vocab && n_embd && token_bos && token_eos && tokenize && detokenize &&
               batch_get_one && batch_init && batch_free && decode && get_logits_ith &&
               get_embeddings_seq && set_embeddings && kv_cache_clear;
    }
};

std::string find_llama_lib() {
    const char *env = std::getenv("AIMS_LLAMA_LIB");
    std::vector<std::string> candidates;
    if (env && *env) {
        std::string e(env);
        std::error_code ec;
        if (fs::is_directory(e, ec)) {
#ifdef _WIN32
            candidates.push_back(e + "/llama.dll");
#else
            candidates.push_back(e + "/libllama.so");
#endif
        } else {
            candidates.push_back(e);
        }
    }
#ifdef _WIN32
    // Installed layout: llama.dll sits next to AIMS.exe (the installer
    // stages it there; see cpp/installer/package-windows.ps1). Resolve the
    // exe directory at runtime — no registry/env setup needed.
    {
        char exe_path[MAX_PATH] = {0};
        if (::GetModuleFileNameA(nullptr, exe_path, MAX_PATH) > 0) {
            std::string dir = fs::path(exe_path).parent_path().string();
            candidates.push_back(dir + "/llama.dll");
        }
    }
#else
    const char *home = std::getenv("HOME");
    if (home && *home) {
        candidates.push_back(std::string(home) +
                             "/workspace/aims-venv/lib/python3.12/site-packages/llama_cpp/lib/libllama.so");
    }
    candidates.push_back("aims-venv/lib/python3.12/site-packages/llama_cpp/lib/libllama.so");
    candidates.push_back("/usr/lib/x86_64-linux-gnu/libllama.so");
    candidates.push_back("/usr/local/lib/libllama.so");
    candidates.push_back("/usr/lib/libllama.so");
#endif
    for (const auto &c : candidates) {
        std::error_code ec;
        if (fs::is_regular_file(c, ec)) return c;
    }
    return "";
}

LlamaApi &llama_api() {
    static LlamaApi api;
    static bool tried = false;
    if (!tried) {
        tried = true;
        std::string path = find_llama_lib();
        if (!path.empty() && api.load(path)) {
            api.backend_init();
            log::info("llm", "llama.cpp backend loaded: " + path + " (llama-cpp-python " +
                                 std::string(kLlamaCppPythonVersion) + ")");
        } else {
            log::warn("llm", "no loadable libllama found; local GGUF inference unavailable");
        }
    }
    return api;
}

const std::string kTruncMark = "\n…（内容过长，已截断中间部分）…\n";

// Trim text to at most `budget` tokens, keeping the head (instructions)
// and the tail (the user's question), dropping the middle — mirrors
// llm_local._fit_text.
std::string fit_text(LlamaApi &api, llama_model *model, const std::string &text, int budget,
                     double head_ratio = 0.6) {
    if (budget <= 0) return "";
    std::vector<llama_token> toks(text.size() + 8);
    int n = api.tokenize(model, text.c_str(), static_cast<int32_t>(text.size()), toks.data(),
                         static_cast<int32_t>(toks.size()), false, false);
    if (n < 0) {
        // Tokenizer unavailable — conservative char cap.
        size_t cap = static_cast<size_t>((std::max)(budget, 1));
        if (text.size() <= cap) return text;
        return text.substr(0, cap / 2) + kTruncMark + text.substr(text.size() - cap / 2);
    }
    if (n <= budget) return text;
    std::vector<llama_token> mark_toks(kTruncMark.size() + 8);
    int mark_n = api.tokenize(model, kTruncMark.c_str(), static_cast<int32_t>(kTruncMark.size()),
                              mark_toks.data(), static_cast<int32_t>(mark_toks.size()), false, false);
    if (mark_n < 0) mark_n = 4;
    int keep = (std::max)(budget - mark_n, 2);
    int head_n = static_cast<int>(keep * head_ratio);
    int tail_n = keep - head_n;
    auto detok = [&](const llama_token *t, int cnt) {
        std::string buf;
        buf.resize(cnt * 8 + 16);
        int out = api.detokenize(model, t, cnt, buf.data(), static_cast<int32_t>(buf.size()), false, false);
        if (out < 0) return std::string();
        return buf.substr(0, static_cast<size_t>(out));
    };
    std::string head = detok(toks.data(), head_n);
    std::string tail = tail_n > 0 ? detok(toks.data() + (n - tail_n), tail_n) : "";
    return head + kTruncMark + tail;
}

std::vector<llama_token> tokenize_all(LlamaApi &api, llama_model *model, const std::string &text,
                                      bool add_special) {
    std::vector<llama_token> toks(text.size() + 16);
    int n = api.tokenize(model, text.c_str(), static_cast<int32_t>(text.size()), toks.data(),
                         static_cast<int32_t>(toks.size()), add_special, false);
    if (n < 0) return {};
    toks.resize(static_cast<size_t>(n));
    return toks;
}

class LlamaCppEngine : public LlmEngine {
public:
    LlamaCppEngine(LlamaApi &api, llama_model *model, llama_context *ctx, int n_ctx,
                   bool embedding, int n_embd)
        : api_(api), model_(model), ctx_(ctx), n_ctx_(n_ctx), embedding_(embedding),
          n_embd_(n_embd) {}
    ~LlamaCppEngine() override {
        if (ctx_) api_.free(ctx_);
        if (model_) api_.free_model(model_);
    }

    std::string backend_name() const override { return "llama.cpp"; }
    int context_size() const override { return n_ctx_; }

    std::optional<std::string> chat(const std::string &prompt,
                                    const std::optional<std::string> &system) override {
        if (embedding_) return std::nullopt;
        std::lock_guard<std::mutex> lock(mutex_);
        int max_new = max_tokens_;
        int overhead = 64;
        int system_budget = (std::max)((n_ctx_ - max_new - overhead) / 4, 64);
        std::string sys = system ? fit_text(api_, model_, *system, system_budget) : "";
        int sys_tokens = 0;
        if (!sys.empty()) {
            auto t = tokenize_all(api_, model_, sys, false);
            sys_tokens = static_cast<int>(t.size());
        }
        int prompt_budget = (std::max)(n_ctx_ - max_new - overhead - sys_tokens, 128);
        std::string fitted = fit_text(api_, model_, prompt, prompt_budget);

        // Build the chat-templated prompt; fall back to plain text when the
        // model ships no usable template.
        std::string full;
        if (api_.chat_apply_template) {
            std::vector<llama_chat_message> msgs;
            std::string sys_holder = sys;
            if (!sys.empty()) msgs.push_back({"system", sys_holder.c_str()});
            msgs.push_back({"user", fitted.c_str()});
            std::vector<char> buf(16384);
            int32_t rc = api_.chat_apply_template(model_, nullptr, msgs.data(), msgs.size(),
                                                  true, buf.data(),
                                                  static_cast<int32_t>(buf.size()));
            if (rc > 0 && rc <= static_cast<int32_t>(buf.size())) {
                full.assign(buf.data(), static_cast<size_t>(rc));
            } else if (rc > static_cast<int32_t>(buf.size())) {
                buf.resize(static_cast<size_t>(rc));
                rc = api_.chat_apply_template(model_, nullptr, msgs.data(), msgs.size(), true,
                                              buf.data(), static_cast<int32_t>(buf.size()));
                if (rc > 0) full.assign(buf.data(), static_cast<size_t>(rc));
            }
        }
        if (full.empty()) {
            full = sys.empty() ? fitted : (sys + "\n" + fitted);
        }

        auto tokens = tokenize_all(api_, model_, full, true);
        if (tokens.empty()) return std::nullopt;
        api_.kv_cache_clear(ctx_);
        // Decode the prompt in one batch (n_batch == n_ctx).
        llama_batch batch = api_.batch_init(static_cast<int32_t>(tokens.size()), 0, 1);
        for (size_t i = 0; i < tokens.size(); ++i) {
            batch.token[i] = tokens[i];
            batch.pos[i] = static_cast<llama_pos>(i);
            // llama_batch_init does NOT initialise seq_id / n_seq_id —
            // they are uninitialised memory. Set them explicitly (one
            // sequence, id 0), exactly like llama-cpp-python's set_batch;
            // garbage seq ids trip llama.cpp's MEAN-pooling assert and
            // crash the server.
            batch.n_seq_id[i] = 1;
            batch.seq_id[i][0] = 0;
            batch.logits[i] = (i + 1 == tokens.size()) ? 1 : 0;
        }
        batch.n_tokens = static_cast<int32_t>(tokens.size());
        int rc = api_.decode(ctx_, batch);
        api_.batch_free(batch);
        if (rc != 0) return std::nullopt;

        int32_t eos = api_.token_eos(model_);
        int32_t n_vocab = api_.n_vocab(model_);
        std::vector<llama_token> out_tokens;
        std::string running;  // detokenized pieces so far, for stop-string checks
        int pos = static_cast<int>(tokens.size());
        // Deterministic RNG for this generation: FNV-1a over the prompt
        // tokens, so the same prompt + model gives the same output.
        uint64_t rng_state = 1469598103934665603ull;
        for (llama_token t : tokens) {
            rng_state ^= static_cast<uint64_t>(static_cast<uint32_t>(t));
            rng_state *= 1099511628211ull;
        }
        for (int step = 0; step < max_new; ++step) {
            // get_logits_ith indexes TOKENS within the last decoded batch
            // (llama-cpp-python passes the last prompt token's index):
            // after the prompt decode the logits live at the last prompt
            // token; after each single-token decode they live at index 0.
            // Passing 0 after the prompt decode returns NULL (that token
            // never requested logits) and silently killed all local chat.
            float *logits = api_.get_logits_ith(
                ctx_, step == 0 ? static_cast<int32_t>(tokens.size()) - 1 : 0);
            if (!logits) break;
            // Temperature sampling + repetition penalty (stage-3 decode
            // fix): greedy argmax loops on diagnose polish with the small
            // Qwen 0.5B model. sample_next_token mutates the logits
            // buffer in place (penalty, then softmax) — safe: the logits
            // are re-derived from the next decode step.
            int32_t best = sample_next_token(logits, n_vocab, out_tokens, temperature_,
                                             repeat_penalty_, rng_state);
            // Stop on any end-of-generation token (llama-cpp-python checks
            // llama_token_is_eog, not just token_eos — some models end
            // with a different EOG token than their eos).
            bool is_eog = api_.token_is_eog ? api_.token_is_eog(model_, best)
                                            : (best == eos);
            if (is_eog) break;
            out_tokens.push_back(best);
            // Stop-string check on the generated text, like
            // llama-cpp-python's `create_completion`: a small model can emit
            // "<|im_end|>" as ordinary text (imitating a transcript) instead
            // of the real EOG token, and then keep inventing fake turns.
            // Detokenize just this token's piece and watch the running text
            // for a ChatML marker.
            {
                llama_token tok = best;
                // One token's piece can be up to the model's max token
                // length (256 bytes for Qwen); a 16-byte buffer would make
                // detokenize fail for long tokens and the marker check
                // below would silently miss them.
                std::string piece;
                piece.resize(320);
                int pc = api_.detokenize(model_, &tok, 1, piece.data(),
                                         static_cast<int32_t>(piece.size()), false, false);
                if (pc > 0) running += piece.substr(0, static_cast<size_t>(pc));
                // A marker anywhere in the running text means stop (the
                // final answer is truncated at it below); compare against
                // the raw running text, not the trimmed truncation.
                if (running.find("<|im_end|>") != std::string::npos ||
                    running.find("<|im_start|>") != std::string::npos ||
                    running.find("<|endoftext|>") != std::string::npos)
                    break;
                // Repetition backstop: stop early instead of burning the
                // whole token budget on a loop (the final answer is cut
                // at the repeat below, so the looped tail never ships).
                if (has_repeated_sentence(running)) break;
            }
            llama_token tok = best;
            llama_batch b = api_.batch_get_one(&tok, 1, pos, 0);
            ++pos;
            if (api_.decode(ctx_, b) != 0) break;
        }
        api_.kv_cache_clear(ctx_);
        if (out_tokens.empty()) return std::nullopt;
        std::string buf;
        buf.resize(out_tokens.size() * 8 + 16);
        int out = api_.detokenize(model_, out_tokens.data(),
                                  static_cast<int32_t>(out_tokens.size()), buf.data(),
                                  static_cast<int32_t>(buf.size()), false, false);
        if (out < 0) return std::nullopt;
        // Cut a looped tail first (a loop that slipped past the early stop
        // still comes back without its repeated sentences), then the
        // ChatML-marker cut.
        std::string answer = truncate_at_chat_stop(
            truncate_at_repetition(buf.substr(0, static_cast<size_t>(out))));
        // Trim like Python (strip()).
        size_t a = answer.find_first_not_of(" \t\r\n");
        size_t b = answer.find_last_not_of(" \t\r\n");
        if (a == std::string::npos) return std::nullopt;
        return answer.substr(a, b - a + 1);
    }

    std::optional<std::vector<std::vector<float>>> embed(
        const std::vector<std::string> &texts) override {
        if (!embedding_ || texts.empty()) return std::nullopt;
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::vector<float>> out;
        for (const auto &text : texts) {
            std::string fitted = fit_text(api_, model_, text, (std::max)(n_ctx_ - 8, 16), 0.8);
            auto tokens = tokenize_all(api_, model_, fitted, true);
            if (tokens.empty()) return std::nullopt;
            api_.kv_cache_clear(ctx_);
            llama_batch batch = api_.batch_init(static_cast<int32_t>(tokens.size()), 0, 1);
            for (size_t i = 0; i < tokens.size(); ++i) {
                batch.token[i] = tokens[i];
                batch.pos[i] = static_cast<llama_pos>(i);
                // See chat(): seq ids must be set explicitly.
                batch.n_seq_id[i] = 1;
                batch.seq_id[i][0] = 0;
                // The last token must request output: with pooling, llama.cpp
                // only produces the sequence embedding when some token asks
                // for output (llama-cpp-python's add_sequence sets
                // logits[-1] = True unconditionally). All-zero logits
                // crashed the server in llama_get_embeddings_seq.
                batch.logits[i] = (i + 1 == tokens.size()) ? 1 : 0;
            }
            batch.n_tokens = static_cast<int32_t>(tokens.size());
            int rc = api_.decode(ctx_, batch);
            api_.batch_free(batch);
            if (rc != 0) return std::nullopt;
            float *emb = api_.get_embeddings_seq(ctx_, 0);
            if (!emb) return std::nullopt;
            out.emplace_back(emb, emb + n_embd_);
        }
        api_.kv_cache_clear(ctx_);
        return out;
    }

    void set_max_tokens(int n) { max_tokens_ = n; }
    void set_temperature(double t) { temperature_ = t; }
    void set_repeat_penalty(double p) { repeat_penalty_ = p; }

private:
    LlamaApi &api_;
    llama_model *model_ = nullptr;
    llama_context *ctx_ = nullptr;
    int n_ctx_ = 0;
    bool embedding_ = false;
    int n_embd_ = 0;
    int max_tokens_ = 512;
    // Decode strategy (stage-3 decode fix): temperature sampling aligned
    // with Python (0.3) + repetition penalty (1.1). Set from Settings in
    // make_llama_engine; tunable via AI_LOCAL_LLM_TEMPERATURE /
    // AI_LOCAL_LLM_REPEAT_PENALTY.
    double temperature_ = 0.3;
    double repeat_penalty_ = 1.1;
    std::mutex mutex_;
};

// ---- remote (OpenAI-compatible) engine ---------------------------------
size_t curl_string_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    auto *s = static_cast<std::string *>(userdata);
    s->append(ptr, size * nmemb);
    return size * nmemb;
}

std::optional<std::string> remote_post(const Settings &settings, const std::string &path,
                                       const std::string &body_json, long timeout_seconds) {
    CURL *curl = curl_easy_init();
    if (!curl) return std::nullopt;
    std::string url = settings.ai_api_base;
    while (!url.empty() && url.back() == '/') url.pop_back();
    url += path;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body_json.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body_json.size()));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_seconds);
    curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    std::string auth = "Authorization: Bearer " + settings.ai_api_key;
    headers = curl_slist_append(headers, auth.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    std::string body;
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_string_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK || code < 200 || code >= 300) return std::nullopt;
    return body;
}

class RemoteEngine : public LlmEngine {
public:
    explicit RemoteEngine(Settings s) : settings_(std::move(s)) {}
    std::string backend_name() const override { return "remote-openai-compatible"; }

    std::optional<std::string> chat(const std::string &prompt,
                                    const std::optional<std::string> &system) override {
        nlohmann::json req;
        req["model"] = settings_.ai_chat_model;
        nlohmann::json messages = nlohmann::json::array();
        if (system) messages.push_back({{"role", "system"}, {"content", *system}});
        messages.push_back({{"role", "user"}, {"content", prompt}});
        req["messages"] = messages;
        auto body = remote_post(settings_, "/chat/completions", req.dump(), 30);
        if (!body) return std::nullopt;
        try {
            auto j = nlohmann::json::parse(*body);
            std::string content = j["choices"][0]["message"]["content"].get<std::string>();
            size_t a = content.find_first_not_of(" \t\r\n");
            if (a == std::string::npos) return std::nullopt;
            size_t b = content.find_last_not_of(" \t\r\n");
            return content.substr(a, b - a + 1);
        } catch (...) {
            return std::nullopt;
        }
    }

    std::optional<std::vector<std::vector<float>>> embed(
        const std::vector<std::string> &texts) override {
        if (texts.empty()) return std::nullopt;
        nlohmann::json req;
        req["model"] = settings_.ai_embedding_model;
        req["input"] = texts;
        auto body = remote_post(settings_, "/embeddings", req.dump(), 60);
        if (!body) return std::nullopt;
        try {
            auto j = nlohmann::json::parse(*body);
            std::vector<std::pair<int, std::vector<float>>> items;
            for (const auto &it : j["data"]) {
                std::vector<float> v;
                for (const auto &x : it["embedding"]) v.push_back(x.get<float>());
                items.emplace_back(it["index"].get<int>(), std::move(v));
            }
            std::sort(items.begin(), items.end(),
                      [](const auto &a, const auto &b) { return a.first < b.first; });
            std::vector<std::vector<float>> out;
            for (auto &it : items) out.push_back(std::move(it.second));
            return out;
        } catch (...) {
            return std::nullopt;
        }
    }

private:
    Settings settings_;
};

// ---- mock engine (unit tests only) -------------------------------------
class MockEngine : public LlmEngine {
public:
    explicit MockEngine(int dim) : dim_(dim) {}
    std::string backend_name() const override { return "mock"; }
    std::optional<std::string> chat(const std::string &prompt,
                                    const std::optional<std::string> &) override {
        return "MOCK-ANSWER: " + prompt.substr(0, 40);
    }
    std::optional<std::vector<std::vector<float>>> embed(
        const std::vector<std::string> &texts) override {
        std::vector<std::vector<float>> out;
        for (const auto &t : texts) {
            // Deterministic hashed bag-of-words vector (L2-normalised) so
            // cosine similarity is meaningful in tests.
            std::vector<float> v(static_cast<size_t>(dim_), 0.0f);
            std::string lower = t;
            for (char &c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            std::string cur;
            auto flush = [&]() {
                if (cur.size() < 2) {
                    cur.clear();
                    return;
                }
                size_t h = std::hash<std::string>{}(cur);
                v[h % static_cast<size_t>(dim_)] += 1.0f;
                cur.clear();
            };
            for (char c : lower) {
                bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
                if (alnum) {
                    cur += c;
                } else {
                    flush();
                }
            }
            flush();
            float norm = 0;
            for (float x : v) norm += x * x;
            norm = std::sqrt(norm);
            if (norm > 0)
                for (float &x : v) x /= norm;
            out.push_back(std::move(v));
        }
        return out;
    }

private:
    int dim_;
};

// ---- manager state ------------------------------------------------------
std::mutex g_mutex;
std::map<std::string, std::shared_ptr<LlmEngine>> g_handles;
std::map<std::string, std::string> g_reasons;

std::shared_ptr<LlmEngine> get_handle(db::Db &db, const Settings &settings,
                                      const std::string &kind) {
    std::lock_guard<std::mutex> lock(g_mutex);
    bool enabled = kind == "llm" ? settings.ai_local_llm_enabled
                                 : settings.ai_local_embedding_enabled;
    if (!enabled) {
        g_reasons[kind] = kind == "llm" ? "本地 LLM 已在配置中禁用 (AI_LOCAL_LLM_ENABLED=false)"
                                       : "本地 embedding 已在配置中禁用 (AI_LOCAL_EMBEDDING_ENABLED=false)";
        return nullptr;
    }
    std::string core_id = registry::get_active(settings.models_dir, kind);
    if (core_id.empty()) {
        g_reasons[kind] = "尚未选择要激活的模型";
        return nullptr;
    }
    std::string cache_key = kind + ":" + core_id;
    auto it = g_handles.find(cache_key);
    if (it != g_handles.end()) return it->second;
    auto path = ai_cores::get_model_path(db, settings.models_dir, core_id);
    if (!path) {
        g_reasons[kind] = "模型 " + core_id + " 尚未下载完成，请到 模型下载 页面下载";
        return nullptr;
    }
    if (!llama_api().lib) {
        g_reasons[kind] =
            "推理引擎 llama.cpp 未安装或加载失败 — 如果这是打包后的 EXE，通常是因为构建时漏打包了依赖库";
        return nullptr;
    }
    std::string error;
    auto engine = make_llama_engine(*path, kind == "embedding", settings, error);
    if (!engine) {
        g_reasons[kind] = "模型文件加载失败 — 文件可能已损坏，请重新下载" +
                          (error.empty() ? std::string() : " (" + error + ")");
        return nullptr;
    }
    g_reasons.erase(kind);
    for (auto itr = g_handles.begin(); itr != g_handles.end();) {
        if (itr->first.rfind(kind + ":", 0) == 0)
            itr = g_handles.erase(itr);
        else
            ++itr;
    }
    g_handles[cache_key] = engine;
    log::info("llm", "loaded local " + kind + " model " + core_id + " from " + *path);
    return engine;
}

}  // namespace

// NOTE: defined here, outside the anonymous namespace — llm_engine.h
// declares it as aims::llm::truncate_at_chat_stop (external linkage, used
// by the unit test and by narration code). It was previously defined inside
// the anonymous namespace, so the test link failed with an undefined
// reference (C++20 + vcpkg build, 2026-11-24). The in-engine call site
// (LlamaCppEngine, inside the anonymous namespace) still resolves it via
// the enclosing aims::llm scope.
std::string truncate_at_chat_stop(const std::string &text) {
    static const char *kMarkers[] = {"<|im_end|>", "<|im_start|>", "<|endoftext|>"};
    size_t cut = std::string::npos;
    for (const char *m : kMarkers) {
        size_t p = text.find(m);
        if (p != std::string::npos && (cut == std::string::npos || p < cut)) cut = p;
    }
    if (cut == std::string::npos) return text;
    std::string out = text.substr(0, cut);
    size_t b = out.find_last_not_of(" \t\r\n");
    return b == std::string::npos ? std::string() : out.substr(0, b + 1);
}

namespace {

// xorshift64* — tiny deterministic RNG (no <random> engine state to carry;
// seeded per chat() call from the prompt tokens).
uint64_t xorshift64star(uint64_t &state) {
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return state * 0x2545F4914F6CDD1Dull;
}

double uniform01(uint64_t &state) {
    // 53 random bits -> [0, 1).
    return static_cast<double>(xorshift64star(state) >> 11) * (1.0 / 9007199254740992.0);
}

std::string normalize_sentence(const std::string &s) {
    std::string out;
    bool last_space = true;  // also trims leading whitespace
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!last_space) out += ' ';
            last_space = true;
        } else {
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            last_space = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// Split into sentences on '.', '!', '?' followed by whitespace/end.
// The terminator stays attached to its sentence.
std::vector<std::string> split_sentences(const std::string &text) {
    std::vector<std::string> out;
    size_t start = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if ((c == '.' || c == '!' || c == '?') &&
            (i + 1 >= text.size() ||
             std::isspace(static_cast<unsigned char>(text[i + 1])))) {
            size_t end = i + 1;
            out.push_back(text.substr(start, end - start));
            start = end;
        }
    }
    if (start < text.size()) out.push_back(text.substr(start));
    return out;
}

}  // namespace

int32_t sample_next_token(float *logits, int32_t n_vocab,
                          const std::vector<int32_t> &recent, double temperature,
                          double repeat_penalty, uint64_t &rng_state) {
    if (!logits || n_vocab <= 0) return 0;
    if (repeat_penalty != 1.0 && !recent.empty()) {
        // CTRL-style repetition penalty on tokens emitted so far.
        std::vector<bool> seen(static_cast<size_t>(n_vocab), false);
        for (int32_t t : recent) {
            if (t < 0 || t >= n_vocab || seen[static_cast<size_t>(t)]) continue;
            seen[static_cast<size_t>(t)] = true;
            if (logits[t] > 0)
                logits[t] = static_cast<float>(logits[t] / repeat_penalty);
            else
                logits[t] = static_cast<float>(logits[t] * repeat_penalty);
        }
    }
    if (temperature <= 0.0) {
        int32_t best = 0;
        for (int32_t i = 1; i < n_vocab; ++i)
            if (logits[i] > logits[best]) best = i;
        return best;
    }
    float max_logit = logits[0];
    for (int32_t i = 1; i < n_vocab; ++i)
        if (logits[i] > max_logit) max_logit = logits[i];
    // Temperature-softmax (subtract max for numerical stability).
    double sum = 0;
    for (int32_t i = 0; i < n_vocab; ++i) {
        double p = std::exp((static_cast<double>(logits[i]) - max_logit) / temperature);
        logits[i] = static_cast<float>(p);  // reuse the buffer as probabilities
        sum += p;
    }
    double draw = uniform01(rng_state) * sum;
    double acc = 0;
    for (int32_t i = 0; i < n_vocab; ++i) {
        acc += logits[i];
        if (draw < acc) return i;
    }
    return n_vocab - 1;
}

bool has_repeated_sentence(const std::string &text) {
    return truncate_at_repetition(text) != text;
}

std::string truncate_at_repetition(const std::string &text) {
    auto sentences = split_sentences(text);
    if (sentences.size() < 3) return text;
    // Look at the last 8 sentences: if any sentence (len >= 10 after
    // normalisation) appears 3+ times, cut just before its SECOND
    // occurrence — the looped tail starts there.
    size_t window_start = sentences.size() > 8 ? sentences.size() - 8 : 0;
    for (size_t i = window_start; i < sentences.size(); ++i) {
        std::string norm = normalize_sentence(sentences[i]);
        if (norm.size() < 10) continue;
        size_t count = 0;
        size_t second = std::string::npos;
        for (size_t j = i; j < sentences.size(); ++j) {
            if (normalize_sentence(sentences[j]) == norm) {
                ++count;
                if (count == 2) second = j;
                if (count >= 3) break;
            }
        }
        if (count >= 3 && second != std::string::npos) {
            std::string out;
            for (size_t k = 0; k < second; ++k) out += sentences[k];
            size_t b = out.find_last_not_of(" \t\r\n");
            return b == std::string::npos ? std::string() : out.substr(0, b + 1);
        }
    }
    return text;
}

bool llama_backend_available() { return llama_api().lib != nullptr; }

std::string llama_library_path() { return find_llama_lib(); }

std::shared_ptr<LlmEngine> make_llama_engine(const std::string &model_path, bool embedding,
                                             const Settings &settings, std::string &error) {
    LlamaApi &api = llama_api();
    if (!api.lib) {
        error = "libllama not found";
        return nullptr;
    }
    auto mparams = api.model_default_params();
    mparams.n_gpu_layers = settings.ai_local_llm_gpu_layers;
    llama_model *model = api.load_model_from_file(model_path.c_str(), mparams);
    if (!model) {
        error = "llama_load_model_from_file failed";
        return nullptr;
    }
    auto cparams = api.context_default_params();
    cparams.n_ctx = static_cast<uint32_t>(embedding ? 512 : settings.ai_local_llm_ctx);
    cparams.n_batch = cparams.n_ctx;
    cparams.n_ubatch = std::min<uint32_t>(512, cparams.n_ctx);
    cparams.n_threads = static_cast<uint32_t>(settings.ai_local_llm_threads);
    cparams.n_threads_batch = cparams.n_threads;
    if (embedding) {
        cparams.embeddings = true;
        // Do NOT set pooling_type: leave it at the default (UNSPECIFIED)
        // so llama.cpp infers the model's own pooling, exactly like
        // llama-cpp-python does. Forcing MEAN here produced vectors with
        // cosine 0.90 against Python's CLS-pooled vectors for
        // bge-small-zh-v1.5 (pooling_type 2) — a different embedding.
    }
    llama_context *ctx = api.new_context_with_model(model, cparams);
    if (!ctx) {
        api.free_model(model);
        error = "llama_new_context_with_model failed";
        return nullptr;
    }
    int n_embd = api.n_embd(model);
    auto engine = std::make_shared<LlamaCppEngine>(api, model, ctx,
                                                   static_cast<int>(cparams.n_ctx), embedding, n_embd);
    engine->set_max_tokens(settings.ai_local_llm_max_tokens);
    engine->set_temperature(settings.ai_local_llm_temperature);
    engine->set_repeat_penalty(settings.ai_local_llm_repeat_penalty);
    return engine;
}

std::shared_ptr<LlmEngine> make_remote_engine(const Settings &settings) {
    if (settings.ai_api_key.empty()) return nullptr;
    return std::make_shared<RemoteEngine>(settings);
}

std::shared_ptr<LlmEngine> make_mock_engine(int embedding_dim) {
    return std::make_shared<MockEngine>(embedding_dim);
}

void unload(const std::string &kind) {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto it = g_handles.begin(); it != g_handles.end();) {
        if (it->first == kind || it->first.rfind(kind + ":", 0) == 0)
            it = g_handles.erase(it);
        else
            ++it;
    }
}

std::optional<std::string> unavailable_reason(const std::string &kind) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_reasons.find(kind);
    if (it == g_reasons.end()) return std::nullopt;
    return it->second;
}

nlohmann::json status_json(db::Db &db, const Settings &settings) {
    std::string active_llm = registry::get_active(settings.models_dir, "llm");
    std::string active_emb = registry::get_active(settings.models_dir, "embedding");
    bool llm_loaded = false, emb_loaded = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        llm_loaded = !active_llm.empty() && g_handles.count("llm:" + active_llm) > 0;
        emb_loaded = !active_emb.empty() && g_handles.count("embedding:" + active_emb) > 0;
    }
    nlohmann::json out;
    out["active_llm"] = active_llm.empty() ? nlohmann::json(nullptr) : nlohmann::json(active_llm);
    out["active_embedding"] =
        active_emb.empty() ? nlohmann::json(nullptr) : nlohmann::json(active_emb);
    out["llm_loaded"] = llm_loaded;
    out["embedding_loaded"] = emb_loaded;
    out["llm_backend_available"] = llama_backend_available();
    auto lr = unavailable_reason("llm");
    out["llm_unavailable_reason"] = lr ? nlohmann::json(*lr) : nlohmann::json(nullptr);
    auto er = unavailable_reason("embedding");
    out["embedding_unavailable_reason"] = er ? nlohmann::json(*er) : nlohmann::json(nullptr);
    return out;
}

std::optional<std::string> chat_local(db::Db &db, const Settings &settings,
                                      const std::string &prompt,
                                      const std::optional<std::string> &system) {
    auto engine = get_handle(db, settings, "llm");
    if (engine) {
        auto answer = engine->chat(prompt, system);
        if (answer) return answer;
    }
    if (!settings.ai_api_key.empty()) {
        auto remote = make_remote_engine(settings);
        if (remote) return remote->chat(prompt, system);
    }
    return std::nullopt;
}

std::optional<std::vector<std::vector<float>>> embed_local(
    db::Db &db, const Settings &settings, const std::vector<std::string> &texts) {
    if (texts.empty()) return std::nullopt;
    auto engine = get_handle(db, settings, "embedding");
    if (engine) {
        auto vecs = engine->embed(texts);
        if (vecs) return vecs;
    }
    if (!settings.ai_api_key.empty()) {
        auto remote = make_remote_engine(settings);
        if (remote) return remote->embed(texts);
    }
    return std::nullopt;
}

}  // namespace aims::llm
