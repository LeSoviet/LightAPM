#pragma once

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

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
    bool last_breakdown_ = false;
    bool last_fps_shown_ = false;
    int last_fps_ = -1;
    int last_dpi_ = -1;
};
