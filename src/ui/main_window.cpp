#include "main_window.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <tuple>
#include <vector>

#include <windowsx.h>

#include "app.h"
#include "app_version.h"
#include "format.h"
#include "gfx.h"
#include "session.h"
#include "theme.h"
#include "util.h"

namespace {

std::wstring widen_utf8(const std::string& value)
{
    if (value.empty())
        return std::wstring();
    const int length = MultiByteToWideChar(CP_UTF8, 0, value.c_str(),
                                           static_cast<int>(value.size()), nullptr, 0);
    if (length <= 0)
        return std::wstring();
    std::wstring out(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()),
                        &out[0], length);
    return out;
}

const wchar_t* overlay_anchor_name(int anchor)
{
    switch (anchor) {
    case kOverlayAnchorTopLeft:
        return L"Top left";
    case kOverlayAnchorTopRight:
        return L"Top right";
    case kOverlayAnchorBottomLeft:
        return L"Bottom left";
    case kOverlayAnchorBottomRight:
        return L"Bottom right";
    default:
        return L"Free";
    }
}

std::wstring fit_text_to_width(Canvas& canvas, const UiFont& font, const std::wstring& text,
                               int max_width)
{
    if (max_width <= 0 || text.empty())
        return std::wstring();
    if (canvas.text_size(font, text).cx <= max_width)
        return text;

    const std::wstring ellipsis = L"...";
    std::wstring trimmed = text;
    while (!trimmed.empty()) {
        trimmed.pop_back();
        if (!trimmed.empty()) {
            const wchar_t last = trimmed.back();
            if (last >= 0xD800 && last <= 0xDBFF)
                trimmed.pop_back();
        }
        if (canvas.text_size(font, trimmed + ellipsis).cx <= max_width)
            return trimmed + ellipsis;
    }
    return canvas.text_size(font, ellipsis).cx <= max_width ? ellipsis : std::wstring();
}

LONG outer_width(int dpi)
{
    RECT rect{ 0, 0, MulDiv(MainWindow::kLogicalWidth, dpi, 96),
               MulDiv(MainWindow::kLogicalHeight, dpi, 96) };
    AdjustWindowRectExForDpi(&rect, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                             FALSE, 0, static_cast<UINT>(dpi));
    return rect.right - rect.left;
}

void force_foreground(HWND hwnd)
{
    if (!hwnd)
        return;
    const HWND foreground = GetForegroundWindow();
    const DWORD foreground_tid = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    const DWORD current_tid = GetCurrentThreadId();
    bool attached = false;
    if (foreground_tid && foreground_tid != current_tid)
        attached = AttachThreadInput(current_tid, foreground_tid, TRUE) != FALSE;
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    if (attached)
        AttachThreadInput(current_tid, foreground_tid, FALSE);
    if (GetForegroundWindow() != hwnd) {
        using SwitchToThisWindowFn = void(WINAPI*)(HWND, BOOL);
        static SwitchToThisWindowFn switch_fn = []() -> SwitchToThisWindowFn {
            HMODULE user32 = GetModuleHandleW(L"user32.dll");
            if (!user32)
                return nullptr;
            return reinterpret_cast<SwitchToThisWindowFn>(
                reinterpret_cast<void*>(GetProcAddress(user32, "SwitchToThisWindow")));
        }();
        if (switch_fn)
            switch_fn(hwnd, TRUE);
    }
}

LONG outer_height(int dpi)
{
    RECT rect{ 0, 0, MulDiv(MainWindow::kLogicalWidth, dpi, 96),
               MulDiv(MainWindow::kLogicalHeight, dpi, 96) };
    AdjustWindowRectExForDpi(&rect, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                             FALSE, 0, static_cast<UINT>(dpi));
    return rect.bottom - rect.top;
}

} // namespace

bool MainWindow::DrawState::operator==(const DrawState& other) const
{
    return std::tie(apm, keys_window, clicks_window, peak, average, total_keys, total_clicks,
                    elapsed_s, sample_count, sample_front, sample_back, paused, session_active,
                    overlay_visible, click_through, box_overlay, overlay_layout, startup,
                    count_keyboard, count_mouse, ignore_injected, opacity, scale, anchor,
                    idle_seconds, dark, accent, history_size, history_best_peak,
                    history_newest_start,
                    history_newest_duration, today_key, records_avg_cpu_temp,
                    records_max_cpu_temp, records_avg_gpu_temp, records_max_gpu_temp,
                    hw_cpu_temp_available, hw_cpu_temp_deci_c,
                    hw_gpu_temp_available, hw_gpu_temp_deci_c, hw_cpu_usage_available,
                    hw_cpu_usage, hw_gpu_usage_available, hw_gpu_usage, hw_ram_usage_available,
                    hw_ram_usage, hw_vram_usage_available, hw_vram_usage) ==
           std::tie(other.apm, other.keys_window, other.clicks_window, other.peak, other.average,
                    other.total_keys, other.total_clicks, other.elapsed_s, other.sample_count,
                    other.sample_front, other.sample_back, other.paused, other.session_active,
                    other.overlay_visible, other.click_through, other.box_overlay,
                    other.overlay_layout, other.startup, other.count_keyboard,
                    other.count_mouse, other.ignore_injected, other.opacity, other.scale,
                    other.anchor, other.idle_seconds, other.dark, other.accent,
                    other.history_size, other.history_best_peak,
                    other.history_newest_start, other.history_newest_duration, other.today_key,
                    other.records_avg_cpu_temp, other.records_max_cpu_temp,
                    other.records_avg_gpu_temp, other.records_max_gpu_temp,
                    other.hw_cpu_temp_available, other.hw_cpu_temp_deci_c,
                    other.hw_gpu_temp_available, other.hw_gpu_temp_deci_c,
                    other.hw_cpu_usage_available, other.hw_cpu_usage,
                    other.hw_gpu_usage_available, other.hw_gpu_usage,
                    other.hw_ram_usage_available, other.hw_ram_usage,
                    other.hw_vram_usage_available, other.hw_vram_usage);
}

void MainWindow::create(App* app, HINSTANCE instance)
{
    app_ = app;
    if (hwnd_ && IsWindow(hwnd_))
        return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON),
                                               GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    dpi_ = static_cast<int>(GetDpiForSystem());
    if (dpi_ <= 0)
        dpi_ = 96;
    recreate_fonts();

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rect{ 0, 0, MulDiv(kLogicalWidth, dpi_, 96), MulDiv(kLogicalHeight, dpi_, 96) };
    AdjustWindowRectExForDpi(&rect, style, FALSE, 0, static_cast<UINT>(dpi_));

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int outer_width = rect.right - rect.left;
    const int outer_height = rect.bottom - rect.top;
    const int x = work.left + ((work.right - work.left) - outer_width) / 2;
    const int y = work.top + ((work.bottom - work.top) - outer_height) / 2;

    hwnd_ = CreateWindowExW(0, kClassName, L"LightAPM v" LIGHTAPM_VERSION_WIDE, style,
                            x, y, outer_width, outer_height,
                            nullptr, nullptr, instance, this);
    if (!hwnd_) {
        destroy_fonts();
        return;
    }

    /* Pin the class icons as the window icons: explorer reads WM_GETICON
       for the taskbar button and falls back to a generic icon when the
       window has none set explicitly. */
    if (wc.hIconSm)
        SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(wc.hIconSm));
    if (wc.hIcon)
        SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(wc.hIcon));

    /* A non-elevated second instance (Desktop shortcut) must be able to
       forward "show main" to an elevated instance; UIPI drops it otherwise. */
    ChangeWindowMessageFilterEx(hwnd_, app_show_main_message(), MSGFLT_ALLOW, nullptr);

    dpi_ = static_cast<int>(GetDpiForWindow(hwnd_));
    if (dpi_ <= 0)
        dpi_ = 96;
    recreate_fonts();
    layout();
}

void MainWindow::destroy()
{
    if (hwnd_ && IsWindow(hwnd_))
        DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    canvas_.discard();
    destroy_fonts();
}

void MainWindow::destroy_fonts()
{
    font_big_ = UiFont{};
    font_record_ = UiFont{};
    font_section_ = UiFont{};
    font_body_ = UiFont{};
    font_small_ = UiFont{};
    font_small_bold_ = UiFont{};
    font_metric_ = UiFont{};
    font_button_ = UiFont{};
    font_value_ = UiFont{};
    font_hero_stat_ = UiFont{};
}

void MainWindow::recreate_fonts()
{
    const wchar_t* display = L"Segoe UI Variable Display";
    const wchar_t* body = L"Segoe UI Variable Text";
    font_big_ = make_ui_font(50, 600, display, dpi_);
    font_record_ = make_ui_font(34, 600, display, dpi_);
    font_section_ = make_ui_font(13, 600, body, dpi_);
    font_body_ = make_ui_font(12, 400, body, dpi_);
    font_small_ = make_ui_font(11, 400, body, dpi_);
    font_small_bold_ = make_ui_font(11, 600, body, dpi_);
    font_metric_ = make_ui_font(13, 600, body, dpi_);
    font_button_ = make_ui_font(12, 600, body, dpi_);
    font_value_ = make_ui_font(19, 600, body, dpi_);
    font_hero_stat_ = make_ui_font(26, 600, body, dpi_);
}

void MainWindow::show()
{
    if (!hwnd_)
        return;
    const bool iconic = IsIconic(hwnd_) != FALSE;
    /* Invalidate before showing and paint synchronously so the first visible
       frame is already complete instead of flashing an empty client area. */
    invalidate_all();
    if (iconic)
        ShowWindow(hwnd_, SW_RESTORE);
    else
        ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    force_foreground(hwnd_);
}

void MainWindow::hide()
{
    if (hwnd_)
        ShowWindow(hwnd_, SW_HIDE);
}

bool MainWindow::is_visible() const
{
    return hwnd_ && IsWindowVisible(hwnd_);
}

void MainWindow::invalidate_all()
{
    if (!hwnd_)
        return;
    has_draw_state_ = false;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::layout()
{
    const int x0 = s(12);
    const int x1 = s(kLogicalWidth) - s(12);

    const int button_gap = s(8);
    /* Now/History tabs are temporarily hidden; APM takes the top card slot. */
    rc_tab_now_ = { x0, s(12), x0 + (x1 - x0 - button_gap) / 2, s(44) };
    rc_tab_history_ = { rc_tab_now_.right + button_gap, s(12), x1, s(44) };

    rc_hero_ = { x0, s(12), x1, s(70) };

    rc_graph_ = { x0, s(78), x1, s(290) };
    rc_plot_ = { rc_graph_.left + s(44), rc_graph_.top + s(40),
                 rc_graph_.right - s(16), rc_graph_.bottom - s(14) };

    rc_hardware_ = { x0, s(298), x1, s(356) };

    const int button_width = (x1 - x0 - button_gap * 3) / 4;
    rc_overlay_box_ = { x0, s(364), x0 + button_width, s(396) };
    rc_click_through_ = { rc_overlay_box_.right + button_gap, s(364),
                          rc_overlay_box_.right + button_gap + button_width, s(396) };
    rc_anchor_ = { rc_click_through_.right + button_gap, s(364),
                   rc_click_through_.right + button_gap + button_width, s(396) };
    rc_overlay_ = { rc_anchor_.right + button_gap, s(364),
                    rc_anchor_.right + button_gap + button_width, s(396) };

    rc_overlay_items_ = { x0, s(404), x0 + s(332), s(668) };
    rc_records_ = { rc_overlay_items_.right + s(10), s(404), x1, s(668) };
    rc_clear_ = { rc_records_.right - s(14) - s(44), rc_records_.top + s(11),
                  rc_records_.right - s(14), rc_records_.top + s(33) };
    rc_overlay_reset_ = { rc_overlay_items_.right - s(14) - s(44),
                          rc_overlay_items_.top + s(11),
                          rc_overlay_items_.right - s(14),
                          rc_overlay_items_.top + s(33) };

    {
        const int inner_x = rc_overlay_items_.left + s(14);
        const int inner_right = rc_overlay_items_.right - s(14);
        const int button_w = s(26);
        const int button_h = s(18);
        for (int i = 0; i < kOverlayItemCount; ++i) {
            const int top = rc_overlay_items_.top + s(42) + i * s(22);
            rc_overlay_row_[i] = { inner_x, top, inner_right, top + s(20) };
            const int button_y = top + (s(20) - button_h) / 2;
            rc_overlay_down_[i] = { inner_right - button_w, button_y,
                                    inner_right, button_y + button_h };
            rc_overlay_up_[i] = { inner_right - button_w * 2 - s(4), button_y,
                                  inner_right - button_w - s(4), button_y + button_h };
            rc_overlay_toggle_[i] = { inner_x, top, rc_overlay_up_[i].left - s(4),
                                      top + s(20) };
        }
    }

    rc_options_ = { x0, s(676), x1, s(828) };
    {
        const int inner_x = rc_options_.left + s(14);
        const int left_right = inner_x + s(292);
        const int column_width = (s(292) - s(8)) / 2;
        const int column_two_x = inner_x + column_width + s(8);
        for (int i = 0; i < 4; ++i) {
            const int row = i / 2;
            const int column = i % 2;
            const int left = column == 0 ? inner_x : column_two_x;
            const int top = rc_options_.top + s(64) + row * s(28);
            rc_check_[i] = { left, top, left + column_width, top + s(20) };
        }
        const int sliders_x = rc_options_.right - s(14) - s(230);
        const int sliders_right = rc_options_.right - s(14);
        rc_admin_ = { sliders_right - s(160), rc_options_.top + s(8),
                      sliders_right, rc_options_.top + s(30) };
        rc_idle_timeout_ = { inner_x, rc_options_.top + s(120), left_right,
                             rc_options_.top + s(140) };
        rc_opacity_track_ = { sliders_x, rc_options_.top + s(86),
                              sliders_right, rc_options_.top + s(92) };
        rc_opacity_hit_ = { sliders_x, rc_options_.top + s(58),
                            sliders_right, rc_options_.top + s(98) };
        rc_scale_track_ = { sliders_x, rc_options_.top + s(126),
                            sliders_right, rc_options_.top + s(132) };
        rc_scale_hit_ = { sliders_x, rc_options_.top + s(98),
                          sliders_right, rc_options_.top + s(138) };
    }

    rc_history_summary_ = { x0, s(52), x1, s(142) };
    rc_history_list_ = { x0, s(150), x1, s(720) };
    rc_history_detail_ = { x0, s(728), x1, s(850) };
    rc_history_clear_ = { rc_history_list_.right - s(14) - s(48),
                          rc_history_list_.top + s(9),
                          rc_history_list_.right - s(14),
                          rc_history_list_.top + s(29) };
    rc_history_delete_ = { rc_history_detail_.right - s(14) - s(52),
                           rc_history_detail_.top + s(8),
                           rc_history_detail_.right - s(14),
                           rc_history_detail_.top + s(28) };
    const int row_top = history_rows_top();
    const int row_pitch = history_row_height() + history_row_gap();
    const int available = rc_history_list_.bottom - s(12) - row_top;
    history_visible_rows_ =
        std::max(1, (available + history_row_gap()) / std::max(1, row_pitch));
}

int MainWindow::history_max_scroll() const
{
    const int count = app_ ? static_cast<int>(app_->history().size()) : 0;
    return std::max(0, count - history_visible_rows_);
}

int MainWindow::history_selection() const
{
    if (!app_)
        return -1;
    const int count = static_cast<int>(app_->history().size());
    if (count <= 0)
        return -1;
    if (selected_history_index_ >= 0 && selected_history_index_ < count)
        return selected_history_index_;
    return count - 1;
}

void MainWindow::clamp_history_state()
{
    const int count = app_ ? static_cast<int>(app_->history().size()) : 0;
    history_scroll_ = std::clamp(history_scroll_, 0, history_max_scroll());
    if (selected_history_index_ < -1 || selected_history_index_ >= count)
        selected_history_index_ = -1;
}

MainWindow::DrawState MainWindow::current_draw_state() const
{
    DrawState state;
    if (!app_)
        return state;
    const AppSettings& settings = app_->settings();
    const ApmStats& stats = app_->stats();
    const std::deque<int>& samples = app_->samples();
    const auto& history = app_->history();

    state.apm = stats.current_apm;
    state.keys_window = stats.keys_in_window;
    state.clicks_window = stats.clicks_in_window;
    state.peak = stats.peak_apm;
    state.average = stats.average_apm;
    state.total_keys = stats.total_keys;
    state.total_clicks = stats.total_clicks;
    state.elapsed_s = stats.elapsed_ms / 1000;
    state.sample_count = samples.size();
    state.sample_front = samples.empty() ? 0 : samples.front();
    state.sample_back = samples.empty() ? 0 : samples.back();
    state.paused = app_->paused();
    state.session_active = app_->session_active();
    state.overlay_visible = settings.overlay_visible;
    state.click_through = settings.overlay_click_through;
    state.box_overlay = settings.overlay_box;
    state.overlay_layout = settings.overlay_layout;
    state.startup = app_->startup_enabled_live();
    state.count_keyboard = settings.count_keyboard;
    state.count_mouse = settings.count_mouse;
    state.ignore_injected = settings.ignore_injected;
    state.opacity = settings.overlay_opacity;
    state.scale = settings.overlay_scale;
    state.anchor = settings.overlay_anchor;
    state.idle_seconds = settings.session_idle_seconds;
    state.dark = app_->theme().dark;
    state.accent = app_->theme().accent;
    state.history_size = history.size();
    {
        int today_key = 0;
        const time_t now_time = std::time(nullptr);
        if (const std::tm* local = std::localtime(&now_time)) {
            today_key = (local->tm_year + 1900) * 10000 + (local->tm_mon + 1) * 100 +
                        local->tm_mday;
        }
        if (!records_cache_valid_ || history.size() != records_cache_size_ ||
            today_key != records_cache_today_) {
            last_records_summary_ = records_summarize(history, unix_now_s(), 0);
            records_cache_size_ = history.size();
            records_cache_today_ = today_key;
            records_cache_valid_ = true;
        }
    }
    const RecordsSummary& live_records = last_records_summary_;
    state.history_best_peak = live_records.best_peak_apm;
    state.records_avg_cpu_temp = live_records.avg_cpu_temp_deci_c;
    state.records_max_cpu_temp = live_records.max_cpu_temp_deci_c;
    state.records_avg_gpu_temp = live_records.avg_gpu_temp_deci_c;
    state.records_max_gpu_temp = live_records.max_gpu_temp_deci_c;
    if (!history.empty()) {
        state.history_newest_start = history.back().start_unix;
        state.history_newest_duration = history.back().duration_ms;
    }
    const time_t now_time = std::time(nullptr);
    if (const std::tm* local = std::localtime(&now_time)) {
        state.today_key = (local->tm_year + 1900) * 10000 + (local->tm_mon + 1) * 100 +
                          local->tm_mday;
    }
    const HardwareReading& hardware = app_->hardware();
    state.hw_cpu_temp_available = hardware.cpu_temp_available;
    state.hw_cpu_temp_deci_c = hardware.cpu_temp_deci_c;
    state.hw_gpu_temp_available = hardware.gpu_temp_available;
    state.hw_gpu_temp_deci_c = hardware.gpu_temp_deci_c;
    state.hw_cpu_usage_available = hardware.cpu_usage_available;
    state.hw_cpu_usage = hardware.cpu_usage_percent;
    state.hw_gpu_usage_available = hardware.gpu_usage_available;
    state.hw_gpu_usage = hardware.gpu_usage_percent;
    state.hw_ram_usage_available = hardware.ram_usage_available;
    state.hw_ram_usage = hardware.ram_usage_percent;
    state.hw_vram_usage_available = hardware.vram_usage_available;
    state.hw_vram_usage = hardware.vram_usage_percent;
    return state;
}

void MainWindow::refresh()
{
    if (!hwnd_ || !IsWindowVisible(hwnd_))
        return;
    const DrawState state = current_draw_state();
    if (has_draw_state_ && state == last_draw_state_)
        return;
    last_draw_state_ = state;
    has_draw_state_ = true;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::paint(HDC target, int width, int height)
{
    if (!app_)
        return;
    last_draw_state_ = current_draw_state();
    has_draw_state_ = true;

    const Theme& theme = app_->theme();
    const AppSettings& settings = app_->settings();
    const ApmStats& stats = app_->stats();
    const auto& samples = app_->samples();
    const auto& history = app_->history();
    const bool paused = app_->paused();

    Canvas& canvas = canvas_;
    if (!canvas.begin(target, width, height, theme.bg, dpi_))
        return;

    auto draw_button = [&](const RECT& rect, const std::wstring& label, int id,
                           bool primary, bool active) {
        const bool enabled = interactive_id(id);
        const bool hover = enabled && hover_id_ == id;
        const bool down = enabled && pressed_id_ == id;
        COLORREF fill;
        COLORREF edge;
        COLORREF text_color;
        if (!enabled) {
            fill = blend_color(theme.card, theme.border, 0.35);
            edge = blend_color(theme.card, theme.border, 0.7);
            text_color = blend_color(theme.card, theme.text2, 0.55);
        } else if (primary || active) {
            fill = down ? blend_color(theme.accent, RGB(0, 0, 0), 0.18)
                        : (hover ? blend_color(theme.accent, RGB(255, 255, 255), 0.14)
                                 : theme.accent);
            edge = fill;
            text_color = theme.on_accent;
        } else {
            fill = down ? theme.pressed : (hover ? theme.hover : theme.control);
            edge = (hover || down) ? blend_color(theme.border, theme.text2, 0.35) : theme.border;
            text_color = theme.text;
        }
        canvas.boxed(rect.left, rect.top, rect.right, rect.bottom, s(8), fill, edge);
        canvas.text(font_button_, label, rect, DT_CENTER, text_color);
    };
    /* Now/History navigation is temporarily hidden; the History view code is
       kept below and shown again only when the tabs are re-enabled. */
    show_history_ = false;

    if (!show_history_) {
    // APM card, styled like the Hardware card (title + small labels + accent values).
    canvas.boxed(rc_hero_.left, rc_hero_.top, rc_hero_.right, rc_hero_.bottom, s(12),
                 theme.card, theme.border);
    {
        const int left = rc_hero_.left + s(14);
        const int right = rc_hero_.right - s(14);
        const int top = rc_hero_.top;
        const int bottom = rc_hero_.bottom;
        RECT title{ left, top, left + s(70), bottom };
        canvas.text(font_section_, L"Overview", title, DT_LEFT, paused ? theme.warn : theme.text);
        struct ApmMetric {
            const wchar_t* label;
            std::wstring value;
        };
        const ApmMetric metrics[5] = {
            { L"APM", std::to_wstring(stats.current_apm) },
            { L"Actions", format_with_commas(stats.total_keys + stats.total_clicks) },
            { L"Keys", format_with_commas(stats.total_keys) },
            { L"Clicks", format_with_commas(stats.total_clicks) },
            { L"Session", format_duration(stats.elapsed_ms) },
        };
        const int metrics_left = left + s(82);
        const int cell_width = (right - metrics_left) / 5;
        for (int i = 0; i < 5; ++i) {
            const int cell_left = metrics_left + i * cell_width;
            const int cell_right = cell_left + cell_width - s(6);
            RECT label_rect{ cell_left, top + s(8), cell_right, top + s(26) };
            RECT value_rect{ cell_left, top + s(27), cell_right, top + s(52) };
            canvas.text(font_small_, metrics[i].label, label_rect, DT_LEFT, theme.text2);
            canvas.text(font_metric_, metrics[i].value, value_rect, DT_LEFT,
                        paused ? theme.warn : theme.accent);
        }
    }

    // Activity graph.
    canvas.boxed(rc_graph_.left, rc_graph_.top, rc_graph_.right, rc_graph_.bottom, s(12),
                 theme.card, theme.border);
    {
        RECT title_rect2{ rc_graph_.left + s(16), rc_graph_.top + s(8),
                           rc_graph_.right - s(140), rc_graph_.top + s(28) };
        RECT sub_rect{ rc_graph_.right - s(160), rc_graph_.top + s(8),
                       rc_graph_.right - s(16), rc_graph_.top + s(28) };
        canvas.text(font_section_, L"Activity", title_rect2, DT_LEFT, theme.text);
        canvas.text(font_small_, L"last 5 minutes", sub_rect, DT_RIGHT, theme.text2);

        const RECT& plot = rc_plot_;
        const int plot_height = plot.bottom - plot.top;

        /* Default axis is 0..400 (100 per grid line); larger values step up
           adaptively to 800, 1000, 2000, ... while keeping five ticks. */
        int raw_max = std::max(0, stats.current_apm);
        for (int value : samples)
            raw_max = std::max(raw_max, value);
        static const int kSteps[] = { 100, 200, 250, 500, 1000, 2000, 2500, 5000 };
        int step = kSteps[sizeof(kSteps) / sizeof(kSteps[0]) - 1];
        for (int candidate : kSteps) {
            if (static_cast<int64_t>(candidate) * 4 >= raw_max) {
                step = candidate;
                break;
            }
        }
        const int y_max = step * 4;

        const COLORREF grid_color = blend_color(theme.card, theme.border, 0.85);
        for (int i = 0; i <= 4; ++i) {
            int y = plot.bottom - MulDiv(plot_height, i, 4);
            if (y > plot.bottom - s(1))
                y = plot.bottom - s(1);
            canvas.fill_rect(plot.left, y, plot.right, y + s(1), grid_color);
            RECT tick_rect{ rc_graph_.left + s(8), y - s(8), plot.left - s(6), y + s(8) };
            canvas.text(font_small_, std::to_wstring(step * i), tick_rect, DT_RIGHT, theme.text2);
        }

        if (samples.empty()) {
            RECT empty_rect = plot;
            canvas.text(font_small_, L"Collecting activity...", empty_rect, DT_CENTER, theme.text2);
        } else {
            const int count = static_cast<int>(samples.size());
            const int slots = static_cast<int>(ApmEngine::kDefaultMaxSamples);
            const int plot_width = plot.right - plot.left;
            const int divisor = std::max(1, slots - 1);

            std::vector<POINT> points;
            points.reserve(static_cast<size_t>(count));
            for (int i = 0; i < count; ++i) {
                const int offset = count - 1 - i;
                int x = plot.right - static_cast<int>(std::lround(
                    static_cast<double>(offset) * plot_width / divisor));
                if (x < plot.left)
                    x = plot.left;
                int y = plot.bottom - static_cast<int>(std::lround(
                    static_cast<double>(samples[static_cast<size_t>(i)]) * plot_height / y_max));
                y = std::clamp(y, static_cast<int>(plot.top) + s(1),
                               static_cast<int>(plot.bottom) - s(1));
                points.push_back(POINT{ x, y });
            }

            canvas.sync_gdi();
            HDC dc = canvas.dc();
            if (count >= 2) {
                std::vector<POINT> area;
                area.reserve(points.size() + 2);
                area.push_back(POINT{ points.front().x, plot.bottom });
                for (const POINT& point : points)
                    area.push_back(point);
                area.push_back(POINT{ points.back().x, plot.bottom });

                HBRUSH fill_brush = CreateSolidBrush(blend_color(theme.card, theme.accent, 0.15));
                HGDIOBJ old_brush = SelectObject(dc, fill_brush);
                HGDIOBJ old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
                Polygon(dc, area.data(), static_cast<int>(area.size()));
                SelectObject(dc, old_pen);
                SelectObject(dc, old_brush);
                DeleteObject(fill_brush);

                HPEN line_pen = CreatePen(PS_SOLID, std::max(1, s(2)), theme.accent);
                old_pen = SelectObject(dc, line_pen);
                Polyline(dc, points.data(), count);
                SelectObject(dc, old_pen);
                DeleteObject(line_pen);
            }

            const int radius = std::max(2, s(3));
            HBRUSH dot_brush = CreateSolidBrush(theme.accent);
            HGDIOBJ old_brush = SelectObject(dc, dot_brush);
            HGDIOBJ old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
            const POINT& last = points.back();
            Ellipse(dc, last.x - radius, last.y - radius, last.x + radius + 1, last.y + radius + 1);
            SelectObject(dc, old_pen);
            SelectObject(dc, old_brush);
            DeleteObject(dot_brush);
        }
    }

    // Hardware card.
    canvas.boxed(rc_hardware_.left, rc_hardware_.top, rc_hardware_.right, rc_hardware_.bottom, s(12),
                 theme.card, theme.border);
    {
        const int left = rc_hardware_.left + s(14);
        const int right = rc_hardware_.right - s(14);
        const int top = rc_hardware_.top;
        const int bottom = rc_hardware_.bottom;
        RECT title{ left, top, left + s(70), bottom };
        canvas.text(font_section_, L"Hardware", title, DT_LEFT, theme.text);

        const HardwareReading& hardware = app_->hardware();
        struct HardwareMetric {
            const wchar_t* label;
            std::wstring value;
            bool available;
        };
        const HardwareMetric metrics[6] = {
            { L"CPU temp", hardware.cpu_temp_available
                               ? format_temperature(hardware.cpu_temp_deci_c) : L"--",
              hardware.cpu_temp_available },
            { L"GPU temp", hardware.gpu_temp_available
                               ? format_temperature(hardware.gpu_temp_deci_c) : L"--",
              hardware.gpu_temp_available },
            { L"CPU usage", hardware.cpu_usage_available
                                ? format_percent(hardware.cpu_usage_percent) : L"--",
              hardware.cpu_usage_available },
            { L"GPU usage", hardware.gpu_usage_available
                                ? format_percent(hardware.gpu_usage_percent) : L"--",
              hardware.gpu_usage_available },
            { L"RAM usage", hardware.ram_usage_available
                                ? format_percent(hardware.ram_usage_percent) : L"--",
              hardware.ram_usage_available },
            { L"VRAM usage", hardware.vram_usage_available
                                 ? format_percent(hardware.vram_usage_percent) : L"--",
              hardware.vram_usage_available },
        };
        const int metrics_left = left + s(82);
        const int cell_width = (right - metrics_left) / 6;
        for (int i = 0; i < 6; ++i) {
            const int cell_left = metrics_left + i * cell_width;
            const int cell_right = cell_left + cell_width - s(6);
            RECT label_rect{ cell_left, top + s(8), cell_right, top + s(26) };
            RECT value_rect{ cell_left, top + s(27), cell_right, top + s(52) };
            canvas.text(font_small_, metrics[i].label, label_rect, DT_LEFT, theme.text2);
            canvas.text(font_metric_, metrics[i].value, value_rect, DT_LEFT,
                        metrics[i].available ? theme.accent : theme.text2);
        }
    }

    // Overlay controls.
    draw_button(rc_overlay_box_, L"Box overlay", ID_OVERLAY_BOX, false, settings.overlay_box);
    draw_button(rc_click_through_, L"Click-through", ID_CLICK_THROUGH, false,
                settings.overlay_click_through);
    draw_button(rc_anchor_,
                std::wstring(L"Anchor: ") + overlay_anchor_name(settings.overlay_anchor),
                ID_ANCHOR, false, false);
    draw_button(rc_overlay_, settings.overlay_visible ? L"Hide overlay" : L"Show overlay",
                ID_OVERLAY, false, false);

    // Overlay items card.
    canvas.boxed(rc_overlay_items_.left, rc_overlay_items_.top, rc_overlay_items_.right,
                 rc_overlay_items_.bottom, s(12), theme.card, theme.border);
    {
        RECT title{ rc_overlay_items_.left + s(14), rc_overlay_items_.top + s(12),
                    rc_overlay_reset_.left - s(4), rc_overlay_items_.top + s(32) };
        canvas.text(font_section_, L"Overlay items", title, DT_LEFT, theme.text);
        canvas.text(font_small_bold_, L"Reset", rc_overlay_reset_, DT_RIGHT,
                    hover_id_ == ID_OVERLAY_RESET ? theme.accent : theme.text2);

        const OverlayLayout& layout = settings.overlay_layout;
        if (drag_overlay_active_ && drag_overlay_index_ >= 0 &&
            drag_overlay_index_ < kOverlayItemCount) {
            const RECT& drag_row = rc_overlay_row_[drag_overlay_index_];
            canvas.round_fill(drag_row.left - s(2), drag_row.top - s(1),
                              drag_row.right + s(2), drag_row.bottom + s(1), s(5),
                              blend_color(theme.card, theme.accent, 0.20));
        }
        for (int i = 0; i < kOverlayItemCount; ++i) {
            const OverlayItem item = layout.order[static_cast<size_t>(i)];
            const bool enabled = overlay_item_enabled(layout, item);
            const RECT& row = rc_overlay_row_[i];
            const int toggle_id = ID_OVERLAY_TOGGLE_BASE + i;
            const bool toggle_hover = hover_id_ == toggle_id;
            const int box = s(14);
            const int box_x = row.left + s(2);
            const int box_y = row.top + (row.bottom - row.top - box) / 2;
            const COLORREF fill =
                enabled ? theme.accent : (toggle_hover ? theme.hover : theme.control);
            const COLORREF edge =
                enabled ? theme.accent
                        : (toggle_hover ? blend_color(theme.border, theme.text2, 0.45)
                                        : theme.border);
            canvas.boxed(box_x, box_y, box_x + box, box_y + box, s(4), fill, edge);
            if (enabled) {
                canvas.sync_gdi();
                HPEN pen = CreatePen(PS_SOLID, std::max(1, s(2)), theme.on_accent);
                HGDIOBJ old_pen = SelectObject(canvas.dc(), pen);
                MoveToEx(canvas.dc(), box_x + s(3), box_y + s(7), nullptr);
                LineTo(canvas.dc(), box_x + s(6), box_y + s(10));
                LineTo(canvas.dc(), box_x + s(11), box_y + s(4));
                SelectObject(canvas.dc(), old_pen);
                DeleteObject(pen);
            }
            RECT number_rect{ row.left + s(22), row.top, row.left + s(38), row.bottom };
            canvas.text(font_small_, std::to_wstring(i + 1), number_rect, DT_RIGHT, theme.text2);
            RECT label{ row.left + s(44), row.top, rc_overlay_up_[i].left - s(4), row.bottom };
            canvas.text(font_body_, overlay_item_name(item), label, DT_LEFT,
                        enabled ? theme.text : theme.text2);

            auto draw_arrow = [&](const RECT& rect, int id, const wchar_t* glyph, bool can_move) {
                const bool hover = can_move && hover_id_ == id;
                const bool down = can_move && pressed_id_ == id;
                const COLORREF fill =
                    !can_move ? blend_color(theme.card, theme.border, 0.35)
                              : (down ? theme.pressed : (hover ? theme.hover : theme.control));
                const COLORREF edge =
                    can_move && (hover || down) ? blend_color(theme.border, theme.text2, 0.35)
                                                : theme.border;
                const COLORREF glyph_color =
                    can_move ? theme.text : blend_color(theme.card, theme.text2, 0.45);
                canvas.boxed(rect.left, rect.top, rect.right, rect.bottom, s(5), fill, edge);
                canvas.text(font_small_bold_, glyph, rect, DT_CENTER, glyph_color);
            };
            draw_arrow(rc_overlay_up_[i], ID_OVERLAY_UP_BASE + i, L"\u25B2", i > 0);
            draw_arrow(rc_overlay_down_[i], ID_OVERLAY_DOWN_BASE + i, L"\u25BC",
                       i + 1 < kOverlayItemCount);
        }
        if (drag_overlay_active_ && drag_overlay_index_ >= 0 &&
            drag_overlay_target_ >= 0 && drag_overlay_index_ < kOverlayItemCount &&
            drag_overlay_target_ < kOverlayItemCount &&
            drag_overlay_target_ != drag_overlay_index_) {
            const int marker_y = drag_overlay_target_ < drag_overlay_index_
                                     ? rc_overlay_row_[drag_overlay_target_].top
                                     : rc_overlay_row_[drag_overlay_target_].bottom;
            canvas.fill_rect(rc_overlay_items_.left + s(14), marker_y - s(1),
                             rc_overlay_items_.right - s(14), marker_y + s(1),
                             theme.accent);
        }
    }

    // Options card.
    canvas.boxed(rc_options_.left, rc_options_.top, rc_options_.right, rc_options_.bottom, s(12),
                 theme.card, theme.border);
    {
        RECT title{ rc_options_.left + s(14), rc_options_.top + s(10),
                    rc_options_.right - s(14), rc_options_.top + s(28) };
        canvas.text(font_section_, L"Options", title, DT_LEFT, theme.text);
        if (app_->elevated()) {
            canvas.boxed(rc_admin_.left, rc_admin_.top, rc_admin_.right, rc_admin_.bottom, s(6),
                         blend_color(theme.card, theme.accent, theme.dark ? 0.18f : 0.10f),
                         blend_color(theme.card, theme.accent, 0.45f));
            canvas.text(font_small_bold_, L"\u2713 Running as administrator", rc_admin_,
                        DT_CENTER, theme.accent);
        } else {
            const bool admin_hover = hover_id_ == ID_ADMIN;
            const bool admin_down = pressed_id_ == ID_ADMIN;
            canvas.boxed(rc_admin_.left, rc_admin_.top, rc_admin_.right, rc_admin_.bottom, s(6),
                         admin_down ? theme.pressed : (admin_hover ? theme.hover : theme.control),
                         (admin_hover || admin_down) ? blend_color(theme.border, theme.text2, 0.35)
                                                     : theme.border);
            canvas.text(font_small_bold_, L"Run as administrator", rc_admin_, DT_CENTER,
                        theme.text);
        }
        const int left_col_x = rc_options_.left + s(14);
        const int left_col_right = left_col_x + s(292);
        const int right_col_x = rc_options_.right - s(14) - s(230);
        const int right_col_right = rc_options_.right - s(14);
        RECT tracking_head{ left_col_x, rc_options_.top + s(44), left_col_right,
                            rc_options_.top + s(58) };
        RECT overlay_head{ right_col_x, rc_options_.top + s(44), right_col_right,
                           rc_options_.top + s(58) };
        canvas.text(font_small_bold_, L"TRACKING", tracking_head, DT_LEFT, theme.text2);
        canvas.text(font_small_bold_, L"OVERLAY", overlay_head, DT_LEFT, theme.text2);
        const int divider_x = left_col_right + s(13);
        canvas.fill_rect(divider_x, rc_options_.top + s(44), divider_x + s(1),
                         rc_options_.top + s(140), theme.border);

        struct CheckDef {
            const wchar_t* label;
            int id;
            bool checked;
        };
        const CheckDef checks[4] = {
            { L"Keyboard", ID_CHECK_KEYBOARD, settings.count_keyboard },
            { L"Mouse clicks", ID_CHECK_MOUSE, settings.count_mouse },
            { L"Ignore injected", ID_CHECK_INJECTED, settings.ignore_injected },
            { L"Start with Windows", ID_CHECK_STARTUP, app_->startup_enabled_live() },
        };
        for (int i = 0; i < 4; ++i) {
            const RECT& row = rc_check_[i];
            const int id = checks[i].id;
            const bool hover = hover_id_ == id;
            const bool checked = checks[i].checked;
            const int box = s(14);
            const int box_x = row.left + s(2);
            const int box_y = row.top + (row.bottom - row.top - box) / 2;
            const COLORREF fill = checked ? theme.accent : (hover ? theme.hover : theme.control);
            const COLORREF edge =
                checked ? theme.accent
                        : (hover ? blend_color(theme.border, theme.text2, 0.45) : theme.border);
            canvas.boxed(box_x, box_y, box_x + box, box_y + box, s(4), fill, edge);
            if (checked) {
                canvas.sync_gdi();
                HPEN pen = CreatePen(PS_SOLID, std::max(1, s(2)), theme.on_accent);
                HGDIOBJ old_pen = SelectObject(canvas.dc(), pen);
                MoveToEx(canvas.dc(), box_x + s(3), box_y + s(7), nullptr);
                LineTo(canvas.dc(), box_x + s(6), box_y + s(10));
                LineTo(canvas.dc(), box_x + s(11), box_y + s(4));
                SelectObject(canvas.dc(), old_pen);
                DeleteObject(pen);
            }
            RECT label{ box_x + box + s(7), row.top, row.right, row.bottom };
            canvas.text(font_body_, checks[i].label, label, DT_LEFT, theme.text);
        }

        auto draw_slider = [&](int id, const RECT& track, const std::wstring& label,
                               int value, int minimum, int maximum) {
            RECT label_rect{ track.left, track.top - s(22), track.right, track.top - s(6) };
            canvas.text(font_body_, label, label_rect, DT_LEFT, theme.text);
            canvas.text(font_small_bold_, std::to_wstring(value) + L"%", label_rect, DT_RIGHT,
                        theme.text2);

            const int radius_track = (track.bottom - track.top) / 2;
            canvas.round_fill(track.left, track.top, track.right, track.bottom, radius_track,
                              blend_color(theme.card, theme.track, theme.dark ? 0.42 : 0.55));

            const double fraction = static_cast<double>(value - minimum) /
                                    static_cast<double>(maximum - minimum);
            const int track_width = track.right - track.left;
            const int thumb_x = track.left + static_cast<int>(std::lround(fraction * track_width));
            if (thumb_x > track.left) {
                canvas.round_fill(track.left, track.top, thumb_x, track.bottom, radius_track,
                                  theme.accent);
            }
            const int center_y = (track.top + track.bottom) / 2;
            const bool active = hover_id_ == id || drag_slider_ == id;
            const int radius = active ? s(7) : s(6);
            canvas.round_fill(thumb_x - radius, center_y - radius,
                              thumb_x + radius, center_y + radius, radius, theme.accent);
        };
        draw_slider(ID_SLIDER_OPACITY, rc_opacity_track_, L"Overlay opacity",
                    settings.overlay_opacity, kOverlayOpacityMin, kOverlayOpacityMax);
        draw_slider(ID_SLIDER_SCALE, rc_scale_track_, L"Overlay size",
                    settings.overlay_scale, kOverlayScaleMin, kOverlayScaleMax);

        const bool idle_hover = hover_id_ == ID_IDLE_TIMEOUT;
        const bool idle_down = pressed_id_ == ID_IDLE_TIMEOUT;
        canvas.boxed(rc_idle_timeout_.left, rc_idle_timeout_.top, rc_idle_timeout_.right,
                     rc_idle_timeout_.bottom, s(6),
                     idle_down ? theme.pressed : (idle_hover ? theme.hover : theme.control),
                     (idle_hover || idle_down) ? blend_color(theme.border, theme.text2, 0.35)
                                               : theme.border);
        RECT idle_label{ rc_idle_timeout_.left + s(8), rc_idle_timeout_.top,
                         rc_idle_timeout_.right - s(48), rc_idle_timeout_.bottom };
        RECT idle_value{ rc_idle_timeout_.right - s(48), rc_idle_timeout_.top,
                         rc_idle_timeout_.right - s(8), rc_idle_timeout_.bottom };
        canvas.text(font_small_, L"Auto-end idle session", idle_label, DT_LEFT, theme.text);
        canvas.text(font_small_bold_,
                    std::to_wstring(settings.session_idle_seconds) + L" s",
                    idle_value, DT_RIGHT, theme.accent);
    }

    // Records card.
    canvas.boxed(rc_records_.left, rc_records_.top, rc_records_.right, rc_records_.bottom, s(12),
                 theme.card, theme.border);
    {
        const int left = rc_records_.left + s(14);
        const int right = rc_records_.right - s(14);
        const int top = rc_records_.top;
        const int width = right - left;

        RECT title{ left, top + s(12), rc_clear_.left - s(4), top + s(32) };
        canvas.text(font_section_, L"Records", title, DT_LEFT, theme.text);

        const bool has_records = !history.empty();
        const bool can_clear = app_->has_archived_history();
        canvas.text(font_small_bold_, L"Clear", rc_clear_, DT_RIGHT,
                    can_clear ? (hover_id_ == ID_CLEAR ? theme.accent : theme.text2)
                              : blend_color(theme.card, theme.text2, 0.4));

        if (!has_records) {
            RECT empty_title{ left, top + s(96), right, top + s(116) };
            RECT empty_hint{ left, top + s(120), right, top + s(136) };
            canvas.text(font_body_, L"No records yet", empty_title, DT_CENTER, theme.text2);
            canvas.text(font_small_,
                        L"Saved after " + std::to_wstring(settings.session_idle_seconds) +
                            L" s idle",
                        empty_hint, DT_CENTER, blend_color(theme.card, theme.text2, 0.7));
        } else {
            const RecordsSummary& records = last_records_summary_;

            // Best peak with the app and date that set it.
            const std::wstring peak_text = std::to_wstring(records.best_peak_apm);
            const int peak_width = std::min(
                width, static_cast<int>(canvas.text_size(font_record_, peak_text).cx) + s(4));
            RECT peak_value{ left, top + s(36), left + peak_width, top + s(80) };
            canvas.text(font_record_, peak_text, peak_value, DT_LEFT, theme.accent);
            const int app_left = peak_value.right + s(8);
            const int app_width = std::max(0, right - app_left);
            RECT peak_app_rect{ app_left, top + s(42), right, top + s(58) };
            RECT peak_date{ app_left, top + s(62), right, top + s(78) };
            canvas.text(font_small_bold_,
                        fit_text_to_width(canvas, font_small_bold_,
                                          widen_utf8(app_display_text(records.best_peak_app)),
                                          app_width),
                        peak_app_rect, DT_LEFT, theme.text);
            canvas.text(font_small_, format_local_datetime(records.best_peak_start_unix),
                        peak_date, DT_LEFT, theme.text2);

            // Per-session average and maximum CPU / GPU temperatures in fixed
            // aligned columns so both rows line up regardless of digit widths.
            const int name_col_width = std::max(
                static_cast<int>(canvas.text_size(font_small_bold_, L"CPU").cx),
                static_cast<int>(canvas.text_size(font_small_bold_, L"GPU").cx));
            const int avg_label_width =
                static_cast<int>(canvas.text_size(font_small_, L"avg").cx);
            const int max_label_width =
                static_cast<int>(canvas.text_size(font_small_, L"max").cx);
            const int temp_slot_width =
                static_cast<int>(canvas.text_size(font_metric_, L"100\u00B0C").cx);
            const int name_x = left;
            const int avg_label_x = left + name_col_width + s(6);
            const int avg_value_x = avg_label_x + avg_label_width + s(4);
            const int max_label_x = avg_value_x + temp_slot_width + s(8);
            const int max_value_x = max_label_x + max_label_width + s(4);
            auto draw_temp_line = [&](int row_top, const wchar_t* who, int avg,
                                      int max) {
                const int row_bottom = row_top + s(16);
                auto put = [&](const UiFont& font, const std::wstring& text, int x,
                               int width, UINT format, COLORREF color, int dy) {
                    RECT rect{ x, row_top + dy, x + width, row_bottom + dy };
                    canvas.text(font, text, rect, format, color);
                };
                /* Different sizes/bold weights center on slightly different
                   baselines; nudge the small name up and the muted labels down
                   so CPU/GPU, avg/max and the 13 px values share one line. */
                put(font_small_bold_, who, name_x, name_col_width, DT_LEFT,
                    theme.text, -s(1));
                put(font_small_, L"avg", avg_label_x, avg_label_width, DT_LEFT,
                    theme.text2, s(1));
                put(font_metric_, avg > 0 ? format_temperature(avg) : L"--",
                    avg_value_x, temp_slot_width, DT_RIGHT,
                    avg > 0 ? theme.accent : theme.text2, 0);
                put(font_small_, L"max", max_label_x, max_label_width, DT_LEFT,
                    theme.text2, s(1));
                put(font_metric_, max > 0 ? format_temperature(max) : L"--",
                    max_value_x, temp_slot_width, DT_RIGHT,
                    max > 0 ? theme.accent : theme.text2, 0);
            };
            draw_temp_line(top + s(86), L"CPU", records.avg_cpu_temp_deci_c,
                           records.max_cpu_temp_deci_c);
            draw_temp_line(top + s(102), L"GPU", records.avg_gpu_temp_deci_c,
                           records.max_gpu_temp_deci_c);

            canvas.fill_rect(left, top + s(128), right, top + s(129),
                             blend_color(theme.card, theme.border, 0.7));

            // Last 7 days activity chart.
            RECT chart_title{ left, top + s(138), right - s(70), top + s(152) };
            canvas.text(font_small_, L"Last 7 days", chart_title, DT_LEFT, theme.text2);
            RECT chart_total{ left, top + s(138), right, top + s(152) };
            canvas.text(font_small_, format_with_commas(records.week_actions),
                        chart_total, DT_CENTER, theme.text2);

            const int bar_gap = s(6);
            const int bar_width =
                (width - bar_gap * (kRecordsActivityDays - 1)) / kRecordsActivityDays;
            const int chart_top = top + s(160);
            const int chart_bottom = top + s(238);
            int64_t max_actions = 0;
            for (int64_t value : records.daily_actions)
                max_actions = std::max(max_actions, value);
            static const wchar_t* const kDayInitials[7] = {
                L"S", L"M", L"T", L"W", L"T", L"F", L"S"
            };
            for (int i = 0; i < kRecordsActivityDays; ++i) {
                const int x = left + i * (bar_width + bar_gap);
                const int64_t actions = records.daily_actions[static_cast<size_t>(i)];
                if (actions > 0 && max_actions > 0) {
                    const int max_height = chart_bottom - chart_top;
                    int height = static_cast<int>(std::lround(
                        static_cast<double>(actions) * max_height /
                        static_cast<double>(max_actions)));
                    height = std::clamp(height, s(3), max_height);
                    const COLORREF color = i == kRecordsActivityDays - 1
                        ? theme.accent : blend_color(theme.card, theme.accent, 0.45);
                    canvas.round_fill(x, chart_bottom - height, x + bar_width, chart_bottom,
                                      s(3), color);
                } else {
                    canvas.round_fill(x, chart_bottom - s(2), x + bar_width, chart_bottom,
                                      s(1), blend_color(theme.card, theme.border, 0.9));
                }
                const int weekday = std::clamp(
                    records.daily_weekdays[static_cast<size_t>(i)], 0, 6);
                RECT day_rect{ x, top + s(240), x + bar_width, top + s(254) };
                canvas.text(font_small_, kDayInitials[weekday], day_rect, DT_CENTER,
                            i == kRecordsActivityDays - 1 ? theme.text : theme.text2);
            }
        }
    }

    } else {
        // History view: summary header + scrollable session list.
        const RecordsSummary& records = last_records_summary_;
        const bool has_records = !history.empty();

        canvas.boxed(rc_history_summary_.left, rc_history_summary_.top,
                     rc_history_summary_.right, rc_history_summary_.bottom, s(12),
                     theme.card, theme.border);
        {
            const int left = rc_history_summary_.left + s(14);
            const int right = rc_history_summary_.right - s(14);
            const int top = rc_history_summary_.top;
            if (has_records) {
                RECT label{ left, top + s(12), left + s(140), top + s(28) };
                canvas.text(font_small_, L"Best peak", label, DT_LEFT, theme.text2);
                const std::wstring peak_text = std::to_wstring(records.best_peak_apm);
                const int peak_width = std::min(
                    s(160),
                    static_cast<int>(canvas.text_size(font_record_, peak_text).cx) + s(4));
                RECT peak_value{ left, top + s(26), left + peak_width, top + s(74) };
                canvas.text(font_record_, peak_text, peak_value, DT_LEFT, theme.accent);
                const int chart_left = right - s(206);
                const int app_left = peak_value.right + s(8);
                const int app_width = std::max(0, chart_left - s(14) - app_left);
                RECT app_rect{ app_left, top + s(36), chart_left - s(14), top + s(54) };
                RECT date_rect{ app_left, top + s(56), chart_left - s(14), top + s(74) };
                canvas.text(font_small_bold_,
                            fit_text_to_width(canvas, font_small_bold_,
                                              widen_utf8(app_display_text(records.best_peak_app)),
                                              app_width),
                            app_rect, DT_LEFT, theme.text);
                canvas.text(font_small_, format_local_datetime(records.best_peak_start_unix),
                            date_rect, DT_LEFT, theme.text2);

                RECT chart_title{ chart_left, top + s(12), chart_left + s(80), top + s(26) };
                RECT chart_total{ chart_left, top + s(12), right, top + s(26) };
                canvas.text(font_small_, L"7 days", chart_title, DT_LEFT, theme.text2);
                canvas.text(font_small_, format_with_commas(records.week_actions), chart_total,
                            DT_RIGHT, theme.text2);
                const int bar_gap = s(5);
                const int chart_width = right - chart_left;
                const int bar_width = std::max(
                    1, (chart_width - bar_gap * (kRecordsActivityDays - 1)) /
                           kRecordsActivityDays);
                const int chart_top = top + s(34);
                const int chart_bottom = top + s(70);
                int64_t max_actions = 0;
                for (int64_t value : records.daily_actions)
                    max_actions = std::max(max_actions, value);
                static const wchar_t* const kDayInitials[7] = {
                    L"S", L"M", L"T", L"W", L"T", L"F", L"S"
                };
                for (int i = 0; i < kRecordsActivityDays; ++i) {
                    const int x = chart_left + i * (bar_width + bar_gap);
                    const int64_t actions = records.daily_actions[static_cast<size_t>(i)];
                    if (actions > 0 && max_actions > 0) {
                        const int max_height = chart_bottom - chart_top;
                        int height = static_cast<int>(std::lround(
                            static_cast<double>(actions) * max_height /
                            static_cast<double>(max_actions)));
                        height = std::clamp(height, s(3), max_height);
                        const COLORREF color = i == kRecordsActivityDays - 1
                            ? theme.accent : blend_color(theme.card, theme.accent, 0.45);
                        canvas.round_fill(x, chart_bottom - height, x + bar_width,
                                          chart_bottom, s(2), color);
                    } else {
                        canvas.round_fill(x, chart_bottom - s(2), x + bar_width, chart_bottom,
                                          s(1), blend_color(theme.card, theme.border, 0.9));
                    }
                    const int weekday = std::clamp(
                        records.daily_weekdays[static_cast<size_t>(i)], 0, 6);
                    RECT day_rect{ x, top + s(74), x + bar_width, top + s(88) };
                    canvas.text(font_small_, kDayInitials[weekday], day_rect, DT_CENTER,
                                i == kRecordsActivityDays - 1 ? theme.text : theme.text2);
                }
            } else {
                RECT empty_rect{ left, top + s(32), right, top + s(60) };
                canvas.text(font_body_, L"No sessions yet", empty_rect, DT_CENTER, theme.text2);
            }
        }

        canvas.boxed(rc_history_list_.left, rc_history_list_.top, rc_history_list_.right,
                     rc_history_list_.bottom, s(12), theme.card, theme.border);
        {
            const int left = rc_history_list_.left + s(14);
            const int right = rc_history_list_.right - s(14);
            const int top = rc_history_list_.top;
            RECT list_title{ left, top + s(10), left + s(120), top + s(30) };
            canvas.text(font_section_, L"Sessions", list_title, DT_LEFT, theme.text);
            RECT count_rect{ left + s(78), top + s(10), rc_history_clear_.left - s(8),
                             top + s(30) };
            canvas.text(font_small_, std::to_wstring(history.size()), count_rect, DT_LEFT,
                        theme.text2);
            const bool can_clear = app_->has_archived_history();
            canvas.text(font_small_bold_, L"Clear", rc_history_clear_, DT_RIGHT,
                        can_clear ? (hover_id_ == ID_CLEAR ? theme.accent : theme.text2)
                                  : blend_color(theme.card, theme.text2, 0.4));

            clamp_history_state();
            if (history.empty()) {
                RECT empty_hint{ left, top + s(240), right, top + s(258) };
                canvas.text(font_small_, L"Sessions save automatically after idle", empty_hint,
                            DT_CENTER, blend_color(theme.card, theme.text2, 0.7));
            } else {
                const int row_left = left;
                const int row_right = history_row_right();
                const int rows_top = history_rows_top();
                const int row_h = history_row_height();
                const int pitch = row_h + history_row_gap();
                const int selected_row = history_selection();
                for (int row = 0; row < history_visible_rows_; ++row) {
                    const int pos = history_scroll_ + row;
                    if (pos >= static_cast<int>(history.size()))
                        break;
                    const int index = static_cast<int>(history.size()) - 1 - pos;
                    const SessionRecord& record = history[static_cast<size_t>(index)];
                    const bool live = app_->history_entry_is_live(static_cast<size_t>(index));
                    const bool selected = selected_row == index;
                    const int rtop = rows_top + row * pitch;
                    const int rbottom = rtop + row_h;
                    canvas.boxed(row_left, rtop, row_right, rbottom, s(8),
                                 selected ? blend_color(theme.card, theme.accent, 0.10)
                                          : theme.control,
                                 selected ? theme.accent : theme.border);
                    const std::wstring app_text = widen_utf8(app_display_text(record.app));
                    const std::wstring date_text = format_local_datetime(record.start_unix);
                    const int date_w =
                        static_cast<int>(canvas.text_size(font_small_, date_text).cx);
                    RECT date_rect{ row_right - s(10) - date_w - s(4), rtop + s(6),
                                    row_right - s(10), rtop + s(22) };
                    canvas.text(font_small_, date_text, date_rect, DT_RIGHT, theme.text2);
                    int app_right = static_cast<int>(date_rect.left) - s(8);
                    if (live) {
                        const int badge_w = s(32);
                        const int badge_l = app_right - badge_w;
                        if (badge_l > row_left + s(10)) {
                            RECT badge{ badge_l, rtop + s(6), app_right, rtop + s(20) };
                            canvas.round_fill(badge.left, badge.top, badge.right, badge.bottom,
                                              s(4), theme.accent);
                            canvas.text(font_small_bold_, L"LIVE", badge, DT_CENTER,
                                        theme.on_accent);
                            app_right = badge_l - s(6);
                        }
                    }
                    const int app_w = std::max(0, app_right - (row_left + s(10)));
                    RECT app_rect{ row_left + s(10), rtop + s(5), app_right, rtop + s(22) };
                    canvas.text(font_small_bold_,
                                fit_text_to_width(canvas, font_small_bold_, app_text, app_w),
                                app_rect, DT_LEFT, theme.text);
                    RECT duration_rect{ row_left + s(10), rtop + s(28), row_left + s(120),
                                        rtop + s(46) };
                    canvas.text(font_small_, format_duration(record.duration_ms), duration_rect,
                                DT_LEFT, theme.text2);
                    const std::wstring avg_text =
                        L"Avg " + std::to_wstring(record.average_apm);
                    const std::wstring peak_text =
                        L"Peak " + std::to_wstring(record.peak_apm);
                    const int peak_w =
                        static_cast<int>(canvas.text_size(font_small_, peak_text).cx);
                    RECT peak_rect{ row_right - s(10) - peak_w - s(2), rtop + s(27),
                                    row_right - s(10), rtop + s(45) };
                    canvas.text(font_small_, peak_text, peak_rect, DT_RIGHT, theme.text2);
                    RECT avg_rect{ peak_rect.left - s(98), rtop + s(25),
                                   peak_rect.left - s(10), rtop + s(45) };
                    canvas.text(font_metric_, avg_text, avg_rect, DT_RIGHT, theme.accent);
                }
                if (static_cast<int>(history.size()) > history_visible_rows_) {
                    const int track_x1 = rc_history_list_.right - s(14);
                    const int track_x0 = track_x1 - s(6);
                    const int track_top = rows_top;
                    const int track_bottom = rc_history_list_.bottom - s(12);
                    const int track_h = track_bottom - track_top;
                    canvas.round_fill(track_x0, track_top, track_x1, track_bottom, s(3),
                                      blend_color(theme.card, theme.border, 0.7));
                    const int thumb_h = std::max(
                        s(24), MulDiv(track_h, history_visible_rows_,
                                      static_cast<int>(history.size())));
                    const int max_scroll = history_max_scroll();
                    const int thumb_y =
                        track_top + (max_scroll > 0
                                         ? MulDiv(track_h - thumb_h, history_scroll_, max_scroll)
                                         : 0);
                    canvas.round_fill(track_x0, thumb_y, track_x1, thumb_y + thumb_h, s(3),
                                      theme.accent);
                }
            }
        }

        canvas.boxed(rc_history_detail_.left, rc_history_detail_.top, rc_history_detail_.right,
                     rc_history_detail_.bottom, s(12), theme.card, theme.border);
        {
            const int left = rc_history_detail_.left + s(14);
            const int right = rc_history_detail_.right - s(14);
            const int top = rc_history_detail_.top;
            const int selected_index = history_selection();
            const bool can_delete = interactive_id(ID_HISTORY_DELETE);
            canvas.text(font_small_bold_, L"Delete", rc_history_delete_, DT_RIGHT,
                        can_delete ? (hover_id_ == ID_HISTORY_DELETE ? theme.accent : theme.text2)
                                   : blend_color(theme.card, theme.text2, 0.4));
            if (selected_index < 0) {
                RECT empty_rect{ left, top + s(44), right, top + s(72) };
                canvas.text(font_body_, L"No session selected", empty_rect, DT_CENTER,
                            theme.text2);
            } else {
                const SessionRecord& record = history[static_cast<size_t>(selected_index)];
                const bool live = app_->history_entry_is_live(static_cast<size_t>(selected_index));
                const std::wstring app_text = widen_utf8(app_display_text(record.app));
                const int app_width = std::max(
                    0, static_cast<int>(rc_history_delete_.left) - s(10) - left);
                const std::wstring shown_app =
                    fit_text_to_width(canvas, font_body_, app_text, app_width);
                RECT app_rect{ left, top + s(10), rc_history_delete_.left - s(10), top + s(28) };
                canvas.text(font_body_, shown_app, app_rect, DT_LEFT, theme.text);
                if (live) {
                    const int app_w =
                        static_cast<int>(canvas.text_size(font_body_, shown_app).cx);
                    RECT badge{ left + app_w + s(8), top + s(12),
                                left + app_w + s(8) + s(32), top + s(26) };
                    canvas.round_fill(badge.left, badge.top, badge.right, badge.bottom, s(4),
                                      theme.accent);
                    canvas.text(font_small_bold_, L"LIVE", badge, DT_CENTER, theme.on_accent);
                }
                RECT meta_rect{ left, top + s(36), right, top + s(52) };
                canvas.text(font_small_,
                            format_local_datetime(record.start_unix) + L"  \u00B7  " +
                                format_duration(record.duration_ms) + L"  \u00B7  " +
                                format_with_commas(record.keys) + L" keys  \u00B7  " +
                                format_with_commas(record.clicks) + L" clicks",
                            meta_rect, DT_LEFT, theme.text2);
                RECT metrics_rect{ left, top + s(58), right, top + s(76) };
                canvas.text(font_metric_,
                            L"Avg " + std::to_wstring(record.average_apm) + L"   Peak " +
                                std::to_wstring(record.peak_apm) + L"   10s " +
                                std::to_wstring(record.peak_10s_apm) + L"   60s " +
                                std::to_wstring(record.peak_60s_apm),
                            metrics_rect, DT_LEFT, theme.accent);
                auto temp_text = [&](int avg, int max) {
                    if (avg <= 0 && max <= 0)
                        return std::wstring(L"--");
                    return (avg > 0 ? format_temperature(avg) : std::wstring(L"--")) + L"/" +
                           (max > 0 ? format_temperature(max) : std::wstring(L"--"));
                };
                RECT temps_rect{ left, top + s(84), right, top + s(100) };
                canvas.text(font_small_,
                            L"CPU " +
                                temp_text(record.avg_cpu_temp_deci_c, record.max_cpu_temp_deci_c) +
                                L"  \u00B7  GPU " +
                                temp_text(record.avg_gpu_temp_deci_c, record.max_gpu_temp_deci_c),
                            temps_rect, DT_LEFT, theme.text2);
            }
        }
    }

    RECT footer{ s(12), s(840), s(kLogicalWidth) - s(12), s(860) };
    canvas.text(font_small_,
                L"Hotkeys: Ctrl+Shift+O overlay  \u00B7  +R end session  \u00B7  +P pause  \u00B7  +C click-through",
                footer, DT_CENTER, theme.text2);

    canvas.end(0, 0);
}

bool MainWindow::point_in(const RECT& rect, POINT pt) const
{
    return pt.x >= rect.left && pt.x < rect.right && pt.y >= rect.top && pt.y < rect.bottom;
}

bool MainWindow::interactive_id(int id) const
{
    if (id == ID_NONE)
        return false;
    if (id == ID_RESET)
        return app_ && app_->session_active();
    if (id == ID_CLEAR)
        return app_ && app_->has_archived_history();
    if (id == ID_ADMIN)
        return app_ && !app_->elevated();
    if (id == ID_HISTORY_DELETE) {
        const int selected = history_selection();
        if (!app_ || selected < 0)
            return false;
        const size_t index = static_cast<size_t>(selected);
        return index < app_->history().size() && !app_->history_entry_is_live(index);
    }
    return true;
}

int MainWindow::hit_test(POINT pt) const
{
    if (show_history_) {
        if (point_in(rc_history_clear_, pt) && interactive_id(ID_CLEAR))
            return ID_CLEAR;
        if (point_in(rc_history_delete_, pt) && interactive_id(ID_HISTORY_DELETE))
            return ID_HISTORY_DELETE;
        if (!app_)
            return ID_NONE;
        const int count = static_cast<int>(app_->history().size());
        if (count <= 0)
            return ID_NONE;
        const int scroll = std::clamp(history_scroll_, 0, std::max(0, count - history_visible_rows_));
        const int row_top = history_rows_top();
        const int row_h = history_row_height();
        const int pitch = row_h + history_row_gap();
        if (pt.x < rc_history_list_.left + s(14) || pt.x >= history_row_right() ||
            pt.y < row_top)
            return ID_NONE;
        const int row = (pt.y - row_top) / std::max(1, pitch);
        const int in_row = (pt.y - row_top) - row * pitch;
        if (row < 0 || row >= history_visible_rows_ || in_row >= row_h)
            return ID_NONE;
        const int pos = scroll + row;
        if (pos >= count)
            return ID_NONE;
        return ID_HISTORY_ROW_BASE + (count - 1 - pos);
    }
    if (point_in(rc_anchor_, pt))
        return ID_ANCHOR;
    if (point_in(rc_overlay_, pt))
        return ID_OVERLAY;
    if (point_in(rc_overlay_box_, pt))
        return ID_OVERLAY_BOX;
    if (point_in(rc_click_through_, pt))
        return ID_CLICK_THROUGH;
    if (point_in(rc_clear_, pt) && interactive_id(ID_CLEAR))
        return ID_CLEAR;
    if (point_in(rc_overlay_reset_, pt))
        return ID_OVERLAY_RESET;
    for (int i = 0; i < kOverlayItemCount; ++i) {
        if (point_in(rc_overlay_toggle_[i], pt))
            return ID_OVERLAY_TOGGLE_BASE + i;
        if (point_in(rc_overlay_up_[i], pt) && i > 0)
            return ID_OVERLAY_UP_BASE + i;
        if (point_in(rc_overlay_down_[i], pt) && i + 1 < kOverlayItemCount)
            return ID_OVERLAY_DOWN_BASE + i;
    }
    for (int i = 0; i < 4; ++i) {
        if (point_in(rc_check_[i], pt))
            return ID_CHECK_KEYBOARD + i;
    }
    if (point_in(rc_admin_, pt) && interactive_id(ID_ADMIN))
        return ID_ADMIN;
    if (point_in(rc_idle_timeout_, pt))
        return ID_IDLE_TIMEOUT;
    if (point_in(rc_opacity_hit_, pt))
        return ID_SLIDER_OPACITY;
    if (point_in(rc_scale_hit_, pt))
        return ID_SLIDER_SCALE;
    return ID_NONE;
}

void MainWindow::update_hover(POINT pt)
{
    const int id = hit_test(pt);
    if (id != hover_id_) {
        hover_id_ = id;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    if (!mouse_tracking_) {
        TRACKMOUSEEVENT track{};
        track.cbSize = sizeof(track);
        track.dwFlags = TME_LEAVE;
        track.hwndTrack = hwnd_;
        if (TrackMouseEvent(&track))
            mouse_tracking_ = true;
    }
}

void MainWindow::clear_mouse_state()
{
    pressed_id_ = ID_NONE;
    drag_slider_ = ID_NONE;
    drag_overlay_index_ = -1;
    drag_overlay_target_ = -1;
    drag_overlay_active_ = false;
    if (hwnd_)
        InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::set_slider_from_x(int id, int x, bool save)
{
    if (!app_)
        return;
    const RECT& track = id == ID_SLIDER_OPACITY ? rc_opacity_track_ : rc_scale_track_;
    const int width = std::max(1, static_cast<int>(track.right - track.left));
    const double fraction = std::clamp(static_cast<double>(x - track.left) / width, 0.0, 1.0);
    if (id == ID_SLIDER_OPACITY) {
        const int value = kOverlayOpacityMin + static_cast<int>(std::lround(
            fraction * (kOverlayOpacityMax - kOverlayOpacityMin)));
        app_->set_overlay_opacity(std::clamp(value, kOverlayOpacityMin, kOverlayOpacityMax), save);
    } else if (id == ID_SLIDER_SCALE) {
        int value = kOverlayScaleMin + static_cast<int>(std::lround(
            fraction * (kOverlayScaleMax - kOverlayScaleMin)));
        value = ((value + 2) / 5) * 5;
        app_->set_overlay_scale(std::clamp(value, kOverlayScaleMin, kOverlayScaleMax), save);
    }
    if (hwnd_)
        InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::on_mouse_down(POINT pt)
{
    const int id = hit_test(pt);
    if (id == ID_SLIDER_OPACITY || id == ID_SLIDER_SCALE) {
        drag_slider_ = id;
        SetCapture(hwnd_);
        set_slider_from_x(id, pt.x, false);
        return;
    }
    if (id >= ID_OVERLAY_TOGGLE_BASE && id < ID_OVERLAY_TOGGLE_BASE + kOverlayItemCount) {
        drag_overlay_index_ = id - ID_OVERLAY_TOGGLE_BASE;
        drag_overlay_target_ = drag_overlay_index_;
        drag_overlay_start_y_ = pt.y;
        drag_overlay_active_ = false;
    }
    if (interactive_id(id)) {
        pressed_id_ = id;
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void MainWindow::on_mouse_move(POINT pt)
{
    if (drag_slider_ != ID_NONE) {
        set_slider_from_x(drag_slider_, pt.x, false);
        return;
    }
    if (drag_overlay_index_ >= 0 && GetCapture() == hwnd_) {
        if (!drag_overlay_active_ &&
            std::abs(pt.y - drag_overlay_start_y_) >= std::max(2, s(4)))
            drag_overlay_active_ = true;
        if (drag_overlay_active_) {
            const int rows_top = rc_overlay_items_.top + s(42);
            const int pitch = std::max(1, s(22));
            const int row = static_cast<int>((pt.y - rows_top) / pitch);
            const int target = std::clamp(row, 0, kOverlayItemCount - 1);
            if (target != drag_overlay_target_) {
                drag_overlay_target_ = target;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
        }
        return;
    }
    update_hover(pt);
}

void MainWindow::on_mouse_up(POINT pt)
{
    if (drag_slider_ != ID_NONE) {
        const int id = drag_slider_;
        drag_slider_ = ID_NONE;
        if (GetCapture() == hwnd_)
            ReleaseCapture();
        set_slider_from_x(id, pt.x, true);
        update_hover(pt);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (drag_overlay_active_) {
        const int from = drag_overlay_index_;
        const int to = drag_overlay_target_;
        drag_overlay_active_ = false;
        drag_overlay_index_ = -1;
        drag_overlay_target_ = -1;
        pressed_id_ = ID_NONE;
        if (GetCapture() == hwnd_)
            ReleaseCapture();
        if (app_ && from >= 0 && to >= 0 && from != to)
            app_->move_overlay_item_to(from, to);
        update_hover(pt);
        if (hwnd_)
            InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    drag_overlay_index_ = -1;
    drag_overlay_target_ = -1;
    if (pressed_id_ != ID_NONE) {
        const int id = pressed_id_;
        pressed_id_ = ID_NONE;
        if (GetCapture() == hwnd_)
            ReleaseCapture();
        if (hit_test(pt) == id)
            activate(id);
        update_hover(pt);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void MainWindow::activate(int id)
{
    if (!app_)
        return;
    const AppSettings& settings = app_->settings();
    switch (id) {
    case ID_RESET:
        app_->reset_session();
        break;
    case ID_PAUSE:
        app_->toggle_pause();
        break;
    case ID_ANCHOR:
        app_->cycle_overlay_anchor();
        break;
    case ID_OVERLAY:
        app_->toggle_overlay();
        break;
    case ID_OVERLAY_BOX:
        app_->set_overlay_box(!settings.overlay_box);
        break;
    case ID_CLICK_THROUGH:
        app_->set_click_through(!settings.overlay_click_through);
        break;
    case ID_CLEAR:
        app_->clear_history();
        selected_history_index_ = -1;
        history_scroll_ = 0;
        break;
    case ID_TAB_NOW:
        show_history_ = false;
        break;
    case ID_TAB_HISTORY:
        show_history_ = true;
        clamp_history_state();
        break;
    case ID_IDLE_TIMEOUT: {
        static const int kValues[] = { 30, 60, 90, 120, 180, 300, 600 };
        int next = kValues[0];
        for (int value : kValues) {
            if (value > settings.session_idle_seconds) {
                next = value;
                break;
            }
        }
        app_->set_session_idle_seconds(next);
        break;
    }
    case ID_HISTORY_DELETE: {
        if (interactive_id(ID_HISTORY_DELETE)) {
            app_->remove_history_entry(static_cast<size_t>(history_selection()));
            selected_history_index_ = -1;
            clamp_history_state();
        }
        break;
    }
    case ID_CHECK_KEYBOARD:
        app_->set_count_keyboard(!settings.count_keyboard);
        break;
    case ID_CHECK_MOUSE:
        app_->set_count_mouse(!settings.count_mouse);
        break;
    case ID_CHECK_INJECTED:
        app_->set_ignore_injected(!settings.ignore_injected);
        break;
    case ID_CHECK_STARTUP:
        app_->set_startup(!app_->startup_enabled_live());
        break;
    case ID_OVERLAY_RESET:
        app_->reset_overlay_layout();
        break;
    case ID_ADMIN:
        app_->run_as_admin();
        break;
    default:
        if (id >= ID_OVERLAY_TOGGLE_BASE && id < ID_OVERLAY_TOGGLE_BASE + kOverlayItemCount) {
            const int index = id - ID_OVERLAY_TOGGLE_BASE;
            const OverlayItem item = settings.overlay_layout.order[static_cast<size_t>(index)];
            app_->set_overlay_item_enabled(item, !overlay_item_enabled(settings.overlay_layout, item));
        } else if (id >= ID_OVERLAY_UP_BASE && id < ID_OVERLAY_UP_BASE + kOverlayItemCount) {
            const int index = id - ID_OVERLAY_UP_BASE;
            const OverlayItem item = settings.overlay_layout.order[static_cast<size_t>(index)];
            app_->move_overlay_item(item, -1);
        } else if (id >= ID_OVERLAY_DOWN_BASE && id < ID_OVERLAY_DOWN_BASE + kOverlayItemCount) {
            const int index = id - ID_OVERLAY_DOWN_BASE;
            const OverlayItem item = settings.overlay_layout.order[static_cast<size_t>(index)];
            app_->move_overlay_item(item, 1);
        } else if (id >= ID_HISTORY_ROW_BASE &&
                   id < ID_HISTORY_ROW_BASE + static_cast<int>(kMaxHistoryEntries)) {
            selected_history_index_ = id - ID_HISTORY_ROW_BASE;
        }
        break;
    }
    if (hwnd_)
        InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::on_dpi_changed(int dpi, const RECT* suggested)
{
    dpi_ = dpi > 0 ? dpi : 96;
    recreate_fonts();
    layout();
    if (suggested && hwnd_) {
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    invalidate_all();
}

LRESULT CALLBACK MainWindow::window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<MainWindow*>(create->lpCreateParams);
        if (self) {
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self)
        return self->handle(msg, wparam, lparam);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT MainWindow::handle(UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == app_show_main_message()) {
        if (app_)
            app_->show_main();
        return 0;
    }
    if (msg == app_taskbar_created_message()) {
        if (app_)
            app_->on_taskbar_created();
        return 0;
    }
    if (msg == app_quit_message()) {
        if (app_)
            app_->request_quit();
        return 0;
    }

    switch (msg) {
    case WM_GETMINMAXINFO: {
        /* Lock the window to its designed outer size. Never use the current
           rect here: while iconic it is a tiny placeholder and would shrink
           the window permanently on restore. */
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        const LONG width = outer_width(dpi_);
        const LONG height = outer_height(dpi_);
        info->ptMinTrackSize.x = width;
        info->ptMinTrackSize.y = height;
        info->ptMaxTrackSize.x = width;
        info->ptMaxTrackSize.y = height;
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd_, &ps);
        RECT rect{};
        GetClientRect(hwnd_, &rect);
        paint(dc, rect.right, rect.bottom);
        EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_TIMER:
        if (wparam == 1 && app_)
            app_->on_timer();
        else if (wparam == kTrayClickTimerId && app_)
            app_->on_tray_click_timer();
        return 0;


    case WM_HOTKEY:
        if (app_)
            app_->on_hotkey(static_cast<int>(wparam));
        return 0;

    case WM_TRAYICON:
        if (app_)
            app_->on_tray_message(wparam, lparam);
        return 0;

    case WM_CLOSE:
        if (app_)
            app_->on_close_requested();
        return 0;

    case WM_DESTROY:
        if (app_)
            app_->on_main_destroyed();
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wparam && app_)
            app_->on_session_end();
        return 0;

    case WM_SETTINGCHANGE:
        if (wparam == 0 && lparam &&
            lstrcmpiW(reinterpret_cast<LPCWSTR>(lparam), L"ImmersiveColorSet") == 0) {
            if (app_)
                app_->on_system_theme_changed();
        }
        return 0;

    case WM_DPICHANGED:
        on_dpi_changed(static_cast<int>(LOWORD(wparam)), reinterpret_cast<const RECT*>(lparam));
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT && hwnd_) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd_, &pt);
            if (interactive_id(hit_test(pt)) || drag_slider_ != ID_NONE) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;

    case WM_MOUSEWHEEL:
        if (show_history_ && app_) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
            const int steps = (delta / WHEEL_DELTA) * 3;
            if (steps != 0) {
                const int before = history_scroll_;
                history_scroll_ = std::clamp(history_scroll_ - steps, 0, history_max_scroll());
                if (history_scroll_ != before)
                    InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        break;

    case WM_MOUSEMOVE: {
        POINT pt{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        on_mouse_move(pt);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        SetFocus(hwnd_);
        POINT pt{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        on_mouse_down(pt);
        return 0;
    }

    case WM_LBUTTONUP: {
        POINT pt{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        on_mouse_up(pt);
        return 0;
    }

    case WM_CAPTURECHANGED:
        clear_mouse_state();
        return 0;

    case WM_MOUSELEAVE:
        mouse_tracking_ = false;
        if (drag_slider_ == ID_NONE && pressed_id_ == ID_NONE) {
            if (hover_id_ != ID_NONE) {
                hover_id_ = ID_NONE;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
        }
        return 0;

    case WM_NCDESTROY: {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        const LRESULT result = DefWindowProcW(hwnd_, msg, wparam, lparam);
        hwnd_ = nullptr;
        mouse_tracking_ = false;
        hover_id_ = ID_NONE;
        pressed_id_ = ID_NONE;
        drag_slider_ = ID_NONE;
        has_draw_state_ = false;
        return result;
    }
    }

    return DefWindowProcW(hwnd_, msg, wparam, lparam);
}
