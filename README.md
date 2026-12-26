<p align="center">
  <img src="docs/screenshots/icon.png" width="96" height="96" alt="LightAPM icon">
</p>
<h1 align="center">LightAPM</h1>
<p align="center"><strong>Tiny native Win32 gaming HUD: APM, FPS, temperatures and hardware usage.</strong></p>
<p align="center">
  <a href="https://github.com/LightSuite/LightAPM/releases/latest"><img src="https://img.shields.io/github/v/release/LightSuite/LightAPM?style=for-the-badge&logo=github&label=release&color=2ea44f" alt="Latest release"></a>
  <a href="#compatibility"><img src="https://img.shields.io/badge/Windows-10%2022H2%20%7C%2011%20x64-0078D4?style=for-the-badge&logo=windows&logoColor=white" alt="Windows 10 22H2 and Windows 11 x64"></a>
  <a href="#building"><img src="https://img.shields.io/badge/C%2B%2B-17-00599C?style=for-the-badge&logo=c%2B%2B&logoColor=white" alt="C++17"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/LightSuite/LightAPM?style=for-the-badge&color=blue" alt="MIT License"></a>
</p>

## What it is

A portable C++17/Win32 counter for your Actions Per Minute, with a customizable overlay showing FPS and hardware stats. No injection, no hooks, no admin needed to run; FPS asks for elevation once.

## Why

Knowing your real APM, frame rate and temperatures at a glance — without a heavy overlay suite running in the background between you and the game.

## Inspiration

MSI Afterburner + RivaTuner statistics, and my own old APM counter, rebuilt native and tiny.

## Features

- **APM:** one action per press (auto-repeat never counts), smooth decay, peak/sustained averages, automatic sessions with per-session records.
- **Overlay:** full-width bar or compact box, drag/anchor/opacity/click-through, every item toggleable and reorderable: APM, CPU/GPU/RAM/VRAM usage, CPU/GPU temp, FPS, Keys, Clicks.
- **FPS:** from ETW present events — no DLL injection or API hooks.
- **Hardware:** CPU temp via the embedded signed PawnIO driver (AMD Zen/Intel) with HWiNFO/LHM/ACPI fallbacks; GPU temp via D3DKMT; usage via PDH. `--` when a source is unavailable.
- **Tray quick panel:** APM, session, temps, overlay switch and session reset from one click.
- **Hotkeys:** `Ctrl+Shift+O` overlay · `Ctrl+Shift+R` end session · `Ctrl+Shift+P` pause · `Ctrl+Shift+C` click-through.

## Download

Get `LightAPM-v*-win64.zip` (portable, just run it) or `LightAPM-v*-Setup-win64.exe` (all-users install) from [Releases](https://github.com/LightSuite/LightAPM/releases/latest). Settings and history live in `%APPDATA%\LightAPM` and survive updates.

## Usage

Run `LightAPM.exe` (close hides to tray; `--minimized` starts there). Enable the `FPS` item once and accept the admin prompt; later runs reuse the on-demand task the app registers. Drag overlay items in **Overlay items** to reorder, ▲▼ buttons included.

## Screenshots

<p align="center">
  <img src="docs/screenshots/demo.gif" alt="LightAPM overlay over a game" width="640">
</p>
<p align="center">
  <img src="docs/screenshots/main-window.png" alt="LightAPM main window" width="340">
  <img src="docs/screenshots/quick-panel.png" alt="LightAPM tray quick panel" width="300">
</p>

## Compatibility

Windows 10 22H2 / Windows 11 x64. FPS needs admin or Performance Log Users (ETW); exclusive fullscreen/anti-cheat may block the overlay or ETW. CPU temp needs PawnIO or a fallback source.

## Building

Requires MinGW-w64 `g++`/`windres` in `PATH`.

```powershell
.\scripts\build.bat                # full: app + tests + setup (gate)
.\scripts\build.bat skip-tests     # iteration: app only, fast
.\scripts\release-local.ps1        # package zip + setup into dist\
```

## Author

Daniel Khadour — MIT, see [LICENSE](LICENSE).
