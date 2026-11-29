// Configuration — see config.h.
#include "config.h"

#include <openssl/rand.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <sddl.h>
#include <windows.h>
#endif

namespace aims {
namespace {

std::string trim(const std::string &s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string env_or(const std::map<std::string, std::string> &file,
                   const std::string &key, const std::string &def) {
    const char *e = std::getenv(key.c_str());
    if (e != nullptr && *e != '\0') return e;
    auto it = file.find(key);
    if (it != file.end()) return it->second;
    return def;
}

int env_int(const std::map<std::string, std::string> &file, const std::string &key, int def) {
    std::string v = env_or(file, key, "");
    if (v.empty()) return def;
    try {
        return std::stoi(trim(v));
    } catch (...) {
        return def;
    }
}

bool env_bool(const std::map<std::string, std::string> &file, const std::string &key, bool def) {
    std::string v = env_or(file, key, "");
    if (v.empty()) return def;
    std::string low;
    for (char c : v) low += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    low = trim(low);
    if (low == "true" || low == "1" || low == "yes" || low == "on") return true;
    if (low == "false" || low == "0" || low == "no" || low == "off") return false;
    return def;
}

double env_double(const std::map<std::string, std::string> &file, const std::string &key,
                  double def) {
    std::string v = env_or(file, key, "");
    if (v.empty()) return def;
    try {
        return std::stod(trim(v));
    } catch (...) {
        return def;
    }
}

bool file_exists(const std::string &p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}

std::string random_token_urlsafe(size_t nbytes) {
    static const char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::vector<unsigned char> raw(nbytes);
    if (RAND_bytes(raw.data(), static_cast<int>(nbytes)) != 1) {
        throw std::runtime_error("CSPRNG (RAND_bytes) failed to generate secret key");
    }
    std::string out;
    out.reserve(nbytes);
    for (unsigned char c : raw) out += kAlphabet[c & 0x3f];
    return out;
}

#ifdef _WIN32
std::wstring utf8_to_wide(const std::string &s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::wstring current_user_sid_w() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return L"";
    DWORD needed = 0;
    GetTokenInformation(tok, TokenUser, nullptr, 0, &needed);
    std::vector<BYTE> buf(needed);
    std::wstring sid_str;
    if (needed > 0 && GetTokenInformation(tok, TokenUser, buf.data(), needed, &needed)) {
        auto *tu = reinterpret_cast<TOKEN_USER *>(buf.data());
        LPWSTR raw = nullptr;
        if (ConvertSidToStringSidW(tu->User.Sid, &raw) && raw) {
            sid_str = raw;
            LocalFree(raw);
        }
    }
    CloseHandle(tok);
    return sid_str;
}
#endif

}  // namespace

void harden_credential_acl(const std::string &path) {
    if (path.empty()) return;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return;
#ifdef _WIN32
    std::wstring wpath = utf8_to_wide(path);
    std::wstring user_sid = current_user_sid_w();
    std::wstring cmd = L"icacls.exe \"" + wpath +
                       L"\" /inheritance:r /grant:r \"*S-1-5-18:F\" \"*S-1-5-32-544:F\"";
    if (!user_sid.empty()) {
        cmd += L" \"*" + user_sid + L":F\"";
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');
    if (CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
#else
    std::filesystem::permissions(
        path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace, ec);
#endif
}

std::map<std::string, std::string> parse_env_file(const std::string &path) {
    std::map<std::string, std::string> out;
    std::ifstream in(path, std::ios::binary);
    if (!in) return out;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // Strip UTF-8 BOM.
    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xef &&
        static_cast<unsigned char>(raw[1]) == 0xbb && static_cast<unsigned char>(raw[2]) == 0xbf) {
        raw = raw.substr(3);
    }
    std::istringstream ss(raw);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq));
        std::string value = trim(line.substr(eq + 1));
        if (value.size() >= 2 && value.front() == value.back() &&
            (value.front() == '"' || value.front() == '\'')) {
            value = value.substr(1, value.size() - 2);
        }
        if (!key.empty()) out[key] = value;
    }
    return out;
}

std::string Settings::sqlite_path() const {
    if (database_url.rfind("sqlite:///", 0) != 0) return "";
    std::string raw = database_url.substr(10);
    if (raw.empty() || raw == ":memory:") return "";
    return raw;
}

Settings load_settings(const std::string &exe_dir) {
    // Locate the env file (first hit wins).
    std::string env_file;
    const char *explicit_file = std::getenv("AIMS_ENV_FILE");
    if (explicit_file && *explicit_file) {
        env_file = explicit_file;
    } else {
        std::vector<std::string> candidates = {
            "aims.env", "config/aims.env", "Config/aims.env", ".env",
        };
        if (!exe_dir.empty()) {
            candidates.push_back(exe_dir + "/aims.env");
            candidates.push_back(exe_dir + "/config/aims.env");
            candidates.push_back(exe_dir + "/Config/aims.env");
            candidates.push_back(exe_dir + "/.env");
        }
        for (const auto &c : candidates) {
            if (file_exists(c)) {
                env_file = c;
                break;
            }
        }
    }
    if (!env_file.empty()) {
        harden_credential_acl(env_file);
    }
    std::map<std::string, std::string> file =
        env_file.empty() ? std::map<std::string, std::string>{} : parse_env_file(env_file);

    Settings s;
    s.app_env = env_or(file, "APP_ENV", "development");
    s.secret_key = env_or(file, "SECRET_KEY", "");
    s.previous_secret_key = env_or(file, "PREVIOUS_SECRET_KEY", "");
    s.access_token_expire_minutes = env_int(file, "ACCESS_TOKEN_EXPIRE_MINUTES", 15);
    s.refresh_token_expire_days = env_int(file, "REFRESH_TOKEN_EXPIRE_DAYS", 7);
    s.jwt_issuer = env_or(file, "JWT_ISSUER", "aims-backend");
    s.jwt_audience = env_or(file, "JWT_AUDIENCE", "aims-api");
    s.login_max_failures = env_int(file, "LOGIN_MAX_FAILURES", 5);
    s.login_max_failures_per_ip = env_int(file, "LOGIN_MAX_FAILURES_PER_IP", 20);
    s.login_lockout_minutes = env_int(file, "LOGIN_LOCKOUT_MINUTES", 15);
    s.database_url = env_or(file, "DATABASE_URL", "sqlite:///./aims_data/aims.db");
    s.host = env_or(file, "HOST", "127.0.0.1");
    s.port = env_int(file, "PORT", 8000);
    {
        std::string v = env_or(file, "ALLOW_DEV_ADMIN", "");
        if (!v.empty()) {
            s.allow_dev_admin_set = true;
            s.allow_dev_admin = env_bool(file, "ALLOW_DEV_ADMIN", true);
        }
    }
    s.dev_admin_username = env_or(file, "DEV_ADMIN_USERNAME", "admin");
    s.dev_admin_password = env_or(file, "DEV_ADMIN_PASSWORD", "");
    s.test_admin_default = env_bool(file, "TEST_ADMIN_DEFAULT", false);
    s.bootstrap_admin_username = env_or(file, "BOOTSTRAP_ADMIN_USERNAME", "");
    s.bootstrap_admin_password = env_or(file, "BOOTSTRAP_ADMIN_PASSWORD", "");
    s.rate_limit_enabled = env_bool(file, "RATE_LIMIT_ENABLED", true);
    s.rate_limit_window_seconds = env_int(file, "RATE_LIMIT_WINDOW_SECONDS", 60);
    s.rate_limit_api_per_window = env_int(file, "RATE_LIMIT_API_PER_WINDOW", 600);
    s.rate_limit_auth_per_window = env_int(file, "RATE_LIMIT_AUTH_PER_WINDOW", 20);
    s.refresh_grace_seconds = env_int(file, "AIMS_REFRESH_GRACE_SECONDS", 5);
    s.launcher_token = env_or(file, "AIMS_LAUNCHER_TOKEN", "");
    s.seed_demo_data = env_bool(file, "SEED_DEMO_DATA", false);
    s.auto_init_db = env_bool(file, "AUTO_INIT_DB", true);
    s.audit_enabled = env_bool(file, "AUDIT_ENABLED", true);

    // AI / RAG (stage 3) — mirrors app/core/config.py Settings.
    s.ai_provider = env_or(file, "AI_PROVIDER", "openai");
    s.ai_api_key = env_or(file, "AI_API_KEY", "");
    s.ai_api_base = env_or(file, "AI_API_BASE", "https://api.openai.com/v1");
    s.ai_chat_model = env_or(file, "AI_CHAT_MODEL", "gpt-4o-mini");
    s.ai_embedding_model = env_or(file, "AI_EMBEDDING_MODEL", "text-embedding-3-small");
    s.ai_embedding_dim = env_int(file, "AI_EMBEDDING_DIM", 1536);
    s.embedding_storage = env_or(file, "EMBEDDING_STORAGE", "auto");
    s.ai_local_llm_enabled = env_bool(file, "AI_LOCAL_LLM_ENABLED", true);
    s.ai_local_llm_threads = env_int(file, "AI_LOCAL_LLM_THREADS", 4);
    s.ai_local_llm_ctx = env_int(file, "AI_LOCAL_LLM_CTX", 4096);
    s.ai_local_llm_max_tokens = env_int(file, "AI_LOCAL_LLM_MAX_TOKENS", 512);
    s.ai_local_llm_gpu_layers = env_int(file, "AI_LOCAL_LLM_GPU_LAYERS", 0);
    s.ai_local_llm_temperature = env_double(file, "AI_LOCAL_LLM_TEMPERATURE", 0.3);
    s.ai_local_llm_repeat_penalty = env_double(file, "AI_LOCAL_LLM_REPEAT_PENALTY", 1.1);
    s.ai_local_embedding_enabled = env_bool(file, "AI_LOCAL_EMBEDDING_ENABLED", true);
    s.models_dir = env_or(file, "MODELS_DIR", "cores/models");

    // ---- Validation (mirrors Settings.validate_security, stage-1 subset) ----
    if (s.test_admin_default) {
        if (s.is_production()) {
            throw std::runtime_error("TEST_ADMIN_DEFAULT must not be enabled in production");
        }
        std::string h = s.host;
        for (char &c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (h != "127.0.0.1" && h != "localhost" && h != "::1") {
            throw std::runtime_error("TEST_ADMIN_DEFAULT only allowed when HOST is loopback");
        }
    }
    static const char *kWeak[] = {"change-me", "changeme", "change-me-to-a-random-secret",
                                  "secret", "secret-key", "your-secret-key",
                                  "please-change-me", "default", "dev", "test"};
    auto is_weak = [&](const std::string &k) {
        std::string low = k;
        for (char &c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (low.size() < 32) return true;
        for (const char *w : kWeak) {
            if (low == w) return true;
        }
        return false;
    };
    if (s.is_production()) {
        if (s.secret_key.empty()) {
            throw std::runtime_error("SECRET_KEY is not set (production requires it)");
        }
        if (is_weak(s.secret_key)) {
            throw std::runtime_error("SECRET_KEY must be a random value of at least 32 characters");
        }
    } else if (s.secret_key.empty()) {
        std::string path;
        std::string db = s.sqlite_path();
        if (!db.empty()) {
            std::filesystem::path p(db);
            path = (p.parent_path() / ".dev_secret_key").string();
        } else {
            path = "aims_data/.dev_secret_key";
        }
        std::error_code ec;
        std::ifstream existing(path);
        std::string val;
        if (existing) std::getline(existing, val);
        if (val.size() >= 32) {
            s.secret_key = trim(val);
            harden_credential_acl(path);
        } else {
            s.secret_key = random_token_urlsafe(64);
            std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
            std::ofstream out(path, std::ios::trunc);
            if (out) {
                out << s.secret_key;
                out.close();
                harden_credential_acl(path);
            }
        }
    }
    if (!s.previous_secret_key.empty() && s.previous_secret_key == s.secret_key) {
        throw std::runtime_error("PREVIOUS_SECRET_KEY must differ from SECRET_KEY");
    }
    if (s.access_token_expire_minutes < 1 || s.access_token_expire_minutes > 60) {
        throw std::runtime_error("ACCESS_TOKEN_EXPIRE_MINUTES must be between 1 and 60");
    }
    if (s.refresh_token_expire_days < 1 || s.refresh_token_expire_days > 90) {
        throw std::runtime_error("REFRESH_TOKEN_EXPIRE_DAYS must be between 1 and 90");
    }
    if (s.login_max_failures < 1 || s.login_max_failures_per_ip < 1 || s.login_lockout_minutes < 1) {
        throw std::runtime_error("Login throttling limits must be positive");
    }
    return s;
}

}  // namespace aims