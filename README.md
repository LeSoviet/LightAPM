<p align="center">
  <img src="docs/screenshots/icon.png" width="96" height="96" alt="LightAPM icon">
</p>
<h1 align="center">LightAPM</h1>
<p align="center">
  <strong>Tiny native Win32 gaming HUD: APM, FPS, temperatures and hardware usage.</strong><br>
  Global APM tracking, live CPU/GPU temperatures and CPU/GPU/RAM/VRAM usage in a customizable full-width overlay.
</p>
<p align="center">
  <a href="https://github.com/LightSuite/LightAPM/releases/latest"><img src="https://img.shields.io/github/v/release/LightSuite/LightAPM?style=for-the-badge&logo=github&label=release&color=2ea44f" alt="Latest release"></a>
  <a href="#compatibility"><img src="https://img.shields.io/badge/Windows-10%2022H2%20%7C%2011%20x64-0078D4?style=for-the-badge&logo=windows&logoColor=white" alt="Windows 10 22H2 and Windows 11 x64"></a>
  <a href="#building"><img src="https://img.shields.io/badge/C%2B%2B-17-00599C?style=for-the-badge&logo=c%2B%2B&logoColor=white" alt="C++17"></a>
  <a href="#features"><img src="https://img.shields.io/badge/FPS-ETW-6D28D9?style=for-the-badge" alt="FPS via ETW present events"></a>
  <a href="#features"><img src="https://img.shields.io/badge/Hardware-CPU%20%7C%20GPU%20%7C%20RAM%20%7C%20VRAM-E11D48?style=for-the-badge" alt="CPU/GPU temperatures and usage"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/LightSuite/LightAPM?style=for-the-badge&color=blue" alt="MIT License"></a>
</p>
<p align="center">
  <a href="#demo">Demo</a> ·
  <a href="#features">Features</a> ·
  <a href="#download">Download</a> ·
  <a href="#usage">Usage</a> ·
  <a href="#compatibility">Compatibility</a> ·
  <a href="#building">Building</a>
</p>

Native C++17 / Win32, single portable exe. Runs without admin rights; FPS asks for elevation once and CPU temperature uses the embedded signed PawnIO driver when available.

## Demo

<p align="center">
  <img src="docs/screenshots/demo.gif" alt="LightAPM overlay over Dota 2" width="640">
</p>
<p align="center">
  <img src="docs/screenshots/main-window.png" alt="LightAPM main window" width="340">
</p>

## Features

- **APM:** keys and clicks with smooth decay; one action per press; injected input ignored.
- **Customizable overlay:** full-width single row or compact box panel, drag, anchor, opacity/size, click-through. Enable and drag-reorder any item: `APM`, CPU/GPU/RAM/VRAM usage, CPU/GPU temp, `FPS`, `Keys`, `Clicks`.
- **Hardware monitor:** CPU/GPU temperatures + CPU/GPU/RAM/VRAM usage in the Hardware card and overlay. CPU temp uses PawnIO (AMD Zen / Intel) with HWiNFO, LibreHardwareMonitor/OpenHardwareMonitor WMI and ACPI fallbacks; `--` if no source exists.
- **FPS:** foreground frame rate from ETW present events; first use asks for admin and installs the on-demand **LightAPM FPS** task.
- **Main window:** compact Overview card (APM, Actions, Keys, Clicks, Session), APM graph, Hardware card, Overlay items editor, Records summary and options.
- **Automatic sessions + records:** sessions start with your first action and auto-save after a configurable idle timeout (default 90 s); live active session + 30 s checkpoints; stores CPU/GPU temperature average and maximum per session.
- **Hotkeys:** `Ctrl+Shift+O` overlay · `Ctrl+Shift+R` end session · `Ctrl+Shift+P` pause · `Ctrl+Shift+C` click-through.
- **Portable:** follows Windows theme, per-monitor DPI, single instance, data in `%APPDATA%\LightAPM`.

## Download

Get the latest `LightAPM-v*-win64.zip` from [Releases](https://github.com/LightSuite/LightAPM/releases/latest), unzip and run `LightAPM.exe`.

Or run `LightAPM-v*-Setup-win64.exe` for an all-users install to `%ProgramFiles%\LightAPM` (Windows asks for administrator rights once, then continues automatically) with a SYSTEM CHECK for CPU, GPU and PawnIO, optional Desktop/Start menu shortcuts and a checkbox to launch LightAPM unelevated when you click **Finish**. Uninstall it from Settings > Apps; updates replace an older per-user install in place, and your settings and history in `%APPDATA%\LightAPM` are kept unless you tick **Also remove settings and history**.

## Usage

- Run `LightAPM.exe` (`--minimized` tray, `--quit` closes). Closing the window hides it to the tray.
- Tray: single click opens the quick panel (APM, session time and counts, CPU/GPU temps, CPU sensor state, **Show overlay** switch, **Reset session** with confirmation, **Open LightAPM**, **Refresh**); double click opens the main window; right-click toggles the quick panel on single click or quits.
- Overlay: drag vertically in bar mode or freely in box mode; toggle visibility from the main window or quick panel; switch bar/box with **Box overlay** and pick an anchor with the **Anchor** button; tick/drag items in **Overlay items** (or ▲▼, **Reset**).
- FPS: accept the admin prompt once; later runs reuse the **LightAPM FPS** task. Enable the `FPS` item in **Overlay items**.
- CPU temp: PawnIO installs silently on elevated start or via the quick panel **Install** pill next to CPU sensor (UAC); remove it in Settings > Apps.
- **Click-through** (`Ctrl+Shift+C` or the main window button) passes mouse input to the game; right-click the overlay opens the main window.
- Sessions save automatically after idle (configurable in **Options**), on quit/quick panel **Reset session**, or with `Ctrl+Shift+R`; **Records** shows best peak, CPU/GPU temps and 7-day activity.

## Compatibility

| Area | Windows 10/11 x64 | Notes |
|---|---|---|
| APM, overlay, stats, records | Yes | No admin needed. |
| Portable zip | Yes | Unzip and run; no admin needed. |
| Setup installer | Admin (UAC) | All-users install to `%ProgramFiles%\LightAPM`; uninstall from Settings > Apps. |
| CPU/GPU temps, usage, RAM/VRAM | Yes | D3DKMT GPU temp, PDH usage; `--` if unsupported. |
| CPU temp (PawnIO) | Yes* | AMD Zen 17h-1Ah and Intel; signed driver installed on elevated start or from the quick panel; fallbacks HWiNFO/LHM/ACPI. |
| FPS | Admin / Performance Log Users | ETW present events; first use can relaunch elevated and install the task. |
| `--minimized` | Yes | Non-elevated: FPS stays `--`, CPU temp may fall back/`--`. |

- **FPS limits:** no injection/hooks; exclusive fullscreen or anti-cheat may hide the overlay or block ETW; hybrid GPUs/multiple swapchains can skew readings.
- **Hardware sources:** CPU/GPU usage, RAM, VRAM and GPU temp use standard Windows APIs/PDH/D3DKMT. CPU temp chain: PawnIO → HWiNFO shared memory → LHM/OHM WMI → ACPI thermal zones.
- **PawnIO:** signed kernel driver (GPL-2.0, modules LGPL-2.1); some anti-cheats block hardware drivers; uninstall from Settings > Apps and only CPU temp falls back. `--minimized` starts non-elevated, so PawnIO CPU temp may need an elevated start or fallback.
- **Data:** settings in `%APPDATA%\LightAPM\config.ini`; up to 100 sessions in `history.csv` (older rows still load).

## Building

Requires MinGW-w64 `g++` (C++17) and `windres`; links `pdh` and `dxgi`. Embedded PawnIO resources: official unmodified `PawnIO_setup.exe` 2.2.0 + modules 0.2.12 `AMDFamily17.bin` / `IntelMSR.bin`; see `resources\PAWNIO-NOTICE.txt` and license files.

```powershell
.\scripts\build.bat
.\scripts\release-local.ps1
```

`build.bat` builds and tests `LightAPM.exe`, `LightAPM-tests.exe` and `LightAPM-Setup.exe`; `release-local.ps1` packages the portable zip, setup exe and their SHA-256 files into `dist\` (`-BackupDir <dir>` also updates a backup copy). CI tests every push; a `v*` tag publishes a GitHub release. `scripts\test_installer.ps1` checks the setup in sandbox mode without a real system install.

## License

MIT. See [LICENSE](LICENSE).

## Author

Daniel Khadour
