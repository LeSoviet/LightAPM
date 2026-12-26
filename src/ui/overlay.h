#pragma once

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "hardware_monitor.h"
#include "overlay_layout.h"

struct IDWriteBitmapRenderTarget;

class App;

// Topmost, layered, borderless overlay drawn with GDI+ into a premultiplied
// 32-bit DIB and presented with UpdateLayeredWindow. Never activates.
class Overlay {
public:
    static constexpr const wchar_t* kClassName = L"LightAPM.Overlay";

    void create(App* app, HINSTANCE instance);
    void destroy();
    HWND hwnd() const { return hwnd_; }

    void apply_state();
    void refresh();
    void force_render();
    void on_dpi_changed(int dpi);

private:
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    LRESULT handle(UINT msg, WPARAM wparam, LPARAM lparam);
    void render();
    void reset_cache();
    bool ensure_surface_cache(int width, int height);
    void release_surface_cache();

    App* app_ = nullptr;
    HWND hwnd_ = nullptr;
    int dpi_ = 96;
    bool dragging_ = false;
    POINT drag_start_cursor_{};
    RECT drag_start_rect_{};

    bool rendered_ = false;
    int last_apm_ = -1;
    int last_keys_ = -1;
    int last_clicks_ = -1;
    bool last_paused_ = false;
    int last_opacity_ = -1;
    int last_scale_ = -1;
    bool last_box_ = false;
    OverlayLayout last_layout_{};
    int last_fps_ = -1;
    HardwareReading last_hw_{};
    int last_dpi_ = -1;
    RECT last_work_{}; // monitor work area at last render (refresh key)

    // Cached render surfaces (main DIB + glyph mask DIB/DCs + DirectWrite
    // render target), recreated only when the pixel size changes, like
    // Canvas in gfx.cpp. bits_ is fully cleared per render; the mask is
    // cleared per glyph box by draw_outlined_text.
    HDC memory_dc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ old_bitmap_ = nullptr;
    void* bits_ = nullptr;
    HDC mask_dc_ = nullptr;
    HBITMAP mask_dib_ = nullptr;
    HGDIOBJ old_mask_bitmap_ = nullptr;
    void* mask_bits_ = nullptr;
    IDWriteBitmapRenderTarget* text_target_ = nullptr;
    int surface_width_ = 0;
    int surface_height_ = 0;
};
