// system_info — see system_info.h.
#include "system_info.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

#include "ts_profiler.h"

namespace aims::sysinfo {
namespace {

bool which(const std::string &name) {
    const char *path = std::getenv("PATH");
    if (!path) return false;
    std::stringstream ss(path);
    std::string dir;
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    while (std::getline(ss, dir, sep)) {
        std::string cand = dir + "/" + name;
#ifdef _WIN32
        cand += ".exe";
#endif
        std::ifstream f(cand, std::ios::binary);
        if (f) return true;
    }
    return false;
}

std::string run_capture(const std::string &cmd) {
    std::string out;
#ifdef _WIN32
    // MSVC has no popen/pclose (C3861); the underscore-prefixed CRT
    // versions are the equivalents (same pattern as engine_installer.cpp).
    FILE *pipe = _popen(cmd.c_str(), "r");
#else
    FILE *pipe = popen(cmd.c_str(), "r");
#endif
    if (!pipe) return out;
    char buf[1024];
    while (std::fgets(buf, sizeof(buf), pipe)) out += buf;
#ifdef _WIN32
    _pclose(pipe);
#else
    pclose(pipe);
#endif
    return out;
}

bool read_linux_meminfo(double &total_gb, double &available_gb) {
    std::ifstream f("/proc/meminfo");
    if (!f) return false;
    long total_kb = -1, avail_kb = -1, free_kb = 0, cached_kb = 0, buffers_kb = 0;
    std::string line;
    while (std::getline(f, line)) {
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = line.substr(0, colon);
        std::string rest = line.substr(colon + 1);
        long val = 0;
        try {
            val = std::stol(rest);
        } catch (...) {
            continue;
        }
        if (key == "MemTotal") total_kb = val;
        else if (key == "MemAvailable") avail_kb = val;
        else if (key == "MemFree") free_kb = val;
        else if (key == "Cached") cached_kb = val;
        else if (key == "Buffers") buffers_kb = val;
    }
    if (total_kb < 0) return false;
    if (avail_kb < 0) avail_kb = free_kb + cached_kb + buffers_kb;
    total_gb = total_kb / 1e6;
    available_gb = avail_kb / 1e6;
    return true;
}

#ifdef _WIN32
bool read_windows_meminfo(double &total_gb, double &available_gb) {
    MEMORYSTATUSEX stat{};
    stat.dwLength = sizeof(stat);
    if (!GlobalMemoryStatusEx(&stat)) return false;
    total_gb = static_cast<double>(stat.ullTotalPhys) / 1e9;
    available_gb = static_cast<double>(stat.ullAvailPhys) / 1e9;
    return true;
}
#endif

#ifdef __APPLE__
bool read_macos_meminfo(double &total_gb, double &available_gb) {
    std::string total_out = run_capture("sysctl -n hw.memsize 2>/dev/null");
    try {
        long long total_bytes = std::stoll(total_out);
        std::string vm = run_capture("vm_stat 2>/dev/null");
        long page_size = 4096;
        long free_pages = 0;
        std::stringstream ss(vm);
        std::string line;
        while (std::getline(ss, line)) {
            if (line.find("page size of") != std::string::npos) {
                try {
                    page_size = std::stol(line.substr(line.find("page size of") + 12));
                } catch (...) {
                }
            }
            for (const char *label : {"Pages free", "Pages inactive"}) {
                if (line.rfind(label, 0) == 0) {
                    auto colon = line.find(':');
                    if (colon != std::string::npos) {
                        try {
                            free_pages += std::stol(line.substr(colon + 1));
                        } catch (...) {
                        }
                    }
                }
            }
        }
        total_gb = total_bytes / 1e9;
        available_gb = free_pages * page_size / 1e9;
        if (available_gb <= 0) available_gb = total_gb * 0.4;
        return true;
    } catch (...) {
        return false;
    }
}
#endif

}  // namespace

nlohmann::json get_system_info() {
    std::string platform;
    double total_gb = 0, available_gb = 0;
    bool detected = false;
#if defined(_WIN32)
    platform = "Windows";
    detected = read_windows_meminfo(total_gb, available_gb);
#elif defined(__APPLE__)
    platform = "Darwin";
    detected = read_macos_meminfo(total_gb, available_gb);
#else
    platform = "Linux";
    detected = read_linux_meminfo(total_gb, available_gb);
#endif
    if (!detected) {
        total_gb = kFallbackTotalRamGb;
        available_gb = kFallbackAvailableRamGb;
    }
    bool gpu_detected = false;
    std::string gpu_source;
    if (which("nvidia-smi")) {
        gpu_detected = true;
        gpu_source = "nvidia-smi";
    }
#if defined(__APPLE__) && defined(__aarch64__)
    gpu_detected = true;
    gpu_source = "apple-silicon";
#endif
    unsigned cores = std::thread::hardware_concurrency();
    nlohmann::json out;
    out["platform"] = platform.empty() ? "unknown" : platform;
    out["total_ram_gb"] = tsprof::py_round(total_gb, 1);
    out["available_ram_gb"] = tsprof::py_round(available_gb, 1);
    out["cpu_cores"] = static_cast<int>(cores ? cores : 4);
    out["gpu_detected"] = gpu_detected;
    out["gpu_source"] = gpu_source.empty() ? nlohmann::json(nullptr) : nlohmann::json(gpu_source);
    out["ram_detected"] = detected;
    return out;
}

}  // namespace aims::sysinfo
