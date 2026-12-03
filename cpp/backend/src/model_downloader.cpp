// Model downloader — see model_downloader.h.
#include "model_downloader.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <fstream>
#include <thread>

#include <curl/curl.h>
#include <openssl/evp.h>

#include "logger.h"

namespace aims::dl {
namespace fs = std::filesystem;

namespace {

struct Sha256 {
    EVP_MD_CTX *ctx = nullptr;
 // R13 fix (T3): EVP_MD_CTX_new()/EVP_DigestInit_ex() return values were
 // never checked. Keep the checks as cheap defence-in-depth, but the
 // "ctx comes back null on Windows" theory behind them is RULED OUT by
 // CI #26: the three crashes are 0xC00000FD (STATUS_STACK_OVERFLOW, not a
 // null deref 0xC0000005), and the JWT tests pass on the same runner using
 // the same OpenSSL EVP calls (HMAC + EVP_sha256). The real crash is the
 // 1 MiB stack buffer in update_file() below — see the note there.
    Sha256() {
        ctx = EVP_MD_CTX_new();
 if (!ctx) throw std::runtime_error("EVP_MD_CTX_new() failed（无法分配 SHA-256 上下文）");
 if (EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr)!= 1) {
 EVP_MD_CTX_free(ctx);
 ctx = nullptr;
 throw std::runtime_error("EVP_DigestInit_ex() failed（SHA-256 初始化失败）");
}
    }
    ~Sha256() { EVP_MD_CTX_free(ctx); }
    void update(const void *data, size_t len) { EVP_DigestUpdate(ctx, data, len); }
    void update_file(const std::string &path) {
        std::ifstream in(path, std::ios::binary);
        // R15 fix (CI #26): this was `char buf[1024 * 1024]` — a 1 MiB
        // array on the stack. Windows threads default to a 1 MiB stack
        // (MSVC /STACK default, nothing overrides it in CMakeLists), so
        // the array alone ate the whole stack and the first call faulted
        // with STATUS_STACK_OVERFLOW (0xC00000FD) in all three stage-3
        // tests that hash a file (Sha256KnownVectors via sha256_file,
        // ResumeAndHash via whole_file_sha, ScanLocalRegistersGguf via
        // sha256_file). Linux (8 MiB stack) never noticed. 64 KiB keeps
        // streaming reads large (hash cost dominates) while leaving ~15/16
        // of the Windows stack free. Verified locally: identical code
        // segfaults under `ulimit -s 1024` with 1 MiB, passes with 64 KiB
        // (see repro/ in cpp-fix-r15).
        char buf[64 * 1024];
        while (in) {
            in.read(buf, sizeof(buf));
            std::streamsize n = in.gcount();
            if (n > 0) update(buf, static_cast<size_t>(n));
        }
    }
    std::string hex() {
        unsigned char digest[EVP_MAX_MD_SIZE];
        unsigned int len = 0;
        EVP_DigestFinal_ex(ctx, digest, &len);
        static const char *kHex = "0123456789abcdef";
        std::string out;
        for (unsigned int i = 0; i < len; ++i) {
            out += kHex[digest[i] >> 4];
            out += kHex[digest[i] & 0xf];
        }
        return out;
    }
};

std::string describe_error(CURLcode code, long http_code) {
    if (code == CURLE_OPERATION_TIMEDOUT) return "下载中读取超时 — 网络可能不稳定，可以重试一次";
    if (code == CURLE_COULDNT_CONNECT || code == CURLE_COULDNT_RESOLVE_HOST)
        return "无法建立连接 — 请检查网络/DNS，或是否需要配置代理（HTTP_PROXY/HTTPS_PROXY 环境变量）才能访问外网";
    if (http_code) return "服务器返回错误状态码 " + std::to_string(http_code) + " — 模型文件地址可能已失效";
    return std::string("curl error ") + std::to_string(static_cast<int>(code)) + ": " +
           curl_easy_strerror(code);
}

struct FileWriteCtx {
    std::ofstream *out = nullptr;
    int64_t total = 0;
    int64_t last_logged = 0;
    bool failed = false;
};

size_t file_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    auto *w = static_cast<FileWriteCtx *>(userdata);
    size_t n = size * nmemb;
    if (!w->out || !w->out->write(ptr, static_cast<std::streamsize>(n))) {
        w->failed = true;
        return 0;
    }
    w->total += static_cast<int64_t>(n);
    if (w->total - w->last_logged >= 50'000'000) {
        log::info("download", "downloading: " + std::to_string(w->total / 1'000'000) + " MB");
        w->last_logged = w->total;
    }
    return n;
}

size_t string_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    auto *s = static_cast<std::string *>(userdata);
    s->append(ptr, size * nmemb);
    return size * nmemb;
}

CURL *make_curl(const std::string &url) {
    CURL *c = curl_easy_init();
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "AIMS-CoreDownloader/1.3");
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 180L);
    return c;
}

// One GET attempt against one URL. The body lands in `tail_path` (fresh
// file); the caller merges it into the .part file according to the HTTP
// status (206 = append/resume, 200 = restart from scratch). Throws
// std::runtime_error on failure. Returns the HTTP status code.
long stream_to_tail(const std::string &url, const std::string &tail_path, int64_t resume_from) {
    CURL *curl = make_curl(url);
    curl_slist *headers = nullptr;
    if (resume_from > 0) {
        std::string range = "Range: bytes=" + std::to_string(resume_from) + "-";
        headers = curl_slist_append(headers, range.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }
    std::ofstream out(tail_path, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (headers) curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        throw std::runtime_error("无法写入临时下载文件 " + tail_path);
    }
    FileWriteCtx wctx{&out, 0, 0, false};
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, file_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wctx);
    CURLcode rc = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    out.close();
    if (headers) curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        std::error_code ec;
        fs::remove(tail_path, ec);
        throw std::runtime_error(describe_error(rc, http_code));
    }
    if (wctx.failed) {
        std::error_code ec;
        fs::remove(tail_path, ec);
        throw std::runtime_error("写入下载文件失败");
    }
    if (http_code < 200 || http_code >= 300) {
        std::error_code ec;
        fs::remove(tail_path, ec);
        throw std::runtime_error(describe_error(CURLE_OK, http_code));
    }
    return http_code;
}

int64_t file_size_or_zero(const std::string &path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return 0;
    return static_cast<int64_t>(fs::file_size(path, ec));
}

std::string whole_file_sha(const std::string &path) {
    Sha256 h;
    h.update_file(path);
    return h.hex();
}

void append_file(const std::string &src, const std::string &dst) {
    std::ifstream in(src, std::ios::binary);
    std::ofstream out(dst, std::ios::binary | std::ios::app);
    // R15 fix (CI #26): same 1 MiB -> 64 KiB stack-buffer fix as
    // update_file() above (reached by ResumeAndHash on the 206 resume
    // path; it would have faulted the same way once update_file was fixed).
    char buf[64 * 1024];
    while (in) {
        in.read(buf, sizeof(buf));
        std::streamsize n = in.gcount();
        if (n > 0) out.write(buf, n);
    }
}

}  // namespace

std::optional<std::string> sha256_file(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    Sha256 h;
    h.update_file(path);
    return h.hex();
}

std::string sha256_bytes(const std::string &data) {
    Sha256 h;
    h.update(data.data(), data.size());
    return h.hex();
}

DownloadResult download_binary(const std::string &primary_url,
                               const std::vector<std::string> &manifest_mirrors,
                               const std::string &dest_path,
                               const MirrorConfig &config,
                               const std::optional<std::string> &expected_sha256,
                               int attempts_per_url) {
    std::error_code ec;
    fs::create_directories(fs::path(dest_path).parent_path(), ec);
    std::string tmp = dest_path + ".part";
    std::string tail = dest_path + ".tail";
    auto cands = candidates(primary_url, manifest_mirrors, config);
    std::vector<std::string> errors;
    for (const auto &cand : cands) {
        for (int attempt = 1; attempt <= attempts_per_url; ++attempt) {
            try {
                int64_t resume_from = file_size_or_zero(tmp);
                long code = stream_to_tail(cand.url, tail, resume_from);
                if (resume_from > 0 && code == 416) {
                    // Partial file already complete (or the server disagrees
                    // about the remote size) — drop it and restart clean.
                    log::info("download", "server returned 416; restarting download from scratch");
                    fs::remove(tmp, ec);
                    code = stream_to_tail(cand.url, tail, 0);
                    resume_from = 0;
                }
                if (resume_from > 0 && code == 206) {
                    log::info("download", "resumed download from " +
                                              std::to_string(resume_from / 1'000'000) + " MB");
                    append_file(tail, tmp);
                } else {
                    if (resume_from > 0)
                        log::info("download", "server ignored Range (got " +
                                                  std::to_string(code) +
                                                  ") — restarting from scratch");
                    fs::remove(tmp, ec);
                    fs::rename(tail, tmp, ec);
                    if (ec) throw std::runtime_error("无法落盘下载文件: " + ec.message());
                }
                fs::remove(tail, ec);
                std::string sha = whole_file_sha(tmp);
                if (expected_sha256 && !expected_sha256->empty() && sha != *expected_sha256)
                    throw std::runtime_error("SHA-256 校验失败：下载的文件与发布方公布的摘要不一致");
                int64_t total = file_size_or_zero(tmp);
                fs::rename(tmp, dest_path, ec);
                if (ec) throw std::runtime_error("无法落盘下载文件: " + ec.message());
                return DownloadResult{total, sha, cand.url};
            } catch (const std::exception &e) {
                std::error_code ec2;
                fs::remove(tail, ec2);
                errors.push_back(label_for(cand.url) + " " + cand.url + " (第" +
                                 std::to_string(attempt) + "次) → " + e.what());
                log::warn("download", "attempt " + std::to_string(attempt) + "/" +
                                          std::to_string(attempts_per_url) + " failed for " +
                                          cand.url + ": " + e.what());
                // Retryable only within the same URL; a hash mismatch or a
                // non-retryable error moves on to the next mirror.
                std::string msg = e.what();
                bool retryable = msg.find("超时") != std::string::npos ||
                                 msg.find("无法建立连接") != std::string::npos ||
                                 msg.find("错误状态码 429") != std::string::npos ||
                                 msg.find("错误状态码 500") != std::string::npos ||
                                 msg.find("错误状态码 502") != std::string::npos ||
                                 msg.find("错误状态码 503") != std::string::npos ||
                                 msg.find("错误状态码 504") != std::string::npos;
                if (attempt < attempts_per_url && retryable) {
                    std::this_thread::sleep_for(
                        std::chrono::seconds((std::min)(1 << attempt, 10)));
                    continue;
                }
                break;
            }
        }
    }
    std::string joined;
    for (size_t i = 0; i < errors.size(); ++i) {
        if (i) joined += "；";
        joined += errors[i];
    }
    throw std::runtime_error(joined);
}

std::pair<std::string, std::string> fetch_bytes(const std::string &url,
                                                const MirrorConfig &config) {
    auto cands = candidate_urls(url, {}, config);
    std::vector<std::string> errors;
    for (const auto &u : cands) {
        CURL *curl = make_curl(u);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
        std::string body;
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, string_cb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
        CURLcode rc = curl_easy_perform(curl);
        long http_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
        curl_easy_cleanup(curl);
        if (rc == CURLE_OK && http_code >= 200 && http_code < 300) return {body, u};
        errors.push_back(label_for(u) + " " + u + " → " +
                         describe_error(rc, http_code));
    }
    std::string joined;
    for (size_t i = 0; i < errors.size(); ++i) {
        if (i) joined += "；";
        joined += errors[i];
    }
    throw std::runtime_error(joined);
}

std::string http_get(const std::string &url, const std::string &user_agent,
                     long timeout_seconds) {
    CURL *curl = curl_easy_init();
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent.c_str());
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_seconds);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, nullptr);
    curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, "Accept: application/vnd.github+json");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    std::string body;
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, string_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    CURLcode rc = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    if (headers) curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) throw std::runtime_error(describe_error(rc, http_code));
    if (http_code < 200 || http_code >= 300)
        throw std::runtime_error(describe_error(CURLE_OK, http_code));
    return body;
}

}  // namespace aims::dl
