// Communication test — see comm_test.h.
#include "comm_test.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "sql_util.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using socket_t = SOCKET;
#define CLOSE_SOCKET closesocket
#define SOCK_ERR WSAGetLastError()
#define SOCK_EINPROGRESS WSAEWOULDBLOCK
#define SOCK_ETIMEDOUT WSAETIMEDOUT
#define SOCK_ECONNREFUSED WSAECONNREFUSED
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
using socket_t = int;
#define CLOSE_SOCKET close
#define SOCK_ERR errno
#define SOCK_EINPROGRESS EINPROGRESS
#define SOCK_ETIMEDOUT ETIMEDOUT
#define SOCK_ECONNREFUSED ECONNREFUSED
#endif

namespace aims::comm {
namespace {

#ifdef _WIN32
struct WinsockInit {
    WinsockInit() {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
};
#endif

double elapsed_ms(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
        .count();
}

// Connect with a timeout (returns 0 on success, -1 timeout, -2 refused,
// -3 dns failure, -4 other error with errno in *err_out).
int connect_timeout(const std::string &host, int port, double timeout, socket_t &sock_out,
                    int &err_out) {
#ifdef _WIN32
    static WinsockInit init;
#endif
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *res = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res)
        return -3;
    socket_t sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock == static_cast<socket_t>(-1)) {
        freeaddrinfo(res);
        err_out = SOCK_ERR;
        return -4;
    }
#ifndef _WIN32
    int flags = fcntl(sock, F_GETFL, 0);
    fcntl(sock, F_SETFL, flags | O_NONBLOCK);
#else
    u_long mode = 1;
    ioctlsocket(sock, FIONBIO, &mode);
#endif
    int rc = connect(sock, res->ai_addr, static_cast<int>(res->ai_addrlen));
    int err = SOCK_ERR;
    if (rc != 0) {
#ifdef _WIN32
        if (err != WSAEWOULDBLOCK) {
            err_out = err;
            CLOSE_SOCKET(sock);
            freeaddrinfo(res);
            return err == SOCK_ECONNREFUSED ? -2 : -4;
        }
#else
        if (err != EINPROGRESS) {
            err_out = err;
            CLOSE_SOCKET(sock);
            freeaddrinfo(res);
            return err == ECONNREFUSED ? -2 : -4;
        }
#endif
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(sock, &wfds);
        timeval tv;
        tv.tv_sec = static_cast<long>(timeout);
        tv.tv_usec = static_cast<long>((timeout - tv.tv_sec) * 1e6);
        int sel = select(static_cast<int>(sock) + 1, nullptr, &wfds, nullptr, &tv);
        if (sel <= 0) {
            CLOSE_SOCKET(sock);
            freeaddrinfo(res);
            return -1;  // timeout (or select error: treat as timeout)
        }
        int so_err = 0;
        socklen_t len = sizeof(so_err);
        getsockopt(sock, SOL_SOCKET, SO_ERROR,
                   reinterpret_cast<char *>(&so_err), &len);
        if (so_err != 0) {
            err_out = so_err;
            CLOSE_SOCKET(sock);
            freeaddrinfo(res);
            return so_err == SOCK_ECONNREFUSED ? -2 : -4;
        }
    }
#ifndef _WIN32
    fcntl(sock, F_SETFL, flags);
#else
    mode = 0;
    ioctlsocket(sock, FIONBIO, &mode);
#endif
    freeaddrinfo(res);
    sock_out = sock;
    return 0;
}

bool set_recv_timeout(socket_t sock, double timeout) {
#ifdef _WIN32
    DWORD ms = static_cast<DWORD>(timeout * 1000);
    return setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&ms),
                      sizeof(ms)) == 0;
#else
    timeval tv;
    tv.tv_sec = static_cast<time_t>(timeout);
    tv.tv_usec = static_cast<suseconds_t>((timeout - tv.tv_sec) * 1e6);
    return setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0;
#endif
}

std::string net_error_text(int err) {
#ifdef _WIN32
    char buf[256];
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err,
                   0, buf, sizeof(buf), nullptr);
    std::string s = buf;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
        s.pop_back();
    return s.empty() ? ("网络错误") : s;
#else
    return std::strerror(err);
#endif
}

}  // namespace

int default_port_for(const std::string &protocol) {
    std::string p = sql::lower_ascii(sql::trim_ascii(protocol));
    if (p == "modbus tcp" || p == "modbus") return 502;
    if (p == "mqtt") return 1883;
    if (p == "opc ua" || p == "opcua") return 4840;
    if (p == "http") return 80;
    if (p == "https") return 443;
    return 502;
}

Outcome run_test(const std::string &host_in, std::optional<int> port,
                 const std::string &protocol, double timeout) {
    std::string host = sql::trim_ascii(host_in);
    if (host.empty()) return Outcome{false, std::nullopt, "缺少主机地址（IP）", std::nullopt};
    int resolved_port = port.value_or(default_port_for(protocol));
    bool is_modbus = sql::lower_ascii(protocol).find("modbus") != std::string::npos;
    std::string target = host + ":" + std::to_string(resolved_port);

    auto start = std::chrono::steady_clock::now();
    socket_t sock = static_cast<socket_t>(-1);
    int err = 0;
    int rc = connect_timeout(host, resolved_port, timeout, sock, err);
    if (rc == -3) {
        return Outcome{false, std::nullopt, "通讯失败（" + target + "）：无法解析主机地址",
                       "无法解析主机地址"};
    }
    if (rc == -1) {
        double lat = elapsed_ms(start);
        return Outcome{false, sql::round1(lat),
                       "通讯失败（" + target + "）：连接超时", "连接超时"};
    }
    if (rc == -2) {
        double lat = elapsed_ms(start);
        return Outcome{false, sql::round1(lat),
                       "通讯失败（" + target + "）：连接被拒绝（端口未开放或服务未启动）",
                       "连接被拒绝（端口未开放或服务未启动）"};
    }
    if (rc == -4) {
        double lat = elapsed_ms(start);
        std::string e = "网络错误：" + net_error_text(err);
        return Outcome{false, sql::round1(lat), "通讯失败（" + target + "）：" + e, e};
    }

    // Connected.
    if (!is_modbus) {
        double lat = elapsed_ms(start);
        CLOSE_SOCKET(sock);
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.0f", lat);
        return Outcome{true, sql::round1(lat),
                       "通讯正常（" + target + "，耗时 " + buf + " ms）", std::nullopt};
    }

    // Modbus TCP probe: MBAP + Read Holding Registers (addr 0, qty 1).
    unsigned char request[12] = {0x00, 0x01, 0x00, 0x00, 0x00, 0x06,
                                 0x01, 0x03, 0x00, 0x00, 0x00, 0x01};
    set_recv_timeout(sock, timeout);
    bool send_ok = send(sock, reinterpret_cast<const char *>(request), sizeof(request), 0) ==
                   static_cast<int>(sizeof(request));
    unsigned char resp[256] = {0};
    int n = -1;
    if (send_ok) {
        n = recv(sock, reinterpret_cast<char *>(resp), sizeof(resp), 0);
        if (n < 0) err = SOCK_ERR;
    }
    double lat = elapsed_ms(start);
    CLOSE_SOCKET(sock);
    auto fail = [&](const std::string &e) {
        return Outcome{false, sql::round1(lat), "通讯失败（" + target + "）：" + e, e};
    };
    if (!send_ok) return fail("网络错误：" + net_error_text(err));
    if (n < 0) {
#ifdef _WIN32
        if (err == WSAETIMEDOUT) return fail("连接或读取超时");
#else
        if (err == EAGAIN || err == EWOULDBLOCK || err == ETIMEDOUT)
            return fail("连接或读取超时");
#endif
        return fail("网络错误：" + net_error_text(err));
    }
    if (n >= 8 && resp[0] == 0x00 && resp[1] == 0x01) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.0f", lat);
        std::string lat_txt = "，耗时 " + std::string(buf) + " ms";
        if (resp[7] == 0x03) {
            return Outcome{true, sql::round1(lat),
                           "通讯正常（" + target + lat_txt + "）", std::nullopt};
        }
        if (resp[7] == 0x83) {
            return Outcome{true, sql::round1(lat),
                           "通讯正常（" + target + lat_txt + "）",
                           "设备已响应（返回 Modbus 异常码，可能是寄存器地址不支持，属正常现象）"};
        }
    }
    return fail("端口已连接，但收到的不是有效的 Modbus TCP 报文");
}

}  // namespace aims::comm
