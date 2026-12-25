#include "settings.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <limits>

#include "session.h"

namespace {

std::string trim(const std::string& value)
{
    size_t begin = 0;
    size_t end = value.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(value[begin])))
        ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1])))
        --end;
    return value.substr(begin, end - begin);
}

std::string lowercase(std::string value)
{
    for (char& c : value)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}

bool parse_int64(const std::string& text, int64_t& out)
{
    if (text.empty())
        return false;
    int64_t value = 0;
    const char* first = text.data();
    const char* last = first + text.size();
    auto result = std::from_chars(first, last, value);
    if (result.ec != std::errc() || result.ptr != last)
        return false;
    out = value;
    return true;
}

bool parse_int(const std::string& text, int& out)
{
    int64_t value = 0;
    if (!parse_int64(text, value) ||
        value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
        return false;
    out = static_cast<int>(value);
    return true;
}

bool parse_bool(const std::string& text, bool& out)
{
    const std::string lower = lowercase(text);
    if (lower == "1" || lower == "true" || lower == "yes" || lower == "on") {
        out = true;
        return true;
    }
    if (lower == "0" || lower == "false" || lower == "no" || lower == "off") {
        out = false;
        return true;
    }
    return false;
}

std::vector<std::string> split_lines(const std::string& text)
{
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        lines.push_back(line);
        if (end == text.size())
            break;
        start = end + 1;
    }
    return lines;
}

} // namespace

bool overlay_position_is_set(const AppSettings& settings)
{
    return settings.overlay_x != kOverlayPosUnset && settings.overlay_y != kOverlayPosUnset;
}

void settings_clamp(AppSettings& settings)
{
    settings.overlay_opacity = std::clamp(settings.overlay_opacity, kOverlayOpacityMin, kOverlayOpacityMax);
    settings.overlay_scale = std::clamp(settings.overlay_scale, kOverlayScaleMin, kOverlayScaleMax);
    settings.overlay_anchor = std::clamp(settings.overlay_anchor, kOverlayAnchorFree, kOverlayAnchorBottomRight);
    settings.session_idle_seconds = std::clamp(settings.session_idle_seconds,
                                              kSessionIdleSecondsMin, kSessionIdleSecondsMax);
    if ((settings.overlay_x == kOverlayPosUnset) != (settings.overlay_y == kOverlayPosUnset)) {
        settings.overlay_x = kOverlayPosUnset;
        settings.overlay_y = kOverlayPosUnset;
    }
    if (settings.overlay_anchor != kOverlayAnchorFree) {
        settings.overlay_x = kOverlayPosUnset;
        settings.overlay_y = kOverlayPosUnset;
    }
}

AppSettings settings_from_text(const std::string& text)
{
    AppSettings settings;
    bool anchor_seen = false;
    bool overlay_items_seen = false;
    bool legacy_fps = false;
    bool legacy_fps_seen = false;
    bool legacy_hardware = true;
    bool legacy_hardware_seen = false;

    for (const std::string& raw_line : split_lines(text)) {
        const std::string line = trim(raw_line);
        if (line.empty() || line[0] == '#' || line[0] == ';')
            continue;

        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;

        const std::string key = lowercase(trim(line.substr(0, eq)));
        const std::string value = trim(line.substr(eq + 1));

        bool flag = false;
        int number = 0;
        if (key == "count_keyboard") {
            if (parse_bool(value, flag))
                settings.count_keyboard = flag;
        } else if (key == "count_mouse") {
            if (parse_bool(value, flag))
                settings.count_mouse = flag;
        } else if (key == "ignore_injected") {
            if (parse_bool(value, flag))
                settings.ignore_injected = flag;
        } else if (key == "overlay_visible") {
            if (parse_bool(value, flag))
                settings.overlay_visible = flag;
        } else if (key == "overlay_click_through") {
            if (parse_bool(value, flag))
                settings.overlay_click_through = flag;
        } else if (key == "overlay_box") {
            if (parse_bool(value, flag))
                settings.overlay_box = flag;
        } else if (key == "overlay_items") {
            settings.overlay_layout = overlay_layout_from_text(value);
            overlay_items_seen = true;
        } else if (key == "overlay_show_breakdown") {
            /* Legacy: KEYS/CLICKS are now individual overlay items. */
        } else if (key == "overlay_show_fps") {
            if (parse_bool(value, flag)) {
                legacy_fps = flag;
                legacy_fps_seen = true;
            }
        } else if (key == "overlay_show_hardware") {
            if (parse_bool(value, flag)) {
                legacy_hardware = flag;
                legacy_hardware_seen = true;
            }
        } else if (key == "overlay_opacity") {
            if (parse_int(value, number))
                settings.overlay_opacity = number;
        } else if (key == "overlay_anchor") {
            if (parse_int(value, number)) {
                settings.overlay_anchor = number;
                anchor_seen = true;
            }
        } else if (key == "overlay_scale") {
            if (parse_int(value, number))
                settings.overlay_scale = number;
        } else if (key == "overlay_x") {
            if (parse_int(value, number))
                settings.overlay_x = number;
        } else if (key == "overlay_y") {
            if (parse_int(value, number))
                settings.overlay_y = number;
        } else if (key == "session_idle_seconds") {
            if (parse_int(value, number))
                settings.session_idle_seconds = number;
        } else if (key == "tray_quick_panel") {
            if (parse_bool(value, flag))
                settings.tray_quick_panel = flag;
        }
    }

    /* Legacy configs have no overlay_anchor: keep a saved free position, or
       fall back to the default top-right corner for fresh installs. */
    if (!anchor_seen)
        settings.overlay_anchor = overlay_position_is_set(settings) ? kOverlayAnchorFree
                                                                  : kOverlayAnchorTopRight;
    if (!overlay_items_seen) {
        /* Files written before overlay_items used three aggregate flags: keep
           the FPS choice and an explicit hardware-off choice; KEYS/CLICKS are
           now individual items and start disabled in the default layout. */
        settings.overlay_layout = overlay_layout_default();
        if (legacy_fps_seen && legacy_fps)
            overlay_layout_set_enabled(settings.overlay_layout, OverlayItem::Fps, true);
        if (legacy_hardware_seen && !legacy_hardware) {
            for (OverlayItem item : { OverlayItem::CpuUsage, OverlayItem::GpuUsage,
                                      OverlayItem::RamUsage, OverlayItem::VramUsage,
                                      OverlayItem::CpuTemp, OverlayItem::GpuTemp })
                overlay_layout_set_enabled(settings.overlay_layout, item, false);
        }
    }
    settings_clamp(settings);
    return settings;
}

std::string settings_to_text(const AppSettings& settings)
{
    auto flag = [](bool value) { return value ? "1" : "0"; };

    std::string out;
    out += "count_keyboard=";
    out += flag(settings.count_keyboard);
    out += "\ncount_mouse=";
    out += flag(settings.count_mouse);
    out += "\nignore_injected=";
    out += flag(settings.ignore_injected);
    out += "\noverlay_visible=";
    out += flag(settings.overlay_visible);
    out += "\noverlay_click_through=";
    out += flag(settings.overlay_click_through);
    out += "\noverlay_box=";
    out += flag(settings.overlay_box);
    out += "\noverlay_items=";
    out += overlay_layout_to_text(settings.overlay_layout);
    out += "\noverlay_opacity=";
    out += std::to_string(settings.overlay_opacity);
    out += "\noverlay_scale=";
    out += std::to_string(settings.overlay_scale);
    out += "\noverlay_anchor=";
    out += std::to_string(settings.overlay_anchor);
    out += "\nsession_idle_seconds=";
    out += std::to_string(settings.session_idle_seconds);
    out += "\ntray_quick_panel=";
    out += flag(settings.tray_quick_panel);
    if (settings.overlay_anchor == kOverlayAnchorFree && overlay_position_is_set(settings)) {
        out += "\noverlay_x=";
        out += std::to_string(settings.overlay_x);
        out += "\noverlay_y=";
        out += std::to_string(settings.overlay_y);
    }
    out += "\n";
    return out;
}

bool history_line_parse(const std::string& line, SessionRecord& out)
{
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t comma = line.find(',', start);
        if (comma == std::string::npos) {
            parts.push_back(line.substr(start));
            break;
        }
        parts.push_back(line.substr(start, comma - start));
        start = comma + 1;
    }
    if (parts.size() < 6 || parts.size() > 13)
        return false;

    int64_t values[6] = {};
    for (size_t i = 0; i < 6; ++i) {
        if (!parse_int64(parts[i], values[i]))
            return false;
    }
    int64_t sustained10 = 0;
    int64_t sustained60 = 0;
    if (parts.size() >= 8 && !parse_int64(parts[7], sustained10))
        return false;
    if (parts.size() >= 9 && !parse_int64(parts[8], sustained60))
        return false;

    int64_t temps[4] = {};
    for (size_t i = 0; i < 4; ++i) {
        const size_t field = 9 + i;
        if (parts.size() > field && !parse_int64(parts[field], temps[i]))
            return false;
    }

    const int64_t max_int = std::numeric_limits<int>::max();
    const int64_t max_history_value = int64_t{ 1 } << 50;
    if (values[0] < 0 || values[1] < 0 || values[2] < 0 || values[3] < 0 ||
        values[0] > max_history_value || values[1] > max_history_value ||
        values[2] > max_history_value || values[3] > max_history_value ||
        values[4] < 0 || values[4] > max_int || values[5] < 0 || values[5] > max_int ||
        sustained10 < 0 || sustained10 > max_int || sustained60 < 0 || sustained60 > max_int)
        return false;
    for (int64_t temp : temps) {
        if (temp < 0 || temp > 1500)
            return false;
    }

    out.start_unix = values[0];
    out.duration_ms = values[1];
    out.keys = values[2];
    out.clicks = values[3];
    out.peak_apm = static_cast<int>(values[4]);
    out.average_apm = static_cast<int>(values[5]);
    out.app = parts.size() >= 7 ? sanitize_app_name(parts[6]) : std::string();
    out.peak_10s_apm = static_cast<int>(sustained10);
    out.peak_60s_apm = static_cast<int>(sustained60);
    out.avg_cpu_temp_deci_c = static_cast<int>(temps[0]);
    out.max_cpu_temp_deci_c = static_cast<int>(temps[1]);
    out.avg_gpu_temp_deci_c = static_cast<int>(temps[2]);
    out.max_gpu_temp_deci_c = static_cast<int>(temps[3]);
    return true;
}

std::string history_line_format(const SessionRecord& record)
{
    return std::to_string(record.start_unix) + "," +
           std::to_string(record.duration_ms) + "," +
           std::to_string(record.keys) + "," +
           std::to_string(record.clicks) + "," +
           std::to_string(record.peak_apm) + "," +
           std::to_string(record.average_apm) + "," +
           sanitize_app_name(record.app) + "," +
           std::to_string(record.peak_10s_apm) + "," +
           std::to_string(record.peak_60s_apm) + "," +
           std::to_string(record.avg_cpu_temp_deci_c) + "," +
           std::to_string(record.max_cpu_temp_deci_c) + "," +
           std::to_string(record.avg_gpu_temp_deci_c) + "," +
           std::to_string(record.max_gpu_temp_deci_c);
}

std::vector<SessionRecord> history_from_text(const std::string& text)
{
    std::vector<SessionRecord> history;
    for (const std::string& raw_line : split_lines(text)) {
        const std::string line = trim(raw_line);
        if (line.empty() || line[0] == '#')
            continue;
        SessionRecord record;
        if (history_line_parse(line, record))
            history.push_back(record);
    }
    if (history.size() > kMaxHistoryEntries)
        history.erase(history.begin(), history.end() - static_cast<ptrdiff_t>(kMaxHistoryEntries));
    return history;
}

std::string history_to_text(const std::vector<SessionRecord>& history)
{
    std::string out;
    for (const SessionRecord& record : history) {
        out += history_line_format(record);
        out += "\n";
    }
    return out;
}
