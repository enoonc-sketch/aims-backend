// Download-mirror policy — see download_mirrors.h.
#include "download_mirrors.h"

#include <algorithm>
#include <cstdlib>
#include <regex>
#include <set>

namespace aims::dl {
namespace {

std::string trim(const std::string &s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string lower_of(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string rstrip_slash(std::string s) {
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

std::string host_of(const std::string &url) {
    // Minimal URL host parse (no extra dependency): scheme://host[:port]/...
    size_t scheme = url.find("://");
    size_t start = scheme == std::string::npos ? 0 : scheme + 3;
    size_t end = url.find_first_of("/?#", start);
    std::string host = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
    size_t colon = host.find(':');
    if (colon != std::string::npos) host = host.substr(0, colon);
    if (!host.empty() && host.front() == '[' && host.back() == ']')
        host = host.substr(1, host.size() - 2);
    return lower_of(host);
}

std::string stored_setting(db::Db *db, const std::string &key) {
    if (!db) return "";
    auto v = db->query_scalar("SELECT value FROM system_settings WHERE key = ?", {key});
    if (!v) return "";
    std::string t = trim(*v);
    return t;
}

std::string env_or_stored(db::Db *db, const char *env_key, const char *setting_key,
                          const std::string &dflt) {
    const char *e = std::getenv(env_key);
    if (e && *e) return std::string(e);
    std::string stored = stored_setting(db, setting_key);
    if (!stored.empty()) return stored;
    return dflt;
}

bool ends_with(const std::string &s, const std::string &suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

}  // namespace

std::string normalize_mode(const std::optional<std::string> &value) {
    if (value) {
        std::string v = lower_of(trim(*value));
        if (v == kModeAuto || v == kModeMirrorFirst || v == kModePrimaryOnly) return v;
    }
    return kDefaultMode;
}

MirrorConfig get_config(db::Db *db) {
    MirrorConfig cfg;
    cfg.mode = normalize_mode(env_or_stored(db, kEnvMode, kSettingMode, kDefaultMode));
    cfg.hf_mirror_base =
        rstrip_slash(env_or_stored(db, kEnvHfMirror, kSettingHfMirror, kDefaultHfMirrorBase));
    cfg.ghproxy_base =
        rstrip_slash(env_or_stored(db, kEnvGhproxy, kSettingGhproxy, kDefaultGhproxyBase));
    return cfg;
}

std::string label_for(const std::string &url) {
    std::string host = host_of(url);
    if (host == "huggingface.co") return "huggingface.co 官方源";
    if (host == "hf-mirror.com") return "hf-mirror.com 镜像";
    if (host == "modelscope.cn" || host == "modelscope.com") return "ModelScope 镜像";
    if (host == "github.com") return "github.com 官方源";
    if (host == "raw.githubusercontent.com" || host == "objects.githubusercontent.com" ||
        host == "release-assets.githubusercontent.com")
        return "GitHub 官方源";
    if (host == "api.github.com") return "GitHub API";
    if (host == "cdn.jsdelivr.net") return "jsDelivr 官方源";
    if (host == "unpkg.com") return "unpkg 镜像";
    if (host == "cdn.sheetjs.com") return "SheetJS CDN 官方源";
    if (ends_with(host, "ghproxy.cn") || host.find("ghproxy") != std::string::npos ||
        host.find("gh-proxy") != std::string::npos)
        return host + " 镜像";
    if (host.find("mirror") != std::string::npos || host.find("proxy") != std::string::npos)
        return host + " 镜像";
    return host + " 官方源";
}

std::vector<std::string> mirror_variants(const std::string &url, const MirrorConfig &cfg) {
    std::string host = host_of(url);
    if (host == "huggingface.co") {
        const std::string prefix = "https://huggingface.co";
        if (url.rfind(prefix, 0) == 0) return {cfg.hf_mirror_base + url.substr(prefix.size())};
        return {};
    }
    static const std::set<std::string> kGhproxyHosts = {
        "github.com", "raw.githubusercontent.com", "objects.githubusercontent.com",
        "release-assets.githubusercontent.com"};
    if (kGhproxyHosts.count(host)) return {cfg.ghproxy_base + "/" + url};

    static const std::regex kJsdelivr(R"(^https://cdn\.jsdelivr\.net/npm/([^/]+@[^/]+)/(.+)$)");
    static const std::regex kUnpkg(R"(^https://unpkg\.com/([^/]+@[^/]+)/(.+)$)");
    std::smatch m;
    if (std::regex_match(url, m, kJsdelivr))
        return {"https://unpkg.com/" + m[1].str() + "/" + m[2].str()};
    if (std::regex_match(url, m, kUnpkg))
        return {"https://cdn.jsdelivr.net/npm/" + m[1].str() + "/" + m[2].str()};
    // NOTE — no rule for cdn.sheetjs.com (see Python): xlsx 0.20.3 is not
    // published on npm, so no npm mirror carries it.
    return {};
}

std::vector<Candidate> candidates(const std::string &url,
                                  const std::vector<std::string> &manifest_mirrors,
                                  const MirrorConfig &cfg) {
    std::vector<Candidate> ordered;
    auto primary = Candidate{url, label_for(url), "primary"};
    std::vector<Candidate> manifest;
    for (const auto &m : manifest_mirrors) manifest.push_back({m, label_for(m), "manifest"});
    std::vector<Candidate> auto_m;
    for (const auto &m : mirror_variants(url, cfg)) auto_m.push_back({m, label_for(m), "mirror"});

    if (cfg.mode == kModePrimaryOnly) {
        ordered = {primary};
    } else if (cfg.mode == kModeMirrorFirst) {
        ordered.insert(ordered.end(), manifest.begin(), manifest.end());
        ordered.insert(ordered.end(), auto_m.begin(), auto_m.end());
        ordered.push_back(primary);
    } else {  // auto
        ordered.push_back(primary);
        ordered.insert(ordered.end(), manifest.begin(), manifest.end());
        ordered.insert(ordered.end(), auto_m.begin(), auto_m.end());
    }
    std::set<std::string> seen;
    std::vector<Candidate> out;
    for (auto &c : ordered) {
        if (seen.insert(c.url).second) out.push_back(c);
    }
    return out;
}

std::vector<std::string> candidate_urls(const std::string &url,
                                        const std::vector<std::string> &manifest_mirrors,
                                        const MirrorConfig &cfg) {
    std::vector<std::string> out;
    for (auto &c : candidates(url, manifest_mirrors, cfg)) out.push_back(c.url);
    return out;
}

nlohmann::json describe(const MirrorConfig &cfg) {
    nlohmann::json out;
    out["mode"] = cfg.mode;
    out["modes"] = nlohmann::json::array({
        {{"id", kModeAuto}, {"label", "自动（官方源优先，失败切镜像）"}},
        {{"id", kModeMirrorFirst}, {"label", "镜像优先（推荐，国内下载更快）"}},
        {{"id", kModePrimaryOnly}, {"label", "仅官方源（不用任何镜像）"}},
    });
    out["hf_mirror_base"] = cfg.hf_mirror_base;
    out["ghproxy_base"] = cfg.ghproxy_base;
    out["rules"] = nlohmann::json::array({
        {{"host", "huggingface.co"}, {"mirror", cfg.hf_mirror_base}, {"label", "HuggingFace 模型 → hf-mirror"}},
        {{"host", "github.com / raw.githubusercontent.com / objects.githubusercontent.com"},
         {"mirror", cfg.ghproxy_base}, {"label", "GitHub 发布/文件 → ghproxy 代理"}},
        {{"host", "cdn.jsdelivr.net"}, {"mirror", "unpkg.com"},
         {"label", "jsDelivr ↔ unpkg 互为镜像（仅限 npm 包内真实存在的文件；jsDelivr 现场生成的 .min.js 在 unpkg 上没有，会快速 404 后继续试下一个源）"}},
        {{"host", "manifest mirrors"}, {"mirror", "ModelScope 等"},
         {"label", "清单里声明的镜像（ModelScope）优先于自动镜像"}},
        {{"host", "cdn.sheetjs.com"}, {"mirror", "（无）"},
         {"label", "xlsx 0.20.3 未发布到 npm，jsDelivr/unpkg/bootcdn/staticfile 均无此版本，暂无可用镜像，走官方源"}},
    });
    return out;
}

}  // namespace aims::dl
