#pragma once

#include <cstdint>
#include <tuple>

// Live hardware readings polled on a background thread every 250 ms.
// Missing sensors (for example CPU temperature on desktops without ACPI
// thermal zones and without HWiNFO) keep their available flag false.
struct HardwareReading {
    bool cpu_temp_available = false;
    int cpu_temp_deci_c = 0;
    bool gpu_temp_available = false;
    int gpu_temp_deci_c = 0;
    bool cpu_usage_available = false;
    int cpu_usage_percent = 0;
    bool gpu_usage_available = false;
    int gpu_usage_percent = 0;
    bool ram_usage_available = false;
    int ram_usage_percent = 0;
    bool vram_usage_available = false;
    int vram_usage_percent = 0;
    // GetTickCount64() when the worker published this snapshot (0 = never
    // sampled). Excluded from operator== so an unchanged reading does not
    // repaint consumers on every poll.
    std::uint64_t sampled_tick_ms = 0;

    bool operator==(const HardwareReading& other) const
    {
        return std::tie(cpu_temp_available, cpu_temp_deci_c, gpu_temp_available,
                        gpu_temp_deci_c, cpu_usage_available, cpu_usage_percent,
                        gpu_usage_available, gpu_usage_percent, ram_usage_available,
                        ram_usage_percent, vram_usage_available, vram_usage_percent) ==
               std::tie(other.cpu_temp_available, other.cpu_temp_deci_c,
                        other.gpu_temp_available, other.gpu_temp_deci_c,
                        other.cpu_usage_available, other.cpu_usage_percent,
                        other.gpu_usage_available, other.gpu_usage_percent,
                        other.ram_usage_available, other.ram_usage_percent,
                        other.vram_usage_available, other.vram_usage_percent);
    }
    bool operator!=(const HardwareReading& other) const { return !(*this == other); }
};

// Starts the polling thread. Returns false when the thread cannot be created.
bool hardware_monitor_start();
void hardware_monitor_stop();
bool hardware_monitor_active();
void hardware_monitor_set_active(bool active);
HardwareReading hardware_monitor_read();
