// Model downloader — see model_downloader.h.
#include "model_downloader.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

#include <curl/curl.h>
#include <openssl/evp.h>

#include "logger.h"
#include "ssrf_guard.h"

namespace aims::dl {
namespace fs = std::filesystem;

namespace {

constexpr int kMaxRedirects = 5;

struct Sha256 {
    EVP_MD_CTX *ctx = nullptr;
    Sha256() {
        ctx = EVP_MD_CTX_new();
        EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr);
    }
    ~Sha256() { EVP_MD_CTX_free(ctx); }
    void update(const void *data, size_t len) { EVP_DigestUpdate(ctx, data, len); }
    void update_file(const std::string &path) {
        std::ifstream in(path, std::ios::binary);
        char buf[1024 * 1024];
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

int url_port(const std::string &url) {
    bool is_https = (url.rfind("https://", 0) == 0);
    size_t start = url.find("://");
    if (start == std::string::npos) return is_https ? 443 : 80;
    start += 3;
    size_t slash = url.find_first_of("/?#", start);
    std::string auth = (slash == std::string::npos) ? url.substr(start)
                                                    : url.substr(start, slash - start);
    size_t at = auth.rfind('@');
    if (at != std::string::npos) auth = auth.substr(at + 1);
    size_t colon = std::string::npos;
    if (!auth.empty() && auth.front() == '[') {
        size_t close = auth.find(']');
        if (close != std::string::npos && close + 1 < auth.size() && auth[close + 1] == ':')
            colon = close + 1;
    } else {
        colon = auth.rfind(':');
    }
    if (colon != std::string::npos) {
        try {
            return std::stoi(auth.substr(colon + 1));
        } catch (...) {
        }
    }
    return is_https ? 443 : 80;
}

bool is_redirect_status(long code) {
    return code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
}

// Build CURLOPT_RESOLVE entry ("host:port:ip") to pin DNS and prevent rebinding.
curl_slist *build_resolve_pin(const ssrf::ResolvedUrl &resolved) {
    if (resolved.host.empty() || resolved.ips.empty()) return nullptr;
    int port = url_port(resolved.url);
    std::string ip = resolved.ips.front();
    if (ip.find(':') != std::string::npos && ip.front() != '[') ip = "[" + ip + "]";
    std::string entry = resolved.host + ":" + std::to_string(port) + ":" + ip;
    return curl_slist_append(nullptr, entry.c_str());
}

CURL *make_curl(const std::string &url, const std::string &user_agent, long timeout_seconds) {
    CURL *c = curl_easy_init();
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);  // P0: manual SSRF-checked redirects
    curl_easy_setopt(c, CURLOPT_USERAGENT, user_agent.c_str());
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, timeout_seconds);
    return c;
}

long stream_to_tail(const std::string &url, const std::string &tail_path, int64_t resume_from) {
    std::string current_url = url;
    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        ssrf::ResolvedUrl resolved = ssrf::resolve_public_url(current_url, "download_url");
        CURL *curl = make_curl(resolved.url, "AIMS-CoreDownloader/1.3", 180L);
        curl_slist *resolve_list = build_resolve_pin(resolved);
        if (resolve_list) curl_easy_setopt(curl, CURLOPT_RESOLVE, resolve_list);
        curl_slist *headers = nullptr;
        if (resume_from > 0) {
            std::string range = "Range: bytes=" + std::to_string(resume_from) + "-";
            headers = curl_slist_append(headers, range.c_str());
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        }
        std::ofstream out(tail_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (headers) curl_slist_free_all(headers);
            if (resolve_list) curl_slist_free_all(resolve_list);
            curl_easy_cleanup(curl);
            throw std::runtime_error("无法写入临时下载文件 " + tail_path);
        }
        FileWriteCtx wctx{&out, 0, 0, false};
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, file_write_cb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wctx);
        CURLcode rc = curl_easy_perform(curl);
        long http_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
        char *redir_ptr = nullptr;
        curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &redir_ptr);
        std::string next_url = redir_ptr ? std::string(redir_ptr) : "";
        out.close();
        if (headers) curl_slist_free_all(headers);
        if (resolve_list) curl_slist_free_all(resolve_list);
        curl_easy_cleanup(curl);

        if (rc != CURLE_OK) {
            std::error_code ec;
            fs::remove(tail_path, ec);
            throw std::runtime_error(describe_error(rc, http_code));
        }
        if (is_redirect_status(http_code) && !next_url.empty()) {
            std::error_code ec;
            fs::remove(tail_path, ec);
            if (hop == kMaxRedirects) throw std::runtime_error("下载重定向次数超过上限");
            current_url = ssrf::validate_redirect_url(next_url, "download_redirect");
            continue;
        }
        if (wctx.failed) {
            std::error_code ec;
            fs::remove(tail_path, ec);
            throw std::runtime_error("写入下载文件失败");
        }
        if (http_code == 416) {
            std::error_code ec;
            fs::remove(tail_path, ec);
            return http_code;
        }
        if (http_code < 200 || http_code >= 300) {
            std::error_code ec;
            fs::remove(tail_path, ec);
            throw std::runtime_error(describe_error(CURLE_OK, http_code));
        }
        return http_code;
    }
    throw std::runtime_error("下载重定向次数超过上限");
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
    char buf[1024 * 1024];
    while (in) {
        in.read(buf, sizeof(buf));
        std::streamsize n = in.gcount();
        if (n > 0) out.write(buf, n);
    }
}

std::string get_string_with_ssrf(const std::string &url, const std::string &user_agent,
                                 long timeout_seconds, const char *accept_header) {
    std::string current_url = url;
    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        ssrf::ResolvedUrl resolved = ssrf::resolve_public_url(current_url, "download_url");
        CURL *curl = make_curl(resolved.url, user_agent, timeout_seconds);
        curl_slist *resolve_list = build_resolve_pin(resolved);
        if (resolve_list) curl_easy_setopt(curl, CURLOPT_RESOLVE, resolve_list);
        curl_slist *headers = nullptr;
        if (accept_header && *accept_header) {
            headers = curl_slist_append(headers, accept_header);
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        }
        std::string body;
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, string_cb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
        CURLcode rc = curl_easy_perform(curl);
        long http_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
        char *redir_ptr = nullptr;
        curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &redir_ptr);
        std::string next_url = redir_ptr ? std::string(redir_ptr) : "";
        if (headers) curl_slist_free_all(headers);
        if (resolve_list) curl_slist_free_all(resolve_list);
        curl_easy_cleanup(curl);

        if (rc != CURLE_OK) throw std::runtime_error(describe_error(rc, http_code));
        if (is_redirect_status(http_code) && !next_url.empty()) {
            if (hop == kMaxRedirects) throw std::runtime_error("HTTP 重定向次数超过上限");
            current_url = ssrf::validate_redirect_url(next_url, "download_redirect");
            continue;
        }
        if (http_code < 200 || http_code >= 300)
            throw std::runtime_error(describe_error(CURLE_OK, http_code));
        return body;
    }
    throw std::runtime_error("HTTP 重定向次数超过上限");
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
                        std::chrono::seconds(std::min(1 << attempt, 10)));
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
        try {
            std::string body = get_string_with_ssrf(u, "AIMS-CoreDownloader/1.3", 60L, nullptr);
            return {body, u};
        } catch (const std::exception &e) {
            errors.push_back(label_for(u) + " " + u + " → " + e.what());
        }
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
    return get_string_with_ssrf(url, user_agent, timeout_seconds,
                                "Accept: application/vnd.github+json");
}

}  // namespace aims::dl