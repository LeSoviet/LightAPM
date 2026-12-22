#include "overlay.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "app.h"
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
    wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    const AppSettings& settings = app_->settings();
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int x = static_cast<int>(work.right) - 220;
    int y = static_cast<int>(work.top) + 24;
    if (overlay_position_is_set(settings)) {
        x = settings.overlay_x;
        y = settings.overlay_y;
    }

    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE,
                            kClassName, L"LightAPM Overlay", WS_POPUP,
                            x, y, 1, 1, nullptr, nullptr, instance, this);
    if (!hwnd_)
        return;

    dpi_ = static_cast<int>(GetDpiForWindow(hwnd_));
    if (dpi_ <= 0)
        dpi_ = 96;
    reset_cache();
}

void Overlay::destroy()
{
    if (hwnd_ && IsWindow(hwnd_)) {
        DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
    dragging_ = false;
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
    last_breakdown_ = false;
    last_fps_shown_ = false;
    last_fps_ = -1;
    last_dpi_ = -1;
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

    if (settings.overlay_visible) {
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
    if (!app_->overlay_visible() || !IsWindowVisible(hwnd_))
        return;

    const AppSettings& settings = app_->settings();
    const ApmStats& stats = app_->stats();
    const bool paused = app_->paused();
    const bool fps_shown = settings.overlay_show_fps;
    const int fps_value = fps_shown && app_->fps_available() ? app_->fps() : -1;

    if (rendered_ &&
        last_apm_ == stats.current_apm &&
        last_keys_ == stats.keys_in_window &&
        last_clicks_ == stats.clicks_in_window &&
        last_paused_ == paused &&
        last_opacity_ == settings.overlay_opacity &&
        last_scale_ == settings.overlay_scale &&
        last_breakdown_ == settings.overlay_show_breakdown &&
        last_fps_shown_ == fps_shown &&
        (!fps_shown || last_fps_ == fps_value) &&
        last_dpi_ == dpi_)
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
    const ApmStats& stats = app_->stats();
    const bool paused = app_->paused();
    const bool show_breakdown = settings.overlay_show_breakdown;
    const bool show_fps = settings.overlay_show_fps;
    const int fps_value = show_fps && app_->fps_available() ? app_->fps() : -1;

    const float scale = (static_cast<float>(dpi_) / 96.0f) *
                        (static_cast<float>(settings.overlay_scale) / 100.0f);
    const float opacity = static_cast<float>(settings.overlay_opacity) / 100.0f;

    /* Dota netgraph-inspired look: uppercase white text with a dark outline,
       labels in a left column and numbers right-aligned in fixed columns. */
    const wchar_t* face = pick_overlay_face();
    const float label_px = 12.0f * scale;
    const float value_px = 16.0f * scale;
    const UiFont label_font = make_overlay_font(label_px, 600, face);
    const UiFont value_font = make_overlay_font(value_px, 600, face);

    const std::wstring row1_label = show_fps ? L"APM / FPS" : L"APM";
    const std::wstring row2_label = L"KEYS / CLICKS";
    const std::wstring apm_value = std::to_wstring(stats.current_apm);
    const std::wstring fps_text = fps_value >= 0 ? std::to_wstring(fps_value) : L"--";
    const std::wstring keys_value = std::to_wstring(stats.keys_in_window);
    const std::wstring clicks_value = std::to_wstring(stats.clicks_in_window);

    const SIZE row1_label_size = text_measure(label_font, row1_label);
    const SIZE row2_label_size = text_measure(label_font, row2_label);
    const SIZE label_slot_size = text_measure(label_font, L"KEYS / CLICKS");
    const SIZE value_slot_size = text_measure(value_font, L"8888");
    const SIZE apm_value_size = text_measure(value_font, apm_value);
    const SIZE fps_value_size = show_fps ? text_measure(value_font, fps_text) : SIZE{};
    const SIZE keys_value_size = show_breakdown ? text_measure(value_font, keys_value) : SIZE{};
    const SIZE clicks_value_size = show_breakdown ? text_measure(value_font, clicks_value) : SIZE{};

    const float pad_x = 8.0f * scale;
    const float pad_y = 4.0f * scale;
    const float label_gap = 12.0f * scale;
    const float column_gap = 12.0f * scale;
    const float line_gap = 2.0f * scale;

    /* Fixed layout: both value columns reserve room for four digits, so values
       changing or FPS showing "--" never resize the overlay. */
    const bool two_columns = show_fps || show_breakdown;
    const float label_column_width = static_cast<float>(label_slot_size.cx);
    const float column_width = static_cast<float>(value_slot_size.cx);
    const float col1_left = label_column_width + label_gap;
    const float col2_left = col1_left + column_width + column_gap;
    const float content_width = two_columns ? col2_left + column_width : col1_left + column_width;
    const float row_height = std::max(std::max(static_cast<float>(row1_label_size.cy),
                                               static_cast<float>(row2_label_size.cy)),
                                      static_cast<float>(value_slot_size.cy));
    const float content_height = show_breakdown ? row_height * 2.0f + line_gap : row_height;
    const int pixel_width = std::max(1, static_cast<int>(std::ceil(
        pad_x * 2.0f + content_width)));
    const int pixel_height = std::max(1, static_cast<int>(std::ceil(
        pad_y * 2.0f + content_height)));

    const float content_x = pad_x;
    const float row1_y = pad_y;
    const float row2_y = row1_y + row_height + line_gap;
    const float col1_right = content_x + col1_left + column_width;
    const float col2_right = content_x + col2_left + column_width;

    RECT window_rect{};
    GetWindowRect(hwnd_, &window_rect);
    int x = window_rect.left;
    int y = window_rect.top;

    RECT desired{ x, y, x + pixel_width, y + pixel_height };
    HMONITOR monitor = MonitorFromRect(&desired, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    RECT work = desired;
    if (monitor && GetMonitorInfoW(monitor, &info))
        work = info.rcWork;
    const int margin = static_cast<int>(std::lround(12.0f * scale));
    const int work_width = static_cast<int>(work.right - work.left);
    const int work_height = static_cast<int>(work.bottom - work.top);

    if (dragging_) {
        /* Keep the live drag position: settings still hold the old anchor or
           saved position until WM_LBUTTONUP, so any timer-driven repaint mid-drag
           must not snap the overlay back. */
        x = pixel_width >= work_width
                ? static_cast<int>(work.left)
                : std::clamp(x, static_cast<int>(work.left), static_cast<int>(work.right) - pixel_width);
        y = pixel_height >= work_height
                ? static_cast<int>(work.top)
                : std::clamp(y, static_cast<int>(work.top), static_cast<int>(work.bottom) - pixel_height);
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
            x = static_cast<int>(work.right) - margin - pixel_width;
            y = static_cast<int>(work.top) + margin;
        }
        x = pixel_width >= work_width
                ? static_cast<int>(work.left)
                : std::clamp(x, static_cast<int>(work.left), static_cast<int>(work.right) - pixel_width);
        y = pixel_height >= work_height
                ? static_cast<int>(work.top)
                : std::clamp(y, static_cast<int>(work.top), static_cast<int>(work.bottom) - pixel_height);
    }

    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    BITMAPINFO bitmap_info{};
    bitmap_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap_info.bmiHeader.biWidth = pixel_width;
    bitmap_info.bmiHeader.biHeight = -pixel_height;
    bitmap_info.bmiHeader.biPlanes = 1;
    bitmap_info.bmiHeader.biBitCount = 32;
    bitmap_info.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bitmap_info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!memory || !dib || !bits) {
        if (dib)
            DeleteObject(dib);
        if (memory)
            DeleteDC(memory);
        ReleaseDC(nullptr, screen);
        return;
    }

    HGDIOBJ old_bitmap = SelectObject(memory, dib);
    std::memset(bits, 0, static_cast<size_t>(pixel_width) * pixel_height * 4);

    /* DirectWrite renders grayscale-antialiased glyphs into a black mask DIB;
       each glyph gets a black outline for a Dota netgraph-style legibility
       without a background panel. */
    void* mask_bits = nullptr;
    HBITMAP mask_dib = CreateDIBSection(screen, &bitmap_info, DIB_RGB_COLORS,
                                        &mask_bits, nullptr, 0);
    HDC mask_dc = mask_dib ? CreateCompatibleDC(screen) : nullptr;
    if (mask_dc && mask_bits) {
        HGDIOBJ old_mask = SelectObject(mask_dc, mask_dib);
        IDWriteBitmapRenderTarget* text_target =
            text_create_render_target(mask_dc, pixel_width, pixel_height);
        if (text_target) {
            const int outline_radius =
                std::max(1, static_cast<int>(std::lround(scale)));
            const int outline_alpha = scaled_alpha(235, opacity);
            auto draw_outlined_text = [&](const UiFont& font, const std::wstring& value,
                                          float left, float top, float width, float height,
                                          UINT format, COLORREF color, int base_alpha) {
                if (value.empty())
                    return;
                std::memset(mask_bits, 0,
                            static_cast<size_t>(pixel_width) * pixel_height * 4);
                GdiFlush();
                RECT rect{ static_cast<LONG>(std::lround(left)),
                           static_cast<LONG>(std::lround(top)),
                           static_cast<LONG>(std::lround(left + width)),
                           static_cast<LONG>(std::lround(top + height)) };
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
                const uint32_t* mask = static_cast<const uint32_t*>(mask_bits);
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
                for (int py = 0; py < pixel_height; ++py) {
                    for (int px = 0; px < pixel_width; ++px) {
                        const int idx = py * pixel_width + px;
                        const int own = static_cast<int>((mask[idx] >> 16) & 0xFF);
                        int outline = own;
                        auto take = [&](int nx, int ny) {
                            if (nx >= 0 && ny >= 0 && nx < pixel_width && ny < pixel_height) {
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
            draw_outlined_text(label_font, row1_label, content_x, row1_y,
                               label_column_width, row_height, DT_LEFT | DT_VCENTER,
                               label_color, 245);

            const float apm_width =
                std::max(column_width, static_cast<float>(apm_value_size.cx));
            draw_outlined_text(value_font, apm_value, col1_right - apm_width, row1_y,
                               apm_width, row_height, DT_RIGHT | DT_VCENTER,
                               RGB(255, 255, 255), paused ? 170 : 255);
            if (show_fps) {
                const float fps_width =
                    std::max(column_width, static_cast<float>(fps_value_size.cx));
                draw_outlined_text(value_font, fps_text, col2_right - fps_width, row1_y,
                                   fps_width, row_height, DT_RIGHT | DT_VCENTER,
                                   RGB(255, 255, 255), fps_value >= 0 ? 255 : 160);
            }
            if (show_breakdown) {
                draw_outlined_text(label_font, row2_label, content_x, row2_y,
                                   label_column_width, row_height, DT_LEFT | DT_VCENTER,
                                   RGB(240, 244, 248), 225);
                const float keys_width =
                    std::max(column_width, static_cast<float>(keys_value_size.cx));
                draw_outlined_text(value_font, keys_value, col1_right - keys_width, row2_y,
                                   keys_width, row_height, DT_RIGHT | DT_VCENTER,
                                   RGB(255, 255, 255), paused ? 160 : 235);
                const float clicks_width =
                    std::max(column_width, static_cast<float>(clicks_value_size.cx));
                draw_outlined_text(value_font, clicks_value, col2_right - clicks_width,
                                   row2_y, clicks_width, row_height,
                                   DT_RIGHT | DT_VCENTER, RGB(255, 255, 255),
                                   paused ? 160 : 235);
            }
            text_release_render_target(text_target);
        }
        SelectObject(mask_dc, old_mask);
        DeleteDC(mask_dc);
    }
    if (mask_dib)
        DeleteObject(mask_dib);
    GdiFlush();

    POINT destination{ x, y };
    SIZE size{ pixel_width, pixel_height };
    POINT source{ 0, 0 };
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.BlendFlags = 0;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(hwnd_, screen, &destination, &size, memory, &source, 0, &blend, ULW_ALPHA);

    SelectObject(memory, old_bitmap);
    DeleteObject(dib);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);

    rendered_ = true;
    last_apm_ = stats.current_apm;
    last_keys_ = stats.keys_in_window;
    last_clicks_ = stats.clicks_in_window;
    last_paused_ = paused;
    last_opacity_ = settings.overlay_opacity;
    last_scale_ = settings.overlay_scale;
    last_breakdown_ = show_breakdown;
    last_fps_shown_ = show_fps;
    last_fps_ = show_fps ? fps_value : -1;
    last_dpi_ = dpi_;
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
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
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
            const int dx = cursor.x - drag_start_cursor_.x;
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
