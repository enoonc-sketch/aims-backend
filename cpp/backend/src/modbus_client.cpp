// Modbus acquisition client — libmodbus (TCP/RTU), with a hardened built-in
// Modbus TCP fallback when libmodbus is not installed (see header).
#include "modbus_client.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <vector>

#ifdef AIMS_HAVE_MODBUS
#include <errno.h>
#include <modbus/modbus.h>
#endif

#ifndef _WIN32
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#else
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

namespace aims::modbus {

namespace {

std::atomic<uint16_t> g_next_tid{1};

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

#ifndef _WIN32
using SocketFd = int;
constexpr SocketFd kBadSocket = -1;
void close_socket(SocketFd fd) { ::close(fd); }
#else
using SocketFd = SOCKET;
constexpr SocketFd kBadSocket = INVALID_SOCKET;
void close_socket(SocketFd fd) { ::closesocket(fd); }
#endif

// Read exactly `need` bytes across potentially fragmented TCP packets.
bool recv_exact(SocketFd fd, uint8_t *buf, size_t need) {
    size_t got = 0;
    while (got < need) {
        int n = ::recv(fd, reinterpret_cast<char *>(buf + got),
                       static_cast<int>(need - got), 0);
        if (n <= 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

// Hardened Modbus TCP transaction (used when libmodbus is unavailable).
// Validates MBAP header (TID, Protocol ID == 0, length bounds, Unit ID),
// reads exact frame length, and prevents buffer over-reads.
bool tcp_transaction(const TcpConfig &cfg, uint8_t function, int address, int count,
                     std::vector<uint16_t> *regs, std::vector<bool> *bits,
                     std::optional<ExceptionCode> *exception, std::string *error) {
    if (address < 0 || address > 0xFFFF || address + count > 0x10000) {
        if (error) *error = "register/coil address out of range";
        return false;
    }
    SocketFd fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd == kBadSocket) {
        if (error) *error = "cannot create socket";
        return false;
    }

    const double clamped_timeout = std::clamp(cfg.timeout_sec, 0.1, 60.0);
#ifdef _WIN32
    // Winsock2 SO_RCVTIMEO / SO_SNDTIMEO take DWORD milliseconds, not timeval.
    DWORD timeout_ms = static_cast<DWORD>(clamped_timeout * 1000.0);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
               reinterpret_cast<const char *>(&timeout_ms), sizeof(timeout_ms));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO,
               reinterpret_cast<const char *>(&timeout_ms), sizeof(timeout_ms));
#else
    struct timeval tv{};
    tv.tv_sec = static_cast<long>(clamped_timeout);
    tv.tv_usec = static_cast<long>((clamped_timeout - tv.tv_sec) * 1e6);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(cfg.port));
    if (inet_pton(AF_INET, cfg.host.c_str(), &addr.sin_addr) != 1) {
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(cfg.host.c_str(), nullptr, &hints, &res) != 0 || !res) {
            if (error) *error = "cannot resolve host";
            close_socket(fd);
            return false;
        }
        addr.sin_addr = reinterpret_cast<sockaddr_in *>(res->ai_addr)->sin_addr;
        freeaddrinfo(res);
    }
    if (::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
        if (error) *error = "connection refused or timed out";
        close_socket(fd);
        return false;
    }

    uint8_t req[12];
    const uint16_t tid = g_next_tid.fetch_add(1, std::memory_order_relaxed);
    req[0] = static_cast<uint8_t>((tid >> 8) & 0xff);
    req[1] = static_cast<uint8_t>(tid & 0xff);
    req[2] = 0;
    req[3] = 0;
    req[4] = 0;
    req[5] = 6;  // length: unit + function + address(2) + count(2)
    req[6] = static_cast<uint8_t>(cfg.unit_id);
    req[7] = function;
    req[8] = static_cast<uint8_t>((address >> 8) & 0xff);
    req[9] = static_cast<uint8_t>(address & 0xff);
    req[10] = static_cast<uint8_t>((count >> 8) & 0xff);
    req[11] = static_cast<uint8_t>(count & 0xff);

    size_t sent = 0;
    while (sent < sizeof(req)) {
        int n = ::send(fd, reinterpret_cast<const char *>(req + sent),
                       static_cast<int>(sizeof(req) - sent), 0);
        if (n <= 0) {
            if (error) *error = "send failed";
            close_socket(fd);
            return false;
        }
        sent += static_cast<size_t>(n);
    }

    // Read 6-byte MBAP prefix first, then exact remaining payload.
    uint8_t resp[260]{};
    if (!recv_exact(fd, resp, 6)) {
        close_socket(fd);
        if (error) *error = "short or empty Modbus MBAP header";
        return false;
    }
    if (resp[0] != req[0] || resp[1] != req[1]) {
        close_socket(fd);
        if (error) *error = "transaction id mismatch";
        return false;
    }
    if (resp[2] != 0 || resp[3] != 0) {
        close_socket(fd);
        if (error) *error = "invalid Modbus protocol id";
        return false;
    }
    const uint16_t mbap_len =
        static_cast<uint16_t>((static_cast<uint16_t>(resp[4]) << 8) | resp[5]);
    if (mbap_len < 2 || mbap_len > 254) {
        close_socket(fd);
        if (error) *error = "invalid Modbus MBAP length";
        return false;
    }
    if (!recv_exact(fd, resp + 6, mbap_len)) {
        close_socket(fd);
        if (error) *error = "truncated Modbus PDU";
        return false;
    }
    close_socket(fd);

    const size_t total_len = 6u + mbap_len;
    if (resp[6] != static_cast<uint8_t>(cfg.unit_id)) {
        if (error) *error = "unit id mismatch";
        return false;
    }
    const uint8_t func = resp[7];
    if (func == (function | 0x80)) {
        if (exception && total_len >= 9)
            *exception = static_cast<ExceptionCode>(resp[8]);
        return true;  // exception is a well-formed answer, not a transport error
    }
    if (func != function) {
        if (error) *error = "unexpected function code in response";
        return false;
    }
    if (function == 0x01 || function == 0x02) {
        const size_t need_bytes = static_cast<size_t>((count + 7) / 8);
        if (total_len < 9 || resp[8] < need_bytes || 9u + need_bytes > total_len) {
            if (error) *error = "short coil response";
            return false;
        }
        if (bits) {
            bits->clear();
            bits->reserve(static_cast<size_t>(count));
            for (int i = 0; i < count; ++i)
                bits->push_back((resp[9 + i / 8] >> (i % 8)) & 1);
        }
        return true;
    }
    const size_t need_bytes = static_cast<size_t>(count) * 2u;
    if (total_len < 9 || resp[8] != need_bytes || 9u + need_bytes > total_len) {
        if (error) *error = "short register response";
        return false;
    }
    if (regs) {
        regs->clear();
        regs->reserve(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i)
            regs->push_back(static_cast<uint16_t>((resp[9 + 2 * i] << 8) | resp[10 + 2 * i]));
    }
    return true;
}

}  // namespace

const char *ModbusClient::exception_name(ExceptionCode code) {
    switch (code) {
        case ExceptionCode::kIllegalFunction: return "illegal function";
        case ExceptionCode::kIllegalDataAddress: return "illegal data address";
        case ExceptionCode::kIllegalDataValue: return "illegal data value";
        case ExceptionCode::kServerFailure: return "server failure";
        case ExceptionCode::kAcknowledge: return "acknowledge";
        case ExceptionCode::kServerBusy: return "server busy";
        case ExceptionCode::kMemoryParityError: return "memory parity error";
        case ExceptionCode::kGatewayUnavailable: return "gateway unavailable";
        case ExceptionCode::kGatewayTargetFailed: return "gateway target failed";
        default: return "no exception";
    }
}

ModbusClient::ModbusClient(TcpConfig cfg) : is_rtu_(false), tcp_(std::move(cfg)) {}
ModbusClient::ModbusClient(RtuConfig cfg) : is_rtu_(true), rtu_cfg_(std::move(cfg)) {}

ModbusClient::~ModbusClient() { close(); }

bool ModbusClient::connect(std::string *error) {
#ifdef AIMS_HAVE_MODBUS
    close();
    modbus_t *ctx = nullptr;
    if (is_rtu_) {
        ctx = modbus_new_rtu(rtu_cfg_.device.c_str(), rtu_cfg_.baud, rtu_cfg_.parity,
                             rtu_cfg_.data_bits, rtu_cfg_.stop_bits);
        if (!ctx) {
            if (error) *error = "cannot create RTU context";
            return false;
        }
        modbus_set_slave(ctx, rtu_cfg_.unit_id);
    } else {
        ctx = modbus_new_tcp(tcp_.host.c_str(), tcp_.port);
        if (!ctx) {
            if (error) *error = "cannot create TCP context";
            return false;
        }
        modbus_set_slave(ctx, tcp_.unit_id);
    }
    double timeout = std::clamp(is_rtu_ ? rtu_cfg_.timeout_sec : tcp_.timeout_sec, 0.1, 60.0);
    uint32_t sec = static_cast<uint32_t>(timeout);
    uint32_t usec = static_cast<uint32_t>((timeout - sec) * 1e6);
    modbus_set_response_timeout(ctx, sec, usec);
    modbus_set_byte_timeout(ctx, sec, usec);
    if (modbus_connect(ctx) != 0) {
        if (error) *error = modbus_strerror(errno);
        modbus_free(ctx);
        return false;
    }
    ctx_ = ctx;
    connected_ = true;
    return true;
#else
    if (is_rtu_) {
        if (error)
            *error = "RTU requires libmodbus, which is not installed in this build";
        return false;
    }
    connected_ = true;
    return true;
#endif
}

void ModbusClient::close() {
#ifdef AIMS_HAVE_MODBUS
    if (ctx_) {
        modbus_close(static_cast<modbus_t *>(ctx_));
        modbus_free(static_cast<modbus_t *>(ctx_));
        ctx_ = nullptr;
    }
#endif
    connected_ = false;
}

bool ModbusClient::connected() const { return connected_; }

ReadResult ModbusClient::read_registers(int function, int address, int count) {
    ReadResult out;
    int64_t start = now_ms();
    if (count <= 0 || count > 125) {
        out.error = "register count out of range (1..125)";
        return out;
    }
    if (address < 0 || address > 0xFFFF || address + count > 0x10000) {
        out.error = "register address out of range";
        return out;
    }
#ifdef AIMS_HAVE_MODBUS
    if (!connected_ && !connect(&out.error)) return out;
    int retries = is_rtu_ ? rtu_cfg_.max_retries : tcp_.max_retries;
    for (int attempt = 0; attempt <= retries; ++attempt) {
        uint16_t buf[125];
        errno = 0;
        int rc = function == 0x03
                     ? modbus_read_registers(static_cast<modbus_t *>(ctx_), address, count, buf)
                     : modbus_read_input_registers(static_cast<modbus_t *>(ctx_), address, count, buf);
        if (rc == count) {
            out.ok = true;
            out.registers.assign(buf, buf + count);
            break;
        }
        if (errno == EMBXILFUN || errno == EMBXILADD || errno == EMBXILVAL ||
            errno == EMBXSFAIL || errno == EMBXACK || errno == EMBXSBUSY ||
            errno == EMBXMEMPAR || errno == EMBXGPATH || errno == EMBXGTAR) {
            out.exception = static_cast<ExceptionCode>(
                errno == EMBXILFUN ? 1 : errno == EMBXILADD ? 2 : errno == EMBXILVAL ? 3
                : errno == EMBXSFAIL ? 4 : errno == EMBXACK ? 5 : errno == EMBXSBUSY ? 6
                : errno == EMBXMEMPAR ? 8 : errno == EMBXGPATH ? 10 : 11);
            out.error = modbus_strerror(errno);
            break;
        }
        out.error = modbus_strerror(errno);
        if (attempt < retries) {
            std::string err;
            if (!connect(&err)) break;
        }
    }
#else
    if (!connected_) {
        out.error = "not connected";
        return out;
    }
    int retries = std::max(0, tcp_.max_retries);
    for (int attempt = 0; attempt <= retries; ++attempt) {
        std::vector<uint16_t> regs;
        std::optional<ExceptionCode> exc;
        std::string err;
        if (tcp_transaction(tcp_, static_cast<uint8_t>(function), address, count,
                            &regs, nullptr, &exc, &err)) {
            if (exc) {
                out.exception = exc;
                out.error = exception_name(*exc);
                out.ok = false;
                break;
            }
            out.ok = true;
            out.registers = std::move(regs);
            break;
        }
        out.error = err;
    }
#endif
    out.latency_ms = static_cast<int>(now_ms() - start);
    return out;
}

ReadResult ModbusClient::read_bits(int function, int address, int count) {
    ReadResult out;
    int64_t start = now_ms();
    if (count <= 0 || count > 2000) {
        out.error = "bit count out of range (1..2000)";
        return out;
    }
    if (address < 0 || address > 0xFFFF || address + count > 0x10000) {
        out.error = "bit address out of range";
        return out;
    }
#ifdef AIMS_HAVE_MODBUS
    if (!connected_ && !connect(&out.error)) return out;
    int retries = is_rtu_ ? rtu_cfg_.max_retries : tcp_.max_retries;
    for (int attempt = 0; attempt <= retries; ++attempt) {
        // libmodbus writes 1 byte per coil/bit into dest; size by count (up to 2000).
        std::vector<uint8_t> buf(static_cast<size_t>(count), 0);
        errno = 0;
        int rc = function == 0x01
                     ? modbus_read_bits(static_cast<modbus_t *>(ctx_), address, count, buf.data())
                     : modbus_read_input_bits(static_cast<modbus_t *>(ctx_), address, count, buf.data());
        if (rc == count) {
            out.ok = true;
            out.bits.assign(buf.begin(), buf.end());
            break;
        }
        out.error = modbus_strerror(errno);
        if (attempt < retries) {
            std::string err;
            if (!connect(&err)) break;
        }
    }
#else
    if (!connected_) {
        out.error = "not connected";
        return out;
    }
    int retries = std::max(0, tcp_.max_retries);
    for (int attempt = 0; attempt <= retries; ++attempt) {
        std::vector<bool> bits;
        std::optional<ExceptionCode> exc;
        std::string err;
        if (tcp_transaction(tcp_, static_cast<uint8_t>(function), address, count,
                            nullptr, &bits, &exc, &err)) {
            if (exc) {
                out.exception = exc;
                out.error = exception_name(*exc);
                break;
            }
            out.ok = true;
            out.bits = std::move(bits);
            break;
        }
        out.error = err;
    }
#endif
    out.latency_ms = static_cast<int>(now_ms() - start);
    return out;
}

ReadResult ModbusClient::read_holding_registers(int address, int count) {
    return read_registers(0x03, address, count);
}
ReadResult ModbusClient::read_input_registers(int address, int count) {
    return read_registers(0x04, address, count);
}
ReadResult ModbusClient::read_coils(int address, int count) {
    return read_bits(0x01, address, count);
}
ReadResult ModbusClient::read_discrete_inputs(int address, int count) {
    return read_bits(0x02, address, count);
}

ReadResult ModbusClient::write_single_register(int address, uint16_t value) {
    ReadResult out;
    if (address < 0 || address > 0xFFFF) {
        out.error = "register address out of range";
        return out;
    }
#ifdef AIMS_HAVE_MODBUS
    if (!connected_ && !connect(&out.error)) return out;
    if (modbus_write_register(static_cast<modbus_t *>(ctx_), address, value) == 1) {
        out.ok = true;
    } else {
        out.error = modbus_strerror(errno);
    }
#else
    (void)value;
    out.error = "write_single_register requires libmodbus in this build";
#endif
    return out;
}

}  // namespace aims::modbus
