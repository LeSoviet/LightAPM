#include "app.h"

#include <algorithm>
#include <string>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "fps_monitor.h"
#include "fps_task.h"
#include "session.h"
#include "util.h"

namespace {

/* Input and decay are sampled every 100 ms, but the main window and overlay
   repaint at most 5 times per second: smooth enough to read the decay, calm
   enough not to flicker or spin the number. */
constexpr UINT_PTR kTickTimerId = 1;
constexpr UINT kTickIntervalMs = 100;
constexpr int64_t kUiRefreshIntervalMs = static_cast<int64_t>(kRefreshIntervalMs);
constexpr int64_t kSessionCheckpointIntervalMs = 30000;

std::wstring executable_path()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length =
            GetModuleFileNameW(nullptr, &path[0], static_cast<DWORD>(path.size()));
        if (length == 0)
            return std::wstring();
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring directory_of(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

std::wstring fps_start_error_text(DWORD error)
{
    if (error == ERROR_NO_SYSTEM_RESOURCES) {
        return L"LightAPM could not start the FPS counter because Windows has reached "
               L"its limit of active ETW tracing sessions. Close other tracing or "
               L"performance tools and try again.";
    }
    return L"LightAPM could not start the FPS counter (Windows error " +
           std::to_wstring(error) + L").";
}

bool relaunch_as_admin(bool minimized, DWORD* out_error)
{
    const std::wstring exe = executable_path();
    if (exe.empty()) {
        if (out_error)
            *out_error = ERROR_FILE_NOT_FOUND;
        return false;
    }
    std::wstring params = L"--takeover";
    if (minimized)
        params += L" --minimized";
    const std::wstring directory = directory_of(exe);

    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = exe.c_str();
    info.lpParameters = params.c_str();
    info.lpDirectory = directory.empty() ? nullptr : directory.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info)) {
        if (out_error)
            *out_error = GetLastError();
        return false;
    }
    if (info.hProcess)
        CloseHandle(info.hProcess);
    return true;
}

} // namespace

UINT app_show_main_message()
{
    static const UINT message = RegisterWindowMessageW(L"LightAPM.ShowMain");
    return message;
}

UINT app_taskbar_created_message()
{
    static const UINT message = RegisterWindowMessageW(L"TaskbarCreated");
    return message;
}

UINT app_quit_message()
{
    static const UINT message = RegisterWindowMessageW(L"LightAPM.Quit");
    return message;
}

App::~App()
{
    shutdown();
}

bool App::init(HINSTANCE instance, bool start_minimized)
{
    instance_ = instance;
    start_minimized_ = start_minimized;

    storage_ok_ = storage_init(storage_);
    if (storage_ok_) {
        storage_load_settings(storage_, settings_);
        history_ = storage_load_history(storage_);
    }
    settings_clamp(settings_);
    theme_ = load_theme();

    apply_input_flags();
    if (!input_hook_start(&input_queue_)) {
        MessageBoxW(nullptr,
                    L"LightAPM could not install the global keyboard and mouse hooks.",
                    L"LightAPM", MB_ICONERROR | MB_OK);
        return false;
    }
    hooks_started_ = true;

    engine_.reset();
    stats_ = engine_.stats();
    session_active_ = false;
    session_now_ms_ = 0;
    session_start_unix_ = 0;
    first_action_session_ms_ = 0;
    last_action_session_ms_ = 0;
    active_row_in_history_ = false;
    checkpoint_saved_ = false;
    checkpoint_dirty_ = false;
    last_checkpoint_ms_ = 0;
    app_counts_.clear();
    dominant_app_.clear();
    dominant_app_count_ = 0;
    last_tick_wall_ms_ = wall_now_ms();
    last_tooltip_ms_ = 0;
    last_ui_refresh_ms_ = 0;

    icon_big_ = LoadIconW(instance_, MAKEINTRESOURCEW(101));
    icon_small_ = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                                GetSystemMetrics(SM_CXSMICON),
                                                GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));

    main_window_.create(this, instance_);
    if (!main_window_.hwnd()) {
        input_hook_stop();
        hooks_started_ = false;
        return false;
    }
    apply_window_theme(main_window_.hwnd(), theme_);

    overlay_.create(this, instance_);

    /* Resolve the optional FPS feature before showing any window, overlay or
       tray icon: when the saved setting requires the elevated task or a UAC
       relaunch, this instance quits without flashing a window first. */
    if (settings_.overlay_show_fps) {
        if (fps_monitor_start()) {
            if (!fps_task_matches_current_exe())
                fps_task_ensure_installed();
        } else if (fps_monitor_last_error() == ERROR_ACCESS_DENIED) {
            /* Only access denied is a permissions problem worth asking about;
               --minimized startup stays silent and keeps the saved toggle. */
            if (!start_minimized_) {
                if (fps_task_matches_current_exe() && fps_task_run()) {
                    request_quit();
                    return true;
                }
                if (confirm_relaunch_as_admin()) {
                    request_quit();
                    return true;
                }
                settings_.overlay_show_fps = false;
                save_settings_now();
            }
        } else if (!start_minimized_) {
            const DWORD error = fps_monitor_last_error();
            const std::wstring message = fps_start_error_text(error);
            MessageBoxW(main_window_.hwnd(), message.c_str(), L"LightAPM",
                        MB_ICONERROR | MB_OK);
            settings_.overlay_show_fps = false;
            save_settings_now();
        }
    }

    overlay_.apply_state();
    tray_.add(main_window_.hwnd(), icon_small_ ? icon_small_ : icon_big_, L"LightAPM");
    update_tooltip(true);

    register_hotkeys();
    SetTimer(main_window_.hwnd(), kTickTimerId, kTickIntervalMs, nullptr);

    if (!start_minimized_)
        show_main();
    return true;
}

void App::shutdown()
{
    fps_monitor_stop();
    fps_available_ = false;
    fps_ = 0;
    if (!finalized_) {
        tick();
        archive_current();
        clear_session_state();
        save_settings_now();
        if (storage_ok_)
            storage_save_history(storage_, history_);
        finalized_ = true;
    }

    if (main_window_.hwnd())
        KillTimer(main_window_.hwnd(), kTickTimerId);
    unregister_hotkeys();
    if (hooks_started_) {
        input_hook_stop();
        hooks_started_ = false;
    }
    if (tray_.added())
        tray_.remove();
    overlay_.destroy();
    if (main_window_.hwnd())
        main_window_.destroy();
}

void App::request_quit()
{
    if (quitting_)
        return;
    fps_monitor_stop();
    fps_available_ = false;
    fps_ = 0;
    if (!finalized_) {
        tick();
        archive_current();
        clear_session_state();
        save_settings_now();
        if (storage_ok_)
            storage_save_history(storage_, history_);
        finalized_ = true;
    }
    quitting_ = true;

    if (main_window_.hwnd())
        KillTimer(main_window_.hwnd(), kTickTimerId);
    unregister_hotkeys();
    if (hooks_started_) {
        input_hook_stop();
        hooks_started_ = false;
    }
    if (tray_.added())
        tray_.remove();
    overlay_.destroy();
    if (main_window_.hwnd())
        main_window_.destroy();
}

void App::apply_input_flags()
{
    input_hook_set_flags(settings_.count_keyboard, settings_.count_mouse,
                         settings_.ignore_injected);
}

void App::register_hotkeys()
{
    HWND hwnd = main_window_.hwnd();
    if (!hwnd)
        return;
    const UINT mods = MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT;
    hotkeys_[0] = RegisterHotKey(hwnd, HOTKEY_TOGGLE_OVERLAY, mods, 'O') != FALSE;
    hotkeys_[1] = RegisterHotKey(hwnd, HOTKEY_RESET, mods, 'R') != FALSE;
    hotkeys_[2] = RegisterHotKey(hwnd, HOTKEY_PAUSE, mods, 'P') != FALSE;
    hotkeys_[3] = RegisterHotKey(hwnd, HOTKEY_CLICK_THROUGH, mods, 'C') != FALSE;
}

void App::unregister_hotkeys()
{
    HWND hwnd = main_window_.hwnd();
    for (int i = 0; i < 4; ++i) {
        if (hwnd && hotkeys_[i])
            UnregisterHotKey(hwnd, i + 1);
        hotkeys_[i] = false;
    }
}

void App::save_settings_now()
{
    if (storage_ok_)
        storage_save_settings(storage_, settings_);
}

bool App::startup_enabled_live() const
{
    return startup_is_enabled();
}

SessionRecord App::current_record(const ApmStats& stats) const
{
    SessionRecord record;
    const int64_t duration_ms =
        session_archived_duration_ms(first_action_session_ms_, last_action_session_ms_);
    record.start_unix = session_start_unix_;
    record.duration_ms = duration_ms;
    record.keys = stats.total_keys;
    record.clicks = stats.total_clicks;
    record.peak_apm = stats.peak_apm;
    record.peak_10s_apm = stats.peak_10s_apm;
    record.peak_60s_apm = stats.peak_60s_apm;
    record.average_apm =
        session_archived_average_apm(stats.total_keys, stats.total_clicks, duration_ms);
    record.app = dominant_app_;
    return record;
}

void App::trim_history()
{
    if (history_.size() > kMaxHistoryEntries) {
        const size_t excess = history_.size() - kMaxHistoryEntries;
        history_.erase(history_.begin(), history_.begin() + static_cast<ptrdiff_t>(excess));
    }
}

void App::update_active_record()
{
    if (!session_active_)
        return;
    const ApmStats stats = engine_.stats();
    if (stats.total_keys + stats.total_clicks <= 0)
        return;
    const SessionRecord record = current_record(stats);
    if (active_row_in_history_ && !history_.empty())
        history_.back() = record;
    else {
        history_.push_back(record);
        active_row_in_history_ = true;
    }
}

void App::archive_current(bool force_save)
{
    if (!session_active_)
        return;

    const ApmStats stats = engine_.stats();
    const int64_t duration_ms =
        session_archived_duration_ms(first_action_session_ms_, last_action_session_ms_);
    const bool has_actions = stats.total_keys + stats.total_clicks > 0;
    const bool keep = force_save
        ? has_actions
        : session_is_relevant(stats.total_keys, stats.total_clicks, duration_ms);
    if (!keep) {
        if (active_row_in_history_ && !history_.empty())
            history_.pop_back();
        active_row_in_history_ = false;
        checkpoint_saved_ = false;
        checkpoint_dirty_ = false;
        return;
    }

    const SessionRecord record = current_record(stats);
    if (active_row_in_history_ && !history_.empty())
        history_.back() = record;
    else
        history_.push_back(record);
    active_row_in_history_ = false;
    checkpoint_saved_ = false;
    checkpoint_dirty_ = false;
    trim_history();
    if (storage_ok_)
        storage_save_history(storage_, history_);
}

void App::clear_session_state()
{
    engine_.reset();
    stats_ = engine_.stats();
    session_active_ = false;
    session_now_ms_ = 0;
    session_start_unix_ = 0;
    first_action_session_ms_ = 0;
    last_action_session_ms_ = 0;
    active_row_in_history_ = false;
    checkpoint_saved_ = false;
    checkpoint_dirty_ = false;
    last_checkpoint_ms_ = 0;
    app_counts_.clear();
    dominant_app_.clear();
    dominant_app_count_ = 0;
}

void App::note_app_actions(const std::string& raw_app, int actions)
{
    if (actions <= 0)
        return;
    const std::string app = sanitize_app_name(raw_app);
    if (app.empty())
        return;
    const int count = (app_counts_[app] += actions);
    if (count >= dominant_app_count_) {
        dominant_app_count_ = count;
        dominant_app_ = app;
    }
}

void App::refresh_ui()
{
    overlay_.refresh();
    main_window_.refresh();
}

void App::update_tooltip(bool force)
{
    (void)force;
    HWND hwnd = main_window_.hwnd();
    if (!hwnd)
        return;

    std::wstring tooltip = L"LightAPM";
    if (paused_)
        tooltip += L" - paused";
    else
        tooltip += L" - " + std::to_wstring(stats_.current_apm) + L" APM";

    if (!tray_.added())
        tray_.add(hwnd, icon_small_ ? icon_small_ : icon_big_, tooltip);
    else
        tray_.update_tooltip(tooltip);
}

void App::tick()
{
    const int64_t wall = wall_now_ms();
    InputEvent event;
    if (!paused_) {
        int64_t delta = wall - last_tick_wall_ms_;
        if (delta < 0)
            delta = 0;
        last_tick_wall_ms_ = wall;

        if (session_active_) {
            session_now_ms_ += delta;
            if (session_now_ms_ - last_action_session_ms_ >= kSessionIdleTimeoutMs) {
                stats_ = engine_.stats();
                archive_current();
                clear_session_state();
            }
        }

        int action_count = 0;
        while (input_queue_.pop(event)) {
            if (!session_active_) {
                session_active_ = true;
                session_now_ms_ = 0;
                session_start_unix_ = unix_now_s();
                first_action_session_ms_ = 0;
                last_action_session_ms_ = 0;
                app_counts_.clear();
                dominant_app_.clear();
                dominant_app_count_ = 0;
            }
            int64_t t = session_now_ms_ - (wall - event.time_ms);
            if (t < 0)
                t = 0;
            if (t > session_now_ms_)
                t = session_now_ms_;
            engine_.record(event.kind, t);
            if (t > last_action_session_ms_)
                last_action_session_ms_ = t;
            ++action_count;
        }
        if (action_count > 0) {
            note_app_actions(foreground_app_name(), action_count);
            checkpoint_dirty_ = true;
        }
        engine_.advance(session_now_ms_);

        if (session_active_) {
            update_active_record();
            const ApmStats stats = engine_.stats();
            const int64_t duration_ms =
                session_archived_duration_ms(first_action_session_ms_, last_action_session_ms_);
            if (checkpoint_dirty_ &&
                session_is_relevant(stats.total_keys, stats.total_clicks, duration_ms) &&
                (!checkpoint_saved_ ||
                 session_now_ms_ - last_checkpoint_ms_ >= kSessionCheckpointIntervalMs)) {
                trim_history();
                if (storage_ok_)
                    storage_save_history(storage_, history_);
                checkpoint_saved_ = true;
                checkpoint_dirty_ = false;
                last_checkpoint_ms_ = session_now_ms_;
            }
        }
    } else {
        while (input_queue_.pop(event)) {
        }
        last_tick_wall_ms_ = wall;
    }

    stats_ = engine_.stats();
    if (last_ui_refresh_ms_ == 0 || wall - last_ui_refresh_ms_ >= kUiRefreshIntervalMs) {
        last_ui_refresh_ms_ = wall;
        update_fps();
        refresh_ui();
    }

    if (wall - last_tooltip_ms_ >= 1000) {
        last_tooltip_ms_ = wall;
        update_tooltip(false);
    }
}

void App::on_timer()
{
    tick();
}

void App::reset_session()
{
    tick();
    archive_current(true);
    clear_session_state();
    last_tick_wall_ms_ = wall_now_ms();
    refresh_ui();
    update_tooltip(true);
}

void App::toggle_pause()
{
    tick();
    paused_ = !paused_;
    last_tick_wall_ms_ = wall_now_ms();
    stats_ = engine_.stats();
    refresh_ui();
    update_tooltip(true);
}

void App::toggle_overlay()
{
    settings_.overlay_visible = !settings_.overlay_visible;
    overlay_.apply_state();
    save_settings_now();
    refresh_ui();
}

void App::on_system_theme_changed()
{
    theme_ = load_theme();
    apply_window_theme(main_window_.hwnd(), theme_);
    refresh_ui();
}

void App::set_click_through(bool enabled)
{
    settings_.overlay_click_through = enabled;
    overlay_.apply_state();
    save_settings_now();
    refresh_ui();
}

void App::set_count_keyboard(bool enabled)
{
    settings_.count_keyboard = enabled;
    apply_input_flags();
    save_settings_now();
    refresh_ui();
}

void App::set_count_mouse(bool enabled)
{
    settings_.count_mouse = enabled;
    apply_input_flags();
    save_settings_now();
    refresh_ui();
}

void App::set_ignore_injected(bool enabled)
{
    settings_.ignore_injected = enabled;
    apply_input_flags();
    save_settings_now();
    refresh_ui();
}

void App::set_overlay_show_breakdown(bool enabled)
{
    settings_.overlay_show_breakdown = enabled;
    save_settings_now();
    refresh_ui();
}

void App::update_fps()
{
    if (!fps_monitor_active()) {
        fps_available_ = false;
        fps_ = 0;
        return;
    }
    std::uint32_t pid = 0;
    HWND foreground = GetForegroundWindow();
    if (foreground) {
        DWORD window_pid = 0;
        GetWindowThreadProcessId(foreground, &window_pid);
        if (window_pid != GetCurrentProcessId())
            pid = static_cast<std::uint32_t>(window_pid);
    }
    fps_monitor_set_target(pid);
    const FpsReading reading = fps_monitor_read();
    fps_available_ = reading.available;
    fps_ = reading.fps;
}

bool App::confirm_relaunch_as_admin()
{
    const int choice = MessageBoxW(
        main_window_.hwnd(),
        L"LightAPM reads the frame rate with Windows ETW, the same method PresentMon uses, "
        L"without injecting into games.\n\n"
        L"Windows requires administrator permissions for this. "
        L"Relaunch LightAPM as administrator now?",
        L"LightAPM - FPS counter", MB_ICONINFORMATION | MB_OKCANCEL | MB_DEFBUTTON1);
    if (choice != IDOK)
        return false;

    DWORD error = 0;
    if (relaunch_as_admin(start_minimized_, &error))
        return true;
    if (error != ERROR_CANCELLED) {
        const std::wstring message = L"LightAPM could not relaunch as administrator (Windows error " +
                                     std::to_wstring(error) + L").";
        MessageBoxW(main_window_.hwnd(), message.c_str(), L"LightAPM", MB_ICONERROR | MB_OK);
    }
    return false;
}

void App::set_overlay_show_fps(bool enabled)
{
    if (!enabled) {
        if (settings_.overlay_show_fps || fps_monitor_active()) {
            settings_.overlay_show_fps = false;
            fps_monitor_stop();
            fps_available_ = false;
            fps_ = 0;
            save_settings_now();
            refresh_ui();
        }
        return;
    }
    if (settings_.overlay_show_fps && fps_monitor_active()) {
        refresh_ui();
        return;
    }

    settings_.overlay_show_fps = true;
    save_settings_now();
    if (fps_monitor_start()) {
        if (!fps_task_matches_current_exe())
            fps_task_ensure_installed();
        refresh_ui();
        return;
    }

    const DWORD error = fps_monitor_last_error();
    if (error == ERROR_ACCESS_DENIED) {
        if (fps_task_matches_current_exe() && fps_task_run()) {
            request_quit();
            return;
        }
        if (confirm_relaunch_as_admin()) {
            request_quit();
            return;
        }
    } else {
        const std::wstring message = fps_start_error_text(error);
        MessageBoxW(main_window_.hwnd(), message.c_str(), L"LightAPM", MB_ICONERROR | MB_OK);
    }
    settings_.overlay_show_fps = false;
    save_settings_now();
    refresh_ui();
}

void App::set_startup(bool enabled)
{
    startup_set(enabled);
    refresh_ui();
}

void App::set_overlay_opacity(int percent, bool save)
{
    const int value = std::clamp(percent, kOverlayOpacityMin, kOverlayOpacityMax);
    if (value == settings_.overlay_opacity) {
        if (save)
            save_settings_now();
        return;
    }
    settings_.overlay_opacity = value;
    if (save)
        save_settings_now();
    refresh_ui();
}

void App::set_overlay_scale(int percent, bool save)
{
    const int value = std::clamp(percent, kOverlayScaleMin, kOverlayScaleMax);
    if (value == settings_.overlay_scale) {
        if (save)
            save_settings_now();
        return;
    }
    settings_.overlay_scale = value;
    if (save)
        save_settings_now();
    refresh_ui();
}

void App::set_overlay_anchor(int anchor)
{
    const int value = std::clamp(anchor, kOverlayAnchorFree, kOverlayAnchorBottomRight);
    if (value != settings_.overlay_anchor) {
        settings_.overlay_anchor = value;
        if (value != kOverlayAnchorFree) {
            settings_.overlay_x = kOverlayPosUnset;
            settings_.overlay_y = kOverlayPosUnset;
        }
        save_settings_now();
    }
    overlay_.force_render();
    refresh_ui();
}

void App::cycle_overlay_anchor()
{
    int next = settings_.overlay_anchor;
    do {
        next = next >= kOverlayAnchorBottomRight ? kOverlayAnchorTopLeft : next + 1;
    } while (next == kOverlayAnchorFree);
    set_overlay_anchor(next);
}

void App::set_overlay_position(int x, int y)
{
    if (settings_.overlay_anchor != kOverlayAnchorFree)
        settings_.overlay_anchor = kOverlayAnchorFree;
    settings_.overlay_x = x;
    settings_.overlay_y = y;
    save_settings_now();
}

void App::clear_history()
{
    history_.clear();
    active_row_in_history_ = false;
    checkpoint_saved_ = false;
    checkpoint_dirty_ = false;
    last_checkpoint_ms_ = 0;
    if (storage_ok_)
        storage_save_history(storage_, history_);
    refresh_ui();
}

void App::show_main()
{
    if (!main_window_.hwnd())
        return;
    main_window_.show();
    refresh_ui();
}

void App::on_close_requested()
{
    if (quitting_)
        return;
    main_window_.hide();
}

void App::on_main_destroyed()
{
    PostQuitMessage(0);
}

void App::on_session_end()
{
    fps_monitor_stop();
    fps_available_ = false;
    fps_ = 0;
    tick();
    archive_current();
    clear_session_state();
    save_settings_now();
    if (storage_ok_)
        storage_save_history(storage_, history_);
}

void App::on_taskbar_created()
{
    update_tooltip(true);
}

void App::on_hotkey(int id)
{
    switch (id) {
    case HOTKEY_TOGGLE_OVERLAY:
        toggle_overlay();
        break;
    case HOTKEY_RESET:
        reset_session();
        break;
    case HOTKEY_PAUSE:
        toggle_pause();
        break;
    case HOTKEY_CLICK_THROUGH:
        set_click_through(!settings_.overlay_click_through);
        break;
    default:
        break;
    }
}

void App::on_tray_message(WPARAM wparam, LPARAM lparam)
{
    (void)wparam;
    if (lparam == WM_LBUTTONUP || lparam == WM_LBUTTONDBLCLK) {
        show_main();
    } else if (lparam == WM_RBUTTONUP || lparam == WM_CONTEXTMENU) {
        show_tray_menu();
    }
}

void App::show_tray_menu()
{
    HWND hwnd = main_window_.hwnd();
    if (!hwnd)
        return;

    enum {
        CMD_OPEN = 100,
        CMD_TOGGLE_OVERLAY,
        CMD_TOGGLE_CLICK_THROUGH,
        CMD_TOGGLE_FPS,
        CMD_ANCHOR_TOP_LEFT,
        CMD_ANCHOR_TOP_RIGHT,
        CMD_ANCHOR_BOTTOM_LEFT,
        CMD_ANCHOR_BOTTOM_RIGHT,
        CMD_TOGGLE_PAUSE,
        CMD_RESET,
        CMD_TOGGLE_STARTUP,
        CMD_QUIT,
    };

    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;

    AppendMenuW(menu, MF_STRING, CMD_OPEN, L"Open LightAPM");
    SetMenuDefaultItem(menu, CMD_OPEN, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (settings_.overlay_visible ? MF_CHECKED : 0),
                CMD_TOGGLE_OVERLAY, L"Show overlay");
    AppendMenuW(menu, MF_STRING | (settings_.overlay_click_through ? MF_CHECKED : 0),
                CMD_TOGGLE_CLICK_THROUGH, L"Click-through overlay");
    AppendMenuW(menu, MF_STRING | (settings_.overlay_show_fps ? MF_CHECKED : 0),
                CMD_TOGGLE_FPS, L"Show FPS counter");

    HMENU anchor_menu = CreatePopupMenu();
    if (anchor_menu) {
        struct AnchorItem {
            int anchor;
            const wchar_t* label;
        };
        const AnchorItem anchors[] = {
            { kOverlayAnchorTopLeft, L"Top left" },
            { kOverlayAnchorTopRight, L"Top right" },
            { kOverlayAnchorBottomLeft, L"Bottom left" },
            { kOverlayAnchorBottomRight, L"Bottom right" },
        };
        for (const AnchorItem& item : anchors) {
            AppendMenuW(anchor_menu,
                        MF_STRING | (settings_.overlay_anchor == item.anchor ? MF_CHECKED : 0),
                        CMD_ANCHOR_TOP_LEFT + (item.anchor - kOverlayAnchorTopLeft), item.label);
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(anchor_menu),
                    L"Overlay position");
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (paused_ ? MF_CHECKED : 0),
                CMD_TOGGLE_PAUSE, L"Pause counting");
    AppendMenuW(menu, MF_STRING, CMD_RESET, L"End session");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (startup_is_enabled() ? MF_CHECKED : 0),
                CMD_TOGGLE_STARTUP, L"Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_QUIT, L"Quit");

    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(hwnd);
    const int command = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                         point.x, point.y, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (command) {
    case CMD_OPEN:
        show_main();
        break;
    case CMD_TOGGLE_OVERLAY:
        toggle_overlay();
        break;
    case CMD_TOGGLE_CLICK_THROUGH:
        set_click_through(!settings_.overlay_click_through);
        break;
    case CMD_TOGGLE_FPS:
        set_overlay_show_fps(!settings_.overlay_show_fps);
        break;
    case CMD_ANCHOR_TOP_LEFT:
        set_overlay_anchor(kOverlayAnchorTopLeft);
        break;
    case CMD_ANCHOR_TOP_RIGHT:
        set_overlay_anchor(kOverlayAnchorTopRight);
        break;
    case CMD_ANCHOR_BOTTOM_LEFT:
        set_overlay_anchor(kOverlayAnchorBottomLeft);
        break;
    case CMD_ANCHOR_BOTTOM_RIGHT:
        set_overlay_anchor(kOverlayAnchorBottomRight);
        break;
    case CMD_TOGGLE_PAUSE:
        toggle_pause();
        break;
    case CMD_RESET:
        reset_session();
        break;
    case CMD_TOGGLE_STARTUP:
        set_startup(!startup_is_enabled());
        break;
    case CMD_QUIT:
        request_quit();
        break;
    default:
        break;
    }
}
