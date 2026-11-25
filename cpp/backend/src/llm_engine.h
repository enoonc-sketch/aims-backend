// Local + remote LLM engine — mirrors app/services/llm_local.py.
//
// A thin `LlmEngine` interface isolates llama.cpp behind it (plan §4.3a):
// upgrading llama.cpp touches one file. Backends:
//  * LlamaCppEngine — the real GGUF backend, loaded at runtime with dlopen
//    from the llama-cpp-python 0.2.90 wheel's bundled libllama.so
//    (version pinned: llama-cpp-python 0.2.90; see
//    kLlamaCppPythonVersion). Chat is temperature sampling (0.3, aligned
//    with Python's llm_local.py) with a repetition penalty (1.1, the
//    llama-cpp-python default) plus a sentence-level repetition guard —
//    NOT greedy argmax: greedy decoding loops on diagnose polish with the
//    small Qwen 0.5B model (stage 7 report §3.3, L18; fixed 2026-11-25).
//    The sampler is implemented directly on the logits — no llama_sampler_*
//    API is used (the bundled lib exposes no such symbols) — and is
//    deterministic: the RNG is seeded from the prompt tokens, so the same
//    prompt + model gives the same output. Embedding uses the mean-pooled
//    sequence embedding.
//  * RemoteEngine — OpenAI-compatible /chat/completions + /embeddings
//    (libcurl, synchronous), used when no local model is available and
//    AI_API_KEY is set.
//  * MockEngine — deterministic canned answers / hash embeddings, unit
//    tests only (never wired into the server).
// Everything degrades to nullopt when the backend or the model is missing,
// exactly like Python (callers fall through to the next option, then to
// rule-based/offline text).
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "config.h"
#include "db.h"

namespace aims::llm {

// llama-cpp-python version whose bundled libllama.so this engine was
// written and verified against. The C API struct layouts below are taken
// from that wheel's llama_cpp.py ctypes bindings.
inline constexpr const char *kLlamaCppPythonVersion = "0.2.90";

class LlmEngine {
public:
    virtual ~LlmEngine() = default;
    virtual std::optional<std::string> chat(
        const std::string &prompt, const std::optional<std::string> &system) = 0;
    virtual std::optional<std::vector<std::vector<float>>> embed(
        const std::vector<std::string> &texts) = 0;
    virtual std::string backend_name() const = 0;
    // Context size actually in use (llama.cpp) or -1 when unknown.
    virtual int context_size() const { return -1; }
};

// True when a loadable libllama shared library was found.
bool llama_backend_available();
// The path of the libllama that would be loaded ("" when none found).
std::string llama_library_path();

// Truncate generated text at the first ChatML control marker
// ("<|im_end|>", "<|im_start|>", "<|endoftext|>"): llama-cpp-python stops
// generation when the generated text contains a stop string, but greedy
// decoding on a small model can emit these markers as ordinary text
// (imitating a transcript) instead of the real end-of-generation token —
// without this, a certification/SOP narrative can come back with leaked
// "<|im_end|>Human: ..." turns appended. No-op when no marker is present.
std::string truncate_at_chat_stop(const std::string &text);

// --- local-chat sampler (stage-3 decode fix, 2026-11-25) ----------------
// Deterministic temperature sampler over raw logits. `logits` is modified
// in place (repetition penalty); `recent` is the tokens emitted so far in
// this generation. temperature <= 0 falls back to argmax. `rng_state` is a
// xorshift64* state seeded per chat() call from the prompt tokens — the
// same prompt + model gives the same output, so comparisons stay stable.
// repeat_penalty is the CTRL-style penalty (logit > 0: divide; logit < 0:
// multiply); 1.0 disables it.
int32_t sample_next_token(float *logits, int32_t n_vocab,
                          const std::vector<int32_t> &recent, double temperature,
                          double repeat_penalty, uint64_t &rng_state);

// True when `text` contains a sentence that appears 3+ times inside its
// last 8 sentences (the loop shape greedy decoding fell into: two
// sentences alternating to max tokens). Used as a backstop: generation
// stops early instead of burning the whole token budget on repeats.
bool has_repeated_sentence(const std::string &text);

// Cut `text` just before the second occurrence of a sentence that repeats
// 3+ times inside the last 8 sentences; unchanged when there is no such
// repetition. Applied to the final answer so a loop that slipped past the
// early stop still comes back without the repeated tail.
std::string truncate_at_repetition(const std::string &text);

// Build a llama.cpp engine for the GGUF file at `model_path`.
// `embedding` selects the embedding context (n_ctx 512, mean pooling).
// Returns nullptr (with `error` set) when the library or the model cannot
// be loaded.
std::shared_ptr<LlmEngine> make_llama_engine(const std::string &model_path, bool embedding,
                                             const Settings &settings, std::string &error);

// OpenAI-compatible remote engine (AI_API_BASE / AI_API_KEY).
std::shared_ptr<LlmEngine> make_remote_engine(const Settings &settings);

// Deterministic mock engine (unit tests only).
std::shared_ptr<LlmEngine> make_mock_engine(int embedding_dim = 1536);

// --- manager: mirrors llm_local's module-level handles / reasons --------
void unload(const std::string &kind);  // "llm" | "embedding"
// Human-readable reason the active local model of this kind isn't usable
// right now (nullopt = it loaded fine last time it was tried).
std::optional<std::string> unavailable_reason(const std::string &kind);

// ActiveModelStatus shape (app/schemas/ai.py ActiveModelStatus).
nlohmann::json status_json(db::Db &db, const Settings &settings);

// Local-first chat: real local LLM, then the remote API when configured.
// Returns nullopt when neither is available (caller falls back).
std::optional<std::string> chat_local(db::Db &db, const Settings &settings,
                                      const std::string &prompt,
                                      const std::optional<std::string> &system = std::nullopt);
// Local-first embedding: real local embedding model, then the remote API.
// Returns nullopt when neither is available.
std::optional<std::vector<std::vector<float>>> embed_local(
    db::Db &db, const Settings &settings, const std::vector<std::string> &texts);

}  // namespace aims::llm
