#include "app.h"

#include <algorithm>
#include <cstring>
#include <string>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "fps_monitor.h"
#include "fps_task.h"
#include "format.h"
#include "lightlink.h"
#include "pawnio_sensor.h"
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
constexpr ULONGLONG kHardwareSnapshotMaxAgeMs = 5000;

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

bool overlay_uses_hardware(const OverlayLayout& layout)
{
    for (OverlayItem item : layout.order) {
        if (!overlay_item_enabled(layout, item))
            continue;
        switch (item) {
        case OverlayItem::CpuUsage:
        case OverlayItem::GpuUsage:
        case OverlayItem::RamUsage:
        case OverlayItem::VramUsage:
        case OverlayItem::CpuTemp:
        case OverlayItem::GpuTemp:
            return true;
        default:
            break;
        }
    }
    return false;
}

bool is_process_elevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = sizeof(elevation);
    const bool elevated = GetTokenInformation(token, TokenElevation, &elevation,
                                              sizeof(elevation), &size) &&
                          elevation.TokenIsElevated != 0;
    CloseHandle(token);
    return elevated;
}

bool relaunch_as_admin(bool minimized, bool silent, DWORD* out_error)
{
    const std::wstring exe = executable_path();
    if (exe.empty()) {
        if (out_error)
            *out_error = ERROR_FILE_NOT_FOUND;
        return false;
    }
    std::wstring params = L"--takeover";
    if (silent)
        params += L" --silent";
    else if (minimized)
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
    /* The elevated process is created by the consent service, not by us, so
       grant it foreground activation before the UAC prompt. */
    AllowSetForegroundWindow(ASFW_ANY);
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

// Visibility intent ("", "minimized" or "silent") handed from an
// unelevated instance to its elevated --takeover replacement through the
// scheduled task, which always launches with bare --takeover. The writer
// deletes it when the handoff fails; the takeover instance consumes and
// deletes it at startup; any other launch deletes a stale marker unused.
static bool write_takeover_marker(const std::wstring& path, const char* mode)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const DWORD len = static_cast<DWORD>(std::strlen(mode));
    const BOOL ok = WriteFile(file, mode, len, &written, nullptr) && written == len;
    CloseHandle(file);
    return ok;
}

static std::string read_takeover_marker(const std::wstring& path)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return {};
    char buffer[32] = {};
    DWORD read = 0;
    const BOOL ok = ReadFile(file, buffer, sizeof(buffer) - 1, &read, nullptr);
    CloseHandle(file);
    return ok ? std::string(buffer, read) : std::string{};
}

App::~App()
{
    shutdown();
}

bool App::init(HINSTANCE instance, bool start_minimized, bool start_silent, bool takeover)
{
    instance_ = instance;
    start_minimized_ = start_minimized;
    silent_ = start_silent;
    takeover_ = takeover;
    elevated_ = is_process_elevated();

    storage_ok_ = storage_init(storage_);
    if (storage_ok_) {
        storage_load_settings(storage_, settings_);
        history_ = storage_load_history(storage_);
        // A --takeover instance inherits the minimized/silent intent its
        // unelevated predecessor handed off through the scheduled task.
        const std::wstring marker = storage_.data_dir + L"\\takeover_mode.txt";
        if (takeover_) {
            const std::string mode = read_takeover_marker(marker);
            if (mode == "silent") {
                silent_ = true;
                start_minimized_ = true;
            } else if (mode == "minimized") {
                start_minimized_ = true;
            }
        }
        DeleteFileW(marker.c_str());
    }
    settings_clamp(settings_);
    theme_ = load_theme();
    link_ok_ = lightlink_init("apm") != 0;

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
    reset_session_temp_stats();
    last_tick_wall_ms_ = wall_now_ms();
    last_tooltip_ms_ = 0;
    last_ui_refresh_ms_ = 0;

    icon_big_ = LoadIconW(instance_, MAKEINTRESOURCEW(101));
    icon_small_ = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                                GetSystemMetrics(SM_CXSMICON),
                                                GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    icon_panel_ = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                                64, 64, LR_DEFAULTCOLOR));

    main_window_.create(this, instance_);
    if (!main_window_.hwnd()) {
        input_hook_stop();
        hooks_started_ = false;
        return false;
    }
    apply_window_theme(main_window_.hwnd(), theme_);

    overlay_.create(this, instance_);
    pawnio_ensure_driver();
    hardware_ = HardwareReading{};
    hardware_monitor_start();

    /* Resolve the optional FPS feature before showing any window, overlay or
       tray icon: when the saved setting requires the elevated task or a UAC
       relaunch, this instance quits without flashing a window first. */
    /* Any elevated launch installs the on-demand task so later unelevated
       launches can start the FPS counter without asking for UAC again. */
    if (elevated_ && !fps_task_matches_current_exe())
        fps_task_ensure_installed();
    /* CPU temperature through PawnIO needs administrator access to the
       driver device (its ACL is administrators-only), so an unelevated
       launch with the driver installed still reads "--". When this exe has
       the elevated task registered, hand off to it (no UAC, same path as
       the FPS counter below); the marker makes the elevated instance keep
       this launch's minimized/silent intent. Without a registered task
       this instance simply keeps running unelevated. */
    if (!elevated_ && !takeover_ && storage_ok_ &&
        overlay_item_enabled(settings_.overlay_layout, OverlayItem::CpuTemp) &&
        pawnio_cpu_supported() && pawnio_driver_ready() && !pawnio_device_openable() &&
        fps_task_matches_current_exe()) {
        const std::wstring marker = storage_.data_dir + L"\\takeover_mode.txt";
        const char* mode = silent_ ? "silent" : start_minimized_ ? "minimized" : "";
        write_takeover_marker(marker, mode);
        AllowSetForegroundWindow(ASFW_ANY);
        if (fps_task_run()) {
            request_quit();
            return true;
        }
        DeleteFileW(marker.c_str());
    }
    if (overlay_item_enabled(settings_.overlay_layout, OverlayItem::Fps)) {
        if (fps_monitor_start()) {
            if (!fps_task_matches_current_exe())
                fps_task_ensure_installed();
            /* Hidden overlay: this start only established that ETW is
               reachable (and registered the task above); do not trace a
               reading nobody displays. Showing the overlay starts the
               monitor via sync_fps_monitor_with_overlay(). */
            if (!settings_.overlay_visible)
                fps_monitor_stop();
        } else if (fps_monitor_last_error() == ERROR_ACCESS_DENIED) {
            /* Only access denied is a permissions problem worth asking about;
               --minimized/--silent startup stays quiet and keeps the toggle. */
            if (!start_minimized_ && !silent_) {
                if (fps_task_matches_current_exe()) {
                    /* Task Scheduler starts the elevated instance without our
                       shortcut foreground activation; grant it explicitly. */
                    AllowSetForegroundWindow(ASFW_ANY);
                    if (fps_task_run()) {
                        request_quit();
                        return true;
                    }
                }
                // No task registered for this exe (first portable run): stay
                // quiet at startup and keep the toggle instead of asking for
                // administrator rights on every launch. Explicitly enabling
                // the FPS item in Overlay items still offers the elevated
                // relaunch at that moment, and any elevated run registers
                // the task for this exe.
            }
        } else if (settings_.overlay_visible && !start_minimized_ && !silent_) {
            const DWORD error = fps_monitor_last_error();
            const std::wstring message = fps_start_error_text(error);
            MessageBoxW(main_window_.hwnd(), message.c_str(), L"LightAPM",
                        MB_ICONERROR | MB_OK);
            overlay_layout_set_enabled(settings_.overlay_layout, OverlayItem::Fps, false);
            save_settings_now();
        }
    }

    overlay_.apply_state();
    if (!silent_)
        tray_.add(main_window_.hwnd(), icon_small_ ? icon_small_ : icon_big_, L"LightAPM");
    update_tooltip(true);

    register_hotkeys();
    SetTimer(main_window_.hwnd(), kTickTimerId, kTickIntervalMs, nullptr);

    if (!start_minimized_ && !silent_)
        show_main();
    return true;
}

void App::shutdown()
{
    hardware_monitor_stop();
    hardware_ = HardwareReading{};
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
    if (icon_small_) {
        DestroyIcon(icon_small_);
        icon_small_ = nullptr;
    }
    if (icon_panel_) {
        DestroyIcon(icon_panel_);
        icon_panel_ = nullptr;
    }
}

void App::request_quit()
{
    if (quitting_)
        return;
    hardware_monitor_stop();
    hardware_ = HardwareReading{};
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
    const uint64_t now = GetTickCount64();
    if (startup_cache_valid_ && now - startup_cache_tick_ < 2000)
        return startup_cache_;
    startup_cache_ = startup_is_enabled();
    startup_cache_tick_ = now;
    startup_cache_valid_ = true;
    return startup_cache_;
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
    if (session_cpu_temp_count_ > 0) {
        record.avg_cpu_temp_deci_c = static_cast<int>(
            (session_cpu_temp_sum_ + session_cpu_temp_count_ / 2) / session_cpu_temp_count_);
        record.max_cpu_temp_deci_c = session_cpu_temp_max_;
    }
    if (session_gpu_temp_count_ > 0) {
        record.avg_gpu_temp_deci_c = static_cast<int>(
            (session_gpu_temp_sum_ + session_gpu_temp_count_ / 2) / session_gpu_temp_count_);
        record.max_gpu_temp_deci_c = session_gpu_temp_max_;
    }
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
    reset_session_temp_stats();
}

void App::reset_session_temp_stats()
{
    session_cpu_temp_sum_ = 0;
    session_cpu_temp_count_ = 0;
    session_cpu_temp_max_ = 0;
    session_gpu_temp_sum_ = 0;
    session_gpu_temp_count_ = 0;
    session_gpu_temp_max_ = 0;
}

void App::accumulate_session_temps()
{
    if (!session_active_ || paused_)
        return;
    /* Ignore the idle tail before the auto-end so the session average
       reflects active play, not idle time after the last action. */
    if (session_now_ms_ - last_action_session_ms_ > 10000)
        return;
    if (hardware_.cpu_temp_available && hardware_.cpu_temp_deci_c > 0) {
        session_cpu_temp_sum_ += hardware_.cpu_temp_deci_c;
        ++session_cpu_temp_count_;
        session_cpu_temp_max_ = std::max(session_cpu_temp_max_, hardware_.cpu_temp_deci_c);
    }
    if (hardware_.gpu_temp_available && hardware_.gpu_temp_deci_c > 0) {
        session_gpu_temp_sum_ += hardware_.gpu_temp_deci_c;
        ++session_gpu_temp_count_;
        session_gpu_temp_max_ = std::max(session_gpu_temp_max_, hardware_.gpu_temp_deci_c);
    }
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

    if (!tray_.added()) {
        if (!silent_)
            tray_.add(hwnd, icon_small_ ? icon_small_ : icon_big_, tooltip);
    } else
        tray_.update_tooltip(tooltip);
}

void App::publish_lightlink_state()
{
    LightLinkState state;
    lightlink_state_clear(&state);
    lightlink_state_set(&state, "paused", paused_ ? "1" : "0");
    lightlink_state_set(&state, "overlay", settings_.overlay_visible ? "1" : "0");
    lightlink_state_set(&state, "click_through", settings_.overlay_click_through ? "1" : "0");
    lightlink_state_set(&state, "box", settings_.overlay_box ? "1" : "0");
    lightlink_state_set(&state, "session", session_active_ ? "1" : "0");
    lightlink_state_set_int(&state, "apm", session_active_ ? stats_.current_apm : 0);
    lightlink_state_set_int(&state, "fps", fps_available_ ? fps_ : 0);
    lightlink_state_set_int(&state, "keys", static_cast<long long>(stats_.total_keys));
    lightlink_state_set_int(&state, "clicks", static_cast<long long>(stats_.total_clicks));
    /* Same gate that keeps the hardware worker sampling in tick(): when no
       consumer needs hardware data the worker idles and hardware_ retains
       its last snapshot, which must not be published as live. A snapshot
       older than the max age is stale for the same reason. */
    const bool hardware_needed =
        main_window_.is_visible() || quick_panel_open_ || session_active_ ||
        (settings_.overlay_visible && overlay_uses_hardware(settings_.overlay_layout));
    const bool hardware_live =
        hardware_needed && hardware_.sampled_tick_ms != 0 &&
        GetTickCount64() - hardware_.sampled_tick_ms <= kHardwareSnapshotMaxAgeMs;
    lightlink_state_set_int(&state, "cpu_temp_deci",
                            hardware_live && hardware_.cpu_temp_available
                                ? hardware_.cpu_temp_deci_c
                                : -1);
    lightlink_state_set_int(&state, "gpu_temp_deci",
                            hardware_live && hardware_.gpu_temp_available
                                ? hardware_.gpu_temp_deci_c
                                : -1);
    /* Derived from driver readiness/support only, never from a retained
       fallback temperature that may no longer be sampled. */
    int sensor_state = 3;
    if (pawnio_driver_ready())
        sensor_state = 1;
    else if (!pawnio_cpu_supported())
        sensor_state = 0;
    lightlink_state_set_int(&state, "sensor_state", sensor_state);
    lightlink_state_set_int(&state, "session_seconds",
                            session_active_ ? static_cast<long long>(session_now_ms_ / 1000) : 0);
    lightlink_state_set(&state, "elevated", elevated_ ? "1" : "0");
    lightlink_state_set(&state, "visible", silent_ ? "0" : "1");
    lightlink_publish("apm", &state);
}

void App::lightlink_command_handler(const char* cmd, const char* arg, void* user)
{
    (void)arg;
    if (!cmd || !user)
        return;
    static_cast<App*>(user)->handle_lightlink_command(cmd);
}

void App::handle_lightlink_command(const char* cmd)
{
    if (std::strcmp(cmd, "toggle_overlay") == 0)
        toggle_overlay();
    else if (std::strcmp(cmd, "toggle_click_through") == 0)
        set_click_through(!settings_.overlay_click_through);
    else if (std::strcmp(cmd, "toggle_box") == 0)
        set_overlay_box(!settings_.overlay_box);
    else if (std::strcmp(cmd, "toggle_pause") == 0)
        toggle_pause();
    else if (std::strcmp(cmd, "end_session") == 0)
        reset_session();
    else if (std::strcmp(cmd, "show_window") == 0)
        show_main();
    else if (std::strcmp(cmd, "refresh") == 0) {
        tick();
        refresh_ui();
    } else if (std::strcmp(cmd, "run_admin") == 0)
        run_as_admin();
    else if (std::strcmp(cmd, "install_sensor") == 0)
        install_cpu_sensor_driver();
}

void App::poll_lightlink_commands()
{
    lightlink_poll_commands("apm", &App::lightlink_command_handler, this);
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
            const int64_t idle_timeout_ms =
                static_cast<int64_t>(settings_.session_idle_seconds) * 1000;
            if (session_now_ms_ - last_action_session_ms_ >= idle_timeout_ms) {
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
                reset_session_temp_stats();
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
        // Only real consumers keep the worker sampling: a visible main
        // window or quick panel, an active session (per-session temps), or a
        // visible overlay with hardware items. silent_/link_ok_ must not
        // force 4 Hz sampling on their own; the suite then reads the last
        // published LightLink snapshot instead.
        const bool hardware_needed =
            main_window_.is_visible() || quick_panel_open_ || session_active_ ||
            (settings_.overlay_visible && overlay_uses_hardware(settings_.overlay_layout));
        hardware_monitor_set_active(hardware_needed);
        hardware_ = hardware_monitor_read();
        accumulate_session_temps();
        refresh_ui();
        poll_lightlink_commands();
        publish_lightlink_state();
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
    sync_fps_monitor_with_overlay();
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

void App::set_overlay_box(bool enabled)
{
    settings_.overlay_box = enabled;
    overlay_.apply_state();
    save_settings_now();
    refresh_ui();
    main_window_.refresh();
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

void App::move_overlay_item(OverlayItem item, int delta)
{
    if (!overlay_layout_move(settings_.overlay_layout, item, delta))
        return;
    save_settings_now();
    refresh_ui();
    main_window_.refresh();
}

void App::move_overlay_item_to(int from_index, int to_index)
{
    if (from_index < 0 || from_index >= kOverlayItemCount || to_index < 0 ||
        to_index >= kOverlayItemCount || from_index == to_index)
        return;
    const OverlayItem item = settings_.overlay_layout.order[static_cast<size_t>(from_index)];
    if (!overlay_layout_move_to(settings_.overlay_layout, item, to_index))
        return;
    save_settings_now();
    refresh_ui();
    main_window_.refresh();
}

void App::reset_overlay_layout()
{
    const bool keep_fps = overlay_item_enabled(settings_.overlay_layout, OverlayItem::Fps);
    settings_.overlay_layout = overlay_layout_default();
    if (keep_fps) {
        overlay_layout_set_enabled(settings_.overlay_layout, OverlayItem::Fps, true);
    } else if (fps_monitor_active()) {
        fps_monitor_stop();
        fps_available_ = false;
        fps_ = 0;
    }
    save_settings_now();
    refresh_ui();
    main_window_.refresh();
}

void App::install_cpu_sensor_driver()
{
    if (!pawnio_cpu_supported()) {
        MessageBoxW(main_window_.hwnd(),
                    L"This processor does not have a supported PawnIO CPU temperature sensor "
                    L"(AMD Zen and Intel are supported).",
                    L"LightAPM - CPU sensor", MB_ICONINFORMATION | MB_OK);
        return;
    }
    if (pawnio_driver_ready()) {
        return;
    }
    std::wstring error;
    if (pawnio_install_driver(&error)) {
        MessageBoxW(main_window_.hwnd(),
                    L"The PawnIO CPU sensor driver was installed. CPU temperature will appear "
                    L"in a few seconds.",
                    L"LightAPM - CPU sensor", MB_ICONINFORMATION | MB_OK);
    } else {
        const std::wstring message =
            error.empty() ? L"PawnIO could not be installed." : error;
        MessageBoxW(main_window_.hwnd(), message.c_str(), L"LightAPM - CPU sensor",
                    MB_ICONWARNING | MB_OK);
    }
    refresh_ui();
}

void App::sync_fps_monitor_with_overlay()
{
    const bool wanted = settings_.overlay_visible &&
                        overlay_item_enabled(settings_.overlay_layout, OverlayItem::Fps);
    if (!wanted) {
        if (fps_monitor_active()) {
            fps_monitor_stop();
            fps_available_ = false;
            fps_ = 0;
        }
        return;
    }
    /* A mere visibility toggle never prompts: when the direct start is
       denied and the elevated task is registered for this exe, hand off to
       it silently (same flow as explicitly enabling the FPS item). Without
       a registered task the monitor simply stays inactive and update_fps()
       reports the reading as unavailable. */
    if (!fps_monitor_active() && !fps_monitor_start() &&
        fps_monitor_last_error() == ERROR_ACCESS_DENIED && fps_task_matches_current_exe()) {
        AllowSetForegroundWindow(ASFW_ANY);
        if (fps_task_run()) {
            request_quit();
            return;
        }
    }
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

void App::run_as_admin()
{
    if (elevated_)
        return;
    DWORD error = 0;
    if (relaunch_as_admin(start_minimized_, silent_, &error)) {
        request_quit();
        return;
    }
    if (error != ERROR_CANCELLED) {
        const std::wstring message =
            L"LightAPM could not relaunch as administrator (Windows error " +
            std::to_wstring(error) + L").";
        MessageBoxW(main_window_.hwnd(), message.c_str(), L"LightAPM", MB_ICONERROR | MB_OK);
    }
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
    if (relaunch_as_admin(start_minimized_, silent_, &error))
        return true;
    if (error != ERROR_CANCELLED) {
        const std::wstring message = L"LightAPM could not relaunch as administrator (Windows error " +
                                     std::to_wstring(error) + L").";
        MessageBoxW(main_window_.hwnd(), message.c_str(), L"LightAPM", MB_ICONERROR | MB_OK);
    }
    return false;
}

void App::set_overlay_item_enabled(OverlayItem item, bool enabled)
{
    if (item == OverlayItem::Fps) {
        if (!enabled) {
            if (overlay_item_enabled(settings_.overlay_layout, OverlayItem::Fps) ||
                fps_monitor_active()) {
                overlay_layout_set_enabled(settings_.overlay_layout, OverlayItem::Fps, false);
                fps_monitor_stop();
                fps_available_ = false;
                fps_ = 0;
                save_settings_now();
                refresh_ui();
                main_window_.refresh();
            }
            return;
        }
        if (overlay_item_enabled(settings_.overlay_layout, OverlayItem::Fps) &&
            fps_monitor_active()) {
            refresh_ui();
            return;
        }
        overlay_layout_set_enabled(settings_.overlay_layout, OverlayItem::Fps, true);
        save_settings_now();
        if (!settings_.overlay_visible) {
            /* Enabling the item while the overlay is hidden must not start
               ETW (or prompt to elevate) for a reading nobody displays;
               showing the overlay starts it via
               sync_fps_monitor_with_overlay(). */
            refresh_ui();
            main_window_.refresh();
            return;
        }
        if (fps_monitor_start()) {
            if (!fps_task_matches_current_exe())
                fps_task_ensure_installed();
            refresh_ui();
            main_window_.refresh();
            return;
        }
        const DWORD error = fps_monitor_last_error();
        if (error == ERROR_ACCESS_DENIED) {
            if (fps_task_matches_current_exe()) {
                AllowSetForegroundWindow(ASFW_ANY);
                if (fps_task_run()) {
                    request_quit();
                    return;
                }
            }
            if (confirm_relaunch_as_admin()) {
                request_quit();
                return;
            }
        } else {
            const std::wstring message = fps_start_error_text(error);
            MessageBoxW(main_window_.hwnd(), message.c_str(), L"LightAPM", MB_ICONERROR | MB_OK);
        }
        overlay_layout_set_enabled(settings_.overlay_layout, OverlayItem::Fps, false);
        save_settings_now();
        refresh_ui();
        main_window_.refresh();
        return;
    }

    overlay_layout_set_enabled(settings_.overlay_layout, item, enabled);
    save_settings_now();
    refresh_ui();
    main_window_.refresh();
}

void App::set_startup(bool enabled)
{
    startup_set(enabled);
    startup_cache_valid_ = false;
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

void App::set_session_idle_seconds(int seconds)
{
    const int value = std::clamp(seconds, kSessionIdleSecondsMin, kSessionIdleSecondsMax);
    if (value == settings_.session_idle_seconds)
        return;
    settings_.session_idle_seconds = value;
    save_settings_now();
    refresh_ui();
    main_window_.refresh();
}

void App::remove_history_entry(size_t index)
{
    if (index >= history_.size() || history_entry_is_live(index))
        return;
    history_.erase(history_.begin() + static_cast<ptrdiff_t>(index));
    if (storage_ok_)
        storage_save_history(storage_, history_);
    refresh_ui();
    main_window_.refresh();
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
    if (silent_) {
        // Leaving --silent startup: restore the tray icon (visible=1).
        silent_ = false;
        if (!tray_.added())
            tray_.add(main_window_.hwnd(), icon_small_ ? icon_small_ : icon_big_, L"LightAPM");
        update_tooltip(true);
    }
    main_window_.show();
    hardware_monitor_set_active(true);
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
    tray_.remove();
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
    HWND hwnd = main_window_.hwnd();
    if (!hwnd)
        return;
    const UINT event = LOWORD(lparam);
    switch (event) {
    case WM_LBUTTONUP:
        if (GetTickCount64() - last_tray_dblclick_tick_ >
            static_cast<uint64_t>(GetDoubleClickTime())) {
            SetTimer(hwnd, kTrayClickTimerId, static_cast<UINT>(GetDoubleClickTime()),
                     nullptr);
        }
        break;
    case WM_LBUTTONDBLCLK:
        KillTimer(hwnd, kTrayClickTimerId);
        last_tray_dblclick_tick_ = GetTickCount64();
        show_main();
        break;
    case WM_RBUTTONUP:
    case WM_CONTEXTMENU:
        KillTimer(hwnd, kTrayClickTimerId);
        show_tray_menu();
        break;
    default:
        break;
    }
}

void App::on_tray_click_timer()
{
    HWND hwnd = main_window_.hwnd();
    if (!hwnd)
        return;
    KillTimer(hwnd, kTrayClickTimerId);
    if (quitting_ || !settings_.tray_quick_panel)
        return;
    show_quick_panel();
}

void App::show_quick_panel()
{
    if (quitting_ || !main_window_.hwnd())
        return;
    TrayPanelCallbacks cb;
    cb.snapshot = [this]() { return tray_panel_state(); };
    cb.toggle_overlay = [this]() { toggle_overlay(); };
    cb.reset_session = [this]() { reset_session(); };
    cb.install_sensor = [this]() { install_cpu_sensor_driver(); };
    cb.refresh = [this]() {
        tick();
        refresh_ui();
    };
    cb.run_as_admin = [this]() { run_as_admin(); };
    tick();
    quick_panel_open_ = true;
    hardware_monitor_set_active(true);
    const int dpi = static_cast<int>(GetDpiForWindow(main_window_.hwnd()));
    const HICON panel_icon =
        icon_panel_ ? icon_panel_ : (icon_big_ ? icon_big_ : icon_small_);
    const TrayPanelRow choice =
        show_tray_panel(theme_, panel_icon, dpi > 0 ? dpi : 96, cb);
    quick_panel_open_ = false;
    if (quitting_)
        return;
    if (choice == TrayPanelRow::Open)
        show_main();
}

TrayPanelState App::tray_panel_state() const
{
    TrayPanelState out;
    out.apm = stats_.current_apm;
    out.session_active = session_active_;
    out.chip_kind = paused_ ? 2 : (session_active_ ? 1 : 0);
    out.chip_label = paused_ ? L"Paused" : (session_active_ ? L"Active" : L"Idle");
    const int64_t duration_ms = session_active_ ? session_now_ms_ : 0;
    out.session_time = format_duration(duration_ms);
    out.keys = stats_.total_keys;
    out.clicks = stats_.total_clicks;
    out.cpu_temp_available = hardware_.cpu_temp_available;
    out.cpu_temp_deci_c = hardware_.cpu_temp_deci_c;
    out.gpu_temp_available = hardware_.gpu_temp_available;
    out.gpu_temp_deci_c = hardware_.gpu_temp_deci_c;
    out.overlay_visible = settings_.overlay_visible;
    out.elevated = elevated_;
    out.can_reset = session_active_;
    if (pawnio_driver_ready()) {
        out.sensor_kind = 1;
        out.sensor_text = L"PawnIO ready";
    } else if (!pawnio_cpu_supported()) {
        out.sensor_kind = 0;
        out.sensor_text = L"Not supported";
    } else if (hardware_.cpu_temp_available) {
        out.sensor_kind = 2;
        out.sensor_text = L"Fallback active";
        out.sensor_installable = true;
    } else {
        out.sensor_kind = 2;
        out.sensor_text = L"Not installed";
        out.sensor_installable = true;
    }
    return out;
}

void App::show_tray_menu()
{
    HWND hwnd = main_window_.hwnd();
    if (!hwnd)
        return;

    enum {
        CMD_SHOW_QUICK_PANEL = 1,
        CMD_QUIT = 2,
    };
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    AppendMenuW(menu, MF_STRING | (settings_.tray_quick_panel ? MF_CHECKED : 0),
                CMD_SHOW_QUICK_PANEL, L"Show quick panel");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_QUIT, L"Quit");

    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(hwnd);
    const int command = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                         point.x, point.y, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (command == CMD_SHOW_QUICK_PANEL) {
        settings_.tray_quick_panel = !settings_.tray_quick_panel;
        save_settings_now();
    } else if (command == CMD_QUIT) {
        request_quit();
    }
}
