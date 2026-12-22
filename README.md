<p align="center">
  <img src="docs/screenshots/icon.png" width="96" height="96" alt="LightAPM icon">
</p>
<h1 align="center">LightAPM</h1>
<p align="center">
  <strong>Tiny native Win32 Actions Per Minute counter for gaming.</strong><br>
  Global keyboard and mouse tracking, a compact topmost overlay, session stats and personal records, and an optional FPS counter.
</p>
<p align="center">
  <a href="https://github.com/LightSuite/LightAPM/releases/latest"><img src="https://img.shields.io/github/v/release/LightSuite/LightAPM?style=for-the-badge&logo=github&label=release&color=2ea44f" alt="Latest release"></a>
  <a href="#compatibility-and-limitations"><img src="https://img.shields.io/badge/Windows-10%2022H2%20%7C%2011%20x64-0078D4?style=for-the-badge&logo=windows&logoColor=white" alt="Windows 10 22H2 and Windows 11 x64"></a>
  <a href="#building"><img src="https://img.shields.io/badge/C%2B%2B-17-00599C?style=for-the-badge&logo=c%2B%2B&logoColor=white" alt="C++17"></a>
  <a href="#features"><img src="https://img.shields.io/badge/Framework-Win32-24292F?style=for-the-badge&logo=windows&logoColor=white" alt="Win32"></a>
  <a href="#features"><img src="https://img.shields.io/badge/Text-DirectWrite-0F172A?style=for-the-badge" alt="DirectWrite"></a>
  <a href="#features"><img src="https://img.shields.io/badge/FPS-ETW%20present%20events-6D28D9?style=for-the-badge" alt="FPS via ETW present events"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/LightSuite/LightAPM?style=for-the-badge&color=blue" alt="MIT License"></a>
</p>
<p align="center">
  <a href="#demo">Demo</a> ·
  <a href="#features">Features</a> ·
  <a href="#download">Download</a> ·
  <a href="#usage">Usage</a> ·
  <a href="#compatibility-and-limitations">Compatibility</a> ·
  <a href="#building">Building</a>
</p>

Native C++17 / Win32, single executable. No installer, service or driver; it runs without admin rights (the optional FPS counter asks for elevation once).

## Demo

<p align="center">
  <img src="docs/screenshots/demo.gif" alt="LightAPM overlay over Dota 2 with a zoomed view of the overlay" width="640">
</p>
<p align="center">
  <img src="docs/screenshots/main-window.png" alt="LightAPM main window" width="340">
</p>

## Features

- **Live APM with smooth decay:** each key press or click adds to the rate and decays continuously, so it never stays stuck.
- **Accurate counting:** one action per press/release cycle; held keys (OS auto-repeat) count once; injected input is ignored by default.
- **Compact overlay:** topmost, draggable, resizable and opacity-controlled, with screen-corner anchors, click-through and right-click to open the main window. Dota netgraph-like style: `APM / FPS` and optional `KEYS / CLICKS` rows, fixed size, white outlined uppercase text, `--` when FPS has no reading.
- **Optional FPS counter:** foreground app frame rate from vendor-neutral Windows ETW present events (DXGI, D3D9 and DxgKrnl, the same event family PresentMon consumes), with no injection or hooks and no vendor SDKs. The first use prompts to relaunch as administrator; an on-demand **LightAPM FPS** scheduled task prevents future UAC prompts.
- **Main window:** current APM, peak and average, 5-minute activity graph, session totals, a Records card with personal bests, top apps and a 7-day activity chart, and options.
- **Session lifecycle and records:** timing starts on the first counted action. A session ends when you press **End session**, after 90 seconds without actions, on quit or on sign-out; the next action starts a fresh session. You do not need to press End session to save progress: the Records card includes the active session live, and once it has at least 10 actions and 10 seconds it is checkpoint-saved immediately and every 30 seconds while new actions arrive (updating the same row), while the 90-second idle end and quit finalize it automatically. Automatic endings archive sessions with at least 10 actions and 10 seconds; manual **End session** saves any session with at least one action. Sessions store their dominant foreground app, first-to-last action duration, consistent average APM and best 10 s/60 s sustained APM. The Records card aggregates saved sessions into best peak (with app and date), best average, best 10 s/60 s, top apps and the last 7 days of activity.
- **Hotkeys and tray:** `Ctrl+Shift+O` overlay, `Ctrl+Shift+R` reset, `Ctrl+Shift+P` pause, `Ctrl+Shift+C` click-through. Tray menu for overlay options, FPS, pause, reset, Start with Windows and quit.
- **Windows integration:** follows the Windows light/dark theme and accent color, per-monitor DPI aware, single instance, portable data in `%APPDATA%\LightAPM`.

## Download

Get the latest `LightAPM-v*-win64.zip` from [Releases](https://github.com/LightSuite/LightAPM/releases/latest), unzip it and run `LightAPM.exe`.

## Usage

Run `LightAPM.exe` (`--minimized` starts in the tray, `--quit` closes the running instance). Closing the window hides it to the tray.

- Drag the overlay with the left mouse button, or choose a corner with the tray **Overlay position** menu or the **Anchor** button.
- Enable **APM details** to show the `KEYS / CLICKS` row.
- Enable **Show FPS counter** to show `FPS`. The first time, accept the administrator prompt (or use an account in **Performance Log Users**); later launches reuse the **LightAPM FPS** scheduled task without asking again.
- **Click-through** passes mouse input to the game; toggle it from the overlay options, tray menu or `Ctrl+Shift+C`.
- Right-click the overlay to open the main window. **End session** (also in the tray menu and `Ctrl+Shift+R`, disabled while idle) saves the current session immediately when it has at least one action and returns to idle until the next action; **Clear** in the Records card deletes saved sessions/records (the live active session reappears on the next update). If you never press End session, Records still updates live, the active session is checkpoint-saved every 30 seconds once relevant, and it closes automatically after 90 seconds without actions; quitting also archives relevant sessions.
- Records group sessions by their dominant foreground app (for example `dota2.exe`); sessions without an app show `Session`. Older sessions without sustained data show `--` for Best 10 s/60 s.

## Compatibility and limitations

| Area | Windows 10 22H2 x64 | Windows 11 x64 | Notes |
|---|---|---|---|
| APM counting, overlay, stats, records | Supported | Supported | No administrator rights needed. |
| FPS counter with administrator rights or Performance Log Users | Supported | Supported | Uses ETW present events; see limitations below. |
| FPS counter as a standard user | Not available (`--`) | Not available (`--`) | Windows blocks ETW trace sessions; enabling FPS offers an elevated relaunch or the **LightAPM FPS** task. |
| Start with Windows (`--minimized`) | Supported | Supported | Runs non-elevated, so FPS stays `--` unless the account is in Performance Log Users or LightAPM is started elevated separately. |
| Other Windows versions or architectures | Untested / unsupported | Untested / unsupported | The release is built for x64 Windows 10 22H2 and Windows 11. |

- **ETW permissions:** Microsoft requires administrators or members of the **Performance Log Users** group to control event tracing sessions ([Microsoft documentation](https://learn.microsoft.com/en-us/windows/win32/etw/controlling-event-tracing-sessions)). Without either, FPS shows `--`. Membership can expose sensitive system telemetry, so grant it only when needed. Enabling FPS can relaunch as administrator once and installs the on-demand **LightAPM FPS** task to avoid future UAC prompts; `--minimized` startup never prompts or runs that task.
- **FPS source:** reads OS ETW present events from `Microsoft-Windows-DXGI`, `Microsoft-Windows-D3D9` and `Microsoft-Windows-DxgKrnl`. It is vendor-neutral across NVIDIA, AMD and Intel and uses the same event family as PresentMon, not vendor SDKs. There is no DLL injection and no graphics API hooking, but the game and Windows must still emit the present events (for example, some Vulkan/OpenGL games only expose kernel present-history events).
- **ETW limits and restrictions:** Windows limits the number of active ETW sessions; if the global limit is reached, LightAPM reports the error and FPS stays `--` until other tracing sessions close. Group policy, security/EDR software or anti-cheat can also restrict trace sessions or present providers.
- **Fullscreen and anti-cheat:** the overlay is a topmost layered window and works over borderless/windowed games; exclusive fullscreen may cover or hide it. Anti-cheat software may block overlays or ETW present events. LightAPM does not bypass anti-cheat and compatibility is not guaranteed.
- **Hybrid GPU and multi-swapchain:** FPS follows the foreground process only and counts all present events from that process ID. Hybrid/multi-GPU systems, multiple monitors, compositors, multiple swapchains or frame-generation features in the same process can overcount or make readings unstable; frames are not attributed per GPU or swapchain.
- **Overlay:** one overlay only, positioned in a monitor work area; it may be covered by exclusive fullscreen, the secure desktop or other topmost windows. Settings live in `%APPDATA%\LightAPM\config.ini`; archived sessions in `%APPDATA%\LightAPM\history.csv` (`start_unix,duration_ms,keys,clicks,peak_apm,avg_apm,app,peak_10s_apm,peak_60s_apm`; older six-, seven- and eight-field rows still load).
- **Record retention:** only the newest 100 sessions are kept and aggregated into the Records card; the active session is kept as the newest row and checkpointed every 30 seconds once relevant. Automatic endings discard sessions shorter than 10 seconds or with fewer than 10 actions; manual **End session** saves any session with at least one action.
- Each action adds `10 APM` (6 s time constant) and decays by `exp(-dt / 6 s)`; a sustained `R` actions/s settles at `60 × R` APM.

## Building

Requires MinGW-w64 `g++` (C++17) and `windres` on `PATH`. The version is defined in `src\app_version.h`.

```powershell
.\scripts\build.bat
.\scripts\release-local.ps1 -BackupDir <dir>
```

`build.bat` builds `LightAPM.exe` and the tests. `release-local.ps1` also packages `LightAPM-v<version>-win64.zip` and its `.sha256`. CI runs the tests on every push; pushing a `v*` tag publishes a GitHub release.

## License

MIT. See [LICENSE](LICENSE).

## Author

Daniel Khadour
