// Local + remote LLM engine — mirrors app/services/llm_local.py.
//
// A thin `LlmEngine` interface isolates llama.cpp behind it (plan §4.3a):
// upgrading llama.cpp touches one file. Backends:
//  * LlamaCppEngine — the real GGUF backend, loaded at runtime with dlopen
//    from the llama-cpp-python 0.2.90 wheel's bundled libllama.so
//    (version pinned: llama-cpp-python 0.2.90; see
//    kLlamaCppPythonVersion). Chat is greedy argmax decoding; embedding
//    uses the mean-pooled sequence embedding. No sampler API is used —
//    the bundled lib exposes no llama_sampler_* symbols, and greedy is
//    deterministic (Python uses temperature 0.3; the difference is noted
//    in the stage-3 report).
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
