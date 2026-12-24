#pragma once

#include <array>
#include <string>

enum class OverlayItem : int {
    Apm = 0,
    CpuUsage,
    GpuUsage,
    RamUsage,
    VramUsage,
    CpuTemp,
    GpuTemp,
    Fps,
    Keys,
    Clicks,
    Count
};

constexpr int kOverlayItemCount = static_cast<int>(OverlayItem::Count);

// Ordered overlay segments with per-item visibility. `order` is a permutation
// of all items; `enabled` is indexed by the item's enum value.
struct OverlayLayout {
    std::array<OverlayItem, kOverlayItemCount> order{};
    std::array<bool, kOverlayItemCount> enabled{};

    bool operator==(const OverlayLayout& other) const
    {
        return order == other.order && enabled == other.enabled;
    }
    bool operator!=(const OverlayLayout& other) const { return !(*this == other); }
};

// Default order: APM, CPU usage, GPU usage, RAM usage, VRAM usage, CPU temp,
// GPU temp, FPS, Keys, Clicks. FPS, Keys and Clicks start disabled; FPS can be
// enabled by legacy migration or the user.
OverlayLayout overlay_layout_default();

bool overlay_item_enabled(const OverlayLayout& layout, OverlayItem item);
void overlay_layout_set_enabled(OverlayLayout& layout, OverlayItem item, bool enabled);
// Swaps the item with its neighbour delta positions away (-1 up, +1 down).
bool overlay_layout_move(OverlayLayout& layout, OverlayItem item, int delta);
// Moves the item to an absolute position (drag and drop / move to).
bool overlay_layout_move_to(OverlayLayout& layout, OverlayItem item, int target_index);
bool overlay_layout_has_enabled(const OverlayLayout& layout);

const wchar_t* overlay_item_name(OverlayItem item);
const char* overlay_item_config_key(OverlayItem item);
bool overlay_item_from_config_key(const std::string& key, OverlayItem& out);

// Text form: "apm+,cpu_usage+,...,clicks-" (order + enabled flag per item).
std::string overlay_layout_to_text(const OverlayLayout& layout);
// Tolerant parser: unknown/duplicate tokens are ignored and any missing items
// are appended disabled in default order. Empty/invalid text yields the default.
OverlayLayout overlay_layout_from_text(const std::string& text);
