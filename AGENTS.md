# LightAPM - Agent Guide

LightAPM is a tiny portable Win32 GUI + overlay for tracking keyboard and mouse Actions Per Minute (APM) while gaming. Native C++17, MinGW-w64, no installer, service or driver. It runs without admin rights; the optional FPS counter asks to relaunch elevated (or uses Performance Log Users) because Windows ETW tracing requires it.

## Commands

| Command | Purpose |
|---|---|
| `scripts\build.bat` | Build `build\LightAPM.exe` and `build\LightAPM-tests.exe`, then run the tests (`TEST_OK`, `BUILD_OK`) |
| `build\LightAPM.exe` | Launch the app (shows the main window and overlay) |
| `build\LightAPM.exe --minimized` | Start hidden in the tray (also `--tray`), used by "Start with Windows" |
| `build\LightAPM.exe --quit` | Close the running instance cleanly, archiving the session |
| `build\LightAPM-tests.exe` | Run the pure logic tests directly |
| `scripts\release-local.ps1 -BackupDir <dir>` | Build, test, package `LightAPM-v<version>-win64.zip` + `.sha256` into `dist\` (or the backup directory) and sync the backup copy |

## Versioning

- Single source of truth: `src\app_version.h` (`LIGHTAPM_VERSION_MAJOR/MINOR/PATCH`, `LIGHTAPM_VERSION_ANSI`, `LIGHTAPM_VERSION_WIDE`).
- Window title shows `LightAPM v<version>`; resource VERSIONINFO uses the same header.
- Bump only `app_version.h`, rebuild, then release. Do not duplicate version strings in source or scripts.

## Architecture

- `src\main.cpp` - `wWinMain`: DPI awareness, `--minimized`/`--quit`/`--takeover`, single-instance mutex (`Local\LightAPM.SingleInstance`), GDI+ + DirectWrite init, message loop.
- `src\app.cpp` / `app.h` - application controller: owns timer, engine, hook queue, tray, windows, settings, history and FPS monitor.
  - Tick every 100 ms: drains input queue into `ApmEngine`, advances decay, updates stats; tooltip every 1 s.
  - Main window and overlay repaint at most every 250 ms from the tick (4 Hz, `kRefreshIntervalMs` shared with the FPS ETW flush timer); explicit user actions repaint immediately.
  - Session timing starts on the first counted action; before that the engine/session clock stays at 0 and the session is idle. The foreground process exe name is sampled for actions and the dominant app (ignoring LightAPM itself, falling back to empty on access denied) is stored per session.
  - Pause freezes session time, rolling counts and decay; queued input is discarded while paused.
  - Sessions end on manual **End session**, after `kSessionIdleTimeoutMs` (90 s) with no actions, on quit and on session end. Ending returns to idle; a new session starts only on the next action. Automatic endings (idle timeout, quit, sign-out) archive only sessions with at least 10 actions and 10 s; manual End session (`archive_current(true)`) archives any session with at least one counted action so the Records card always reflects an explicit end. While a session is active its live `SessionRecord` is kept as the last row of `history_` (`update_active_record`) so the Records card updates in real time; once the session is relevant it is checkpoint-saved to `history.csv` immediately and every 30 s (`kSessionCheckpointIntervalMs`) when new actions occurred (`checkpoint_dirty_`), replacing the same row instead of duplicating it. If an automatic ending discards a trivial active session, its live row is popped again; manual Clear also drops the live row and the next tick re-adds the ongoing session (Clear is disabled while only the live row exists). The UI button and tray item are labeled `End session` (never `Reset session`) and the button is disabled while no session is active; the empty Records hint says `Saved after 90 s idle`. Archived duration is first-to-last action with a 1 s floor and archived average APM is computed from that duration.
  - Hotkeys: `Ctrl+Shift+O` toggle overlay, `Ctrl+Shift+R` reset, `Ctrl+Shift+P` pause/resume, `Ctrl+Shift+C` toggle click-through.
  - Tray icon/menu: Open, Show overlay, Click-through, Show FPS counter, Overlay position (top/bottom left/right anchors), Pause, End session, Start with Windows, Quit. Close hides to tray; Show desktop minimizes normally to the taskbar.
  - FPS (`overlay_show_fps`, default off): enabling starts the ETW monitor; on `ERROR_ACCESS_DENIED` it first tries the on-demand scheduled task "LightAPM FPS" (`fps_task.*`, created/updated by the elevated instance), which starts the current exe with `--takeover` and highest privileges without UAC. If the task is missing or stale, a prompt offers to relaunch elevated (`ShellExecuteExW` `runas` with `--takeover`; the old instance quits, the new one waits briefly for the mutex). Declining UAC leaves the setting off. At 4 Hz (same cadence as APM) the tick resolves the foreground window PID and reads its frame rate; `--minimized` startup never prompts or runs the task and keeps the saved toggle. `App::init` resolves the FPS startup path (task run / elevated relaunch) before showing the main window, overlay or tray icon, so a non-elevated launch that hands off to the elevated task never flashes a window.
- `src\core\` (pure logic, no Win32, unit-tested):
  - `apm_engine.*` - `ApmEngine`. `current_apm` = exponentially smoothed rate over the trailing 60 s window: each action adds `60000 / tau` APM and decays continuously by `exp(-dt / tau)` with `tau = 6 s`, so sustained `R` actions/s settles at `60 * R` APM and a single press fades in a few seconds. `keys_in_window`/`clicks_in_window` are raw counts in the 60 s window. Peak, sustained peaks over raw trailing 10 s and 60 s action-count windows (`peak_10s_apm`/`peak_60s_apm`), average (`total * 60000 / elapsed`), totals and 1 Hz graph samples (max 300 = 5 min) are kept here.
  - `input_filter.*` - `KeyEdgeFilter`: returns true only on up -> down transitions so OS key auto-repeat while holding a key counts once per press+release cycle.
  - `settings.*` - `AppSettings` (INI text) and `SessionRecord` (CSV history), clamping, parsing/formatting. Theme is NOT stored: UI follows Windows light/dark + accent automatically.
  - `session.*` - session relevance threshold (`session_is_relevant`), archived duration/average APM helpers, app-name sanitization/display fallback/truncation, and `records_summarize` (aggregates every archived session into best peak, best average, best 10 s/60 s, top apps and 7-day local-time activity buckets).
  - `format.*` - comma numbers, `M:SS`/`H:MM:SS` duration, local datetime.
- `src\platform\` (Win32 integration):
  - `input_hook.*` - `WH_KEYBOARD_LL` / `WH_MOUSE_LL` on a dedicated thread with its own message loop; callbacks only timestamp into a lock-free SPSC ring queue (`InputQueue`). Keys count once per press (`KeyEdgeFilter`), mouse clicks count on button down (left/right/middle/X). Injected events are skipped when `ignore_injected` is on (default) while still updating key state.
  - `storage.*` - `%APPDATA%\LightAPM\config.ini` and `history.csv` (atomic temp+replace writes; `start_unix,duration_ms,keys,clicks,peak_apm,avg_apm,app,peak_10s_apm,peak_60s_apm`, max 100 rows; the active session may be present as a checkpointed last row; legacy 6-field rows parse with empty app and 7/8-field rows parse with zeroed missing sustained fields); per-user startup value `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\LightAPM = "<exe>" --minimized`.
  - `fps_monitor.*` - real-time ETW session (`LightAPM-FPS-<session id>`, QPC clock, 250 ms flush matching the UI refresh) counting present events from `Microsoft-Windows-DXGI` (Present_Start/Stop 42/43, PresentMultiplaneOverlay_Start/Stop 55/56), `Microsoft-Windows-D3D9` (1/2) and `Microsoft-Windows-DxgKrnl` (PresentHistory_Start 171, PresentHistoryDetailed_Start 215) with event-ID filters. Callback only records QPC timestamps for the target foreground PID; runtime providers are preferred over kernel, kernel events closer than 2 ms are collapsed, FPS is frames over the newest 1 s span, readings older than 4 s are unavailable (overlay shows `--`). No injection or hooks. Needs admin or Performance Log Users; returns `ERROR_ACCESS_DENIED` otherwise.
  - `fps_task.*` - Task Scheduler COM helper for the per-user on-demand task "LightAPM FPS" (interactive token, highest privileges, action `<exe> --takeover`, no triggers); verifies the action points at the current exe and starts it without UAC. Needs COM initialized on the calling thread (done in `wWinMain`).
  - `util.*` - monotonic QPC milliseconds, unix time, foreground process exe basename (UTF-8).
- `src\ui\`:
  - `main_window.*` - fixed 600x708 logical custom-painted window. `MainWindow::layout` defines logical rects scaled by DPI; `MainWindow::paint` draws with `Canvas` (32-bit DIB + anti-aliased rounded shapes) and DirectWrite text. `MainWindow::show` invalidates before showing and calls `UpdateWindow` to paint the first frame synchronously (no blank flash). Header has no title text (only a PAUSED pill while paused); there is no theme switch or LIVE pill. Graph axis defaults to 0/100/200/300/400 and steps adaptively to 800, 1000, 2000, ... keeping five ticks with labels. Hero card is compact (92 logical px), graph is taller. All single-line `Canvas::text` calls are vertically centered. Right card is `Records`: Clear, a large accent best-peak value with its app name/fallback `Session` and date, one compact metrics line with muted `font_small_` labels and 13 px bold accent values in `font_metric_` (`Avg <n>  10s <n|-->  60s <n|-->`), Top 2 apps as name + peak only, and a `Last 7 days` bar chart (week total centered above the bars, today accent, other days muted) with weekday initials; all aggregates come from every archived session, not just the newest rows. Keep these within 400..664 without touching the 600x708 height.
  - `overlay.*` - topmost layered tool window (`WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE`, plus `WS_EX_TRANSPARENT` for click-through). Dota netgraph-style overlay: transparent background, uppercase Bahnschrift text with a black outline, two rows (`APM / FPS  <apm> <fps>` and optional `KEYS / CLICKS  <keys> <clicks>`, controlled by `overlay_show_breakdown` labeled "APM details"). Labels sit in a fixed left column and values are right-aligned in two fixed four-digit columns; FPS shows `--` when no reading; height fits one or two rows. Rendered as a premultiplied 32-bit DIB and presented with `UpdateLayeredWindow` (DirectWrite glyph coverage into the alpha channel); left-drag moves (switching the anchor to Free and saving x/y), right-click opens the main window. Position: corner anchor (`kOverlayAnchor*`, default top right, 12 px margin) recomputed from the monitor work area on every render, or a saved free position clamped to the work area. Padding 8x4 (x/y). The main window is never topmost; only the overlay is.
  - `theme.*` - system light/dark (`AppsUseLightTheme`) + accent palette (`AccentPalette`); reloaded on `WM_SETTINGCHANGE` (`ImmersiveColorSet`).
  - `text.*` / `gfx.*` - DirectWrite (Segoe UI Variable Display/Text, grayscale AA) text layout rendered through an `IDWriteBitmapRenderTarget` seeded from the canvas so overlapping text never erases; Canvas DIB helper.
  - `tray.*` - `Shell_NotifyIconW` wrapper; re-added on `TaskbarCreated`.
- `src\tests\test_main.cpp` - pure tests for engine decay/window/peak/sustained/average/samples/capacity, key edge filter, settings, history CSV old/new compatibility, session thresholds/archived avg, app-name helpers, records summary, formatting.
- `resources\LightAPM.rc` + `lightapm.ico` - icon (ID 101) + VERSIONINFO.
- `scripts\build.bat` - MinGW-w64 `g++` (C++17, static libgcc/libstdc++) + `windres`; outputs `build\LightAPM.exe`, `build\LightAPM-tests.exe`, runs tests.
- `scripts\release-local.ps1` - build + test + portable zip + SHA-256 + optional backup sync.
- `.github\workflows\ci.yml` and `release.yml` - GitHub Actions CI and tag release (MSYS2 UCRT64 toolchain).

## Invariants

- APM counts discrete presses: holding a key counts once until keyup (`KeyEdgeFilter`); auto-repeat must never add actions.
- `current_apm` decay is continuous via exponential smoothing (`tau = 60000 ms` window, `tau = 6000 ms` default); never reintroduce a raw 60 s count that stays stuck for a minute.
- Tick-driven APM/FPS/UI refresh stays capped at 250 ms (shared `kRefreshIntervalMs`); immediate repaints only for direct user actions.
- UI theme follows Windows automatically; do not add a theme switch or LIVE pill.
- Overlay repaint only when its displayed state changes; fixed layout with four-digit value slots (no resizing as values change or FPS shows `--`).
- No hardcoded user paths or drive letters. Use `%APPDATA%` (shell) and `HKCU`; startup points to the current exe.
- Keep binary portable and dependency-free (only Windows system DLLs: GDI+, DirectWrite, shell, advapi, ole32, oleaut32, Task Scheduler COM).
- FPS is read only through ETW present events (no DLL injection, no API hooks); never require elevation except for that optional feature.
- Never commit, push, tag or publish releases unless the user explicitly asks.
- English only for code, identifiers, comments, docs, README, screenshots and release notes; never expose personal paths or machine-specific config.

## Delivery

- **Delivery is mandatory for every edit/fix/feature, not only releases:** the user must receive the updated app running the latest build, ready to inspect/test; source edits, build output or passing tests alone are not a deliverable. Every change ends with the app running the freshly built `build\LightAPM.exe`. If an elevated instance is running from the "LightAPM FPS" task, stop it with `schtasks /End /TN "LightAPM FPS"`, run `scripts\build.bat`, then relaunch elevated with `schtasks /Run /TN "LightAPM FPS"` and confirm the new process is alive and the main window is visible. Leave it running for the user; if the task/elevation cannot be started, report plainly which build/version remains running.

## Verification

- `scripts\build.bat` ends with `TEST_OK <n> checks` and `BUILD_OK`.
- Launch `build\LightAPM.exe`; check title `LightAPM v<version>`, graph labels 0..400, compact hero, taller graph.
- Hold a key: APM rises once and decays smoothly; holding does not stream actions.
- Overlay: compact for 1/2/3 digits, drag saves position, click-through blocks mouse, right-click opens main, opacity/scale sliders update live.
- FPS: enabling as non-admin shows the relaunch prompt; accepting UAC relaunches elevated (old instance exits) and the green FPS column tracks the foreground game; cancelling leaves the checkbox off; `--minimized` startup never prompts; FPS hidden when unavailable.
- Hotkeys (footer shows `+R end session`), pause (PAUSED pill, frozen time), End session button (disabled while idle; saves any non-empty session and returns to idle), auto-idle end after 90 s, live Records row for the active session with 30 s checkpoints, automatic endings discard trivial sessions, Records card (Clear, best peak/avg/10 s/60 s, top apps, 7-day chart), Start with Windows registry toggle, `--minimized`, `--quit`, single instance.
- `scripts\release-local.ps1 -BackupDir <dir>` produces zip + sha256 and updates the backup.

## Skills

- `skills\lightapm-engineering\SKILL.md` - implementation and debugging guide.
- `skills\lightapm-release\SKILL.md` - version bump, packaging, tag and GitHub release checklist.
