// Modbus acquisition client — libmodbus (TCP/RTU).
//
// Python has no direct Modbus acquisition (it only probes Modbus TCP with a
// raw socket in comm_test.py and names the protocol in device_selection.py);
// this module is the stage-2 acquisition path the plan calls for. Behaviour
// mirrors pymodbus/libmodbus conventions: connect timeout, reconnect on
// failure, Modbus exception codes surfaced (not swallowed), unit id
// (slave id) per request.
//
// Build: when libmodbus is found (vcpkg on Windows, libmodbus-dev on
// Linux) the client uses it for both TCP and RTU. Without libmodbus the
// TCP path falls back to a minimal built-in Modbus TCP implementation
// (same MBAP framing as comm_test._modbus_probe); RTU is unavailable
// then and connect() reports it.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aims::modbus {

// Modbus exception codes (Modbus Application Protocol Specification).
enum class ExceptionCode : int {
    kNone = 0,
    kIllegalFunction = 1,
    kIllegalDataAddress = 2,
    kIllegalDataValue = 3,
    kServerFailure = 4,
    kAcknowledge = 5,
    kServerBusy = 6,
    kMemoryParityError = 8,
    kGatewayUnavailable = 10,
    kGatewayTargetFailed = 11,
};

struct ReadResult {
    bool ok = false;
    std::vector<uint16_t> registers;  // holding/input register values
    std::vector<bool> bits;           // coils / discrete inputs
    std::optional<ExceptionCode> exception;  // set when the device answered with an exception
    std::string error;                // transport error text (timeout, refused, ...)
    int latency_ms = 0;
};

struct TcpConfig {
    std::string host;
    int port = 502;  // Modbus TCP default (comm_test._DEFAULT_PORTS)
    int unit_id = 1;
    double timeout_sec = 3.0;
    int max_retries = 1;  // reconnect attempts after a transport failure
};

struct RtuConfig {
    std::string device;  // e.g. "/dev/ttyS0" (Linux) / "COM3" (Windows)
    int baud = 9600;
    char parity = 'N';  // N / E / O
    int data_bits = 8;
    int stop_bits = 1;
    int unit_id = 1;
    double timeout_sec = 3.0;
    int max_retries = 1;
};

class ModbusClient {
public:
    explicit ModbusClient(TcpConfig cfg);
    explicit ModbusClient(RtuConfig cfg);
    ~ModbusClient();

    bool is_rtu() const { return is_rtu_; }
    // (Re)connect. Returns false + error text when the transport cannot be
    // opened (RTU without libmodbus is such a case).
    bool connect(std::string *error = nullptr);
    void close();
    bool connected() const;

    ReadResult read_holding_registers(int address, int count);
    ReadResult read_input_registers(int address, int count);
    ReadResult read_coils(int address, int count);
    ReadResult read_discrete_inputs(int address, int count);
    // Write one holding register (function 0x06). ok=false on exception.
    ReadResult write_single_register(int address, uint16_t value);

    static const char *exception_name(ExceptionCode code);

private:
    bool is_rtu_ = false;
    TcpConfig tcp_;
    RtuConfig rtu_cfg_;
    void *ctx_ = nullptr;  // modbus_t* when libmodbus is used
    bool connected_ = false;
    ReadResult read_registers(int function, int address, int count);
    ReadResult read_bits(int function, int address, int count);
};

}  // namespace aims::modbus
