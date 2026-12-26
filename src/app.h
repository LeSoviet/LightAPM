#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "apm_engine.h"
#include "hardware_monitor.h"
#include "input_hook.h"
#include "main_window.h"
#include "overlay.h"
#include "settings.h"
#include "storage.h"
#include "theme.h"
#include "tray.h"
#include "tray_panel.h"

constexpr UINT_PTR kTrayClickTimerId = 2;

enum HotkeyId {
    HOTKEY_TOGGLE_OVERLAY = 1,
    HOTKEY_RESET = 2,
    HOTKEY_PAUSE = 3,
    HOTKEY_CLICK_THROUGH = 4,
};

UINT app_show_main_message();
UINT app_taskbar_created_message();
UINT app_quit_message();

class App {
public:
    App() = default;
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    bool init(HINSTANCE instance, bool start_minimized, bool start_silent = false, bool takeover = false);
    void shutdown();

    // UI callbacks.
    void on_timer();
    void on_tray_click_timer();
    void on_hotkey(int id);
    void on_tray_message(WPARAM wparam, LPARAM lparam);
    void on_close_requested();
    void on_main_destroyed();
    void on_session_end();
    void on_system_theme_changed();
    void on_taskbar_created();
    void show_main();
    void request_quit();

    // State read by the UI.
    const AppSettings& settings() const { return settings_; }
    const Theme& theme() const { return theme_; }
    const ApmStats& stats() const { return stats_; }
    const std::deque<int>& samples() const { return engine_.samples(); }
    const std::vector<SessionRecord>& history() const { return history_; }
    bool history_entry_is_live(size_t index) const
    {
        return active_row_in_history_ && index + 1 == history_.size();
    }
    bool paused() const { return paused_; }
    bool session_active() const { return session_active_; }
    bool has_archived_history() const
    {
        return history_.size() > (active_row_in_history_ ? 1u : 0u);
    }
    bool overlay_visible() const { return settings_.overlay_visible; }
    bool elevated() const { return elevated_; }
    bool fps_available() const { return fps_available_; }
    int fps() const { return fps_; }
    const HardwareReading& hardware() const { return hardware_; }
    bool startup_enabled_live() const;
    void save_settings_now();

    // User actions.
    void reset_session();
    void toggle_pause();
    void toggle_overlay();
    void set_click_through(bool enabled);
    void set_overlay_box(bool enabled);
    void set_count_keyboard(bool enabled);
    void set_count_mouse(bool enabled);
    void set_ignore_injected(bool enabled);
    void set_overlay_item_enabled(OverlayItem item, bool enabled);
    void run_as_admin();
    void move_overlay_item(OverlayItem item, int delta);
    void move_overlay_item_to(int from_index, int to_index);
    void reset_overlay_layout();
    void install_cpu_sensor_driver();
    void set_startup(bool enabled);
    void set_overlay_opacity(int percent, bool save);
    void set_overlay_scale(int percent, bool save);
    void set_overlay_anchor(int anchor);
    void cycle_overlay_anchor();
    void set_overlay_position(int x, int y);
    void set_session_idle_seconds(int seconds);
    void remove_history_entry(size_t index);
    void clear_history();

private:
    void tick();
    void refresh_ui();
    void publish_lightlink_state();
    void poll_lightlink_commands();
    void handle_lightlink_command(const char* cmd);
    static void lightlink_command_handler(const char* cmd, const char* arg, void* user);
    void update_fps();
    void sync_fps_monitor_with_overlay();
    bool confirm_relaunch_as_admin();
    void archive_current(bool force_save = false);
    void update_active_record();
    SessionRecord current_record(const ApmStats& stats) const;
    void trim_history();
    void clear_session_state();
    void reset_session_temp_stats();
    void accumulate_session_temps();
    void note_app_actions(const std::string& app, int actions);
    void update_tooltip(bool force);
    void show_tray_menu();
    void show_quick_panel();
    TrayPanelState tray_panel_state() const;
    void apply_input_flags();
    void register_hotkeys();
    void unregister_hotkeys();

    HINSTANCE instance_ = nullptr;
    MainWindow main_window_;
    Overlay overlay_;
    Tray tray_;
    Theme theme_;
    StoragePaths storage_;
    AppSettings settings_;
    // startup_enabled_live() reads the registry; it is polled on every
    // snapshot (5 Hz). Cache with a 2 s TTL, invalidated by set_startup().
    mutable bool startup_cache_ = false;
    mutable uint64_t startup_cache_tick_ = 0;
    mutable bool startup_cache_valid_ = false;
    std::vector<SessionRecord> history_;
    ApmEngine engine_;
    InputQueue input_queue_;
    ApmStats stats_;
    bool storage_ok_ = false;
    bool hooks_started_ = false;
    bool paused_ = false;
    bool fps_available_ = false;
    int fps_ = 0;
    HardwareReading hardware_;
    bool quitting_ = false;
    bool finalized_ = false;
    bool start_minimized_ = false;
    bool silent_ = false; // --silent startup: no main window, no tray until show_main
    bool takeover_ = false; // --takeover: elevated relaunch replacing an unelevated instance
    bool link_ok_ = false; // LightLink bus initialized (suite may read hardware state any time)
    bool elevated_ = false;
    bool session_active_ = false;
    int64_t session_now_ms_ = 0;
    int64_t last_tick_wall_ms_ = 0;
    int64_t session_start_unix_ = 0;
    int64_t first_action_session_ms_ = 0;
    int64_t last_action_session_ms_ = 0;
    bool active_row_in_history_ = false;
    bool checkpoint_saved_ = false;
    bool checkpoint_dirty_ = false;
    int64_t last_checkpoint_ms_ = 0;
    std::unordered_map<std::string, int> app_counts_;
    std::string dominant_app_;
    int dominant_app_count_ = 0;
    int64_t session_cpu_temp_sum_ = 0;
    int session_cpu_temp_count_ = 0;
    int session_cpu_temp_max_ = 0;
    int64_t session_gpu_temp_sum_ = 0;
    int session_gpu_temp_count_ = 0;
    int session_gpu_temp_max_ = 0;
    int64_t last_tooltip_ms_ = 0;
    int64_t last_ui_refresh_ms_ = 0;
    uint64_t last_tray_dblclick_tick_ = 0;
    bool quick_panel_open_ = false;
    HICON icon_big_ = nullptr;
    HICON icon_small_ = nullptr;
    HICON icon_panel_ = nullptr;
    bool hotkeys_[4] = {};
};
