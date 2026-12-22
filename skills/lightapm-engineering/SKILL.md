---
name: lightapm-engineering
description: Work on LightAPM's APM engine, global input hook, Win32 main window, layered overlay, tray, settings/history and tests. Use when modifying action counting, decay, overlay rendering, main UI layout, hotkeys or persistence in LightAPM.
---

# LightAPM Engineering

## Start Here

1. Read `AGENTS.md` at repo root.
2. Identify the layer:
   - `src\core` - pure logic and tests-target code (`apm_engine`, `input_filter`, `settings`, `format`). No Win32 includes.
   - `src\platform` - Win32 OS integration (`input_hook`, `storage`, `util`).
   - `src\ui` - rendering and windows (`main_window`, `overlay`, `theme`, `text`, `gfx`, `tray`).
   - `src\app.*`, `src\main.cpp` - controller/session state, timer, hotkeys, tray menu, CLI flags.
3. Check contracts before changing them.

## Key Contracts

### APM engine (`src\core\apm_engine.*`)

- `current_apm = round((60000 / tau_ms) * (keys_weight + clicks_weight))`, with `tau_ms = 6000` default.
- On `record(kind, t)`: decay existing weights to `t`, prune events at `t <= t - window_ms`, add weight 1.0, enforce `max_events` (drop oldest and subtract its decayed weight), update peak.
- On `advance(t)`: decay to `t`, prune, update peak, push 1 Hz samples capped at 300 (5 min); large time jumps fill at most `max_samples`.
- Window counts (`keys_in_window`, `clicks_in_window`) are raw 60 s counts; totals are cumulative; average = `total * 60000 / elapsed_ms`.
- `dropFront()` must subtract that event's decayed weight (`exp(-(now - t)/tau)`) from the matching weight so artificial test windows stay consistent.
- Keep timestamps monotonic (clamp backwards times to `clock_ms_`).

### Session lifecycle and history (`src\core\session.*`, `src\app.cpp`)

- Session timing starts with the first counted action. Before that, `session_active_` is false and the engine/session clock stays at 0. Idle sessions never advance.
- Auto-end an active session after `kSessionIdleTimeoutMs` (300000 ms) without actions; manual Reset ends the current session immediately. Both archive only when relevant (`session_is_relevant`: >= 10 keys+clicks and >= 10000 ms) and return to idle. Quit and session end use the same relevance check via `archive_current()`.
- Archived duration is first-to-last action with a 1 s floor (`session_archived_duration_ms`); archived average APM comes from `session_archived_average_apm` using that duration, never the live engine elapsed.
- Pause freezes session time and discards queued input; it also prevents auto-end while paused.
- Foreground process exe basename is sampled on ticks with counted actions (`foreground_app_name`), ignoring LightAPM itself and empty on access denied; the dominant app (ties go to the latest) is stored in `SessionRecord.app`.

### Input hook (`src\platform\input_hook.*`, `src\core\input_filter.*`)

- Hooks live on a dedicated thread with its own message loop; hook callbacks do only timestamp + lock-free queue push (`InputQueue`, 8192 events).
- Keyboard: track up/down through `KeyEdgeFilter`; count only the up -> down transition so OS auto-repeat counts once. Always release on `WM_KEYUP`/`WM_SYSKEYUP`.
- Mouse: left/right/middle/X button down = one click.
- Injected events are skipped when `ignore_injected` is enabled (default) but key state still updates.
- `App::tick()` maps wall timestamps into session-local time and discards queued input while paused.

### UI (`src\ui\main_window.*`, `overlay.*`)

- Main window: fixed 600x708 logical, custom painted through `Canvas` + DirectWrite. All coordinates logical via `s()`, DPI aware (`WM_DPICHANGED`).
- Header: no title text; PAUSED pill only when paused. No theme switch, no LIVE pill. Theme always follows Windows (`theme.*`).
- Layout: hero 48..140 (big APM 50 px), graph 148..286 with plot left +44 for tick labels, stats 294..352, buttons 360..392, options/history 400..664, footer 672..692 with a 16 px bottom margin in the 708 height. Options checkboxes are 20 px rows on a 26 px pitch; opacity/scale tracks are 6 px tall at 584..590 and 636..642; the history title/summary sit at 412..432 and 436..452.
- History card: title `History` + Clear, summary `Best <peak> · <n> sessions` (`format_history_summary`), up to 3 rows of 62 logical px starting at 460 with app name/fallback `Session` (`app_display_text`, ellipsized to fit the measured app column), full local date/time, peak/average, duration, action count, and an accent `Best` marker for the all-time peak. Keep these within 400..664 without touching the 600x708 height.
- Graph axis: five ticks; default 0/100/200/300/400; adaptive steps `{100, 200, 250, 500, 1000, 2000, 2500, 5000}` so `step * 4 >= max(samples, current APM)`.
- `Canvas::text` adds `DT_VCENTER | DT_SINGLELINE`; `text_draw` seeds the DirectWrite render target from the canvas DC before drawing and copies back only the glyph box, so overlapping rects never erase earlier text.
- Overlay: `WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE` (+ `WS_EX_TRANSPARENT` click-through). Left drag, right click shows main, position clamped/saved. Width follows actual digits; no 3-digit reserve. Corner anchors (`overlay_anchor`, 12 px margin) are recomputed on every render; free positions persist as `overlay_x/y` and dragging clears the anchor. Padding 8x4 (x/y), gap 8, line gap 2, radius 14, big font 34 at 100%. The main window is normal z-order and must never be made topmost.
- Direct interaction (click, drag, toggle) repaints immediately; periodic refresh is throttled in `app.cpp` (`kTickIntervalMs = 100`, `kUiRefreshIntervalMs = 200`).

### Persistence and startup (`src\platform\storage.*`)

- Data dir: `%APPDATA%\LightAPM` (`config.ini`, `history.csv`); atomic write via `.tmp` + `MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)`.
- History CSV: `start_unix,duration_ms,keys,clicks,peak_apm,avg_apm,app`, max 100 entries. `app` is sanitized (basename, bounded, no commas/control chars); legacy 6-field rows parse with an empty app. Never reject old rows or drop the seventh field.
- Settings INI keys: `count_keyboard`, `count_mouse`, `ignore_injected`, `overlay_visible`, `overlay_click_through`, `overlay_show_breakdown`, `overlay_opacity`, `overlay_scale`, `overlay_anchor` (0 free, 1 top-left, 2 top-right, 3 bottom-left, 4 bottom-right; legacy files without the key keep a saved free position or default to top-right), optional `overlay_x`/`overlay_y` (free positions only). `theme` is intentionally ignored (system theme only).
- Startup: `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\LightAPM = "<exe>" --minimized`, validated against current exe path.

## Common Tasks

- **Change decay feel:** edit `kDefaultTauMs` in `apm_engine.h` (comment explains relation `steady APM = 60 * actions/s`); update tests that assert exact decay values.
- **Change refresh rate:** adjust `kTickIntervalMs` / `kUiRefreshIntervalMs` in `app.cpp`; keep engine tick <= 2x UI interval and never remove input drain from tick.
- **Add UI control:** update `layout()`, `paint()`, `hit_test()`, `activate()`, and `DrawState` snapshot fields so `refresh()` invalidates on changes; preserve rounded-card geometry and text alignment.
- **Overlay look:** edit `Overlay::render()` padding/fonts/colors; verify 1-, 2- and 3-digit widths plus paused label; keep `refresh()` cache checks in sync with settings fields used by `render()`.
- **New test:** put pure cases in `src\tests\test_main.cpp` and call from `main()`. Do not test Win32 APIs there.

## Verification Checklist

- **Delivery (every edit/fix/feature):** after the checks below, leave the freshly built app running for the user via the `LightAPM FPS` scheduled task (`schtasks /End`, rebuild, `schtasks /Run`, confirm process/window visible). Source edits, build output or tests alone are not a deliverable; if the task/elevation cannot be started, report which build/version remains running.
- `scripts\build.bat` ends with `TEST_OK <n> checks` and `BUILD_OK`.
- Hold a key: counts once, decays continuously (roughly 37 % left after 6 s).
- Pause/resume, reset (archives only relevant sessions and returns to idle), 5 min auto-idle end, trivial sessions discarded, history entry with app tag, Clear, hotkeys, tray, `--minimized`, `--quit`, single instance.
- Graph labels 0..400 by default and adapt above 400; hero short, graph tall.
- Overlay compact for 1/2/3 digits; drag position persists; click-through works.
- Never leave test data, personal paths, temp files or running helper processes behind.
