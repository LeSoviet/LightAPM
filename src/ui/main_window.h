#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "gfx.h"
#include "overlay_layout.h"
#include "session.h"
#include "text.h"

class App;

class MainWindow {
public:
    static constexpr const wchar_t* kClassName = L"LightAPM.MainWindow";
    static constexpr int kLogicalWidth = 600;
    static constexpr int kLogicalHeight = 872;

    void create(App* app, HINSTANCE instance);
    void destroy();
    HWND hwnd() const { return hwnd_; }

    void refresh();
    void invalidate_all();
    void show();
    void hide();
    bool is_visible() const;
    void on_dpi_changed(int dpi, const RECT* suggested);

private:
    enum Id {
        ID_NONE = 0,
        ID_RESET,
        ID_PAUSE,
        ID_ANCHOR,
        ID_OVERLAY,
        ID_OVERLAY_BOX,
        ID_CLICK_THROUGH,
        ID_CLEAR,
        ID_CHECK_KEYBOARD,
        ID_CHECK_MOUSE,
        ID_CHECK_INJECTED,
        ID_CHECK_STARTUP,
        ID_SLIDER_OPACITY,
        ID_SLIDER_SCALE,
        ID_OVERLAY_RESET,
        ID_TAB_NOW,
        ID_TAB_HISTORY,
        ID_IDLE_TIMEOUT,
        ID_ADMIN,
        ID_HISTORY_DELETE,
        ID_OVERLAY_TOGGLE_BASE = 100,
        ID_OVERLAY_UP_BASE = 130,
        ID_OVERLAY_DOWN_BASE = 160,
        ID_HISTORY_ROW_BASE = 200,
        ID_COUNT
    };

    struct DrawState {
        int apm = 0;
        int keys_window = 0;
        int clicks_window = 0;
        int peak = 0;
        int average = 0;
        int64_t total_keys = 0;
        int64_t total_clicks = 0;
        int64_t elapsed_s = 0;
        size_t sample_count = 0;
        int sample_front = 0;
        int sample_back = 0;
        bool paused = false;
        bool session_active = false;
        bool overlay_visible = false;
        bool click_through = false;
        bool box_overlay = false;
        OverlayLayout overlay_layout{};
        bool startup = false;
        bool count_keyboard = false;
        bool count_mouse = false;
        bool ignore_injected = false;
        int opacity = 0;
        int scale = 0;
        int anchor = 0;
        int idle_seconds = 0;
        bool dark = false;
        COLORREF accent = 0;
        size_t history_size = 0;
        int history_best_peak = 0;
        int64_t history_newest_start = -1;
        int64_t history_newest_duration = -1;
        int today_key = 0;
        int records_avg_cpu_temp = 0;
        int records_max_cpu_temp = 0;
        int records_avg_gpu_temp = 0;
        int records_max_gpu_temp = 0;
        bool hw_cpu_temp_available = false;
        int hw_cpu_temp_deci_c = 0;
        bool hw_gpu_temp_available = false;
        int hw_gpu_temp_deci_c = 0;
        bool hw_cpu_usage_available = false;
        int hw_cpu_usage = 0;
        bool hw_gpu_usage_available = false;
        int hw_gpu_usage = 0;
        bool hw_ram_usage_available = false;
        int hw_ram_usage = 0;
        bool hw_vram_usage_available = false;
        int hw_vram_usage = 0;

        bool operator==(const DrawState& other) const;
    };

    static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    LRESULT handle(UINT msg, WPARAM wparam, LPARAM lparam);

    int s(int logical) const { return MulDiv(logical, dpi_, 96); }
    int history_row_height() const { return s(52); }
    int history_row_gap() const { return s(4); }
    int history_rows_top() const { return rc_history_list_.top + s(40); }
    int history_row_right() const { return rc_history_list_.right - s(14) - s(16); }
    int history_max_scroll() const;
    int history_selection() const;
    void clamp_history_state();
    void layout();
    void recreate_fonts();
    void destroy_fonts();
    void paint(HDC target, int width, int height);
    DrawState current_draw_state() const;

    int hit_test(POINT pt) const;
    void update_hover(POINT pt);
    void on_mouse_down(POINT pt);
    void on_mouse_move(POINT pt);
    void on_mouse_up(POINT pt);
    void clear_mouse_state();
    void activate(int id);
    void set_slider_from_x(int id, int x, bool save_on_release);
    bool point_in(const RECT& rect, POINT pt) const;
    bool interactive_id(int id) const;

    App* app_ = nullptr;
    HWND hwnd_ = nullptr;
    Canvas canvas_;
    int dpi_ = 96;
    bool mouse_tracking_ = false;
    int hover_id_ = ID_NONE;
    int pressed_id_ = ID_NONE;
    int drag_slider_ = ID_NONE;
    int drag_overlay_index_ = -1;
    int drag_overlay_target_ = -1;
    int drag_overlay_start_y_ = 0;
    bool drag_overlay_active_ = false;
    bool show_history_ = false;
    int history_scroll_ = 0;
    int history_visible_rows_ = 1;
    int selected_history_index_ = -1;
    bool has_draw_state_ = false;
    DrawState last_draw_state_;
    mutable RecordsSummary last_records_summary_;
    // Cache key for last_records_summary_: records_summarize is O(history)
    // with allocations + mktime per record; history only changes on save.
    mutable size_t records_cache_size_ = static_cast<size_t>(-1);
    mutable int records_cache_today_ = 0;
    mutable bool records_cache_valid_ = false;

    UiFont font_big_;
    UiFont font_record_;
    UiFont font_section_;
    UiFont font_body_;
    UiFont font_small_;
    UiFont font_small_bold_;
    UiFont font_metric_;
    UiFont font_button_;
    UiFont font_value_;
    UiFont font_hero_stat_;

    RECT rc_hero_{};
    RECT rc_graph_{};
    RECT rc_plot_{};
    RECT rc_hardware_{};
    RECT rc_tab_now_{};
    RECT rc_tab_history_{};
    RECT rc_anchor_{};
    RECT rc_overlay_{};
    RECT rc_overlay_box_{};
    RECT rc_click_through_{};
    RECT rc_overlay_items_{};
    RECT rc_overlay_reset_{};
    RECT rc_overlay_row_[kOverlayItemCount]{};
    RECT rc_overlay_toggle_[kOverlayItemCount]{};
    RECT rc_overlay_up_[kOverlayItemCount]{};
    RECT rc_overlay_down_[kOverlayItemCount]{};
    RECT rc_options_{};
    RECT rc_records_{};
    RECT rc_clear_{};
    RECT rc_check_[4]{};
    RECT rc_opacity_track_{};
    RECT rc_scale_track_{};
    RECT rc_opacity_hit_{};
    RECT rc_scale_hit_{};
    RECT rc_idle_timeout_{};
    RECT rc_admin_{};
    RECT rc_history_summary_{};
    RECT rc_history_list_{};
    RECT rc_history_detail_{};
    RECT rc_history_delete_{};
    RECT rc_history_clear_{};
};
