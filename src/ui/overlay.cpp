#include "overlay.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "app.h"
#include "format.h"
#include "text.h"

#include <objidl.h>
#include <gdiplus.h>

using namespace Gdiplus;

namespace {

const wchar_t* pick_overlay_face()
{
    static const wchar_t* face = []() -> const wchar_t* {
        Gdiplus::FontFamily bahnschrift(L"Bahnschrift");
        if (bahnschrift.GetLastStatus() == Gdiplus::Ok && bahnschrift.IsAvailable())
            return L"Bahnschrift";
        Gdiplus::FontFamily family(L"Segoe UI Variable Display");
        if (family.GetLastStatus() == Gdiplus::Ok && family.IsAvailable())
            return L"Segoe UI Variable Display";
        return L"Segoe UI";
    }();
    return face;
}

UiFont make_overlay_font(float pixel_size, int weight, const wchar_t* face)
{
    UiFont font;
    font.face = face ? face : L"Segoe UI";
    font.pixel_size = pixel_size;
    font.weight = weight;
    return font;
}

int scaled_alpha(int base, float opacity)
{
    const int value = static_cast<int>(static_cast<float>(base) * opacity + 0.5f);
    return std::clamp(value, 0, 255);
}

struct OverlaySegment {
    std::wstring label;
    std::wstring value;
    float label_width = 0.0f;
    float value_slot_width = 0.0f;
    float left = 0.0f;
    float top = 0.0f;
    float value_left = 0.0f;
    int value_alpha = 255;
};

void fill_rounded_rect(uint32_t* bits, int width, int height, float l, float t, float r,
                       float b, float radius, int cr, int cg, int cb, int alpha)
{
    if (!bits || alpha <= 0 || r <= l || b <= t)
        return;
    radius = std::clamp(radius, 0.0f, std::min(r - l, b - t) * 0.5f);
    const float cx = (l + r) * 0.5f;
    const float cy = (t + b) * 0.5f;
    const float hx = (r - l) * 0.5f - radius;
    const float hy = (b - t) * 0.5f - radius;
    const int x0 = std::clamp(static_cast<int>(std::floor(l)) - 1, 0, width);
    const int x1 = std::clamp(static_cast<int>(std::ceil(r)) + 1, 0, width);
    const int y0 = std::clamp(static_cast<int>(std::floor(t)) - 1, 0, height);
    const int y1 = std::clamp(static_cast<int>(std::ceil(b)) + 1, 0, height);
    for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
            const float qx = std::fabs(static_cast<float>(px) + 0.5f - cx) - hx;
            const float qy = std::fabs(static_cast<float>(py) + 0.5f - cy) - hy;
            const float ox = std::max(qx, 0.0f);
            const float oy = std::max(qy, 0.0f);
            const float dist = std::sqrt(ox * ox + oy * oy) +
                               std::min(std::max(qx, qy), 0.0f) - radius;
            if (dist >= 0.5f)
                continue;
            const float coverage = dist <= -0.5f ? 1.0f : (0.5f - dist);
            const int sa = static_cast<int>(static_cast<float>(alpha) * coverage + 0.5f);
            if (sa <= 0)
                continue;
            uint32_t& pixel = bits[py * width + px];
            const int inv = 255 - sa;
            const int da = static_cast<int>((pixel >> 24) & 0xFF);
            const int dr = static_cast<int>((pixel >> 16) & 0xFF);
            const int dg = static_cast<int>((pixel >> 8) & 0xFF);
            const int db = static_cast<int>(pixel & 0xFF);
            const int oa = (255 * sa + da * inv + 127) / 255;
            const int orr = (cr * sa + dr * inv + 127) / 255;
            const int og = (cg * sa + dg * inv + 127) / 255;
            const int ob = (cb * sa + db * inv + 127) / 255;
            pixel = (static_cast<uint32_t>(oa) << 24) |
                    (static_cast<uint32_t>(orr) << 16) |
                    (static_cast<uint32_t>(og) << 8) |
                    static_cast<uint32_t>(ob);
        }
    }
}

} // namespace

void Overlay::create(App* app, HINSTANCE instance)
{
    app_ = app;
    if (hwnd_ && IsWindow(hwnd_))
        return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_SIZENS);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    const AppSettings& settings = app_->settings();
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int y = static_cast<int>(work.top) + 12;
    if (overlay_position_is_set(settings))
        y = settings.overlay_y;

    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE,
                            kClassName, L"LightAPM Overlay", WS_POPUP,
                            static_cast<int>(work.left), y, 1, 1, nullptr, nullptr, instance,
                            this);
    if (!hwnd_)
        return;

    dpi_ = static_cast<int>(GetDpiForWindow(hwnd_));
    if (dpi_ <= 0)
        dpi_ = 96;
    reset_cache();
}

void Overlay::destroy()
{
    if (hwnd_ && IsWindow(hwnd_))
        DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    dragging_ = false;
    release_surface_cache();
    reset_cache();
}

void Overlay::reset_cache()
{
    rendered_ = false;
    last_apm_ = -1;
    last_keys_ = -1;
    last_clicks_ = -1;
    last_paused_ = false;
    last_opacity_ = -1;
    last_scale_ = -1;
    last_box_ = false;
    last_layout_ = OverlayLayout{};
    last_fps_ = -1;
    last_hw_ = HardwareReading{};
    last_dpi_ = -1;
    last_work_ = RECT{};
}

bool Overlay::ensure_surface_cache(int width, int height)
{
    if (memory_dc_ && dib_ && bits_ && mask_dc_ && mask_dib_ && mask_bits_ && text_target_ &&
        surface_width_ == width && surface_height_ == height)
        return true;

    release_surface_cache();
    HDC screen = GetDC(nullptr);
    if (!screen)
        return false;

    BITMAPINFO bitmap_info{};
    bitmap_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap_info.bmiHeader.biWidth = width;
    bitmap_info.bmiHeader.biHeight = -height;
    bitmap_info.bmiHeader.biPlanes = 1;
    bitmap_info.bmiHeader.biBitCount = 32;
    bitmap_info.bmiHeader.biCompression = BI_RGB;

    memory_dc_ = CreateCompatibleDC(screen);
    if (memory_dc_)
        dib_ = CreateDIBSection(screen, &bitmap_info, DIB_RGB_COLORS, &bits_, nullptr, 0);
    if (memory_dc_ && dib_ && bits_)
        old_bitmap_ = SelectObject(memory_dc_, dib_);

    mask_dc_ = CreateCompatibleDC(screen);
    if (mask_dc_)
        mask_dib_ = CreateDIBSection(screen, &bitmap_info, DIB_RGB_COLORS, &mask_bits_, nullptr, 0);
    if (mask_dc_ && mask_dib_ && mask_bits_) {
        old_mask_bitmap_ = SelectObject(mask_dc_, mask_dib_);
        text_target_ = text_create_render_target(mask_dc_, width, height);
    }

    ReleaseDC(nullptr, screen);
    if (!memory_dc_ || !dib_ || !bits_ || !mask_dc_ || !mask_dib_ || !mask_bits_ ||
        !text_target_) {
        release_surface_cache();
        return false;
    }
    surface_width_ = width;
    surface_height_ = height;
    return true;
}

void Overlay::release_surface_cache()
{
    if (text_target_) {
        text_release_render_target(text_target_);
        text_target_ = nullptr;
    }
    if (mask_dc_) {
        if (old_mask_bitmap_)
            SelectObject(mask_dc_, old_mask_bitmap_);
        if (mask_dib_)
            DeleteObject(mask_dib_);
        DeleteDC(mask_dc_);
    }
    mask_dc_ = nullptr;
    mask_dib_ = nullptr;
    old_mask_bitmap_ = nullptr;
    mask_bits_ = nullptr;
    if (memory_dc_) {
        if (old_bitmap_)
            SelectObject(memory_dc_, old_bitmap_);
        if (dib_)
            DeleteObject(dib_);
        DeleteDC(memory_dc_);
    }
    memory_dc_ = nullptr;
    dib_ = nullptr;
    old_bitmap_ = nullptr;
    bits_ = nullptr;
    surface_width_ = 0;
    surface_height_ = 0;
}

void Overlay::apply_state()
{
    if (!hwnd_ || !app_)
        return;

    const AppSettings& settings = app_->settings();
    LONG_PTR ex_style = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE;
    if (settings.overlay_click_through)
        ex_style |= WS_EX_TRANSPARENT;
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex_style);

    if (settings.overlay_visible && overlay_layout_has_enabled(settings.overlay_layout)) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        reset_cache();
        render();
    } else {
        ShowWindow(hwnd_, SW_HIDE);
        reset_cache();
    }
}

void Overlay::refresh()
{
    if (!hwnd_ || !app_)
        return;
    if (!app_->overlay_visible())
        return;

    const AppSettings& settings = app_->settings();
    if (!overlay_layout_has_enabled(settings.overlay_layout)) {
        if (IsWindowVisible(hwnd_)) {
            ShowWindow(hwnd_, SW_HIDE);
            reset_cache();
        }
        return;
    }
    if (!IsWindowVisible(hwnd_)) {
        apply_state();
        return;
    }

    const ApmStats& stats = app_->stats();
    const bool paused = app_->paused();
    const bool fps_shown = overlay_item_enabled(settings.overlay_layout, OverlayItem::Fps);
    const int fps_value = fps_shown && app_->fps_available() ? app_->fps() : -1;
    const HardwareReading hw = app_->hardware();

    // The bar spans the monitor work area: a resolution/monitor change must
    // invalidate even when no displayed value changed (WM_DISPLAYCHANGE also
    // forces this via rendered_ = false).
    RECT cur_work{};
    {
        RECT window_rect{};
        GetWindowRect(hwnd_, &window_rect);
        HMONITOR monitor = MonitorFromRect(&window_rect, MONITOR_DEFAULTTONEAREST);
        MONITORINFO monitor_info{};
        monitor_info.cbSize = sizeof(monitor_info);
        if (monitor && GetMonitorInfoW(monitor, &monitor_info))
            cur_work = monitor_info.rcWork;
        else
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &cur_work, 0);
    }
    const bool work_same = cur_work.left == last_work_.left && cur_work.top == last_work_.top &&
                           cur_work.right == last_work_.right &&
                           cur_work.bottom == last_work_.bottom;

    if (rendered_ &&
        last_apm_ == stats.current_apm &&
        last_keys_ == stats.keys_in_window &&
        last_clicks_ == stats.clicks_in_window &&
        last_paused_ == paused &&
        last_opacity_ == settings.overlay_opacity &&
        last_scale_ == settings.overlay_scale &&
        last_box_ == settings.overlay_box &&
        last_layout_ == settings.overlay_layout &&
        (!fps_shown || last_fps_ == fps_value) &&
        last_hw_ == hw &&
        last_dpi_ == dpi_ &&
        work_same)
        return;
    render();
}

void Overlay::force_render()
{
    if (!hwnd_ || !app_ || !app_->overlay_visible())
        return;
    rendered_ = false;
    render();
}

void Overlay::on_dpi_changed(int dpi)
{
    dpi_ = dpi > 0 ? dpi : 96;
    rendered_ = false;
    refresh();
}

void Overlay::render()
{
    if (!hwnd_ || !app_)
        return;

    const AppSettings& settings = app_->settings();
    const OverlayLayout& layout = settings.overlay_layout;
    const ApmStats& stats = app_->stats();
    const HardwareReading hw = app_->hardware();
    const bool paused = app_->paused();
    const bool show_fps = overlay_item_enabled(layout, OverlayItem::Fps);
    const int fps_value = show_fps && app_->fps_available() ? app_->fps() : -1;

    const float scale = (static_cast<float>(dpi_) / 96.0f) *
                        (static_cast<float>(settings.overlay_scale) / 100.0f);
    const float opacity = static_cast<float>(settings.overlay_opacity) / 100.0f;

    /* Dota netgraph-inspired look in a single full-width row: uppercase white
       text with a dark outline, label + value groups spread across the width. */
    const wchar_t* face = pick_overlay_face();
    const float label_px = 12.0f * scale;
    const float value_px = 16.0f * scale;
    const UiFont label_font = make_overlay_font(label_px, 600, face);
    const UiFont value_font = make_overlay_font(value_px, 600, face);

    std::vector<OverlaySegment> segments;
    segments.reserve(static_cast<size_t>(kOverlayItemCount));
    auto add_segment = [&](const std::wstring& label, const std::wstring& value,
                           const std::wstring& placeholder, int value_alpha) {
        OverlaySegment segment;
        segment.label = label;
        segment.value = value;
        segment.value_alpha = value_alpha;
        segment.label_width = static_cast<float>(text_measure(label_font, label).cx);
        segment.value_slot_width = static_cast<float>(text_measure(value_font, placeholder).cx);
        segments.push_back(std::move(segment));
    };

    for (OverlayItem item : layout.order) {
        if (!overlay_item_enabled(layout, item))
            continue;
        switch (item) {
        case OverlayItem::Apm:
            add_segment(L"APM", std::to_wstring(stats.current_apm), L"8888",
                        paused ? 170 : 255);
            break;
        case OverlayItem::Fps: {
            const std::wstring text = fps_value >= 0 ? std::to_wstring(fps_value) : L"--";
            add_segment(L"FPS", text, L"888", fps_value >= 0 ? 255 : 160);
            break;
        }
        case OverlayItem::CpuUsage:
            add_segment(L"CPU",
                        hw.cpu_usage_available ? format_percent(hw.cpu_usage_percent) : L"--",
                        L"100%", paused ? 160 : (hw.cpu_usage_available ? 255 : 160));
            break;
        case OverlayItem::GpuUsage:
            add_segment(L"GPU",
                        hw.gpu_usage_available ? format_percent(hw.gpu_usage_percent) : L"--",
                        L"100%", paused ? 160 : (hw.gpu_usage_available ? 255 : 160));
            break;
        case OverlayItem::RamUsage:
            add_segment(L"RAM",
                        hw.ram_usage_available ? format_percent(hw.ram_usage_percent) : L"--",
                        L"100%", paused ? 160 : (hw.ram_usage_available ? 255 : 160));
            break;
        case OverlayItem::VramUsage:
            add_segment(L"VRAM",
                        hw.vram_usage_available ? format_percent(hw.vram_usage_percent) : L"--",
                        L"100%", paused ? 160 : (hw.vram_usage_available ? 255 : 160));
            break;
        case OverlayItem::CpuTemp:
            add_segment(L"CPU TEMP",
                        hw.cpu_temp_available ? format_temperature(hw.cpu_temp_deci_c) : L"--",
                        L"100\u00B0C", paused ? 160 : (hw.cpu_temp_available ? 255 : 160));
            break;
        case OverlayItem::GpuTemp:
            add_segment(L"GPU TEMP",
                        hw.gpu_temp_available ? format_temperature(hw.gpu_temp_deci_c) : L"--",
                        L"100\u00B0C", paused ? 160 : (hw.gpu_temp_available ? 255 : 160));
            break;
        case OverlayItem::Keys:
            add_segment(L"KEYS", std::to_wstring(stats.keys_in_window), L"8888",
                        paused ? 160 : 235);
            break;
        case OverlayItem::Clicks:
            add_segment(L"CLICKS", std::to_wstring(stats.clicks_in_window), L"8888",
                        paused ? 160 : 235);
            break;
        default:
            break;
        }
    }
    if (segments.empty())
        return;

    const SIZE row_label_size = text_measure(label_font, L"CPU TEMP");
    const SIZE row_value_size = text_measure(value_font, L"100\u00B0C");
    const float pad_x = 14.0f * scale;
    const float pad_y = 4.0f * scale;
    const float label_gap = 8.0f * scale;
    const float min_segment_gap = 8.0f * scale;

    const float row_height = std::max(static_cast<float>(row_label_size.cy),
                                      static_cast<float>(row_value_size.cy));

    RECT window_rect{};
    GetWindowRect(hwnd_, &window_rect);
    HMONITOR monitor = MonitorFromRect(&window_rect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitor_info{};
    monitor_info.cbSize = sizeof(monitor_info);
    RECT work{};
    if (!(monitor && GetMonitorInfoW(monitor, &monitor_info))) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    } else {
        work = monitor_info.rcWork;
    }

    const bool box_mode = settings.overlay_box;
    int pixel_width = 0;
    int pixel_height = 0;
    if (box_mode) {
        /* Compact vertical stats panel: one label/value row per enabled item. */
        const float box_pad_x = 12.0f * scale;
        const float box_pad_y = 8.0f * scale;
        const float row_gap = 4.0f * scale;
        const float value_gap = 14.0f * scale;
        float max_label_width = 0.0f;
        float max_value_width = 0.0f;
        for (const OverlaySegment& segment : segments) {
            max_label_width = std::max(max_label_width, segment.label_width);
            max_value_width = std::max(max_value_width, segment.value_slot_width);
        }
        const float content_width = max_label_width + value_gap + max_value_width;
        const float content_height =
            static_cast<float>(segments.size()) * row_height +
            static_cast<float>(segments.size() - 1) * row_gap;
        pixel_width = std::max(1, static_cast<int>(std::ceil(content_width + box_pad_x * 2.0f)));
        pixel_height =
            std::max(1, static_cast<int>(std::ceil(content_height + box_pad_y * 2.0f)));
        const float value_right = box_pad_x + max_label_width + value_gap + max_value_width;
        for (size_t i = 0; i < segments.size(); ++i) {
            OverlaySegment& segment = segments[i];
            segment.left = box_pad_x;
            segment.top = box_pad_y + static_cast<float>(i) * (row_height + row_gap);
            segment.value_left = value_right - segment.value_slot_width;
        }
    } else {
        const float content_height = row_height;
        pixel_height =
            std::max(1, static_cast<int>(std::ceil(pad_y * 2.0f + content_height)));
        /* Bar mode: a single long strip spanning the whole monitor work area. */
        pixel_width = std::max(1, static_cast<int>(work.right - work.left));
        const float available_width =
            std::max(1.0f, static_cast<float>(pixel_width) - pad_x * 2.0f);

        float total_width = 0.0f;
        for (const OverlaySegment& segment : segments)
            total_width += segment.label_width + label_gap + segment.value_slot_width;
        const float segment_gap_total =
            segments.size() > 1 ? min_segment_gap * static_cast<float>(segments.size() - 1)
                                : 0.0f;

        if (segments.size() == 1) {
            const float width =
                segments[0].label_width + label_gap + segments[0].value_slot_width;
            segments[0].left = pad_x + (available_width - width) * 0.5f;
        } else if (total_width + segment_gap_total <= available_width) {
            /* Even columns across the full width, each label/value group centered. */
            const float column_width = available_width / static_cast<float>(segments.size());
            for (size_t i = 0; i < segments.size(); ++i) {
                OverlaySegment& segment = segments[i];
                const float width =
                    segment.label_width + label_gap + segment.value_slot_width;
                segment.left = pad_x + static_cast<float>(i) * column_width +
                               std::max(0.0f, (column_width - width) * 0.5f);
            }
        } else {
            const float gap = min_segment_gap;
            float x = pad_x;
            for (OverlaySegment& segment : segments) {
                segment.left = x;
                x += segment.label_width + label_gap + segment.value_slot_width + gap;
            }
        }
        for (OverlaySegment& segment : segments) {
            segment.top = pad_y;
            segment.value_left = segment.left + segment.label_width + label_gap;
        }
    }

    const int margin = static_cast<int>(std::lround(12.0f * scale));
    const int work_width = static_cast<int>(work.right - work.left);
    const int work_height = static_cast<int>(work.bottom - work.top);
    auto clamp_x = [&](int value) {
        return pixel_width >= work_width
                   ? static_cast<int>(work.left)
                   : std::clamp(value, static_cast<int>(work.left),
                                static_cast<int>(work.right) - pixel_width);
    };
    auto clamp_y = [&](int value) {
        return pixel_height >= work_height
                   ? static_cast<int>(work.top)
                   : std::clamp(value, static_cast<int>(work.top),
                                static_cast<int>(work.bottom) - pixel_height);
    };
    int x = static_cast<int>(work.left);
    int y = static_cast<int>(work.top) + margin;
    if (box_mode) {
        if (dragging_) {
            x = clamp_x(static_cast<int>(window_rect.left));
            y = clamp_y(static_cast<int>(window_rect.top));
        } else if (settings.overlay_anchor == kOverlayAnchorTopLeft) {
            x = static_cast<int>(work.left) + margin;
            y = static_cast<int>(work.top) + margin;
        } else if (settings.overlay_anchor == kOverlayAnchorTopRight) {
            x = static_cast<int>(work.right) - margin - pixel_width;
            y = static_cast<int>(work.top) + margin;
        } else if (settings.overlay_anchor == kOverlayAnchorBottomLeft) {
            x = static_cast<int>(work.left) + margin;
            y = static_cast<int>(work.bottom) - margin - pixel_height;
        } else if (settings.overlay_anchor == kOverlayAnchorBottomRight) {
            x = static_cast<int>(work.right) - margin - pixel_width;
            y = static_cast<int>(work.bottom) - margin - pixel_height;
        } else {
            if (overlay_position_is_set(settings)) {
                x = settings.overlay_x;
                y = settings.overlay_y;
            } else {
                x = static_cast<int>(work.left) + margin;
                y = static_cast<int>(work.top) + margin;
            }
        }
        x = clamp_x(x);
        y = clamp_y(y);
    } else if (dragging_) {
        x = static_cast<int>(work.left);
        y = clamp_y(static_cast<int>(window_rect.top));
    } else if (settings.overlay_anchor == kOverlayAnchorTopLeft ||
               settings.overlay_anchor == kOverlayAnchorTopRight) {
        x = static_cast<int>(work.left);
        y = static_cast<int>(work.top) + margin;
    } else if (settings.overlay_anchor == kOverlayAnchorBottomLeft ||
               settings.overlay_anchor == kOverlayAnchorBottomRight) {
        x = static_cast<int>(work.left);
        y = static_cast<int>(work.bottom) - margin - pixel_height;
    } else {
        x = static_cast<int>(work.left);
        if (overlay_position_is_set(settings))
            y = settings.overlay_y;
        else
            y = static_cast<int>(work.top) + margin;
        y = clamp_y(y);
    }

    if (!ensure_surface_cache(pixel_width, pixel_height))
        return;
    HDC screen = GetDC(nullptr);
    uint32_t* bits = static_cast<uint32_t*>(bits_);
    std::memset(bits, 0, static_cast<size_t>(pixel_width) * pixel_height * 4);

    if (box_mode) {
        /* Translucent rounded panel behind the text for the compact box mode. */
        const float box_radius = 8.0f * scale;
        fill_rounded_rect(static_cast<uint32_t*>(bits), pixel_width, pixel_height,
                          0.0f, 0.0f, static_cast<float>(pixel_width),
                          static_cast<float>(pixel_height), box_radius,
                          210, 216, 226, scaled_alpha(85, opacity));
        fill_rounded_rect(static_cast<uint32_t*>(bits), pixel_width, pixel_height,
                          1.0f, 1.0f, static_cast<float>(pixel_width) - 1.0f,
                          static_cast<float>(pixel_height) - 1.0f,
                          std::max(0.0f, box_radius - 1.0f),
                          10, 12, 16, scaled_alpha(190, opacity));
    }

    /* DirectWrite renders grayscale-antialiased glyphs into a black mask DIB;
       each glyph gets a black outline for a Dota netgraph-style legibility
       without a background panel. */
    uint32_t* mask_bits = static_cast<uint32_t*>(mask_bits_);
    HDC mask_dc = mask_dc_;
    if (mask_dc && mask_bits) {
        IDWriteBitmapRenderTarget* text_target = text_target_;
        if (text_target) {
            const int outline_radius =
                std::max(1, static_cast<int>(std::lround(scale)));
            const int outline_alpha = scaled_alpha(235, opacity);
            auto draw_outlined_text = [&](const UiFont& font, const std::wstring& value,
                                          float left, float top, float width, float height,
                                          UINT format, COLORREF color, int base_alpha) {
                if (value.empty())
                    return;
                RECT rect{ static_cast<LONG>(std::lround(left)),
                           static_cast<LONG>(std::lround(top)),
                           static_cast<LONG>(std::lround(left + width)),
                           static_cast<LONG>(std::lround(top + height)) };
                const int margin_x =
                    outline_radius + static_cast<int>(std::ceil(24.0f * scale));
                const int margin_y =
                    outline_radius + static_cast<int>(std::ceil(8.0f * scale));
                const int clear_left =
                    std::clamp(static_cast<int>(rect.left) - margin_x, 0, pixel_width);
                const int clear_top =
                    std::clamp(static_cast<int>(rect.top) - margin_y, 0, pixel_height);
                const int clear_right =
                    std::clamp(static_cast<int>(rect.right) + margin_x, 0, pixel_width);
                const int clear_bottom =
                    std::clamp(static_cast<int>(rect.bottom) + margin_y, 0, pixel_height);
                if (clear_right <= clear_left || clear_bottom <= clear_top)
                    return;
                uint32_t* mask = static_cast<uint32_t*>(mask_bits);
                const size_t clear_bytes =
                    static_cast<size_t>(clear_right - clear_left) * sizeof(uint32_t);
                for (int py = clear_top; py < clear_bottom; ++py)
                    std::memset(mask + static_cast<size_t>(py) * pixel_width + clear_left,
                                0, clear_bytes);
                GdiFlush();
                text_draw(text_target, mask_dc, pixel_width, pixel_height, font, value,
                          rect, format, RGB(255, 255, 255));
                GdiFlush();

                const int alpha = scaled_alpha(base_alpha, opacity);
                if (alpha <= 0)
                    return;
                const int cr = GetRValue(color);
                const int cg = GetGValue(color);
                const int cb = GetBValue(color);
                uint32_t* dest = static_cast<uint32_t*>(bits);
                auto blend_pixel = [](uint32_t& pixel, int sr, int sg, int sb, int sa) {
                    const int inv = 255 - sa;
                    const int da = static_cast<int>((pixel >> 24) & 0xFF);
                    const int dr = static_cast<int>((pixel >> 16) & 0xFF);
                    const int dg = static_cast<int>((pixel >> 8) & 0xFF);
                    const int db = static_cast<int>(pixel & 0xFF);
                    const int oa = (255 * sa + da * inv + 127) / 255;
                    const int orr = (sr * sa + dr * inv + 127) / 255;
                    const int og = (sg * sa + dg * inv + 127) / 255;
                    const int ob = (sb * sa + db * inv + 127) / 255;
                    pixel = (static_cast<uint32_t>(oa) << 24) |
                            (static_cast<uint32_t>(orr) << 16) |
                            (static_cast<uint32_t>(og) << 8) |
                            static_cast<uint32_t>(ob);
                };

                const int r = outline_radius;
                for (int py = clear_top; py < clear_bottom; ++py) {
                    for (int px = clear_left; px < clear_right; ++px) {
                        const int idx = py * pixel_width + px;
                        const int own = static_cast<int>((mask[idx] >> 16) & 0xFF);
                        int outline = own;
                        auto take = [&](int nx, int ny) {
                            if (nx >= clear_left && ny >= clear_top &&
                                nx < clear_right && ny < clear_bottom) {
                                const int c = static_cast<int>(
                                    (mask[ny * pixel_width + nx] >> 16) & 0xFF);
                                if (c > outline)
                                    outline = c;
                            }
                        };
                        take(px - r, py - r);
                        take(px, py - r);
                        take(px + r, py - r);
                        take(px - r, py);
                        take(px + r, py);
                        take(px - r, py + r);
                        take(px, py + r);
                        take(px + r, py + r);
                        if (outline == 0)
                            continue;
                        uint32_t& pixel = dest[idx];
                        if (outline_alpha > 0) {
                            const int sa = outline * outline_alpha / 255;
                            if (sa > 0)
                                blend_pixel(pixel, 0, 0, 0, sa);
                        }
                        if (own > 0) {
                            const int sa = own * alpha / 255;
                            if (sa > 0)
                                blend_pixel(pixel, cr, cg, cb, sa);
                        }
                    }
                }
            };

            const COLORREF label_color = paused ? RGB(251, 191, 36) : RGB(240, 244, 248);
            for (const OverlaySegment& segment : segments) {
                draw_outlined_text(label_font, segment.label, segment.left, segment.top,
                                   segment.label_width, row_height, DT_LEFT | DT_VCENTER,
                                   label_color, 245);
                draw_outlined_text(value_font, segment.value, segment.value_left, segment.top,
                                   segment.value_slot_width, row_height, DT_RIGHT | DT_VCENTER,
                                   RGB(255, 255, 255), segment.value_alpha);
            }
        }
    }
    GdiFlush();

    POINT destination{ x, y };
    SIZE size{ pixel_width, pixel_height };
    POINT source{ 0, 0 };
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.BlendFlags = 0;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(hwnd_, screen, &destination, &size, memory_dc_, &source, 0, &blend,
                        ULW_ALPHA);

    ReleaseDC(nullptr, screen);

    rendered_ = true;
    last_apm_ = stats.current_apm;
    last_keys_ = stats.keys_in_window;
    last_clicks_ = stats.clicks_in_window;
    last_paused_ = paused;
    last_opacity_ = settings.overlay_opacity;
    last_scale_ = settings.overlay_scale;
    last_box_ = settings.overlay_box;
    last_layout_ = layout;
    last_fps_ = show_fps ? fps_value : -1;
    last_hw_ = hw;
    last_dpi_ = dpi_;
    last_work_ = work;
}

LRESULT CALLBACK Overlay::window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    Overlay* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<Overlay*>(create->lpCreateParams);
        if (self) {
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
    } else {
        self = reinterpret_cast<Overlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self)
        return self->handle(msg, wparam, lparam);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT Overlay::handle(UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            const bool box = app_ && app_->settings().overlay_box;
            SetCursor(LoadCursorW(nullptr, box ? IDC_SIZEALL : IDC_SIZENS));
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN:
        if (!dragging_ && app_) {
            dragging_ = true;
            GetCursorPos(&drag_start_cursor_);
            GetWindowRect(hwnd_, &drag_start_rect_);
            SetCapture(hwnd_);
        }
        return 0;

    case WM_MOUSEMOVE:
        if (dragging_ && GetCapture() == hwnd_) {
            POINT cursor{};
            GetCursorPos(&cursor);
            const bool box = app_ && app_->settings().overlay_box;
            const int dx = box ? cursor.x - drag_start_cursor_.x : 0;
            const int dy = cursor.y - drag_start_cursor_.y;
            SetWindowPos(hwnd_, HWND_TOPMOST,
                         drag_start_rect_.left + dx, drag_start_rect_.top + dy,
                         0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        }
        return 0;

    case WM_LBUTTONUP:
        if (dragging_) {
            dragging_ = false;
            if (GetCapture() == hwnd_)
                ReleaseCapture();
            RECT rect{};
            GetWindowRect(hwnd_, &rect);
            if (app_)
                app_->set_overlay_position(rect.left, rect.top);
        }
        return 0;

    case WM_CAPTURECHANGED:
        if (dragging_) {
            dragging_ = false;
            if (app_ && hwnd_) {
                RECT rect{};
                GetWindowRect(hwnd_, &rect);
                app_->set_overlay_position(rect.left, rect.top);
            }
        }
        return 0;

    case WM_RBUTTONUP:
        if (app_)
            app_->show_main();
        return 0;

    case WM_DPICHANGED:
        on_dpi_changed(static_cast<int>(HIWORD(wparam)));
        return 0;

    case WM_DISPLAYCHANGE:
        rendered_ = false;
        refresh();
        return 0;

    case WM_CLOSE:
        return 0;

    case WM_NCDESTROY: {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        const LRESULT result = DefWindowProcW(hwnd_, msg, wparam, lparam);
        hwnd_ = nullptr;
        dragging_ = false;
        rendered_ = false;
        return result;
    }
    }

    return DefWindowProcW(hwnd_, msg, wparam, lparam);
}
