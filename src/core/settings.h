#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "overlay_layout.h"

constexpr int kOverlayPosUnset = (-2147483647 - 1);
constexpr int kOverlayAnchorFree = 0;
constexpr int kOverlayAnchorTopLeft = 1;
constexpr int kOverlayAnchorTopRight = 2;
constexpr int kOverlayAnchorBottomLeft = 3;
constexpr int kOverlayAnchorBottomRight = 4;
constexpr int kOverlayOpacityMin = 35;
constexpr int kOverlayOpacityMax = 100;
constexpr int kOverlayScaleMin = 75;
constexpr int kOverlayScaleMax = 150;
constexpr int kSessionIdleSecondsDefault = 90;
constexpr int kSessionIdleSecondsMin = 15;
constexpr int kSessionIdleSecondsMax = 600;
constexpr size_t kMaxHistoryEntries = 100;

struct AppSettings {
    bool count_keyboard = true;
    bool count_mouse = true;
    bool ignore_injected = true;
    bool overlay_visible = true;
    bool overlay_click_through = false;
    bool overlay_box = false;
    OverlayLayout overlay_layout = overlay_layout_default();
    int overlay_opacity = 85;
    int overlay_scale = 100;
    int overlay_anchor = kOverlayAnchorTopRight;
    int overlay_x = kOverlayPosUnset;
    int overlay_y = kOverlayPosUnset;
    int session_idle_seconds = kSessionIdleSecondsDefault;
    bool tray_quick_panel = true;
};

struct SessionRecord {
    int64_t start_unix = 0;
    int64_t duration_ms = 0;
    int64_t keys = 0;
    int64_t clicks = 0;
    int peak_apm = 0;
    int average_apm = 0;
    std::string app;
    int peak_10s_apm = 0;
    int peak_60s_apm = 0;
    int avg_cpu_temp_deci_c = 0;
    int max_cpu_temp_deci_c = 0;
    int avg_gpu_temp_deci_c = 0;
    int max_gpu_temp_deci_c = 0;
};

bool overlay_position_is_set(const AppSettings& settings);
void settings_clamp(AppSettings& settings);

// Pure text (de)serialization; no Windows calls, covered by unit tests.
AppSettings settings_from_text(const std::string& text);
std::string settings_to_text(const AppSettings& settings);

bool history_line_parse(const std::string& line, SessionRecord& out);
std::string history_line_format(const SessionRecord& record);
std::vector<SessionRecord> history_from_text(const std::string& text);
std::string history_to_text(const std::vector<SessionRecord>& history);
