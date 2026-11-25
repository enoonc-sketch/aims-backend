// SSRF guard — mirrors app/services/ssrf_guard.py.
#include "ssrf_guard.h"

#ifdef _WIN32
// Winsock2 provides inet_pton/inet_ntop/getaddrinfo/freeaddrinfo on
// Windows; the POSIX headers do not exist on MSVC (C1083). winsock2.h
// comes before windows.h (see Microsoft's documented include order).
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <mutex>
#else
#include <arpa/inet.h>
#include <netdb.h>
#endif

#include <cstring>
#include <set>
#include <stdexcept>

#include "sql_util.h"

namespace aims::ssrf {
namespace {

#ifdef _WIN32
// getaddrinfo/gethostname require Winsock to be initialised (WSAStartup);
// inet_pton/inet_ntop do not, but resolve_host() uses getaddrinfo.
void ensure_winsock() {
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    });
}
#endif

bool ip_is_private(const std::string &ip) {
    in_addr a{};
    if (inet_pton(AF_INET, ip.c_str(), &a) == 1) {
        uint32_t v = ntohl(a.s_addr);
        auto in = [&](uint32_t net, int bits) {
            uint32_t mask = bits == 0 ? 0u : (~0u << (32 - bits));
            return (v & mask) == net;
        };
        if (in(0x0A000000, 8)) return true;    // 10/8
        if (in(0xAC100000, 12)) return true;   // 172.16/12
        if (in(0xC0A80000, 16)) return true;   // 192.168/16
        if (in(0x7F000000, 8)) return true;    // 127/8 loopback
        if (in(0xA9FE0000, 16)) return true;   // 169.254/16 link-local
        if (in(0x00000000, 8)) return true;    // 0/8 unspecified
        if (in(0xC0000000, 24)) return true;   // 192.0.0.0/24 (IETF assignments)
        if (in(0xC0000200, 24)) return true;   // 192.0.2/24 TEST-NET-1
        if (in(0xC6120000, 15)) return true;   // 198.18.0.0/15 benchmarking/CGNAT
        if (in(0xC6336400, 24)) return true;   // 198.51.100/24
        if (in(0xCB007100, 24)) return true;   // 203.0.113/24
        if (in(0xE0000000, 4)) return true;    // 224/4 multicast
        if (in(0xF0000000, 4)) return true;    // 240/4 reserved
        if (v == 0xFFFFFFFFu) return true;     // broadcast
        return false;
    }
    in6_addr a6{};
    if (inet_pton(AF_INET6, ip.c_str(), &a6) == 1) {
        if (IN6_IS_ADDR_LOOPBACK(&a6) || IN6_IS_ADDR_UNSPECIFIED(&a6) ||
            IN6_IS_ADDR_LINKLOCAL(&a6) || IN6_IS_ADDR_SITELOCAL(&a6) ||
            IN6_IS_ADDR_MULTICAST(&a6))
            return true;
        // fc00::/7 unique local
        if ((a6.s6_addr[0] & 0xFE) == 0xFC) return true;
        // 2001:db8::/32 documentation
        if (a6.s6_addr[0] == 0x20 && a6.s6_addr[1] == 0x01 && a6.s6_addr[2] == 0x0D &&
            a6.s6_addr[3] == 0xB8)
            return true;
        return false;
    }
    return true;  // unparseable: treat as unsafe
}

std::vector<std::string> resolve_host(const std::string &host) {
#ifdef _WIN32
    ensure_winsock();
#endif
    std::vector<std::string> ips;
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *res = nullptr;
    int rc = getaddrinfo(host.c_str(), nullptr, &hints, &res);
    if (rc != 0) {
        // Mirrors Python resolve_host: SSRFError("无法解析主机名: {host} ({err})").
        throw std::invalid_argument(std::string("无法解析主机名: ") + host + " (" +
                                    gai_strerror(rc) + ")");
    }
    for (addrinfo *ai = res; ai; ai = ai->ai_next) {
        char buf[INET6_ADDRSTRLEN];
        const void *addr = nullptr;
        if (ai->ai_family == AF_INET)
            addr = &reinterpret_cast<sockaddr_in *>(ai->ai_addr)->sin_addr;
        else if (ai->ai_family == AF_INET6)
            addr = &reinterpret_cast<sockaddr_in6 *>(ai->ai_addr)->sin6_addr;
        else
            continue;
        if (inet_ntop(ai->ai_family, addr, buf, sizeof(buf))) ips.push_back(buf);
    }
    freeaddrinfo(res);
    if (ips.empty()) {
        throw std::invalid_argument("主机名没有可用的 IP 地址: " + host);
    }
    return ips;
}

// Minimal URL parse: scheme://[userinfo@]host[:port][/path...]
struct Parsed {
    std::string scheme;
    std::string host;
    int port = -1;
    bool ok = false;
};

Parsed parse_url(const std::string &url) {
    Parsed p;
    size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos) return p;
    p.scheme = url.substr(0, scheme_end);
    std::string rest = url.substr(scheme_end + 3);
    size_t slash = rest.find('/');
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    size_t at = authority.rfind('@');
    if (at != std::string::npos) authority = authority.substr(at + 1);
    if (!authority.empty() && authority.front() == '[') {
        size_t close = authority.find(']');
        if (close == std::string::npos) return p;
        p.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size() && authority[close + 1] == ':') {
            try {
                p.port = std::stoi(authority.substr(close + 2));
            } catch (...) {
                return p;
            }
        }
    } else {
        size_t colon = authority.rfind(':');
        if (colon != std::string::npos) {
            std::string port_s = authority.substr(colon + 1);
            if (!port_s.empty()) {
                try {
                    size_t used = 0;
                    p.port = std::stoi(port_s, &used);
                    if (used != port_s.size()) return p;
                } catch (...) {
                    return p;
                }
            }
            p.host = authority.substr(0, colon);
        } else {
            p.host = authority;
        }
    }
    if (p.host.empty()) return p;
    p.ok = true;
    return p;
}

}  // namespace

std::string parse_hostname(const std::string &target) {
    std::string t = sql::trim_ascii(target);
    if (t.size() >= 2 && t.front() == '[' && t.back() == ']') return t.substr(1, t.size() - 2);
    auto colon = t.rfind(':');
    if (colon != std::string::npos && t.find(':', colon + 1) == std::string::npos)
        return t.substr(0, colon);
    return t;
}

// Mirrors app/services/ssrf_guard.py::validate_public_url exactly,
// including the field-prefixed messages (the HTTP layer returns e.what()
// verbatim as the 400 detail, so the wording must match Python).
std::string validate_public_url(const std::string &url, const std::string &field) {
    std::string u = sql::trim_ascii(url);
    if (u.empty()) return url;
    Parsed p = parse_url(u);
    if (!p.ok || (p.scheme != "http" && p.scheme != "https")) {
        throw std::invalid_argument(field + " 只允许 http/https，当前 scheme: " +
                                    (p.scheme.empty() ? "(空)" : p.scheme));
    }
    if (p.host.empty()) {
        throw std::invalid_argument(field + " 缺少主机名: " + u);
    }
    // NOTE: no localhost/metadata special case — Python resolves the name
    // and rejects the resulting loopback/link-local address below.
    std::vector<std::string> ips = resolve_host(p.host);
    for (const auto &ip : ips) {
        if (ip_is_private(ip)) {
            throw std::invalid_argument(field + " 指向内网/保留地址（" + ip +
                                        "）。外部数据源必须配置公网厂商平台地址。");
        }
    }
    return url;
}

ResolvedUrl resolve_public_url(const std::string &url, const std::string &field) {
    std::string v = validate_public_url(url, field);
    Parsed p = parse_url(v);
    ResolvedUrl r;
    r.url = v;
    r.host = p.host;
    r.ips = resolve_host(p.host);
    return r;
}

std::string validate_probe_target(const std::string &target) {
    std::string t = sql::trim_ascii(target);
    if (t.empty()) throw std::invalid_argument("探测目标不能为空。");
    if (t.size() > 253) throw std::invalid_argument("探测目标过长。");
    for (char c : t) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' ||
              c == '_' || c == ':' || c == '[' || c == ']'))
            throw std::invalid_argument("探测目标包含非法字符。");
    }
    return t;
}

bool check_probe_target(db::Db &db, const std::string &target, std::string &err) {
    std::string host = parse_hostname(validate_probe_target(target));
    std::vector<std::string> ips;
    try {
        ips = resolve_host(host);
    } catch (const std::invalid_argument &e) {
        err = e.what();
        return false;
    }
    bool any_private = false;
    for (const auto &ip : ips)
        if (ip_is_private(ip)) any_private = true;
    if (!any_private) return true;
    // Private: allowed when it is a registered gateway / TAG address or a
    // loopback address; otherwise refused.
    auto gw = db.query("SELECT COUNT(*) FROM gateways WHERE ip_address = ?", {host});
    if (!gw.empty() && sql::cell_int(gw[0], 0).value_or(0) > 0) return true;
    auto tag = db.query(
        "SELECT COUNT(*) FROM device_components WHERE tag_address = ?", {host, host});
    if (!tag.empty() && sql::cell_int(tag[0], 0).value_or(0) > 0) return true;
    if (host == "127.0.0.1" || host == "::1" || host == "localhost") return true;
    err = "目标地址 " + host + " 是内网地址且未在系统登记。";
    return false;
}

}  // namespace aims::ssrf
