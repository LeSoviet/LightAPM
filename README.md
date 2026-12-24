<p align="center">
  <img src="docs/screenshots/icon.png" width="96" height="96" alt="LightAPM icon">
</p>
<h1 align="center">LightAPM</h1>
<p align="center">
  <strong>Tiny native Win32 gaming HUD: APM, FPS, temperatures and hardware usage.</strong><br>
  Global keyboard and mouse APM tracking, a customizable full-width topmost overlay, live CPU/GPU temperatures and CPU/GPU/RAM/VRAM usage, session stats and personal records, and an optional FPS counter.
</p>
<p align="center">
  <a href="https://github.com/LightSuite/LightAPM/releases/latest"><img src="https://img.shields.io/github/v/release/LightSuite/LightAPM?style=for-the-badge&logo=github&label=release&color=2ea44f" alt="Latest release"></a>
  <a href="#compatibility-and-limitations"><img src="https://img.shields.io/badge/Windows-10%2022H2%20%7C%2011%20x64-0078D4?style=for-the-badge&logo=windows&logoColor=white" alt="Windows 10 22H2 and Windows 11 x64"></a>
  <a href="#building"><img src="https://img.shields.io/badge/C%2B%2B-17-00599C?style=for-the-badge&logo=c%2B%2B&logoColor=white" alt="C++17"></a>
  <a href="#features"><img src="https://img.shields.io/badge/Framework-Win32-24292F?style=for-the-badge&logo=windows&logoColor=white" alt="Win32"></a>
  <a href="#features"><img src="https://img.shields.io/badge/Text-DirectWrite-0F172A?style=for-the-badge" alt="DirectWrite"></a>
  <a href="#features"><img src="https://img.shields.io/badge/FPS-ETW%20present%20events-6D28D9?style=for-the-badge" alt="FPS via ETW present events"></a>
  <a href="#features"><img src="https://img.shields.io/badge/Hardware-CPU%20%7C%20GPU%20%7C%20RAM%20%7C%20VRAM-E11D48?style=for-the-badge" alt="CPU/GPU temperatures and usage monitor"></a>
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

Native C++17 / Win32, single executable. It tracks APM, shows FPS, CPU/GPU temperatures and CPU/GPU/RAM/VRAM usage in one customizable overlay, and keeps session records. It runs without admin rights; the FPS counter asks for elevation once, and CPU temperature uses the signed PawnIO driver from an embedded official installer (installed automatically on an elevated start or from the tray).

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
- **Full-width, customizable overlay:** topmost, vertically draggable, resizable and opacity-controlled, with screen-corner anchors, click-through and right-click to open the main window. Dota netgraph-like style in one long row across the monitor width showing any enabled items in your chosen order: `APM`, `CPU usage`, `GPU usage`, `RAM usage`, `VRAM usage`, `CPU temp`, `GPU temp`, `FPS`, `Keys`, `Clicks` — fixed value slots, white outlined uppercase text, `--` when a reading is unavailable.
- **Hardware monitor:** live CPU temperature, GPU temperature, CPU usage, GPU usage, RAM usage and VRAM usage in the main window Hardware card and in the overlay. No vendor SDK: GPU temperature uses Windows D3DKMT adapter performance data, GPU usage uses Windows GPU Engine performance counters, VRAM usage uses GPU Adapter Memory counters divided by the DXGI dedicated VRAM total, CPU/RAM usage use Win32 system APIs. CPU temperature is read directly through the signed **PawnIO** driver and official modules (the same mechanism LibreHardwareMonitor 0.9.6+ uses), so no HWiNFO or other monitor needs to be running; the official signed installer and modules are embedded in `LightAPM.exe`. If PawnIO is missing on an elevated start with an AMD Zen or Intel CPU, LightAPM installs it silently once; when not elevated, the tray offers **Install CPU sensor driver (PawnIO)**. If PawnIO cannot be used it falls back to HWiNFO shared memory, LibreHardwareMonitor/OpenHardwareMonitor WMI, and ACPI thermal zones (`MSAcpi_ThermalZoneTemperature` / `Win32_PerfFormattedData_Counters_ThermalZoneInformation`), showing `--` only when nothing is available.
- **Optional FPS counter:** foreground app frame rate from vendor-neutral Windows ETW present events (DXGI, D3D9 and DxgKrnl, the same event family PresentMon consumes), with no injection or hooks and no vendor SDKs. The first use prompts to relaunch as administrator; an on-demand **LightAPM FPS** scheduled task prevents future UAC prompts.
- **Overlay items editor:** every overlay item is independent — `APM`, `CPU usage`, `GPU usage`, `RAM usage`, `VRAM usage`, `CPU temp`, `GPU temp`, `FPS`, `Keys`, `Clicks`. Toggle each one and reorder by dragging its row or with the up/down arrows in the main window **Overlay items** card; the order and visibility persist in `config.ini` (`overlay_items=...`) and **Reset** restores the default layout while keeping FPS if it was enabled. Default order: `APM, CPU, GPU, RAM, VRAM, CPU TEMP, GPU TEMP, FPS` (plus optional `KEYS`, `CLICKS`).
- **Main window:** current APM, peak and average, 5-minute activity graph, a Hardware card (CPU/GPU temp, CPU/GPU usage, RAM usage, VRAM usage), session totals, the Overlay items editor, a Records card with the best peak, CPU/GPU temperature average and maximum and a 7-day activity chart, and options.
- **Session lifecycle and records:** timing starts on the first counted action. A session ends when you press **End session**, after 90 seconds without actions, on quit or on sign-out; the next action starts a fresh session. You do not need to press End session to save progress: the Records card includes the active session live, and once it has at least 10 actions and 10 seconds it is checkpoint-saved immediately and every 30 seconds while new actions arrive (updating the same row), while the 90-second idle end and quit finalize it automatically. Automatic endings archive sessions with at least 10 actions and 10 seconds; manual **End session** saves any session with at least one action. Sessions store their dominant foreground app, first-to-last action duration, consistent average APM, best 10 s/60 s sustained APM, and the average and maximum CPU/GPU temperature observed while the session was active. The Records card aggregates saved sessions into best peak (with app and date), CPU/GPU temperature average/max and the last 7 days of activity.
- **Hotkeys and tray:** `Ctrl+Shift+O` overlay, `Ctrl+Shift+R` end session, `Ctrl+Shift+P` pause, `Ctrl+Shift+C` click-through. Tray menu: Open, Show overlay, Click-through, Show FPS counter, Install CPU sensor driver (PawnIO), Overlay position, Pause counting, End session, Start with Windows and Quit.
- **Windows integration:** follows the Windows light/dark theme and accent color, per-monitor DPI aware, single instance, portable data in `%APPDATA%\LightAPM`.

## Download

Get the latest `LightAPM-v*-win64.zip` from [Releases](https://github.com/LightSuite/LightAPM/releases/latest), unzip it and run `LightAPM.exe`. No installer is needed: the PawnIO CPU sensor installer and modules for CPU temperatures are embedded in the executable and installed only when needed.

## Usage

Run `LightAPM.exe` (`--minimized` starts in the tray, `--quit` closes the running instance). Closing the window hides it to the tray.

- Drag the overlay with the left mouse button, or choose a corner with the tray **Overlay position** menu or the **Anchor** button.
- In the main window **Overlay items** card, tick the items you want (`APM`, `CPU usage`, `GPU usage`, `RAM usage`, `VRAM usage`, `CPU temp`, `GPU temp`, `FPS`, `Keys`, `Clicks`) and drag a row (or use the up/down arrows) to set their left-to-right order in the overlay; **Reset** restores the default order and visibility.
- `FPS` needs administrator permissions / Performance Log Users: the first time accept the prompt (or the **LightAPM FPS** task); later launches reuse the task without asking again. The tray **Show FPS counter** item toggles it too.
- CPU temperature works out of the box on AMD Zen (Ryzen/Threadripper/EPYC, family 17h-1Ah) and Intel CPUs through the embedded **PawnIO** sensor driver and signed modules; when LightAPM runs elevated (for example from the **LightAPM FPS** task) it installs PawnIO silently the first time, otherwise use the tray **Install CPU sensor driver (PawnIO)** item (Windows asks for permission). PawnIO can be removed anytime from **Settings > Apps**; LightAPM then falls back to HWiNFO shared memory, LibreHardwareMonitor/OpenHardwareMonitor WMI or ACPI thermal zones, or shows `--`.
- **Click-through** passes mouse input to the game; toggle it from the overlay options, tray menu or `Ctrl+Shift+C`.
- Right-click the overlay to open the main window. **End session** (also in the tray menu and `Ctrl+Shift+R`, disabled while idle) saves the current session immediately when it has at least one action and returns to idle until the next action; **Clear** in the Records card deletes saved sessions/records (the live active session reappears on the next update). If you never press End session, Records still updates live, the active session is checkpoint-saved every 30 seconds once relevant, and it closes automatically after 90 seconds without actions; quitting also archives relevant sessions.
- Records group sessions by their dominant foreground app (for example `dota2.exe`); sessions without an app show `Session`. Older sessions without sustained or temperature data show `--` for the missing metrics.

## Compatibility and limitations

| Area | Windows 10 22H2 x64 | Windows 11 x64 | Notes |
|---|---|---|---|
| APM counting, overlay, stats, records | Supported | Supported | No administrator rights needed. |
| CPU/GPU usage, GPU temp, RAM/VRAM usage | Supported | Supported | Standard Windows APIs: `GetSystemTimes`, `GlobalMemoryStatusEx`, PDH GPU counters and D3DKMT; `--` when a sensor/counter is not exposed. |
| CPU temperature (PawnIO) | Supported | Supported | AMD Zen (17h-1Ah) and Intel CPUs. Uses the signed PawnIO driver + embedded official modules; installed silently on an elevated start or via the tray item (UAC). Falls back to HWiNFO shared memory, LibreHardwareMonitor/OpenHardwareMonitor WMI or ACPI thermal zones, otherwise `--`. |
| FPS counter with administrator rights or Performance Log Users | Supported | Supported | Uses ETW present events; see limitations below. |
| FPS counter as a standard user | Not available (`--`) | Not available (`--`) | Windows blocks ETW trace sessions; enabling FPS offers an elevated relaunch or the **LightAPM FPS** task. |
| Start with Windows (`--minimized`) | Supported | Supported | Runs non-elevated, so FPS stays `--` and PawnIO CPU temp may fall back/`--` unless the account is in Performance Log Users or LightAPM is started elevated separately. |
| Other Windows versions or architectures | Untested / unsupported | Untested / unsupported | The release is built for x64 Windows 10 22H2 and Windows 11. |

- **ETW permissions:** Microsoft requires administrators or members of the **Performance Log Users** group to control event tracing sessions ([Microsoft documentation](https://learn.microsoft.com/en-us/windows/win32/etw/controlling-event-tracing-sessions)). Without either, FPS shows `--`. Membership can expose sensitive system telemetry, so grant it only when needed. Enabling FPS can relaunch as administrator once and installs the on-demand **LightAPM FPS** task to avoid future UAC prompts; `--minimized` startup never prompts or runs that task.
- **FPS source:** reads OS ETW present events from `Microsoft-Windows-DXGI`, `Microsoft-Windows-D3D9` and `Microsoft-Windows-DxgKrnl`. It is vendor-neutral across NVIDIA, AMD and Intel and uses the same event family as PresentMon, not vendor SDKs. There is no DLL injection and no graphics API hooking, but the game and Windows must still emit the present events (for example, some Vulkan/OpenGL games only expose kernel present-history events).
- **Hardware sources and limits:** CPU usage comes from `GetSystemTimes`, RAM usage from `GlobalMemoryStatusEx`, GPU usage from PDH `GPU Engine(*)\Utilization Percentage` (reports the busiest engine, similar to Task Manager), VRAM usage from PDH `GPU Adapter Memory(*)\Dedicated Usage` split by the DXGI adapter with the largest dedicated VRAM (percentage of that adapter's dedicated memory, `--` when DXGI/PDH expose no adapter), and GPU temperature from `D3DKMTQueryAdapterInfo(KMTQAITYPE_ADAPTERPERFDATA)` where the display driver exposes it (otherwise `--`). CPU temperature is resolved through a generic chain, never a machine-specific setting: (1) **PawnIO** direct sensor with the embedded signed `AMDFamily17` (AMD Zen 17h-1Ah) or `IntelMSR` module; (2) HWiNFO shared memory (free edition stops publishing after about 12 hours until restarted); (3) LibreHardwareMonitor/OpenHardwareMonitor WMI namespaces (LHM 0.9.4 and older expose WMI; newer builds removed the provider); (4) ACPI thermal zones through `MSAcpi_ThermalZoneTemperature` and `Win32_PerfFormattedData_Counters_ThermalZoneInformation` (a system/chassis zone that tracks CPU temperature on most laptops, while many desktop boards declare no zone). PawnIO is a signed kernel driver (GPL-2.0, modules LGPL-2.1) and some kernel anti-cheats keep blocklists of hardware-access drivers; if a game refuses to start, uninstall PawnIO from Settings > Apps and only CPU temperature falls back. ACPI readings commonly need administrator rights, which the **LightAPM FPS** task already provides.
- **ETW limits and restrictions:** Windows limits the number of active ETW sessions; if the global limit is reached, LightAPM reports the error and FPS stays `--` until other tracing sessions close. Group policy, security/EDR software or anti-cheat can also restrict trace sessions or present providers.
- **Fullscreen and anti-cheat:** the overlay is a topmost layered window and works over borderless/windowed games; exclusive fullscreen may cover or hide it. Anti-cheat software may block overlays or ETW present events. LightAPM does not bypass anti-cheat and compatibility is not guaranteed.
- **Hybrid GPU and multi-swapchain:** FPS follows the foreground process only and counts all present events from that process ID. Hybrid/multi-GPU systems, multiple monitors, compositors, multiple swapchains or frame-generation features in the same process can overcount or make readings unstable; frames are not attributed per GPU or swapchain.
- **Overlay:** one overlay only, a single full-width row in the top or bottom of a monitor work area (vertical drag / free y persists; left/right anchors coincide); it shows the enabled items in the configured order and hides when none are enabled. It may be covered by exclusive fullscreen, the secure desktop or other topmost windows. Settings live in `%APPDATA%\LightAPM\config.ini` (`overlay_items=apm+,cpu_usage+,...` holds the custom order/visibility); archived sessions in `%APPDATA%\LightAPM\history.csv` (`start_unix,duration_ms,keys,clicks,peak_apm,avg_apm,app,peak_10s_apm,peak_60s_apm,avg_cpu_temp,max_cpu_temp,avg_gpu_temp,max_gpu_temp`, temperatures in tenths of Celsius, 0 = unavailable; older 6- to 12-field rows still load).
- **Record retention:** only the newest 100 sessions are kept and aggregated into the Records card; the active session is kept as the newest row and checkpointed every 30 seconds once relevant. Automatic endings discard sessions shorter than 10 seconds or with fewer than 10 actions; manual **End session** saves any session with at least one action.
- Each action adds `10 APM` (6 s time constant) and decays by `exp(-dt / 6 s)`; a sustained `R` actions/s settles at `60 × R` APM.

## Building

Requires MinGW-w64 `g++` (C++17) and `windres` on `PATH`; links the Windows `pdh` and `dxgi` system libraries for GPU counters/VRAM. The version is defined in `src\app_version.h`.

Embedded third-party resources in `resources\`: unmodified official `PawnIO_setup.exe` 2.2.0 (source: https://github.com/namazso/PawnIO.Setup/releases/tag/2.2.0, driver GPL-2.0: https://github.com/namazso/PawnIO) and signed PawnIO modules 0.2.12 `AMDFamily17.bin` / `IntelMSR.bin` (LGPL-2.1: https://github.com/namazso/PawnIO.Modules/releases/tag/0.2.12). Checksums, license texts and notices are in `resources\PAWNIO-NOTICE.txt`.

```powershell
.\scripts\build.bat
.\scripts\release-local.ps1 -BackupDir <dir>
```

`build.bat` builds `LightAPM.exe` and the tests. `release-local.ps1` also packages `LightAPM-v<version>-win64.zip` and its `.sha256`. CI runs the tests on every push; pushing a `v*` tag publishes a GitHub release.

## License

MIT. See [LICENSE](LICENSE).

## Author

Daniel Khadour
