@echo off
setlocal
set "SKIP_TESTS="
if "%~1"=="skip-tests" set "SKIP_TESTS=1"
for %%I in ("%~dp0..") do set "ROOT=%%~fI"
if not exist "%ROOT%\build" mkdir "%ROOT%\build"

pushd "%ROOT%\resources"
windres -I "%ROOT%\src" LightAPM.rc -O coff -o "%ROOT%\build\LightAPM.res"
if errorlevel 1 (popd & exit /b 1)
popd

pushd "%ROOT%"
set "CXXFLAGS=-std=c++17 -O2 -Wall -Wextra -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -Isrc -Isrc/core -Isrc/platform -Isrc/ui"

rem The embedded manifest replaces MinGW's default manifest; newer WinLibs
rem toolchains otherwise link both and warn about merging non-default manifests.
g++ %CXXFLAGS% -municode -mwindows -specs="%ROOT%\scripts\no-default-manifest.specs" -static-libgcc -static-libstdc++ -o "build\LightAPM.exe" ^
  "src\main.cpp" ^
  "src\app.cpp" ^
  "src\core\apm_engine.cpp" ^
  "src\core\settings.cpp" ^
  "src\core\session.cpp" ^
  "src\core\format.cpp" ^
  "src\core\input_filter.cpp" ^
  "src\core\overlay_layout.cpp" ^
  "src\core\sensors.cpp" ^
  "src\platform\util.cpp" ^
  "src\platform\storage.cpp" ^
  "src\platform\input_hook.cpp" ^
  "src\platform\fps_monitor.cpp" ^
  "src\platform\fps_task.cpp" ^
  "src\platform\hardware_monitor.cpp" ^
  "src\platform\pawnio_sensor.cpp" ^
  "src\platform\lightlink.cpp" ^
  "src\ui\theme.cpp" ^
  "src\ui\text.cpp" ^
  "src\ui\gfx.cpp" ^
  "src\ui\main_window.cpp" ^
  "src\ui\overlay.cpp" ^
  "src\ui\tray.cpp" ^
  "src\ui\tray_panel.cpp" ^
  "build\LightAPM.res" ^
  -lgdiplus -ldwrite -lgdi32 -luser32 -lshell32 -ladvapi32 -lole32 -loleaut32 -luuid -lpdh -ldxgi
if errorlevel 1 (popd & exit /b 1)

if defined SKIP_TESTS (popd & goto :done)

g++ %CXXFLAGS% -o "build\LightAPM-tests.exe" ^
  "src\tests\test_main.cpp" ^
  "src\core\apm_engine.cpp" ^
  "src\core\settings.cpp" ^
  "src\core\session.cpp" ^
  "src\core\format.cpp" ^
  "src\core\input_filter.cpp" ^
  "src\core\overlay_layout.cpp" ^
  "src\core\sensors.cpp"
if errorlevel 1 (popd & exit /b 1)

"build\LightAPM-tests.exe"
if errorlevel 1 (popd & exit /b 1)
popd

pushd "%ROOT%\src\setup"
windres -I "%ROOT%\src" setup.rc -O coff -o "%ROOT%\build\LightAPM-Setup.res"
if errorlevel 1 (popd & exit /b 1)
popd

pushd "%ROOT%"
g++ %CXXFLAGS% -municode -mwindows -specs="%ROOT%\scripts\no-default-manifest.specs" -static-libgcc -static-libstdc++ -o "build\LightAPM-Setup.exe" ^
  "src\setup\setup.cpp" ^
  "src\ui\theme.cpp" ^
  "src\ui\text.cpp" ^
  "src\ui\gfx.cpp" ^
  "build\LightAPM-Setup.res" ^
  -lgdiplus -ldwrite -lgdi32 -luser32 -lshell32 -ladvapi32 -lole32 -luuid
if errorlevel 1 (popd & exit /b 1)
popd

:done
echo BUILD_OK
