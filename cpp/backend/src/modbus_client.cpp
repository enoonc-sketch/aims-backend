// Modbus acquisition client — libmodbus (TCP/RTU), with a built-in
// Modbus TCP fallback when libmodbus is not installed (see header).
#include "modbus_client.h"

#include <algorithm>
#include <chrono>
#include <cstring>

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

// Minimal Modbus TCP transaction (used when libmodbus is unavailable).
// Returns false on transport error; fills `exception` on a Modbus exception
// response (function code | 0x80).
bool tcp_transaction(const TcpConfig &cfg, uint8_t function, int address, int count,
                     std::vector<uint16_t> *regs, std::vector<bool> *bits,
                     std::optional<ExceptionCode> *exception, std::string *error) {
    int64_t start = now_ms();
    (void)start;
    SocketFd fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd == kBadSocket) {
        if (error) *error = "cannot create socket";
        return false;
    }
    struct timeval tv;
    tv.tv_sec = static_cast<long>(cfg.timeout_sec);
    tv.tv_usec = static_cast<long>((cfg.timeout_sec - tv.tv_sec) * 1e6);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(cfg.port));
    if (inet_pton(AF_INET, cfg.host.c_str(), &addr.sin_addr) != 1) {
        // Resolve a hostname.
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(cfg.host.c_str(), nullptr, &hints, &res) != 0 || !res) {
            if (error) *error = "cannot resolve host";
            close_socket(fd);
            return false;
        }
        addr.sin_addr = ((sockaddr_in *)res->ai_addr)->sin_addr;
        freeaddrinfo(res);
    }
    if (::connect(fd, (sockaddr *)&addr, sizeof(addr)) != 0) {
        if (error) *error = "connection refused or timed out";
        close_socket(fd);
        return false;
    }
    uint8_t req[12];
    uint16_t tid = 1;
    req[0] = (tid >> 8) & 0xff;
    req[1] = tid & 0xff;
    req[2] = 0;
    req[3] = 0;
    req[4] = 0;
    req[5] = 6;  // length: unit + function + address(2) + count(2)
    req[6] = static_cast<uint8_t>(cfg.unit_id);
    req[7] = function;
    req[8] = (address >> 8) & 0xff;
    req[9] = address & 0xff;
    req[10] = (count >> 8) & 0xff;
    req[11] = count & 0xff;
    size_t sent = 0;
    while (sent < sizeof(req)) {
        int n = ::send(fd, (const char *)req + sent, (int)(sizeof(req) - sent), 0);
        if (n <= 0) {
            if (error) *error = "send failed";
            close_socket(fd);
            return false;
        }
        sent += (size_t)n;
    }
    uint8_t resp[260];
    int n = ::recv(fd, (char *)resp, sizeof(resp), 0);
    close_socket(fd);
    if (n < 8) {
        if (error) *error = "short or empty Modbus response";
        return false;
    }
    if (resp[0] != req[0] || resp[1] != req[1]) {
        if (error) *error = "transaction id mismatch";
        return false;
    }
    uint8_t func = resp[7];
    if (func == (function | 0x80)) {
        if (exception && n >= 9)
            *exception = static_cast<ExceptionCode>(resp[8]);
        return true;  // exception is a well-formed answer, not a transport error
    }
    if (func != function) {
        if (error) *error = "unexpected function code in response";
        return false;
    }
    if (function == 0x01 || function == 0x02) {
        if (n < 9 || resp[8] * 8 < count) {
            if (error) *error = "short coil response";
            return false;
        }
        if (bits) {
            bits->clear();
            for (int i = 0; i < count; ++i)
                bits->push_back((resp[9 + i / 8] >> (i % 8)) & 1);
        }
        return true;
    }
    if (n < 9 || resp[8] != count * 2) {
        if (error) *error = "short register response";
        return false;
    }
    if (regs) {
        regs->clear();
        for (int i = 0; i < count; ++i)
            regs->push_back((uint16_t)((resp[9 + 2 * i] << 8) | resp[10 + 2 * i]));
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
    double timeout = is_rtu_ ? rtu_cfg_.timeout_sec : tcp_.timeout_sec;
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
    // TCP fallback: no persistent connection; each read opens its own socket.
    connected_ = true;
    return true;
#endif
}

void ModbusClient::close() {
#ifdef AIMS_HAVE_MODBUS
    if (ctx_) {
        modbus_close((modbus_t *)ctx_);
        modbus_free((modbus_t *)ctx_);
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
#ifdef AIMS_HAVE_MODBUS
    if (!connected_ && !connect(&out.error)) return out;
    int retries = is_rtu_ ? rtu_cfg_.max_retries : tcp_.max_retries;
    for (int attempt = 0; attempt <= retries; ++attempt) {
        uint16_t buf[125];
        errno = 0;
        int rc = function == 0x03
                     ? modbus_read_registers((modbus_t *)ctx_, address, count, buf)
                     : modbus_read_input_registers((modbus_t *)ctx_, address, count, buf);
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
    TcpConfig cfg = tcp_;
    std::vector<uint16_t> regs;
    std::optional<ExceptionCode> exc;
    std::string err;
    if (!tcp_transaction(cfg, (uint8_t)function, address, count, &regs, nullptr,
                         &exc, &err)) {
        out.error = err;
        return out;
    }
    if (exc) {
        out.exception = exc;
        out.error = exception_name(*exc);
        out.ok = false;
        return out;
    }
    out.ok = true;
    out.registers = regs;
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
#ifdef AIMS_HAVE_MODBUS
    if (!connected_ && !connect(&out.error)) return out;
    int retries = is_rtu_ ? rtu_cfg_.max_retries : tcp_.max_retries;
    for (int attempt = 0; attempt <= retries; ++attempt) {
        uint8_t buf[250];
        errno = 0;
        int rc = function == 0x01
                     ? modbus_read_bits((modbus_t *)ctx_, address, count, buf)
                     : modbus_read_input_bits((modbus_t *)ctx_, address, count, buf);
        if (rc == count) {
            out.ok = true;
            out.bits.assign(buf, buf + count);  // uint8_t -> bool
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
    std::vector<bool> bits;
    std::optional<ExceptionCode> exc;
    std::string err;
    if (!tcp_transaction(tcp_, (uint8_t)function, address, count, nullptr, &bits,
                         &exc, &err)) {
        out.error = err;
        return out;
    }
    if (exc) {
        out.exception = exc;
        out.error = exception_name(*exc);
        return out;
    }
    out.ok = true;
    out.bits = bits;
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
#ifdef AIMS_HAVE_MODBUS
    if (!connected_ && !connect(&out.error)) return out;
    if (modbus_write_register((modbus_t *)ctx_, address, value) == 1) {
        out.ok = true;
    } else {
        out.error = modbus_strerror(errno);
    }
#else
    (void)address;
    (void)value;
    out.error = "write_single_register requires libmodbus in this build";
#endif
    return out;
}

}  // namespace aims::modbus
