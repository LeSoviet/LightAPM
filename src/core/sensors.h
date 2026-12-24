#pragma once

#include <cstdint>
#include <string>

// CPU load percentage from deltas of idle time and total system time (kernel +
// user, where kernel already includes idle). Returns -1 when total_delta is 0.
int cpu_usage_from_deltas(std::uint64_t idle_delta, std::uint64_t total_delta);

// A plausible hardware temperature in tenths of degrees Celsius.
bool temperature_plausible(int deci_celsius);

// Scores a sensor reading label with its parent/sensor context as a CPU
// temperature source. Works for HWiNFO, LibreHardwareMonitor and
// OpenHardwareMonitor naming (Tctl/Tdie, CPU Package, Core, CCD, ...).
// Higher is better; 0 means it is not a CPU temperature candidate.
int cpu_temp_sensor_score(const std::string& label, const std::string& context);
