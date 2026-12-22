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
        Gdiplus::FontFamily family(L"Segoe UI Variable Display");
        if (family.GetLastStatus() == Gdiplus::Ok && family.IsAvailable())
            return L"Segoe UI Variable Display";
        return L"Segoe UI";
    }();
    return face;
}

const wchar_t* pick_overlay_text_face()
{
    static const wchar_t* face = []() -> const wchar_t* {
        Gdiplus::FontFamily family(L"Segoe UI Variable Text");
        if (family.GetLastStatus() == Gdiplus::Ok && family.IsAvailable())
            return L"Segoe UI Variable Text";
        return pick_overlay_face();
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

void add_round_rect(GraphicsPath& path, const RectF& rect, float radius)
{
    float diameter = radius * 2.0f;
    if (diameter > rect.Width)
        diameter = rect.Width;
    if (diameter > rect.Height)
        diameter = rect.Height;
    if (diameter <= 0.0f) {
        path.AddRectangle(rect);
        return;
    }
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0f, 90.0f);
    path.AddArc(rect.X + rect.Width - diameter, rect.Y, diameter, diameter, 270.0f, 90.0f);
    path.AddArc(rect.X + rect.Width - diameter, rect.Y + rect.Height - diameter,
                diameter, diameter, 0.0f, 90.0f);
    path.AddArc(rect.X, rect.Y + rect.Height - diameter, diameter, diameter, 90.0f, 90.0f);
    path.CloseFigure();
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

    if (rendered_ &&
        last_apm_ == stats.current_apm &&
        last_keys_ == stats.keys_in_window &&
        last_clicks_ == stats.clicks_in_window &&
        last_paused_ == paused &&
        last_opacity_ == settings.overlay_opacity &&
        last_scale_ == settings.overlay_scale &&
        last_breakdown_ == settings.overlay_show_breakdown &&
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

    const float scale = (static_cast<float>(dpi_) / 96.0f) *
                        (static_cast<float>(settings.overlay_scale) / 100.0f);
    const float opacity = static_cast<float>(settings.overlay_opacity) / 100.0f;

    const wchar_t* face = pick_overlay_face();
    const wchar_t* text_face = pick_overlay_text_face();
    const float big_px = 34.0f * scale;
    const float label_px = 11.5f * scale;
    const float detail_px = 14.0f * scale;
    const UiFont big_font = make_overlay_font(big_px, 600, face);
    const UiFont label_font = make_overlay_font(label_px, 600, text_face);
    const UiFont detail_font = make_overlay_font(detail_px, 400, text_face);

    const std::wstring number = std::to_wstring(stats.current_apm);
    const std::wstring label = paused ? L"PAUSED" : L"APM";
    const std::wstring detail = L"K " + std::to_wstring(stats.keys_in_window) +
                                L" \u00B7 C " + std::to_wstring(stats.clicks_in_window);

    const SIZE number_size = text_measure(big_font, number);
    const SIZE label_size = text_measure(label_font, label);
    const SIZE detail_size = text_measure(detail_font, detail);

    const float pad_x = 8.0f * scale;
    const float pad_y = 4.0f * scale;
    const float gap = 8.0f * scale;
    const float line_gap = 2.0f * scale;
    /* Width follows the actual digit count so 1- and 2-digit values stay tight. */
    const float reserve_width = static_cast<float>(number_size.cx);
    const float column_width = show_breakdown
                                   ? static_cast<float>(std::max(label_size.cx, detail_size.cx))
                                   : 0.0f;
    const float column_height = show_breakdown
                                    ? static_cast<float>(label_size.cy + line_gap + detail_size.cy)
                                    : 0.0f;
    const float content_height = show_breakdown
                                     ? std::max(static_cast<float>(number_size.cy), column_height)
                                     : static_cast<float>(number_size.cy);
    const float column_extra = show_breakdown ? gap + column_width : 0.0f;
    const int pixel_width = std::max(1, static_cast<int>(std::ceil(pad_x * 2.0f + reserve_width + column_extra)));
    const int pixel_height = std::max(1, static_cast<int>(std::ceil(pad_y * 2.0f + content_height)));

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
    {
        Bitmap surface(pixel_width, pixel_height, pixel_width * 4,
                       PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
        Graphics graphics(&surface);
        graphics.SetSmoothingMode(SmoothingModeAntiAlias);
        graphics.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        graphics.Clear(Color(0, 0, 0, 0));

        const float pen_width = std::max(1.0f, scale);
        const float inset = pen_width * 0.5f;
        const float radius = 14.0f * scale;
        GraphicsPath background_path;
        add_round_rect(background_path,
                       RectF(inset, inset,
                             static_cast<float>(pixel_width) - pen_width,
                             static_cast<float>(pixel_height) - pen_width),
                       radius);

        SolidBrush background_brush(Color(scaled_alpha(215, opacity), 14, 17, 23));
        graphics.FillPath(&background_brush, &background_path);
        Pen border_pen(Color(scaled_alpha(42, opacity), 255, 255, 255), pen_width);
        graphics.DrawPath(&border_pen, &background_path);
        graphics.Flush(FlushIntentionSync);
    }

    /* DirectWrite renders grayscale-antialiased glyphs into a black mask DIB;
       blending that coverage into the premultiplied overlay avoids the GDI+
       GridFit pixelation while keeping per-pixel alpha intact. */
    void* mask_bits = nullptr;
    HBITMAP mask_dib = CreateDIBSection(screen, &bitmap_info, DIB_RGB_COLORS,
                                        &mask_bits, nullptr, 0);
    HDC mask_dc = mask_dib ? CreateCompatibleDC(screen) : nullptr;
    if (mask_dc && mask_bits) {
        HGDIOBJ old_mask = SelectObject(mask_dc, mask_dib);
        IDWriteBitmapRenderTarget* text_target =
            text_create_render_target(mask_dc, pixel_width, pixel_height);
        if (text_target) {
            auto draw_masked_text = [&](const UiFont& font, const std::wstring& value,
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
                const int count = pixel_width * pixel_height;
                for (int i = 0; i < count; ++i) {
                    const int coverage = static_cast<int>((mask[i] >> 16) & 0xFF);
                    if (coverage == 0)
                        continue;
                    const int src_a = coverage * alpha / 255;
                    const int inv = 255 - src_a;
                    const uint32_t d = dest[i];
                    const int da = static_cast<int>((d >> 24) & 0xFF);
                    const int dr = static_cast<int>((d >> 16) & 0xFF);
                    const int dg = static_cast<int>((d >> 8) & 0xFF);
                    const int db = static_cast<int>(d & 0xFF);
                    const int oa = (255 * src_a + da * inv + 127) / 255;
                    const int orr = (cr * src_a + dr * inv + 127) / 255;
                    const int og = (cg * src_a + dg * inv + 127) / 255;
                    const int ob = (cb * src_a + db * inv + 127) / 255;
                    dest[i] = (static_cast<uint32_t>(oa) << 24) |
                              (static_cast<uint32_t>(orr) << 16) |
                              (static_cast<uint32_t>(og) << 8) |
                              static_cast<uint32_t>(ob);
                }
            };

            draw_masked_text(big_font, number, pad_x, pad_y, reserve_width, content_height,
                             DT_LEFT | DT_VCENTER, RGB(255, 255, 255), paused ? 175 : 255);
            if (show_breakdown) {
                const float column_x = pad_x + reserve_width + gap;
                const float column_y = pad_y + (content_height - column_height) * 0.5f;
                const COLORREF label_color = paused ? RGB(251, 191, 36) : RGB(56, 189, 248);
                draw_masked_text(label_font, label, column_x, column_y, column_width,
                                 static_cast<float>(label_size.cy), DT_LEFT, label_color, 255);
                draw_masked_text(detail_font, detail, column_x,
                                 column_y + static_cast<float>(label_size.cy) + line_gap,
                                 column_width, static_cast<float>(detail_size.cy), DT_LEFT,
                                 RGB(226, 232, 240), 245);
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
