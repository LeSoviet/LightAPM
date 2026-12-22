# LightAPM

A tiny portable Windows APM (Actions Per Minute) counter for gaming: global keyboard and mouse tracking, a compact topmost overlay, session stats, history and an optional FPS counter.

Native C++17 / Win32, single executable. No installer, service or driver; it runs without admin rights (the optional FPS counter asks for elevation once).

## Demo

![LightAPM overlay over Dota 2 with a zoomed view of the overlay](docs/screenshots/demo.gif)

![LightAPM main window](docs/screenshots/main-window.png)

## Features

- **Live APM with smooth decay:** each key press or click adds to the rate and decays continuously, so it never stays stuck.
- **Accurate counting:** one action per press/release cycle; held keys (OS auto-repeat) count once; injected input is ignored by default.
- **Compact overlay:** topmost, draggable, resizable and opacity-controlled, with screen-corner anchors, click-through and right-click to open the main window. Dota netgraph-like style: `APM / FPS` and optional `KEYS / CLICKS` rows, fixed size, white outlined uppercase text, `--` when FPS has no reading.
- **Optional FPS counter:** foreground app frame rate from Windows ETW present events (DXGI, D3D9 and DxgKrnl, same source as PresentMon), with no injection or hooks. The first use prompts to relaunch as administrator; an on-demand **LightAPM FPS** scheduled task prevents future UAC prompts.
- **Main window:** current APM, peak and average, 5-minute activity graph, session totals, history and options.
- **Hotkeys and tray:** `Ctrl+Shift+O` overlay, `Ctrl+Shift+R` reset, `Ctrl+Shift+P` pause, `Ctrl+Shift+C` click-through. Tray menu for overlay options, FPS, pause, reset, Start with Windows and quit.
- **Windows integration:** follows the Windows light/dark theme and accent color, per-monitor DPI aware, single instance, portable data in `%APPDATA%\LightAPM`.

## Download

Get the latest `LightAPM-v*-win64.zip` from [Releases](https://github.com/LeSoviet/LightAPM/releases/latest), unzip it and run `LightAPM.exe`.

## Usage

Run `LightAPM.exe` (`--minimized` starts in the tray, `--quit` closes the running instance). Closing the window hides it to the tray.

- Drag the overlay with the left mouse button, or choose a corner with the tray **Overlay position** menu or the **Anchor** button.
- Enable **APM details** to show the `KEYS / CLICKS` row.
- Enable **Show FPS counter** to show `FPS`. The first time, accept the administrator prompt (or use an account in **Performance Log Users**); later launches reuse the **LightAPM FPS** scheduled task without asking again.
- **Click-through** passes mouse input to the game; toggle it from the overlay options, tray menu or `Ctrl+Shift+C`.
- Right-click the overlay to open the main window. Reset archives the current session to history; Clear empties the list.

## Notes

- Windows 10/11 x64; uses only built-in Windows DLLs (GDI+, DirectWrite, shell, advapi32, ole32, Task Scheduler COM).
- Works over borderless/windowed games; exclusive fullscreen may cover the overlay.
- Settings live in `%APPDATA%\LightAPM\config.ini`; history in `%APPDATA%\LightAPM\history.csv`.
- FPS follows the foreground process only; some Vulkan/OpenGL games are covered through kernel present events. The **Start with Windows** entry starts non-elevated, so FPS stays `--` there unless the account is in Performance Log Users.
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
