#pragma once
// Shared /health payload for the Stage 0 skeleton.
// Field names match the Python版 (app/main.py health_check):
//   {"status": "ok", "version": <version>}
// The version VALUE is the C++ skeleton's own version, not the Python
// 1.0.14 — the two builds are different binaries and must not claim
// to be each other. The wire format (field names + status value) is identical.
#include <string>

namespace aims {

inline constexpr const char *kCppVersion = "0.1.0-stage6";

inline std::string healthStatusJson() {
    return std::string("{\"status\":\"ok\",\"version\":\"") + kCppVersion + "\"}";
}

}  // namespace aims
