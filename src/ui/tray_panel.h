#pragma once

#include <cstdint>
#include <functional>
#include <string>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "text.h"
#include "theme.h"

// Compact tray quick panel: session APM, CPU/GPU temperatures, sensor state,
// overlay toggle, session reset (inline confirmation) and Open / Refresh /
// Run as administrator rows. Advanced settings stay in the main window. Drawn
// with the app Theme and closed on outside click, deactivation, capture loss,
// Escape or WM_CLOSE.

struct TrayPanelState {
    int apm = 0;
    bool session_active = false;
    int chip_kind = 0; // 0 neutral, 1 active accent, 2 warning
    std::wstring chip_label;
    std::wstring session_time;
    int64_t keys = 0;
    int64_t clicks = 0;
    bool cpu_temp_available = false;
    int cpu_temp_deci_c = 0;
    bool gpu_temp_available = false;
    int gpu_temp_deci_c = 0;
    bool overlay_visible = false;
    bool elevated = false;
    bool can_reset = false;
    std::wstring sensor_text;
    int sensor_kind = 0; // 0 neutral, 1 good/accent, 2 warning
    bool sensor_installable = false;
};

struct TrayPanelCallbacks {
    std::function<TrayPanelState()> snapshot;
    std::function<void()> toggle_overlay;
    std::function<void()> reset_session;
    std::function<void()> install_sensor;
    std::function<void()> refresh;
    std::function<void()> run_as_admin;
};

enum class TrayPanelRow {
    None = 0,
    Open = 1,
};

// Shows the quick panel anchored bottom-right of the cursor monitor's work
// area and runs a local message loop until dismissed. Returns the chosen row.
TrayPanelRow show_tray_panel(const Theme& theme, HICON icon, int dpi,
                             const TrayPanelCallbacks& callbacks);
