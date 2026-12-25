#include <cwchar>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <objbase.h>
#include <objidl.h>
#include <gdiplus.h>

#include "app.h"
#include "text.h"

namespace {

struct ComScope {
    HRESULT hr;
    ComScope()
        : hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))
    {
    }
    ~ComScope()
    {
        if (SUCCEEDED(hr))
            CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
};

void enable_per_monitor_dpi()
{
    /* The embedded manifest declares PerMonitorV2 for modern Windows; this
       runtime fallback keeps older toolchains and Windows builds covered. */
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32)
        return;
    using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    auto set_context = reinterpret_cast<SetProcessDpiAwarenessContextFn>(
        reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
    if (set_context) {
        if (set_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
            return;
        if (GetLastError() == ERROR_ACCESS_DENIED)
            return; // Already set by the manifest.
    }
    using SetProcessDpiAwareFn = BOOL(WINAPI*)();
    auto set_aware = reinterpret_cast<SetProcessDpiAwareFn>(
        reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDPIAware")));
    if (set_aware)
        set_aware();
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    ComScope com;
    enable_per_monitor_dpi();
    /* Stable taskbar identity so the button groups under LightAPM (and its
       installed shortcut when present) instead of a generic icon. */
    SetCurrentProcessExplicitAppUserModelID(L"LightSuite.LightAPM");

    bool start_minimized = false;
    bool start_silent = false;
    bool quit_requested = false;
    bool takeover = false;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (wcscmp(argv[i], L"--minimized") == 0 || wcscmp(argv[i], L"--tray") == 0)
                start_minimized = true;
            else if (wcscmp(argv[i], L"--silent") == 0)
                start_silent = true;
            else if (wcscmp(argv[i], L"--quit") == 0)
                quit_requested = true;
            else if (wcscmp(argv[i], L"--takeover") == 0)
                takeover = true;
        }
        LocalFree(argv);
    }

    if (quit_requested) {
        HWND existing = FindWindowW(MainWindow::kClassName, nullptr);
        const UINT quit_message = RegisterWindowMessageW(L"LightAPM.Quit");
        if (existing && quit_message)
            PostMessageW(existing, quit_message, 0, 0);
        return 0;
    }

    /* "--takeover" is used when relaunching elevated for the FPS counter: the
       old instance quits right after launching us, so wait briefly for it to
       release the single-instance mutex instead of exiting. */
    HANDLE mutex = nullptr;
    bool already_running = false;
    const int mutex_attempts = takeover ? 100 : 1;
    for (int attempt = 0; attempt < mutex_attempts; ++attempt) {
        mutex = CreateMutexW(nullptr, TRUE, L"Local\\LightAPM.SingleInstance");
        already_running = mutex && GetLastError() == ERROR_ALREADY_EXISTS;
        if (!already_running)
            break;
        CloseHandle(mutex);
        mutex = nullptr;
        if (attempt + 1 < mutex_attempts)
            Sleep(50);
    }
    if (already_running) {
        const UINT show_message = RegisterWindowMessageW(L"LightAPM.ShowMain");
        HWND existing = FindWindowW(MainWindow::kClassName, nullptr);
        if (existing && show_message && !start_silent) {
            /* This shortcut launch is the foreground activation; hand that
               right to the already-running instance so it can raise its window. */
            DWORD existing_pid = 0;
            GetWindowThreadProcessId(existing, &existing_pid);
            if (existing_pid)
                AllowSetForegroundWindow(existing_pid);
            PostMessageW(existing, show_message, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) {
        MessageBoxW(nullptr, L"LightAPM could not initialize GDI+.", L"LightAPM",
                    MB_ICONERROR | MB_OK);
        if (mutex)
            CloseHandle(mutex);
        return 1;
    }

    if (!text_init()) {
        MessageBoxW(nullptr, L"LightAPM could not initialize DirectWrite text rendering.",
                    L"LightAPM", MB_ICONERROR | MB_OK);
        Gdiplus::GdiplusShutdown(token);
        if (mutex) {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
        }
        return 1;
    }

    int exit_code = 0;
    {
        App app;
        if (app.init(instance, start_minimized, start_silent, takeover)) {
            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            app.shutdown();
            exit_code = static_cast<int>(msg.wParam);
        } else {
            exit_code = 1;
        }
    }

    text_shutdown();
    Gdiplus::GdiplusShutdown(token);
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return exit_code;
}
