#pragma once

#include <cstdint>

// Shared cadence for ETW flushing and APM/FPS overlay refreshes (4 Hz).
constexpr unsigned long kRefreshIntervalMs = 250;

struct FpsReading {
    bool available = false;
    int fps = 0;
};

// Frame rate of the foreground process from Windows ETW present events
// (Microsoft-Windows-DXGI, D3D9 and DxgKrnl), the same source PresentMon uses.
// No injection or hooks. Starting a real-time trace requires administrator
// rights or membership in the Performance Log Users group; returns false and
// sets fps_monitor_last_error() to ERROR_ACCESS_DENIED otherwise (or to
// ERROR_NO_SYSTEM_RESOURCES when Windows has no free ETW session slots).
bool fps_monitor_start();
void fps_monitor_stop();
bool fps_monitor_active();
unsigned long fps_monitor_last_error();

// Process whose presents are counted; 0 stops counting.
void fps_monitor_set_target(std::uint32_t pid);
FpsReading fps_monitor_read();
