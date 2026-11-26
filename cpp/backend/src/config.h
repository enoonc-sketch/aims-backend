// Configuration — mirrors app/core/config.py Settings (stage-1 subset).
// Sources, in priority order: real environment variables > aims.env file.
// The env file is found at AIMS_ENV_FILE, or the first existing candidate:
// ./aims.env, ./config/aims.env, ./Config/aims.env, <exe dir>/aims.env,
// <exe dir>/config/aims.env, <exe dir>/Config/aims.env, ./.env.
// File parsing matches app/deploy/conf.py parse_env_file (KEY=VALUE, strip
// quotes, '#' comments, UTF-8 with BOM tolerated).
#pragma once

#include <map>
#include <string>

namespace aims {

struct Settings {
    std::string app_env = "development";
    std::string secret_key;
    std::string previous_secret_key;
    int access_token_expire_minutes = 15;
    int refresh_token_expire_days = 7;
    std::string jwt_issuer = "aims-backend";
    std::string jwt_audience = "aims-api";

    int login_max_failures = 5;
    int login_max_failures_per_ip = 20;
    int login_lockout_minutes = 15;

    std::string database_url = "sqlite:///./aims_data/aims.db";
    std::string host = "127.0.0.1";
    int port = 8000;

    bool allow_dev_admin_set = false;
    bool allow_dev_admin = true;
    std::string dev_admin_username = "admin";
    std::string dev_admin_password = "admin123";
    bool test_admin_default = false;
    std::string bootstrap_admin_username;
    std::string bootstrap_admin_password;

    bool rate_limit_enabled = true;
    int rate_limit_window_seconds = 60;
    int rate_limit_api_per_window = 600;
    int rate_limit_auth_per_window = 20;
    int refresh_grace_seconds = 5;
    std::string launcher_token;
    bool seed_demo_data = false;
    bool auto_init_db = true;
    bool audit_enabled = true;

    // AI / RAG (stage 3) — mirrors app/core/config.py Settings.
    std::string ai_provider = "openai";
    std::string ai_api_key;
    std::string ai_api_base = "https://api.openai.com/v1";
    std::string ai_chat_model = "gpt-4o-mini";
    std::string ai_embedding_model = "text-embedding-3-small";
    int ai_embedding_dim = 1536;
    std::string embedding_storage = "auto";
    bool ai_local_llm_enabled = true;
    int ai_local_llm_threads = 4;
    int ai_local_llm_ctx = 4096;
    int ai_local_llm_max_tokens = 512;
    int ai_local_llm_gpu_layers = 0;
    // Local chat decode strategy (stage-3 decode fix, 2026-11-25):
    // temperature sampling aligned with Python (llm_local.py passes
    // temperature=0.3) + repetition penalty (llama-cpp-python default
    // 1.1). The old greedy argmax looped on diagnose polish with the
    // small Qwen 0.5B model (stage 7 report §3.3, L18).
    double ai_local_llm_temperature = 0.3;
    double ai_local_llm_repeat_penalty = 1.1;
    bool ai_local_embedding_enabled = true;
    std::string models_dir = "cores/models";

    // Derived (match Settings properties).
    bool is_production() const {
        return app_env == "prod" || app_env == "production";
    }
    bool dev_admin_allowed() const {
        if (is_production()) return false;
        // The well-known dev admin credential must never be reachable from
        // the network, even in development.
        if (host != "127.0.0.1" && host != "localhost" && host != "::1") return false;
        if (!allow_dev_admin_set) return true;
        return allow_dev_admin;
    }
    bool test_admin_active() const {
        return test_admin_default && !is_production() &&
               (host == "127.0.0.1" || host == "localhost" || host == "::1");
    }
    // SQLite file path from DATABASE_URL, or empty for :memory:/Postgres.
    std::string sqlite_path() const;
};

// Load settings. `exe_dir` is the directory of the running binary (used for
// the aims.env search and for the dev-secret path). Throws std::runtime_error
// on invalid production configuration (mirrors Settings.validate_security).
Settings load_settings(const std::string &exe_dir);

// Parse one aims.env-style file into key/value pairs (empty map if missing).
std::map<std::string, std::string> parse_env_file(const std::string &path);

}  // namespace aims
