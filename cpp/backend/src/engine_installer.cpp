// Engine installer — see engine_installer.h.
#include "engine_installer.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>

#include <zlib.h>

#include "download_mirrors.h"
#include "logger.h"
#include "model_downloader.h"
#include "util_time.h"

namespace aims::engine {
namespace fs = std::filesystem;

namespace {

struct CatalogEntry {
    std::string id, name, name_en, description, description_en;
    std::string asset_pattern, companion_pattern;  // "" when none
    int64_t download_size_hint = 0;
    // NOTE: member is named requires_text, not `requires` — `requires` is a
    // C++20 keyword and cannot be used as a member name (C++20 + nlohmann
    // 3.12 build, 2026-11-24). The JSON key stays "requires".
    std::string requires_text;
};

const std::vector<CatalogEntry> kCatalog = {
    {"llama-cpu", "本地推理引擎（CPU 版，独立安装）", "Local inference engine (CPU, standalone)",
     "官方 llama.cpp 预编译 Windows 二进制（llama-server.exe），纯 CPU 推理，任何 x64 电脑都能用。约 25 MB，推荐首选。EXE 安装版也能装，无需重新打包。",
     "Official prebuilt llama.cpp Windows binaries (llama-server.exe). Pure CPU inference — works on any x64 machine. ~25 MB, recommended. Installable from the packaged EXE, no rebuild needed.",
     R"(^llama-b\d+-bin-win-cpu-x64\.zip$)", "", 25000000, "Windows x64，无需显卡"},
    {"llama-cuda124", "本地推理引擎（NVIDIA CUDA 12.4 版，独立安装）",
     "Local inference engine (NVIDIA CUDA 12.4, standalone)",
     "官方 llama.cpp CUDA 12.4 预编译二进制 + NVIDIA 运行时（cudart）伴生包，两者缺一不可，装完才能启动。合计约 710 MB，需要 NVIDIA 显卡与匹配驱动，下载时间较长。",
     "Official prebuilt llama.cpp CUDA 12.4 binaries plus the NVIDIA runtime (cudart) companion — both are required for it to start. ~710 MB total, needs an NVIDIA GPU and matching driver.",
     R"(^llama-b\d+-bin-win-cuda-12\.4-x64\.zip$)",
     R"(^cudart-llama-bin-win-cuda-12\.4-x64\.zip$)", 710000000,
     "Windows x64 + NVIDIA 显卡（CUDA 12.4 驱动）"},
    {"llama-vulkan", "本地推理引擎（Vulkan 版，独立安装）", "Local inference engine (Vulkan, standalone)",
     "官方 llama.cpp Vulkan 预编译二进制（llama-server.exe），AMD / Intel 显卡可用，无需 CUDA，约 38 MB。",
     "Official prebuilt llama.cpp Vulkan binaries (llama-server.exe). GPU acceleration for AMD / Intel GPUs, no CUDA needed. ~38 MB.",
     R"(^llama-b\d+-bin-win-vulkan-x64\.zip$)", "", 38000000, "Windows x64 + 支持 Vulkan 的显卡"},
};

const CatalogEntry *find_catalog(const std::string &id) {
    for (const auto &e : kCatalog)
        if (e.id == id) return &e;
    return nullptr;
}

fs::path engines_root(const std::string &models_dir) {
    return fs::path(models_dir) / "engines";
}
fs::path state_path(const std::string &models_dir) {
    return engines_root(models_dir) / "installed.json";
}

nlohmann::json read_state(const std::string &models_dir) {
    std::ifstream in(state_path(models_dir));
    if (!in) return nlohmann::json::object();
    try {
        nlohmann::json data = nlohmann::json::parse(in);
        return data.is_object() ? data : nlohmann::json::object();
    } catch (...) {
        log::warn("engine", "engine state unreadable: " + state_path(models_dir).string());
        return nlohmann::json::object();
    }
}

void write_state(const std::string &models_dir, const nlohmann::json &state) {
    std::error_code ec;
    fs::create_directories(engines_root(models_dir), ec);
    std::string tmp = (engines_root(models_dir) / "installed.json.tmp").string();
    {
        std::ofstream out(tmp, std::ios::trunc);
        out << state.dump(2, ' ', true) << "\n";
    }
    fs::rename(tmp, state_path(models_dir), ec);
}

int64_t dir_total_size(const fs::path &dir) {
    int64_t total = 0;
    std::error_code ec;
    for (const auto &de : fs::recursive_directory_iterator(dir, ec))
        if (de.is_regular_file(ec)) total += static_cast<int64_t>(de.file_size(ec));
    return total;
}

std::string lower_of(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string host_of(const std::string &url) {
    auto pos = url.find("://");
    if (pos == std::string::npos) return "";
    std::string rest = url.substr(pos + 3);
    size_t end = rest.find_first_of("/?#");
    std::string host = rest.substr(0, end);
    size_t colon = host.rfind(':');
    if (colon != std::string::npos) host = host.substr(0, colon);
    if (!host.empty() && host.front() == '[' && host.back() == ']')
        host = host.substr(1, host.size() - 2);
    return lower_of(host);
}

void check_download_url(const std::string &url, const dl::MirrorConfig &cfg) {
    std::set<std::string> allowed = {"api.github.com", "github.com",
                                     "objects.githubusercontent.com",
                                     "release-assets.githubusercontent.com", "127.0.0.1",
                                     "localhost", "::1"};
    std::string gh = host_of(cfg.ghproxy_base);
    if (!gh.empty()) allowed.insert(gh);
    std::string host = host_of(url);
    if (allowed.count(host)) return;
    throw EngineInstallError("拒绝从非 GitHub 官方地址下载引擎：" + host);
}

// ---- minimal ZIP reader (central directory + inflate) --------------------
struct ZipMember {
    std::string name;
    uint16_t method = 0;
    uint32_t comp_size = 0, uncomp_size = 0, local_offset = 0, external_attr = 0;
};

uint16_t rd16(const std::vector<unsigned char> &b, size_t o) {
    return static_cast<uint16_t>(b[o] | (b[o + 1] << 8));
}
uint32_t rd32(const std::vector<unsigned char> &b, size_t o) {
    return static_cast<uint32_t>(b[o]) | (static_cast<uint32_t>(b[o + 1]) << 8) |
           (static_cast<uint32_t>(b[o + 2]) << 16) | (static_cast<uint32_t>(b[o + 3]) << 24);
}

std::vector<ZipMember> read_central_directory(const std::string &zip_path) {
    std::ifstream in(zip_path, std::ios::binary);
    if (!in) throw EngineInstallError("无法打开引擎包：" + zip_path);
    in.seekg(0, std::ios::end);
    std::streamoff size = in.tellg();
    if (size < 22) throw EngineInstallError("引擎包损坏（过小）");
    // Find End Of Central Directory (search the last 64 KiB + 22 bytes).
    std::streamoff search = std::max<std::streamoff>(0, size - 65536 - 22);
    in.seekg(search);
    std::vector<unsigned char> tail(static_cast<size_t>(size - search));
    in.read(reinterpret_cast<char *>(tail.data()), tail.size());
    int eocd = -1;
    for (int i = static_cast<int>(tail.size()) - 22; i >= 0; --i) {
        if (rd32(tail, static_cast<size_t>(i)) == 0x06054b50) {
            eocd = i;
            break;
        }
    }
    if (eocd < 0) throw EngineInstallError("引擎包损坏（找不到中央目录）");
    uint16_t count = rd16(tail, static_cast<size_t>(eocd) + 10);
    uint32_t cd_offset = rd32(tail, static_cast<size_t>(eocd) + 16);
    in.seekg(static_cast<std::streamoff>(cd_offset));
    std::vector<ZipMember> members;
    for (int i = 0; i < count; ++i) {
        std::vector<unsigned char> h(46);
        in.read(reinterpret_cast<char *>(h.data()), 46);
        if (in.gcount() != 46 || rd32(h, 0) != 0x02014b50)
            throw EngineInstallError("引擎包损坏（中央目录损坏）");
        ZipMember m;
        m.method = rd16(h, 10);
        m.comp_size = rd32(h, 20);
        m.uncomp_size = rd32(h, 24);
        uint16_t name_len = rd16(h, 28);
        uint16_t extra_len = rd16(h, 30);
        uint16_t comment_len = rd16(h, 32);
        m.local_offset = rd32(h, 42);
        m.external_attr = rd32(h, 38);
        std::string name(name_len, '\0');
        in.read(name.data(), name_len);
        in.seekg(extra_len + comment_len, std::ios::cur);
        m.name = name;
        members.push_back(m);
    }
    return members;
}

bool zip_slip_path(const std::string &name) {
    if (name.empty()) return false;
    if (name[0] == '/' || name[0] == '\\') return true;
    if (name.size() >= 2 && name[1] == ':') return true;  // drive letter
    size_t i = 0;
    while (i < name.size()) {
        size_t slash = name.find('/', i);
        std::string part = name.substr(i, slash == std::string::npos ? std::string::npos
                                                                      : slash - i);
        if (part == "..") return true;
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
    return false;
}

void safe_extract_zip(const std::string &zip_path, const fs::path &target_tmp) {
    auto members = read_central_directory(zip_path);
    if (static_cast<int>(members.size()) > kMaxZipMembers)
        throw EngineInstallError("引擎包内文件过多，拒绝解压");
    int64_t total_uncompressed = 0;
    for (const auto &m : members) {
        total_uncompressed += m.uncomp_size;
        if (total_uncompressed > kMaxUncompressedBytes)
            throw EngineInstallError("引擎包解压后过大，拒绝解压");
        if (m.name.empty() || m.name.back() == '/') continue;
        if (zip_slip_path(m.name))
            throw EngineInstallError("引擎包内含非法路径，已拒绝解压：" + m.name);
        if ((m.external_attr >> 16) & 0120000)
            throw EngineInstallError("引擎包内含符号链接，已拒绝解压：" + m.name);
    }
    std::ifstream in(zip_path, std::ios::binary);
    std::error_code ec;
    fs::create_directories(target_tmp, ec);
    for (const auto &m : members) {
        if (m.name.empty() || m.name.back() == '/') continue;
        // Local file header.
        in.seekg(static_cast<std::streamoff>(m.local_offset));
        std::vector<unsigned char> lh(30);
        in.read(reinterpret_cast<char *>(lh.data()), 30);
        if (in.gcount() != 30 || rd32(lh, 0) != 0x04034b50)
            throw EngineInstallError("引擎包损坏（本地文件头损坏）");
        uint16_t name_len = rd16(lh, 26);
        uint16_t extra_len = rd16(lh, 28);
        in.seekg(name_len + extra_len, std::ios::cur);
        std::vector<unsigned char> comp(m.comp_size);
        in.read(reinterpret_cast<char *>(comp.data()), comp.size());
        if (static_cast<uint32_t>(in.gcount()) != m.comp_size)
            throw EngineInstallError("引擎包损坏（数据截断）");
        fs::path dest = target_tmp / m.name;
        fs::create_directories(dest.parent_path(), ec);
        std::ofstream out(dest, std::ios::binary | std::ios::trunc);
        if (m.method == 0) {
            out.write(reinterpret_cast<const char *>(comp.data()), comp.size());
        } else if (m.method == 8) {
            z_stream strm{};
            strm.next_in = comp.data();
            strm.avail_in = static_cast<uInt>(comp.size());
            if (inflateInit2(&strm, -MAX_WBITS) != Z_OK)
                throw EngineInstallError("解压失败（inflate 初始化失败）");
            std::vector<unsigned char> buf(65536);
            int ret = Z_OK;
            do {
                strm.next_out = buf.data();
                strm.avail_out = static_cast<uInt>(buf.size());
                ret = inflate(&strm, Z_NO_FLUSH);
                if (ret != Z_OK && ret != Z_STREAM_END && ret != Z_BUF_ERROR) {
                    inflateEnd(&strm);
                    throw EngineInstallError("解压失败（inflate 错误）");
                }
                size_t have = buf.size() - strm.avail_out;
                if (have) out.write(reinterpret_cast<const char *>(buf.data()), have);
            } while (ret != Z_STREAM_END);
            inflateEnd(&strm);
        } else {
            throw EngineInstallError("引擎包使用了不支持的压缩方式: " + m.name);
        }
    }
}

std::pair<bool, std::string> verify_server_exe(const fs::path &server_exe) {
#ifdef _WIN32
    std::string cmd = "\"" + server_exe.string() + "\" --version 2>&1";
    FILE *pipe = _popen(cmd.c_str(), "r");
    if (!pipe) return {false, "无法运行验证"};
    char buf[512];
    std::string out;
    while (std::fgets(buf, sizeof(buf), pipe)) out += buf;
    int rc = _pclose(pipe);
    if (rc == 0) {
        auto nl = out.find('\n');
        return {true, nl == std::string::npos ? out : out.substr(0, nl)};
    }
    return {false, "退出码 " + std::to_string(rc) + "：" + out.substr(0, 200)};
#else
    (void)server_exe;
    return {false, "非 Windows 系统，未运行验证"};
#endif
}

// Download one release asset (mirror-aware, sha/size verified).
// Returns (size_bytes, sha256_hex, used_url).
std::tuple<int64_t, std::string, std::string> download_asset(
    const nlohmann::json &asset, const std::string &dest, db::Db *db) {
    std::string url = asset.value("browser_download_url", "");
    if (url.empty())
        throw EngineInstallError("引擎包 " + asset.value("name", "") + " 没有可下载地址");
    std::optional<std::string> expected_sha;
    std::string digest = asset.value("digest", "");
    if (digest.rfind("sha256:", 0) == 0) expected_sha = lower_of(digest.substr(7));
    std::optional<int64_t> expected_size;
    if (asset.contains("size") && asset["size"].is_number_integer())
        expected_size = asset["size"].get<int64_t>();
    if (expected_size && *expected_size > kMaxZipBytes)
        throw EngineInstallError("引擎包过大（" + std::to_string(*expected_size / 1000000) +
                                 " MB），拒绝下载");
    dl::MirrorConfig cfg = dl::get_config(db);
    auto cands = dl::candidates(url, {}, cfg);
    std::vector<std::string> errors;
    for (const auto &cand : cands) {
        try {
            check_download_url(cand.url, cfg);
            auto res = dl::download_binary(cand.url, {}, dest, cfg);
            if (expected_sha && lower_of(res.sha256) != *expected_sha) {
                std::error_code ec;
                fs::remove(dest, ec);
                throw EngineInstallError("引擎包校验失败（sha256 不符），已丢弃该文件，请重试");
            }
            if (expected_size && res.size_bytes != *expected_size) {
                std::error_code ec;
                fs::remove(dest, ec);
                throw EngineInstallError("引擎包大小不符（应为 " + std::to_string(*expected_size) +
                                         " 字节，实际 " + std::to_string(res.size_bytes) +
                                         " 字节）");
            }
            return {res.size_bytes, res.sha256, cand.url};
        } catch (const EngineInstallError &e) {
            errors.push_back(cand.label + " " + cand.url + " → " + e.what());
            log::warn("engine", "engine asset download failed from " + cand.url + ": " + e.what());
        }
    }
    throw EngineInstallError("引擎包 " + asset.value("name", "") + " 全部下载源都失败了：" +
                             [&] {
                                 std::string s;
                                 for (size_t i = 0; i < errors.size(); ++i) {
                                     if (i) s += "；";
                                     s += errors[i];
                                 }
                                 return s;
                             }());
}

}  // namespace

nlohmann::json list_engines(const std::string &models_dir) {
    auto state = read_state(models_dir);
    nlohmann::json out = nlohmann::json::array();
    for (const auto &entry : kCatalog) {
        fs::path dir = engines_root(models_dir) / entry.id;
        nlohmann::json rec = state.contains(entry.id) && state[entry.id].is_object()
                                 ? state[entry.id]
                                 : nlohmann::json::object();
        bool installed = false;
        {
            std::error_code ec;
            installed = fs::is_regular_file(dir / "llama-server.exe", ec);
        }
        nlohmann::json item;
        item["id"] = entry.id;
        item["name"] = entry.name;
        item["name_en"] = entry.name_en;
        item["description"] = entry.description;
        item["description_en"] = entry.description_en;
        item["download_size_hint"] = entry.download_size_hint;
        item["requires"] = entry.requires_text;
        item["installed"] = installed;
        item["tag"] = rec.value("tag", nlohmann::json(nullptr));
        item["asset"] = rec.value("asset", nlohmann::json(nullptr));
        item["sha256"] = rec.value("sha256", nlohmann::json(nullptr));
        item["size_bytes"] =
            installed ? nlohmann::json(dir_total_size(dir)) : nlohmann::json(nullptr);
        item["installed_at"] = rec.value("installed_at", nlohmann::json(nullptr));
        item["server_path"] = installed ? nlohmann::json((dir / "llama-server.exe").string())
                                        : nlohmann::json(nullptr);
        item["verify_ok"] = rec.value("verify_ok", nlohmann::json(nullptr));
        item["verify_error"] = rec.value("verify_error", nlohmann::json(nullptr));
        item["download_source"] = rec.value("download_source", nlohmann::json(nullptr));
        out.push_back(item);
    }
    return out;
}

std::optional<nlohmann::json> get_engine(const std::string &engine_id,
                                         const std::string &models_dir) {
    for (const auto &e : list_engines(models_dir))
        // NOTE: explicit json(e) — plain `return e;` is ambiguous with
        // nlohmann 3.12 (json's explicit operator ValueType vs optional's
        // converting constructor); C++20 + nlohmann 3.12 build, 2026-11-24.
        if (e["id"].get<std::string>() == engine_id) return nlohmann::json(e);
    return std::nullopt;
}

nlohmann::json resolve_release(const std::string &asset_pattern,
                               const std::optional<std::string> &companion_pattern,
                               const std::optional<std::string> &tag, int per_page) {
    std::string url;
    if (tag) {
        url = "https://api.github.com/repos/ggml-org/llama.cpp/releases/tags/" + *tag;
    } else {
        url = std::string(kGithubApiReleases) + "?per_page=" + std::to_string(per_page);
    }
    dl::MirrorConfig cfg = dl::get_config(nullptr);
    (void)cfg;
    std::string body = dl::http_get(
        url, "AIMS-AI-Engine-Installer/1.0 (+https://aims.local)");
    nlohmann::json releases;
    try {
        releases = nlohmann::json::parse(body);
    } catch (...) {
        throw EngineInstallError("解析 llama.cpp 发布列表失败");
    }
    if (tag) releases = nlohmann::json::array({releases});
    std::regex asset_re(asset_pattern);
    std::optional<std::regex> companion_re;
    if (companion_pattern) companion_re = std::regex(*companion_pattern);
    for (const auto &rel : releases) {
        std::string rel_tag = rel.value("tag_name", "");
        if (!tag && !std::regex_match(rel_tag, std::regex(R"(b\d+)"))) continue;
        nlohmann::json assets = rel.value("assets", nlohmann::json::array());
        nlohmann::json asset = nullptr;
        for (const auto &a : assets)
            if (std::regex_match(a.value("name", ""), asset_re)) {
                asset = a;
                break;
            }
        if (asset.is_null()) continue;
        nlohmann::json companion = nullptr;
        if (companion_re) {
            for (const auto &a : assets)
                if (std::regex_match(a.value("name", ""), *companion_re)) {
                    companion = a;
                    break;
                }
            if (companion.is_null()) {
                log::warn("engine", "release " + rel_tag + " has " +
                                        asset.value("name", "") +
                                        " but no cudart companion — skipping");
                continue;
            }
        }
        return {{"tag", rel_tag}, {"asset", asset}, {"companion", companion}};
    }
    throw EngineInstallError("在 llama.cpp 最新发布里没找到对应的 Windows 引擎包（可能上游改了包名），请稍后重试");
}

nlohmann::json install_engine(const std::string &engine_id, const std::string &models_dir,
                              const std::optional<std::string> &tag, bool allow_non_windows) {
    const CatalogEntry *entry = find_catalog(engine_id);
    if (!entry) throw EngineInstallError("未知推理引擎：" + engine_id);
#ifdef _WIN32
    (void)allow_non_windows;
#else
    if (!allow_non_windows)
        throw EngineInstallError("独立推理引擎仅支持 Windows x64，当前系统无法安装");
#endif
    auto resolved = resolve_release(entry->asset_pattern,
                                    entry->companion_pattern.empty()
                                        ? std::nullopt
                                        : std::optional<std::string>(entry->companion_pattern),
                                    tag);
    auto asset = resolved["asset"];
    auto companion = resolved["companion"];
    std::string rel_tag = resolved["tag"].get<std::string>();

    fs::path root = engines_root(models_dir);
    fs::path downloads_dir = root / ".downloads";
    fs::path engine_dir = root / engine_id;
    fs::path tmp_dir = root / (".tmp-" + engine_id + "-" + rel_tag);
    std::error_code ec;
    fs::create_directories(downloads_dir, ec);
    if (fs::exists(tmp_dir, ec)) fs::remove_all(tmp_dir, ec);

    std::string main_source, companion_source;
    try {
        fs::path main_zip = downloads_dir / asset.value("name", "engine.zip");
        auto [size, sha, used] = download_asset(asset, main_zip.string(), nullptr);
        (void)size;
        (void)sha;
        main_source = used;
        safe_extract_zip(main_zip.string(), tmp_dir);
        if (!companion.is_null()) {
            fs::path companion_zip = downloads_dir / companion.value("name", "companion.zip");
            auto [csize, csha, cused] = download_asset(companion, companion_zip.string(), nullptr);
            (void)csize;
            (void)csha;
            companion_source = cused;
            safe_extract_zip(companion_zip.string(), tmp_dir);
        }
        fs::path server_exe = tmp_dir / "llama-server.exe";
        if (!fs::is_regular_file(server_exe, ec))
            throw EngineInstallError("引擎包解压后缺少 llama-server.exe（" +
                                     asset.value("name", "") + "），安装已中止");
        auto [verify_ok, verify_info] = verify_server_exe(server_exe);
        if (fs::exists(engine_dir, ec)) fs::remove_all(engine_dir, ec);
        fs::rename(tmp_dir, engine_dir, ec);
        if (ec) throw EngineInstallError("安装引擎失败：无法替换引擎目录");
        auto state = read_state(models_dir);
        std::string digest = asset.value("digest", "");
        if (digest.rfind("sha256:", 0) == 0) digest = digest.substr(7);
        nlohmann::json rec;
        rec["tag"] = rel_tag;
        rec["asset"] = asset.value("name", "");
        rec["sha256"] = digest;
        rec["installed_at"] = util::format_iso(util::now_utc()) + "+00:00";
        rec["verify_ok"] = verify_ok;
        rec["verify_error"] = verify_ok ? nlohmann::json(nullptr) : nlohmann::json(verify_info);
        rec["version"] = verify_ok ? nlohmann::json(verify_info) : nlohmann::json(nullptr);
        rec["download_source"] = main_source;
        rec["companion_download_source"] =
            companion.is_null() ? nlohmann::json(nullptr) : nlohmann::json(companion_source);
        state[engine_id] = rec;
        write_state(models_dir, state);
        log::info("engine", "engine installed: " + engine_id + " " + rel_tag);
    } catch (const EngineInstallError &) {
        std::error_code ec2;
        fs::remove_all(tmp_dir, ec2);
        throw;
    } catch (const std::exception &e) {
        std::error_code ec2;
        fs::remove_all(tmp_dir, ec2);
        throw EngineInstallError(std::string("安装引擎失败：") + e.what());
    }
    auto row = get_engine(engine_id, models_dir);
    if (!row) throw EngineInstallError("安装完成但无法读取引擎状态");
    return *row;
}

nlohmann::json uninstall_engine(const std::string &engine_id, const std::string &models_dir) {
    if (!find_catalog(engine_id)) throw EngineInstallError("未知推理引擎：" + engine_id);
    fs::path engine_dir = engines_root(models_dir) / engine_id;
    bool removed = false;
    std::error_code ec;
    if (fs::exists(engine_dir, ec)) {
        fs::remove_all(engine_dir, ec);
        removed = true;
    }
    auto state = read_state(models_dir);
    state.erase(engine_id);
    write_state(models_dir, state);
    return {{"id", engine_id},
            {"uninstalled", true},
            {"dir_removed", removed},
            {"engines", list_engines(models_dir)}};
}

}  // namespace aims::engine
