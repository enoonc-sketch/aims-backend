// Best-effort hardware detection — mirrors app/services/system_info.py.
// No new dependency: /proc/meminfo on Linux, GlobalMemoryStatusEx on
// Windows, sysctl/vm_stat on macOS. Every path degrades to a conservative
// guess rather than throwing — this only ever feeds a recommendation.
#pragma once

#include <nlohmann/json.hpp>

namespace aims::sysinfo {

inline constexpr double kFallbackTotalRamGb = 8.0;
inline constexpr double kFallbackAvailableRamGb = 4.0;

// {platform, total_ram_gb, available_ram_gb, cpu_cores, gpu_detected,
//  gpu_source|null, ram_detected}
nlohmann::json get_system_info();

}  // namespace aims::sysinfo
