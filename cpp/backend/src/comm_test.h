// Communication test — mirrors app/services/comm_test.py.
// Two levels: a generic TCP handshake, and a real Modbus TCP probe
// (Read Holding Registers) for Modbus protocols.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace aims::comm {

struct Outcome {
    bool success = false;
    std::optional<double> latency_ms;  // rounded to 1 decimal, like Python
    std::string message;
    std::optional<std::string> detail;
};

int default_port_for(const std::string &protocol);

// host:port reachability + protocol probe. timeout in seconds (default 3.0).
Outcome run_test(const std::string &host, std::optional<int> port,
                 const std::string &protocol, double timeout = 3.0);

}  // namespace aims::comm
