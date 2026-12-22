# LightAPM

A tiny, portable native Windows APM (Actions Per Minute) counter for gaming: global keyboard and mouse tracking, a compact topmost overlay, session stats and history.

Native C++17 / Win32, single executable, no installer, service or driver. Runs without administrator rights; the optional FPS counter asks to relaunch elevated because Windows ETW tracing requires it.

## Demo

![LightAPM overlay counting and decaying](docs/screenshots/demo.gif)

## Features

- **Live APM with smooth decay:** each key press adds to the rate and the value continuously decays when you stop, so it never stays stuck.
- **Accurate key counting:** one action per press + release cycle; holding a key (OS auto-repeat) counts once, while mouse clicks count once per button press.
- **Compact overlay:** topmost, draggable, resizable and opacity-controlled; width follows the actual number of digits. Optional **APM details** row, click-through mode, right-click opens the main window. The overlay follows a Dota netgraph-like style: transparent background, uppercase white text with a dark outline, labels in a left column and values right-aligned in fixed columns. Row 1 is `APM / FPS` with both values, and enabling **APM details** adds `KEYS / CLICKS` below; FPS shows `--` when there is no reading. Four-digit slots keep the overlay size fixed as values change. Snap to a screen corner (top/bottom, left/right) from the tray menu or the **Anchor** button.
- **Optional FPS counter:** foreground app frame rate in the overlay, read from Windows ETW present events (DXGI, D3D9 and DxgKrnl, the same source PresentMon uses) with no injection or hooks. Enable **Show FPS counter** in the main window or tray; the first time Windows asks to relaunch LightAPM as administrator (or run it from an account in the **Performance Log Users** group). After that, LightAPM registers an on-demand per-user scheduled task ("LightAPM FPS", highest privileges) and uses it on later launches, so UAC is not requested again. APM and FPS refresh at the same 4 Hz cadence.
- **Main window:** current APM, peak and average, activity graph for the last 5 minutes with an adaptive axis (0-400 by default), keys/clicks/actions totals and session time.
- **Session history:** recent sessions with peak, average, duration, date and action count; Reset archives the current session and Clear empties the list.
- **Global hotkeys:** toggle overlay, reset, pause and click-through without leaving the game.
- **Tray integration:** tray icon with menu (Open, Show overlay, Click-through, Show FPS counter, Pause, Reset, Start with Windows, Quit). Closing the window hides it to the tray.
- **Windows integration:** follows the Windows light/dark theme and accent color automatically, per-monitor DPI aware, per-user "Start with Windows" (minimized), single instance.
- **Portable and private:** all data stays local in `%APPDATA%\LightAPM`; no telemetry, no network access.

## Download

Download the latest `LightAPM-v*-win64.zip` from [Releases](https://github.com/LeSoviet/LightAPM/releases/latest), unzip it and run `LightAPM.exe`.

## Screenshots

![LightAPM main window](docs/screenshots/main-window.png)

## Usage

Run `LightAPM.exe`. The main window and overlay appear; the overlay stays above games and other apps.

| Shortcut | Action |
| --- | --- |
| `Ctrl+Shift+O` | Show / hide the overlay |
| `Ctrl+Shift+R` | Reset the current session (archives it to history) |
| `Ctrl+Shift+P` | Pause / resume counting |
| `Ctrl+Shift+C` | Toggle overlay click-through |

- **Move the overlay:** drag it with the left mouse button (dragging switches it to a free position). Or pick a screen corner with the tray menu **Overlay position** (top/bottom, left/right) or the **Anchor** button in the main window, which cycles the corners. The chosen corner is re-applied on every monitor/DPI change.
- **Overlay menu:** right-click the overlay to open the main window. Use the main window or tray menu for the remaining actions.
- **Click-through:** when enabled, mouse clicks pass through the overlay to the app or game underneath. Disable it from the main window checkbox, tray menu or `Ctrl+Shift+C`.
- **FPS counter:** enable **Show FPS counter**. The first time, a prompt offers to relaunch LightAPM as administrator (or it starts through the installed "LightAPM FPS" scheduled task); accept to see the FPS column in the overlay. Later launches reuse that permission without prompting. It follows the foreground window and shows `FPS : --` when that app presents no frames (desktop, browser, LightAPM itself) or no permission is available.
- **Close button:** hides LightAPM to the tray and keeps counting. Quit from the tray menu or run `LightAPM.exe --quit`.

## Settings and data

- Settings: `%APPDATA%\LightAPM\config.ini` (counting toggles, overlay visibility/click-through/APM details/FPS, opacity, scale, corner anchor or saved overlay position).
- History: `%APPDATA%\LightAPM\history.csv` (last 100 sessions).
- "Start with Windows" writes a per-user `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\LightAPM` entry pointing to the current executable with `--minimized`.
- FPS permission: after the first elevated start, an on-demand per-user Task Scheduler entry named `LightAPM FPS` (interactive token, highest privileges, no triggers, action `"<exe>" --takeover`) is registered so later launches start elevated without UAC. It is updated automatically if the executable moves.

## Command line

```text
LightAPM.exe               launch normally (main window + overlay)
LightAPM.exe --minimized   start hidden in the tray (alias: --tray)
LightAPM.exe --quit        close the running instance cleanly
LightAPM.exe --takeover    internal: wait for a previous instance while relaunching elevated
```

## How APM is calculated

- Each discrete key press or mouse click adds `10 APM` (with the default 6 second time constant) and the total decays continuously by `exp(-dt / 6 s)`.
- A sustained rate of `R` actions per second settles at `60 × R` APM, and a single action fades out within a few seconds.
- Keys are counted on the up-to-down transition only; OS auto-repeat while holding a key is ignored until the key is released. Mouse clicks count on button down.
- Input injected by automation (for example `SendInput`) is ignored by default (`Ignore injected` checkbox).

## Requirements

- Windows 10 or 11 (x64).
- No additional runtime dependencies (uses built-in Windows DLLs: GDI+, DirectWrite, shell, advapi32, ole32).
- FPS counter: administrator rights or membership in **Performance Log Users** (Windows ETW real-time sessions). Everything else works without elevation.

## Notes and limitations

- LightAPM uses standard Windows low-level input hooks. Both keyboard and mouse are counted globally while the app is running; use Pause (`Ctrl+Shift+P`) or Reset when needed.
- Games running as administrator do not send input to a non-elevated hook. Run LightAPM at the same elevation if your game is elevated. Some anti-cheat protected games may restrict global hooks or overlays.
- The overlay uses normal topmost layered windows and works over borderless/windowed games. Exclusive fullscreen games may cover it; use borderless or windowed fullscreen for the overlay.
- The overlay position is stored in physical pixels and clamped to the monitor work area on load.
- The FPS counter reads present events from the foreground process only; it does not inject into games or hook graphics APIs. Some games using only Vulkan/OpenGL are covered through kernel present-history events. If FPS requires elevation, the "Start with Windows" entry starts non-elevated, so FPS stays hidden there unless the account is in Performance Log Users.

## Building

Requirements: MinGW-w64 `g++` (C++17) and `windres` in `PATH`. The version is defined in `src\app_version.h`.

```powershell
.\scripts\build.bat
```

Builds `build\LightAPM.exe` and `build\LightAPM-tests.exe`, then runs the unit tests (`TEST_OK` and `BUILD_OK`).

```powershell
.\scripts\release-local.ps1 -BackupDir <dir>
```

Builds, tests, packages `LightAPM-v<version>-win64.zip` plus its `.sha256` into `dist\` (or the given backup directory) and optionally syncs a backup copy.

GitHub Actions workflows:

- `CI` builds and runs the tests on every push and pull request (MSYS2 UCRT64 toolchain).
- `Release` runs when a `v*` tag is pushed: builds, tests, checks the tag matches `src\app_version.h`, packages the portable zip, attests build provenance and publishes the GitHub release.

## Project structure

```text
LightAPM\
├── .github\                 CI, release workflow and issue template
├── docs\screenshots\        README screenshots and demo GIF
├── resources\               icon and Win32 resource script
├── scripts\                 build.bat and release-local.ps1
├── skills\                  engineering and release guides for agents
└── src\
    ├── app.cpp / app.h      session controller, timer, hotkeys, tray menu
    ├── app_version.h        single source of truth for the version
    ├── main.cpp             wWinMain, DPI, single instance, CLI flags
    ├── core\                pure logic: APM engine, key edge filter, settings, formatting
    ├── platform\            input hooks, storage, Win32 utilities
    ├── ui\                  main window, overlay, theme, DirectWrite text, GDI+ canvas, tray
    └── tests\               unit tests for the pure core logic
```

## License

MIT. See [LICENSE](LICENSE).

## Author

Daniel Khadour
