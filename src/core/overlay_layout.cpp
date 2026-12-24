#include "overlay_layout.h"

#include <algorithm>
#include <cctype>
#include <vector>

namespace {

struct ItemDef {
    OverlayItem item;
    const char* key;
    const wchar_t* name;
    bool default_enabled;
};

constexpr ItemDef kItems[] = {
    { OverlayItem::Apm, "apm", L"APM", true },
    { OverlayItem::CpuUsage, "cpu_usage", L"CPU usage", true },
    { OverlayItem::GpuUsage, "gpu_usage", L"GPU usage", true },
    { OverlayItem::RamUsage, "ram_usage", L"RAM usage", true },
    { OverlayItem::VramUsage, "vram_usage", L"VRAM usage", true },
    { OverlayItem::CpuTemp, "cpu_temp", L"CPU temp", true },
    { OverlayItem::GpuTemp, "gpu_temp", L"GPU temp", true },
    { OverlayItem::Fps, "fps", L"FPS", false },
    { OverlayItem::Keys, "keys", L"Keys", false },
    { OverlayItem::Clicks, "clicks", L"Clicks", false },
};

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

} // namespace

OverlayLayout overlay_layout_default()
{
    OverlayLayout layout;
    for (int i = 0; i < kOverlayItemCount; ++i) {
        layout.order[static_cast<size_t>(i)] = kItems[i].item;
        layout.enabled[static_cast<size_t>(i)] = kItems[i].default_enabled;
    }
    return layout;
}

bool overlay_item_enabled(const OverlayLayout& layout, OverlayItem item)
{
    const int index = static_cast<int>(item);
    if (index < 0 || index >= kOverlayItemCount)
        return false;
    return layout.enabled[static_cast<size_t>(index)];
}

void overlay_layout_set_enabled(OverlayLayout& layout, OverlayItem item, bool enabled)
{
    const int index = static_cast<int>(item);
    if (index >= 0 && index < kOverlayItemCount)
        layout.enabled[static_cast<size_t>(index)] = enabled;
}

bool overlay_layout_move(OverlayLayout& layout, OverlayItem item, int delta)
{
    int position = -1;
    for (int i = 0; i < kOverlayItemCount; ++i) {
        if (layout.order[static_cast<size_t>(i)] == item) {
            position = i;
            break;
        }
    }
    if (position < 0)
        return false;
    const int target = position + delta;
    if (target < 0 || target >= kOverlayItemCount || target == position)
        return false;
    std::swap(layout.order[static_cast<size_t>(position)],
              layout.order[static_cast<size_t>(target)]);
    return true;
}

bool overlay_layout_move_to(OverlayLayout& layout, OverlayItem item, int target_index)
{
    if (target_index < 0 || target_index >= kOverlayItemCount)
        return false;
    int from = -1;
    for (int i = 0; i < kOverlayItemCount; ++i) {
        if (layout.order[static_cast<size_t>(i)] == item) {
            from = i;
            break;
        }
    }
    if (from < 0 || from == target_index)
        return false;
    const OverlayItem moved = layout.order[static_cast<size_t>(from)];
    if (from < target_index) {
        for (int i = from; i < target_index; ++i)
            layout.order[static_cast<size_t>(i)] = layout.order[static_cast<size_t>(i + 1)];
    } else {
        for (int i = from; i > target_index; --i)
            layout.order[static_cast<size_t>(i)] = layout.order[static_cast<size_t>(i - 1)];
    }
    layout.order[static_cast<size_t>(target_index)] = moved;
    return true;
}

bool overlay_layout_has_enabled(const OverlayLayout& layout)
{
    for (bool value : layout.enabled) {
        if (value)
            return true;
    }
    return false;
}

const wchar_t* overlay_item_name(OverlayItem item)
{
    for (const ItemDef& def : kItems) {
        if (def.item == item)
            return def.name;
    }
    return L"";
}

const char* overlay_item_config_key(OverlayItem item)
{
    for (const ItemDef& def : kItems) {
        if (def.item == item)
            return def.key;
    }
    return "";
}

bool overlay_item_from_config_key(const std::string& key, OverlayItem& out)
{
    const std::string lower = lowercase(key);
    for (const ItemDef& def : kItems) {
        if (lower == def.key) {
            out = def.item;
            return true;
        }
    }
    return false;
}

std::string overlay_layout_to_text(const OverlayLayout& layout)
{
    std::string out;
    for (int i = 0; i < kOverlayItemCount; ++i) {
        const OverlayItem item = layout.order[static_cast<size_t>(i)];
        if (i != 0)
            out += ',';
        out += overlay_item_config_key(item);
        out += overlay_item_enabled(layout, item) ? '+' : '-';
    }
    return out;
}

OverlayLayout overlay_layout_from_text(const std::string& text)
{
    OverlayLayout layout{};
    layout.enabled.fill(false);
    std::array<bool, kOverlayItemCount> seen{};
    seen.fill(false);
    int count = 0;

    size_t start = 0;
    while (start <= text.size()) {
        size_t comma = text.find(',', start);
        if (comma == std::string::npos)
            comma = text.size();
        std::string token = trim(text.substr(start, comma - start));
        if (!token.empty()) {
            bool enabled = true;
            const char last = token.back();
            if (last == '+' || last == '-') {
                enabled = last == '+';
                token.pop_back();
            } else if (last == '1' || last == '0') {
                enabled = last == '1';
                token.pop_back();
            }
            token = trim(token);
            OverlayItem item;
            if (overlay_item_from_config_key(token, item)) {
                const int index = static_cast<int>(item);
                if (!seen[static_cast<size_t>(index)]) {
                    seen[static_cast<size_t>(index)] = true;
                    layout.order[static_cast<size_t>(count)] = item;
                    layout.enabled[static_cast<size_t>(index)] = enabled;
                    ++count;
                }
            }
        }
        if (comma == text.size())
            break;
        start = comma + 1;
    }
    if (count == 0)
        return overlay_layout_default();

    const OverlayLayout defaults = overlay_layout_default();
    for (OverlayItem item : defaults.order) {
        const int index = static_cast<int>(item);
        if (!seen[static_cast<size_t>(index)] && count < kOverlayItemCount) {
            layout.order[static_cast<size_t>(count)] = item;
            layout.enabled[static_cast<size_t>(index)] = false;
            seen[static_cast<size_t>(index)] = true;
            ++count;
        }
    }
    return layout;
}
