# LightAPM - Agent Guide

LightAPM is a tiny portable Win32 GUI + overlay for tracking keyboard and mouse Actions Per Minute (APM) while gaming. Native C++17, MinGW-w64, no installer, service, driver or admin rights required.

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

- `src\main.cpp` - `wWinMain`: DPI awareness, `--minimized`/`--quit`, single-instance mutex (`Local\LightAPM.SingleInstance`), GDI+ + DirectWrite init, message loop.
- `src\app.cpp` / `app.h` - application controller: owns timer, engine, hook queue, tray, windows, settings and history.
  - Tick every 100 ms: drains input queue into `ApmEngine`, advances decay, updates stats; tooltip every 1 s.
  - Main window and overlay repaint at most every 200 ms from the tick (5 Hz); explicit user actions repaint immediately.
  - Pause freezes session time, rolling counts and decay; queued input is discarded while paused.
  - Reset archives the current session (if it had actions) to history and starts a new one. Quit also archives.
  - Hotkeys: `Ctrl+Shift+O` toggle overlay, `Ctrl+Shift+R` reset, `Ctrl+Shift+P` pause/resume, `Ctrl+Shift+C` toggle click-through.
  - Tray icon/menu: Open, Show overlay, Click-through, Overlay position (top/bottom left/right anchors), Pause, Reset, Start with Windows, Quit. Close hides to tray; Show desktop minimizes normally to the taskbar.
- `src\core\` (pure logic, no Win32, unit-tested):
  - `apm_engine.*` - `ApmEngine`. `current_apm` = exponentially smoothed rate over the trailing 60 s window: each action adds `60000 / tau` APM and decays continuously by `exp(-dt / tau)` with `tau = 6 s`, so sustained `R` actions/s settles at `60 * R` APM and a single press fades in a few seconds. `keys_in_window`/`clicks_in_window` are raw counts in the 60 s window. Peak, average (`total * 60000 / elapsed`), totals and 1 Hz graph samples (max 300 = 5 min) are kept here.
  - `input_filter.*` - `KeyEdgeFilter`: returns true only on up -> down transitions so OS key auto-repeat while holding a key counts once per press+release cycle.
  - `settings.*` - `AppSettings` (INI text) and `SessionRecord` (CSV history), clamping, parsing/formatting. Theme is NOT stored: UI follows Windows light/dark + accent automatically.
  - `format.*` - comma numbers, `M:SS`/`H:MM:SS` duration, local datetime.
- `src\platform\` (Win32 integration):
  - `input_hook.*` - `WH_KEYBOARD_LL` / `WH_MOUSE_LL` on a dedicated thread with its own message loop; callbacks only timestamp into a lock-free SPSC ring queue (`InputQueue`). Keys count once per press (`KeyEdgeFilter`), mouse clicks count on button down (left/right/middle/X). Injected events are skipped when `ignore_injected` is on (default) while still updating key state.
  - `storage.*` - `%APPDATA%\LightAPM\config.ini` and `history.csv` (atomic temp+replace writes); per-user startup value `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\LightAPM = "<exe>" --minimized`.
  - `util.*` - monotonic QPC milliseconds, unix time.
- `src\ui\`:
  - `main_window.*` - fixed 600x628 logical custom-painted window. `MainWindow::layout` defines logical rects scaled by DPI; `MainWindow::paint` draws with `Canvas` (32-bit DIB + anti-aliased rounded shapes) and DirectWrite text. Header has only the title (plus a PAUSED pill while paused); there is no theme switch or LIVE pill. Graph axis defaults to 0/100/200/300/400 and steps adaptively to 800, 1000, 2000, ... keeping five ticks with labels. Hero card is compact (92 logical px), graph is taller. All single-line `Canvas::text` calls are vertically centered.
  - `overlay.*` - topmost layered tool window (`WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE`, plus `WS_EX_TRANSPARENT` for click-through). GDI+ renders a premultiplied 32-bit DIB and presents with `UpdateLayeredWindow`; width follows actual digit count; left-drag moves (switching the anchor to Free and saving x/y), right-click opens the main window. Position: corner anchor (`kOverlayAnchor*`, default top right, 12 px margin) recomputed from the monitor work area on every render, or a saved free position clamped to the work area. Padding 8x4 (x/y), gap 8, radius 14 at 100%. The main window is never topmost; only the overlay is.
  - `theme.*` - system light/dark (`AppsUseLightTheme`) + accent palette (`AccentPalette`); reloaded on `WM_SETTINGCHANGE` (`ImmersiveColorSet`).
  - `text.*` / `gfx.*` - DirectWrite (Segoe UI Variable Display/Text, grayscale AA) text layout rendered through an `IDWriteBitmapRenderTarget` seeded from the canvas so overlapping text never erases; Canvas DIB helper.
  - `tray.*` - `Shell_NotifyIconW` wrapper; re-added on `TaskbarCreated`.
- `src\tests\test_main.cpp` - pure tests for engine decay/window/peak/average/samples/capacity, key edge filter, settings, history CSV, formatting.
- `resources\LightAPM.rc` + `lightapm.ico` - icon (ID 101) + VERSIONINFO.
- `scripts\build.bat` - MinGW-w64 `g++` (C++17, static libgcc/libstdc++) + `windres`; outputs `build\LightAPM.exe`, `build\LightAPM-tests.exe`, runs tests.
- `scripts\release-local.ps1` - build + test + portable zip + SHA-256 + optional backup sync.
- `.github\workflows\ci.yml` and `release.yml` - GitHub Actions CI and tag release (MSYS2 UCRT64 toolchain).

## Invariants

- APM counts discrete presses: holding a key counts once until keyup (`KeyEdgeFilter`); auto-repeat must never add actions.
- `current_apm` decay is continuous via exponential smoothing (`tau = 60000 ms` window, `tau = 6000 ms` default); never reintroduce a raw 60 s count that stays stuck for a minute.
- Tick-driven UI refresh stays capped at 200 ms; immediate repaints only for direct user actions.
- UI theme follows Windows automatically; do not add a theme switch or LIVE pill.
- Overlay repaint only when its displayed state changes; compact width, no reserved digit padding.
- No hardcoded user paths or drive letters. Use `%APPDATA%` (shell) and `HKCU`; startup points to the current exe.
- Keep binary portable and dependency-free (only Windows system DLLs: GDI+, DirectWrite, shell, advapi, ole32).
- Never commit, push, tag or publish releases unless the user explicitly asks.
- English only for code, identifiers, comments, docs, README, screenshots and release notes; never expose personal paths or machine-specific config.

## Verification

- `scripts\build.bat` ends with `TEST_OK <n> checks` and `BUILD_OK`.
- Launch `build\LightAPM.exe`; check title `LightAPM v<version>`, graph labels 0..400, compact hero, taller graph.
- Hold a key: APM rises once and decays smoothly; holding does not stream actions.
- Overlay: compact for 1/2/3 digits, drag saves position, click-through blocks mouse, right-click opens main, opacity/scale sliders update live.
- Hotkeys, pause (PAUSED pill, frozen time), reset (history entry), Clear, Start with Windows registry toggle, `--minimized`, `--quit`, single instance.
- `scripts\release-local.ps1 -BackupDir <dir>` produces zip + sha256 and updates the backup.

## Skills

- `skills\lightapm-engineering\SKILL.md` - implementation and debugging guide.
- `skills\lightapm-release\SKILL.md` - version bump, packaging, tag and GitHub release checklist.
