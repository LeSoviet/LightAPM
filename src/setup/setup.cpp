// LightAPM Setup - self-contained installer and uninstaller.
//
// Modes:
//   (no args)                     Installer UI (asInvoker; elevates on Install)
//   --uninstall                   Uninstaller UI
//   --unattended [--dir <path>] [--no-system] [--no-shortcuts]
//                                 Silent install/uninstall for QA/automation
//   --continue                    Internal: auto-start the action after elevation
//   --elevated                    Internal: marks the elevated relaunch
//   --uninstall-continue <dir> <0|1>
//                                 Internal: cleanup step run from a temp copy
//   --wait-pid <pid>              Internal: wait for the parent to exit first
//
// Payload: LightAPM.exe embedded as RCDATA resource 501.

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <initguid.h>
#include <knownfolders.h>
#include <cpuid.h>

#include "app_version.h"
#include "gfx.h"
#include "text.h"
#include "theme.h"

namespace {

constexpr UINT kPayloadResource = 501;
constexpr wchar_t kAppName[] = L"LightAPM";
constexpr wchar_t kPublisher[] = L"Daniel Khadour";
constexpr wchar_t kRepoUrl[] = L"https://github.com/LightSuite/LightAPM";
constexpr wchar_t kUninstallKey[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LightAPM";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kAppWindowClass[] = L"LightAPM.MainWindow";
constexpr wchar_t kQuitMessage[] = L"LightAPM.Quit";
constexpr wchar_t kScheduledTask[] = L"LightAPM FPS";
constexpr wchar_t kAppDescription[] = L"LightAPM - Actions Per Minute counter";

struct Options {
    bool uninstall_mode = false;
    bool elevated = false;
    bool auto_continue = false;
    bool unattended = false;
    bool no_system = false;
    bool no_shortcuts = false;
    bool no_desktop = false;
    bool no_startmenu = false;
    bool no_launch = false;
    std::wstring dir_override;
    std::wstring uninstall_dir;
    bool uninstall_remove_data = false;
    bool uninstall_continue = false;
    DWORD wait_pid = 0;
};

Options g_opt;

struct SetupFonts {
    UiFont title;
    UiFont section;
    UiFont body;
    UiFont body_strong;
    UiFont small;
    UiFont small_strong;
    UiFont button;
    UiFont icons_small;
};

SetupFonts make_setup_fonts(int dpi)
{
    const wchar_t* display = L"Segoe UI Variable Display";
    const wchar_t* body = L"Segoe UI Variable Text";
    SetupFonts f;
    f.title = make_ui_font(15, 600, display, dpi);
    f.section = make_ui_font(11, 600, body, dpi);
    f.body = make_ui_font(13, 400, body, dpi);
    f.body_strong = make_ui_font(13, 600, body, dpi);
    f.small = make_ui_font(11, 400, body, dpi);
    f.small_strong = make_ui_font(11, 600, body, dpi);
    f.button = make_ui_font(12, 600, body, dpi);
    f.icons_small = make_icon_font(10, dpi);
    return f;
}

COLORREF style_accent_hover(const Theme& t)
{
    return blend_color(t.accent, t.on_accent, 0.14);
}

COLORREF style_disabled(const Theme& t)
{
    return blend_color(t.bg, t.text2, 0.45);
}

struct SetupState {
    enum class Mode { Install, Uninstall };
    enum class Stage { Idle, Busy, Done };
    Mode mode = Mode::Install;
    Stage stage = Stage::Idle;
    bool opt_desktop = true;
    bool opt_start_menu = true;
    bool opt_launch = true;
    bool opt_remove_data = false;
    bool installed_before = false;
    bool install_ok = false;
    std::wstring install_dir;
    std::wstring cpu_name;
    bool cpu_ok = false;
    std::wstring gpu_name;
    bool gpu_ok = false;
    std::wstring pawnio_text;
    int pawnio_state = 1;
    std::wstring status;
    bool status_error = false;
    HWND hwnd = nullptr;
    Theme theme;
    SetupFonts fonts;
    int dpi = 96;
    HICON icon = nullptr;
    RECT rc_opt1{}, rc_opt2{}, rc_opt3{}, rc_primary{}, rc_secondary{};
    bool hover_primary = false, hover_secondary = false;
    int s(int v) const { return MulDiv(v, dpi, 96); }
};

std::wstring known_folder(REFKNOWNFOLDERID id)
{
    PWSTR raw = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &raw)) && raw) {
        out = raw;
        CoTaskMemFree(raw);
    }
    return out;
}

std::wstring join_ws(const std::wstring& a, const std::wstring& b)
{
    if (a.empty())
        return b;
    if (a.back() == L'\\')
        return a + b;
    return a + L"\\" + b;
}

std::wstring lower_ws(const std::wstring& s)
{
    std::wstring out = s;
    for (wchar_t& c : out) {
        if (c >= L'A' && c <= L'Z')
            c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return out;
}

bool file_exists(const std::wstring& path)
{
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::wstring module_path()
{
    wchar_t buf[MAX_PATH * 4] = L"";
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return std::wstring(buf, n);
}

std::wstring default_install_dir()
{
    std::wstring pf = known_folder(FOLDERID_ProgramFiles);
    if (pf.empty()) {
        wchar_t buf[MAX_PATH] = L"";
        if (GetEnvironmentVariableW(L"ProgramFiles", buf, MAX_PATH))
            pf = buf;
    }
    return join_ws(pf.empty() ? L"C:\\Program Files" : pf, L"LightAPM");
}

// Previous per-user releases installed under %LOCALAPPDATA%\Programs\LightAPM.
std::wstring legacy_install_dir()
{
    std::wstring base = known_folder(FOLDERID_LocalAppData);
    if (base.empty()) {
        wchar_t buf[MAX_PATH] = L"";
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH))
            base = buf;
    }
    return base.empty() ? std::wstring() : join_ws(join_ws(base, L"Programs"), L"LightAPM");
}

std::wstring desktop_lnk()
{
    std::wstring dir = known_folder(FOLDERID_Desktop);
    return join_ws(dir, L"LightAPM.lnk");
}

std::wstring startmenu_lnk()
{
    std::wstring dir = known_folder(FOLDERID_Programs);
    return join_ws(dir, L"LightAPM.lnk");
}

bool is_elevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elev{};
    DWORD size = 0;
    const bool ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &size) && elev.TokenIsElevated;
    CloseHandle(token);
    return ok;
}

bool create_link(const std::wstring& lnk, const std::wstring& target, const std::wstring& workdir,
                 const std::wstring& desc, const std::wstring& icon)
{
    if (lnk.empty())
        return false;
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                reinterpret_cast<void**>(&link))) ||
        !link)
        return false;
    link->SetPath(target.c_str());
    if (!workdir.empty())
        link->SetWorkingDirectory(workdir.c_str());
    if (!desc.empty())
        link->SetDescription(desc.c_str());
    if (!icon.empty())
        link->SetIconLocation(icon.c_str(), 0);
    IPersistFile* file = nullptr;
    bool ok = false;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file))) && file) {
        ok = SUCCEEDED(file->Save(lnk.c_str(), TRUE));
        file->Release();
    }
    link->Release();
    return ok;
}

bool delete_file_if_exists(const std::wstring& path)
{
    if (path.empty())
        return true;
    if (DeleteFileW(path.c_str()))
        return true;
    const DWORD e = GetLastError();
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
}

bool write_payload(const std::wstring& target, std::wstring& error)
{
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(inst, MAKEINTRESOURCEW(kPayloadResource), RT_RCDATA);
    if (!res) {
        error = L"The installer payload is missing.";
        return false;
    }
    DWORD size = SizeofResource(inst, res);
    const void* data = LockResource(LoadResource(inst, res));
    if (!data || size == 0) {
        error = L"Could not read the installer payload.";
        return false;
    }
    HANDLE f = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        error = L"Could not write " + target +
                L". If LightAPM is running, close it and try again.";
        return false;
    }
    const BYTE* p = static_cast<const BYTE*>(data);
    DWORD left = size;
    bool ok = true;
    while (left > 0) {
        DWORD wrote = 0;
        const DWORD chunk = std::min<DWORD>(left, 1u << 20);
        if (!WriteFile(f, p, chunk, &wrote, nullptr) || wrote != chunk) {
            ok = false;
            break;
        }
        p += chunk;
        left -= chunk;
    }
    CloseHandle(f);
    if (!ok) {
        DeleteFileW(target.c_str());
        error = L"Could not write " + target + L".";
        return false;
    }
    return true;
}

bool reg_set_string(HKEY root, const wchar_t* subkey, const wchar_t* name, const std::wstring& value)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subkey, 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    const LONG r = RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    RegCloseKey(key);
    return r == ERROR_SUCCESS;
}

bool reg_set_dword(HKEY root, const wchar_t* subkey, const wchar_t* name, DWORD value)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subkey, 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    const LONG r = RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
    return r == ERROR_SUCCESS;
}

void reg_delete_tree(HKEY root, const wchar_t* subkey)
{
    RegDeleteTreeW(root, subkey);
}

void reg_delete_value(HKEY root, const wchar_t* subkey, const wchar_t* name)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, name);
        RegCloseKey(key);
    }
}

bool run_value_exists()
{
    DWORD bytes = 0;
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, kRunKey, kAppName, RRF_RT_REG_SZ, nullptr, nullptr,
                                         &bytes);
    return status == ERROR_SUCCESS || status == ERROR_MORE_DATA;
}

void update_run_value_if_present(const std::wstring& exe)
{
    if (!run_value_exists())
        return;
    const std::wstring command = L"\"" + exe + L"\" --minimized";
    reg_set_string(HKEY_CURRENT_USER, kRunKey, kAppName, command);
}

void delete_run_value()
{
    reg_delete_value(HKEY_CURRENT_USER, kRunKey, kAppName);
}

bool dir_exists(const std::wstring& p)
{
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// Recursive delete without following reparse points; best effort with retries.
bool remove_dir_recursive(const std::wstring& dir, int depth = 0)
{
    if (depth > 32)
        return false;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(join_ws(dir, L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                continue;
            const std::wstring child = join_ws(dir, fd.cFileName);
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
                    RemoveDirectoryW(child.c_str());
                else
                    remove_dir_recursive(child, depth + 1);
            } else {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0)
                    SetFileAttributesW(child.c_str(), fd.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
                DeleteFileW(child.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    for (int attempt = 0; attempt < 6; ++attempt) {
        if (RemoveDirectoryW(dir.c_str()))
            return true;
        if (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND)
            return true;
        Sleep(120);
    }
    return !dir_exists(dir);
}

// Ask the running app to archive its session and quit so the installed exe can
// be replaced or removed. Never force-terminate it.
bool close_running_app()
{
    HWND w = FindWindowW(kAppWindowClass, nullptr);
    if (!w)
        return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    const UINT quit_message = RegisterWindowMessageW(kQuitMessage);
    if (!quit_message || !PostMessageW(w, quit_message, 0, 0))
        return false;
    HANDLE process = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        const bool window_gone = FindWindowW(kAppWindowClass, nullptr) == nullptr;
        const bool process_gone = !process || WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
        if (window_gone && process_gone)
            break;
        if (GetTickCount64() - start >= 5000)
            break;
        if (process)
            WaitForSingleObject(process, 50);
        else
            Sleep(50);
    }
    const bool stopped = FindWindowW(kAppWindowClass, nullptr) == nullptr &&
                         (!process || WaitForSingleObject(process, 0) == WAIT_OBJECT_0);
    if (process)
        CloseHandle(process);
    return stopped;
}

// (Re)creates the on-demand elevated task pointing at the just-installed
// exe, so unelevated launches hand off to it without any UAC prompt —
// including right after an update, instead of deleting the task and asking
// for administrator rights again on the next visible launch.
void create_scheduled_task(const std::wstring& exe)
{
    wchar_t sys[MAX_PATH] = L"";
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return;
    const std::wstring schtasks = std::wstring(sys, n) + L"\\schtasks.exe";
    if (GetFileAttributesW(schtasks.c_str()) == INVALID_FILE_ATTRIBUTES)
        return;
    std::wstring cmd = L"\"" + schtasks + L"\" /Create /F /TN \"" + std::wstring(kScheduledTask) +
                       L"\" /TR \"\\\"" + exe + L"\\\" --takeover\" /RL HIGHEST /IT /SC ONCE /ST 00:00";
    std::vector<wchar_t> buffer(cmd.begin(), cmd.end());
    buffer.push_back(L'\0');
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(schtasks.c_str(), buffer.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                       nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void delete_scheduled_task()
{
    wchar_t sys[MAX_PATH] = L"";
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return;
    const std::wstring exe = std::wstring(sys, n) + L"\\schtasks.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES)
        return;
    std::wstring cmd = L"\"" + exe + L"\" /Delete /F /TN \"" + std::wstring(kScheduledTask) + L"\"";
    std::vector<wchar_t> buffer(cmd.begin(), cmd.end());
    buffer.push_back(L'\0');
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(exe.c_str(), buffer.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                       nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

// Clean up a previous per-user install (HKCU uninstall entry and
// %LOCALAPPDATA%\Programs\LightAPM) before laying down the per-machine copy.
void cleanup_legacy_per_user(const std::wstring& new_dir)
{
    reg_delete_tree(HKEY_CURRENT_USER, kUninstallKey);
    const std::wstring old_dir = legacy_install_dir();
    if (old_dir.empty() || lower_ws(old_dir) == lower_ws(new_dir))
        return;
    if (!file_exists(join_ws(old_dir, L"LightAPM.exe")))
        return;
    delete_file_if_exists(desktop_lnk());
    delete_file_if_exists(startmenu_lnk());
    remove_dir_recursive(old_dir);
}

bool install_product(const std::wstring& dir, bool create_desktop, bool create_startmenu,
                     bool elevated_allowed_system, std::wstring& status, bool& error)
{
    error = false;
    auto fail = [&](const std::wstring& msg) {
        status = msg;
        error = true;
        return false;
    };
    if (dir.empty())
        return fail(L"Could not resolve the install folder.");
    const int mk = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    if (mk != ERROR_SUCCESS && mk != ERROR_ALREADY_EXISTS && mk != ERROR_FILE_EXISTS)
        return fail(L"Could not create " + dir);
    const std::wstring exe = join_ws(dir, L"LightAPM.exe");
    const std::wstring uninst = join_ws(dir, L"Uninstall.exe");
    if (!close_running_app())
        return fail(L"LightAPM is still running. Quit LightAPM from its tray icon menu and run the setup again.");
    if (elevated_allowed_system)
        cleanup_legacy_per_user(dir);
    std::wstring werr;
    if (!write_payload(exe, werr))
        return fail(werr);
    const std::wstring self = module_path();
    if (lower_ws(self) != lower_ws(uninst)) {
        if (!CopyFileW(self.c_str(), uninst.c_str(), FALSE))
            return fail(L"Could not install the uninstaller to " + uninst);
    }
    if (create_desktop)
        create_link(desktop_lnk(), exe, dir, kAppDescription, exe);
    if (create_startmenu)
        create_link(startmenu_lnk(), exe, dir, kAppDescription, exe);
    if (elevated_allowed_system) {
        update_run_value_if_present(exe);
        // (Re)create the elevated task for this exe: a task left over from
        // an older install location would keep starting the old executable,
        // and deleting it would make the next visible launch ask for
        // administrator rights again until an elevated run recreates it.
        create_scheduled_task(exe);
        wchar_t date[16] = L"";
        SYSTEMTIME st{};
        GetLocalTime(&st);
        swprintf(date, 16, L"%04d%02d%02d", st.wYear, st.wMonth, st.wDay);
        unsigned long long size_bytes = 0;
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (GetFileAttributesExW(exe.c_str(), GetFileExInfoStandard, &fad))
            size_bytes += (static_cast<unsigned long long>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        if (GetFileAttributesExW(uninst.c_str(), GetFileExInfoStandard, &fad))
            size_bytes += (static_cast<unsigned long long>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        reg_set_string(HKEY_LOCAL_MACHINE, kUninstallKey, L"DisplayName", kAppName);
        reg_set_string(HKEY_LOCAL_MACHINE, kUninstallKey, L"DisplayVersion", LIGHTAPM_VERSION_WIDE);
        reg_set_string(HKEY_LOCAL_MACHINE, kUninstallKey, L"Publisher", kPublisher);
        reg_set_string(HKEY_LOCAL_MACHINE, kUninstallKey, L"DisplayIcon", exe + L",0");
        reg_set_string(HKEY_LOCAL_MACHINE, kUninstallKey, L"InstallLocation", dir);
        reg_set_string(HKEY_LOCAL_MACHINE, kUninstallKey, L"UninstallString", L"\"" + uninst + L"\" --uninstall");
        reg_set_string(HKEY_LOCAL_MACHINE, kUninstallKey, L"QuietUninstallString",
                       L"\"" + uninst + L"\" --uninstall --unattended");
        reg_set_string(HKEY_LOCAL_MACHINE, kUninstallKey, L"InstallDate", date);
        reg_set_string(HKEY_LOCAL_MACHINE, kUninstallKey, L"URLInfoAbout", kRepoUrl);
        reg_set_dword(HKEY_LOCAL_MACHINE, kUninstallKey, L"EstimatedSize",
                      static_cast<DWORD>((size_bytes + 1023) / 1024));
        reg_set_dword(HKEY_LOCAL_MACHINE, kUninstallKey, L"NoModify", 1);
        reg_set_dword(HKEY_LOCAL_MACHINE, kUninstallKey, L"NoRepair", 1);
    }
    status = L"LightAPM " LIGHTAPM_VERSION_WIDE L" installed to " + dir;
    return true;
}

bool uninstall_cleanup(const std::wstring& dir, bool remove_data, bool remove_system, std::wstring& status)
{
    const bool stopped = close_running_app();
    bool ok = stopped;
    if (!delete_file_if_exists(desktop_lnk()) || !delete_file_if_exists(startmenu_lnk()))
        ok = false;
    delete_run_value();
    if (remove_system) {
        reg_delete_tree(HKEY_LOCAL_MACHINE, kUninstallKey);
        reg_delete_tree(HKEY_CURRENT_USER, kUninstallKey);
        delete_scheduled_task();
    }
    if (remove_data) {
        std::wstring appdata;
        wchar_t buf[MAX_PATH] = L"";
        if (GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH))
            appdata = buf;
        if (!appdata.empty() && !remove_dir_recursive(join_ws(appdata, L"LightAPM")))
            ok = false;
    }
    if (!dir.empty() && !remove_dir_recursive(dir))
        ok = false;
    status = ok ? L"LightAPM was uninstalled."
                : (stopped ? L"Some files could not be removed; close LightAPM and try again."
                           : L"LightAPM is still running; close it and try again.");
    return ok;
}

std::vector<std::wstring> split_args(const std::wstring& cmd)
{
    std::vector<std::wstring> out;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(cmd.c_str(), &argc);
    if (!argv)
        return out;
    for (int i = 1; i < argc; ++i)
        out.emplace_back(argv[i]);
    LocalFree(argv);
    return out;
}

// Starts the cleanup step from a temp copy of this exe (so the install
// directory, including the running Uninstall.exe, can be fully deleted).
bool spawn_temp_uninstaller(const std::wstring& dir, bool remove_data, bool no_system)
{
    wchar_t tmp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring temp_exe = join_ws(tmp, L"LightAPMUninstall.exe");
    const std::wstring self = module_path();
    if (lower_ws(self) != lower_ws(temp_exe)) {
        if (!CopyFileW(self.c_str(), temp_exe.c_str(), FALSE))
            return false;
    }
    std::wstring args = L"--uninstall-continue \"" + dir + L"\" " + (remove_data ? L"1" : L"0");
    if (no_system)
        args += L" --no-system";
    wchar_t pid_arg[40] = L"";
    swprintf(pid_arg, 40, L" --wait-pid %lu", static_cast<unsigned long>(GetCurrentProcessId()));
    args += pid_arg;
    std::wstring cmd = L"\"" + temp_exe + L"\" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back(L'\0');
    if (!CreateProcessW(temp_exe.c_str(), mutable_cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si,
                        &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool elevate_and_relaunch(const std::wstring& extra_args)
{
    const std::wstring self = module_path();
    std::wstring args = extra_args;
    if (!args.empty())
        args.push_back(L' ');
    args += L"--elevated";
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"runas";
    sei.lpFile = self.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei))
        return false;
    if (sei.hProcess)
        CloseHandle(sei.hProcess);
    return true;
}

std::wstring parent_dir(const std::wstring& path)
{
    const size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring() : path.substr(0, pos);
}

void allow_child_foreground(DWORD pid)
{
    if (pid != 0)
        AllowSetForegroundWindow(pid);
}

bool spawn_direct(const std::wstring& exe, DWORD& pid)
{
    const std::wstring cmd = L"\"" + exe + L"\"";
    std::vector<wchar_t> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back(L'\0');
    const std::wstring workdir = parent_dir(exe);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), mutable_cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        workdir.empty() ? nullptr : workdir.c_str(), &si, &pi))
        return false;
    pid = pi.dwProcessId;
    allow_child_foreground(pid);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool spawn_with_shell_token(const std::wstring& exe, DWORD& pid)
{
    HWND shell = GetShellWindow();
    if (!shell)
        return false;
    DWORD shell_pid = 0;
    GetWindowThreadProcessId(shell, &shell_pid);
    if (!shell_pid)
        return false;
    HANDLE shell_proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, shell_pid);
    if (!shell_proc)
        return false;
    HANDLE token = nullptr;
    const bool opened = OpenProcessToken(shell_proc, TOKEN_DUPLICATE | TOKEN_QUERY, &token) != FALSE;
    CloseHandle(shell_proc);
    if (!opened || !token)
        return false;
    HANDLE primary = nullptr;
    const bool duplicated =
        DuplicateTokenEx(token, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation, TokenPrimary,
                         &primary) != FALSE;
    CloseHandle(token);
    if (!duplicated || !primary)
        return false;
    const std::wstring cmd = L"\"" + exe + L"\"";
    std::vector<wchar_t> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back(L'\0');
    const std::wstring workdir = parent_dir(exe);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const bool created =
        CreateProcessWithTokenW(primary, LOGON_WITH_PROFILE, exe.c_str(), mutable_cmd.data(), 0,
                                nullptr, workdir.empty() ? nullptr : workdir.c_str(), &si, &pi) !=
        FALSE;
    CloseHandle(primary);
    if (!created)
        return false;
    pid = pi.dwProcessId;
    allow_child_foreground(pid);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void launch_app_unelevated(const std::wstring& exe)
{
    DWORD pid = 0;
    if (spawn_with_shell_token(exe, pid))
        return;
    if (!is_elevated() && spawn_direct(exe, pid))
        return;
    wchar_t win[MAX_PATH] = L"";
    const UINT n = GetWindowsDirectoryW(win, static_cast<UINT>(std::size(win)));
    if (n == 0 || n >= std::size(win))
        return;
    const std::wstring explorer = join_ws(win, L"explorer.exe");
    const std::wstring cmd = L"\"" + explorer + L"\" \"" + exe + L"\"";
    std::vector<wchar_t> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(explorer.c_str(), mutable_cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                       nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

// ------------------------------------------------------------ detection ----

std::wstring trim_ws(const std::wstring& value)
{
    size_t begin = 0;
    size_t end = value.size();
    while (begin < end && (value[begin] == L' ' || value[begin] == L'\t' || value[begin] == L'\r' ||
                           value[begin] == L'\n'))
        ++begin;
    while (end > begin &&
           (value[end - 1] == L' ' || value[end - 1] == L'\t' || value[end - 1] == L'\r' ||
            value[end - 1] == L'\n'))
        --end;
    return value.substr(begin, end - begin);
}

std::wstring cpu_name_from_registry()
{
    const wchar_t* subkey = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
    const DWORD views[] = { KEY_READ | KEY_WOW64_64KEY, KEY_READ };
    for (DWORD view : views) {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, subkey, 0, view, &key) != ERROR_SUCCESS)
            continue;
        wchar_t value[256] = L"";
        DWORD size = sizeof(value);
        DWORD type = 0;
        const LSTATUS status = RegQueryValueExW(key, L"ProcessorNameString", nullptr, &type,
                                                reinterpret_cast<BYTE*>(value), &size);
        RegCloseKey(key);
        if (status == ERROR_SUCCESS && type == REG_SZ && value[0] != L'\0')
            return trim_ws(value);
    }
    return std::wstring();
}

bool cpu_sensor_supported()
{
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(0, &eax, &ebx, &ecx, &edx))
        return false;
    char vendor[13] = {};
    memcpy(vendor + 0, &ebx, 4);
    memcpy(vendor + 4, &edx, 4);
    memcpy(vendor + 8, &ecx, 4);
    if (strcmp(vendor, "GenuineIntel") == 0)
        return true;
    if (strcmp(vendor, "AuthenticAMD") != 0)
        return false;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx))
        return false;
    const unsigned int base_family = (eax >> 8) & 0xFu;
    const unsigned int family = base_family == 0xFu ? base_family + ((eax >> 20) & 0xFFu) : base_family;
    return family >= 0x17u && family <= 0x1Au;
}

// Same readiness rule as src\platform\pawnio_sensor.cpp pawnio_driver_ready.
bool pawnio_status(std::wstring& text, int& state)
{
    const wchar_t* key_path = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PawnIO";
    const DWORD views[] = { KEY_READ | KEY_WOW64_64KEY, KEY_READ };
    std::wstring version;
    int major = 0;
    for (DWORD view : views) {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key_path, 0, view, &key) != ERROR_SUCCESS)
            continue;
        wchar_t value[64] = L"";
        DWORD size = sizeof(value);
        DWORD type = 0;
        const LSTATUS status = RegQueryValueExW(key, L"DisplayVersion", nullptr, &type,
                                                reinterpret_cast<BYTE*>(value), &size);
        RegCloseKey(key);
        if (status == ERROR_SUCCESS && type == REG_SZ && value[0] != L'\0') {
            version = value;
            major = static_cast<int>(wcstoul(value, nullptr, 10));
            break;
        }
    }
    bool device_ok = false;
    if (major == 0) {
        HANDLE device = CreateFileW(L"\\\\?\\GLOBALROOT\\Device\\PawnIO", GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
        if (device != INVALID_HANDLE_VALUE) {
            device_ok = true;
            CloseHandle(device);
        }
    }
    if (major >= 2 || (major == 0 && device_ok)) {
        state = 2;
        text = version.empty() ? L"PawnIO driver ready" : (L"PawnIO " + version + L" installed");
        return true;
    }
    if (major > 0) {
        state = 1;
        text = L"PawnIO " + version + L" - update required";
        return false;
    }
    if (cpu_sensor_supported()) {
        state = 1;
        text = L"Not installed - LightAPM installs it";
        return false;
    }
    state = 1;
    text = L"Not installed - CPU sensor unsupported";
    return false;
}

void detect_hardware(SetupState& st)
{
    st.cpu_name = cpu_name_from_registry();
    st.cpu_ok = !st.cpu_name.empty();
    if (!st.cpu_ok)
        st.cpu_name = L"Not detected";

    std::wstring primary, first;
    for (DWORD i = 0;; ++i) {
        DISPLAY_DEVICEW dd{};
        dd.cb = sizeof(dd);
        if (!EnumDisplayDevicesW(nullptr, i, &dd, 0))
            break;
        if ((dd.StateFlags & DISPLAY_DEVICE_ACTIVE) &&
            !(dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) && dd.DeviceString[0]) {
            if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) {
                primary = dd.DeviceString;
                break;
            }
            if (first.empty())
                first = dd.DeviceString;
        }
    }
    st.gpu_name = !primary.empty() ? primary : first;
    st.gpu_ok = !st.gpu_name.empty();
    if (!st.gpu_ok)
        st.gpu_name = L"Not detected";

    pawnio_status(st.pawnio_text, st.pawnio_state);
}

// ------------------------------------------------------------------ UI ----

void wrap_lines(Canvas& c, const UiFont& font, const std::wstring& text, int max_width,
                std::vector<std::wstring>& lines)
{
    lines.clear();
    if (max_width < 8)
        max_width = 8;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(L'\n', start);
        std::wstring paragraph = text.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        if (paragraph.empty()) {
            lines.push_back(L"");
        } else {
            size_t pos = 0;
            while (pos < paragraph.size()) {
                size_t lo = pos + 1, hi = paragraph.size();
                size_t best = pos + 1;
                while (lo <= hi) {
                    size_t mid = lo + (hi - lo) / 2;
                    SIZE sz = c.text_size(font, paragraph.substr(pos, mid - pos));
                    if (sz.cx <= max_width) {
                        best = mid;
                        lo = mid + 1;
                    } else {
                        if (mid == 0)
                            break;
                        hi = mid - 1;
                    }
                }
                if (best < paragraph.size() && best > pos) {
                    size_t brk = paragraph.rfind(L' ', best);
                    if (brk != std::wstring::npos && brk > pos)
                        best = brk;
                    else if (best == pos)
                        best = pos + 1;
                }
                std::wstring line = paragraph.substr(pos, best - pos);
                while (!line.empty() && line.back() == L' ')
                    line.pop_back();
                lines.push_back(line);
                pos = best;
                while (pos < paragraph.size() && paragraph[pos] == L' ')
                    ++pos;
            }
        }
        if (end == std::wstring::npos)
            break;
        start = end + 1;
        if (start == text.size())
            lines.push_back(L"");
    }
}

int draw_wrapped(Canvas& c, const UiFont& font, const std::wstring& text, RECT rect, COLORREF color,
                 int line_height, int max_lines)
{
    std::vector<std::wstring> lines;
    wrap_lines(c, font, text, rect.right - rect.left, lines);
    int y = rect.top;
    int count = 0;
    for (const std::wstring& line : lines) {
        if (count >= max_lines || y + line_height > rect.bottom + line_height / 2)
            break;
        RECT lr{ rect.left, y, rect.right, y + line_height };
        c.text(font, line, lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX, color);
        y += line_height;
        ++count;
    }
    return y - rect.top;
}

void paint_setup_dc(SetupState& st, HDC dc, int w, int h)
{
    Canvas c;
    if (!c.begin(dc, w, h, st.theme.bg, st.dpi))
        return;
    const int pad = st.s(24);
    if (st.icon) {
        DrawIconEx(c.dc(), pad, pad, st.icon, st.s(44), st.s(44), 0, nullptr, DI_NORMAL);
        c.sync_gdi();
    }
    const int tx = pad + st.s(58);
    const bool uninstall = st.mode == SetupState::Mode::Uninstall;
    c.text(st.fonts.title, uninstall ? L"Uninstall LightAPM" : L"LightAPM Setup",
           RECT{ tx, pad - st.s(2), w - pad, pad + st.s(24) }, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX,
           st.theme.text);
    std::wstring subtitle = uninstall ? (L"LightAPM " LIGHTAPM_VERSION_WIDE)
                                      : (L"Version " LIGHTAPM_VERSION_WIDE L" \u00B7 Created by Daniel Khadour");
    c.text(st.fonts.small, subtitle, RECT{ tx, pad + st.s(22), w - pad, pad + st.s(42) },
           DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX, st.theme.text2);

    int y = pad + st.s(68);
    const int left = pad;
    const int right = w - pad;

    auto checkbox = [&](RECT r, const std::wstring& label, bool checked) {
        const int size = st.s(18);
        RECT box{ r.left, r.top + (r.bottom - r.top - size) / 2, r.left + size,
                  r.top + (r.bottom - r.top - size) / 2 + size };
        c.boxed(box.left, box.top, box.right, box.bottom, st.s(4), checked ? st.theme.accent : st.theme.bg,
                checked ? st.theme.accent : blend_color(st.theme.bg, st.theme.text2, 0.65));
        if (checked)
            c.text(st.fonts.icons_small, L"\uE73E", box, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX,
                   st.theme.on_accent);
        c.text(st.fonts.body, label, RECT{ box.right + st.s(10), r.top, r.right, r.bottom },
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX, st.theme.text);
    };
    auto button = [&](RECT r, const std::wstring& label, bool primary, bool danger, bool hover, bool enabled) {
        COLORREF fill = primary ? (hover ? style_accent_hover(st.theme) : st.theme.accent)
                                : danger ? (hover ? blend_color(st.theme.bad, st.theme.text, 0.12) : st.theme.bad)
                                         : (hover ? st.theme.hover : st.theme.control);
        COLORREF edge = primary || danger ? fill : st.theme.border;
        COLORREF fg = primary ? st.theme.on_accent : danger ? (st.theme.dark ? RGB(0, 0, 0) : RGB(255, 255, 255))
                                                             : st.theme.text;
        if (!enabled) {
            fill = st.theme.control;
            edge = st.theme.border;
            fg = style_disabled(st.theme);
        }
        c.boxed(r.left, r.top, r.right, r.bottom, st.s(6), fill, edge);
        c.text(st.fonts.button, label, r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX, fg);
    };

    if (st.stage == SetupState::Stage::Done) {
        c.text(st.fonts.body_strong, uninstall ? L"LightAPM was uninstalled." : L"LightAPM is installed.",
               RECT{ left, y, right, y + st.s(26) }, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX, st.theme.text);
        y += st.s(34);
        draw_wrapped(c, st.fonts.body, st.status, RECT{ left, y, right, y + st.s(80) }, st.theme.text2, st.s(20), 4);
        RECT btn{ right - st.s(116), h - pad - st.s(32), right, h - pad };
        st.rc_primary = btn;
        button(btn, uninstall ? L"Close" : L"Finish", true, false, st.hover_primary, true);
        c.end(0, 0);
        return;
    }

    if (uninstall) {
        draw_wrapped(c, st.fonts.body, L"Remove LightAPM from this computer? The installed files, shortcuts and the "
                                     L"uninstall entry in Windows Settings will be removed.",
                     RECT{ left, y, right, y + st.s(70) }, st.theme.text2, st.s(20), 4);
        y += st.s(58);
        st.rc_opt1 = RECT{ left, y, right, y + st.s(26) };
        checkbox(st.rc_opt1, L"Also remove settings and history", st.opt_remove_data);
        y += st.s(42);
        if (!st.status.empty()) {
            draw_wrapped(c, st.fonts.small_strong, st.status, RECT{ left, y, right, y + st.s(44) },
                         st.status_error ? st.theme.bad : st.theme.accent, st.s(17), 2);
        }
        const int bw = st.s(116), bh = st.s(32);
        st.rc_primary = RECT{ right - bw, h - pad - bh, right, h - pad };
        st.rc_secondary = RECT{ st.rc_primary.left - st.s(8) - st.s(96), h - pad - bh,
                                st.rc_primary.left - st.s(8), h - pad };
        button(st.rc_secondary, L"Cancel", false, false, st.hover_secondary, st.stage == SetupState::Stage::Idle);
        button(st.rc_primary, L"Uninstall", false, true, st.hover_primary, st.stage == SetupState::Stage::Idle);
        c.end(0, 0);
        return;
    }

    // Install / update.
    if (st.installed_before)
        c.text(st.fonts.small_strong, L"An existing installation will be updated in place.", RECT{ left, y, right, y + st.s(18) },
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX, st.theme.accent);
    else
        c.text(st.fonts.small, L"Installs LightAPM for all users. Windows will ask for administrator rights.",
               RECT{ left, y, right, y + st.s(18) }, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX,
               st.theme.text2);
    y += st.s(26);
    c.text(st.fonts.section, L"SYSTEM CHECK", RECT{ left, y, right, y + st.s(16) },
           DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX, st.theme.text2);
    y += st.s(18);
    const int card_h = st.s(86);
    c.boxed(left, y, right, y + card_h, st.s(8), st.theme.card, st.theme.border);
    auto check_row = [&](int row_y, const std::wstring& label, const std::wstring& value, int state) {
        const COLORREF col = state == 2 ? st.theme.good : (state == 1 ? st.theme.warn : st.theme.bad);
        const wchar_t* glyph = state == 2 ? L"\uE73E" : L"\uE7BA";
        c.text(st.fonts.icons_small, glyph,
               RECT{ left + st.s(12), row_y, left + st.s(28), row_y + st.s(24) },
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX, col);
        c.text(st.fonts.small, label,
               RECT{ left + st.s(34), row_y, left + st.s(126), row_y + st.s(24) },
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX, st.theme.text2);
        c.text(st.fonts.body, value,
               RECT{ left + st.s(132), row_y, right - st.s(12), row_y + st.s(24) },
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX, st.theme.text);
    };
    check_row(y + st.s(6), L"CPU", st.cpu_name, st.cpu_ok ? 2 : 0);
    check_row(y + st.s(31), L"GPU", st.gpu_name, st.gpu_ok ? 2 : 0);
    check_row(y + st.s(56), L"PawnIO", st.pawnio_text, st.pawnio_state);
    y += card_h + st.s(12);
    c.text(st.fonts.section, L"INSTALL LOCATION", RECT{ left, y, right, y + st.s(16) },
           DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX, st.theme.text2);
    y += st.s(18);
    c.boxed(left, y, right, y + st.s(32), st.s(6), st.theme.card, st.theme.border);
    c.text(st.fonts.small, st.install_dir, RECT{ left + st.s(10), y, right - st.s(10), y + st.s(32) },
           DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_PATH_ELLIPSIS | DT_NOPREFIX, st.theme.text);
    y += st.s(44);

    st.rc_opt1 = RECT{ left, y, right, y + st.s(26) };
    checkbox(st.rc_opt1, L"Create a Desktop shortcut", st.opt_desktop);
    y += st.s(30);
    st.rc_opt2 = RECT{ left, y, right, y + st.s(26) };
    checkbox(st.rc_opt2, L"Create a Start Menu shortcut", st.opt_start_menu);
    y += st.s(30);
    st.rc_opt3 = RECT{ left, y, right, y + st.s(26) };
    checkbox(st.rc_opt3, L"Launch LightAPM after installing", st.opt_launch);
    y += st.s(34);
    if (!st.status.empty()) {
        draw_wrapped(c, st.fonts.small_strong, st.status, RECT{ left, y, right, y + st.s(44) },
                     st.status_error ? st.theme.bad : st.theme.accent, st.s(17), 2);
    }

    const int bw = st.s(116), bh = st.s(32);
    st.rc_primary = RECT{ right - bw, h - pad - bh, right, h - pad };
    st.rc_secondary = RECT{ st.rc_primary.left - st.s(8) - st.s(96), h - pad - bh,
                            st.rc_primary.left - st.s(8), h - pad };
    const bool idle = st.stage == SetupState::Stage::Idle;
    button(st.rc_secondary, L"Cancel", false, false, st.hover_secondary, idle);
    button(st.rc_primary, st.installed_before ? L"Update" : L"Install", true, false, st.hover_primary, idle);
    c.end(0, 0);
}

void paint_setup(SetupState& st)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(st.hwnd, &ps);
    RECT rc{};
    GetClientRect(st.hwnd, &rc);
    paint_setup_dc(st, dc, rc.right, rc.bottom);
    EndPaint(st.hwnd, &ps);
}

void do_install(SetupState& st)
{
    st.stage = SetupState::Stage::Busy;
    st.status = L"Installing...";
    st.status_error = false;
    InvalidateRect(st.hwnd, nullptr, FALSE);
    UpdateWindow(st.hwnd);
    const bool system = !g_opt.no_system && g_opt.elevated;
    const bool ok = install_product(st.install_dir, st.opt_desktop, st.opt_start_menu, system, st.status,
                                    st.status_error);
    st.install_ok = ok;
    st.stage = SetupState::Stage::Done;
    InvalidateRect(st.hwnd, nullptr, FALSE);
    UpdateWindow(st.hwnd);
}

void do_uninstall(SetupState& st)
{
    if (!g_opt.elevated && !g_opt.no_system) {
        // Elevate: rerun self as elevated uninstaller (carry the data option
        // and continue automatically without asking for a second click).
        std::wstring args = L"--uninstall --continue";
        if (st.opt_remove_data)
            args += L" --remove-data";
        if (!g_opt.dir_override.empty())
            args += L" --dir \"" + g_opt.dir_override + L"\"";
        if (!elevate_and_relaunch(args)) {
            st.status = L"Administrator rights are required to uninstall.";
            st.status_error = true;
            InvalidateRect(st.hwnd, nullptr, FALSE);
            return;
        }
        PostMessageW(st.hwnd, WM_CLOSE, 0, 0);
        return;
    }
    st.stage = SetupState::Stage::Busy;
    if (!close_running_app()) {
        st.stage = SetupState::Stage::Idle;
        st.status = L"LightAPM is still running; close it and try again.";
        st.status_error = true;
        InvalidateRect(st.hwnd, nullptr, FALSE);
        return;
    }
    if (!spawn_temp_uninstaller(st.install_dir, st.opt_remove_data, g_opt.no_system)) {
        st.stage = SetupState::Stage::Idle;
        st.status = L"Could not prepare the uninstaller.";
        st.status_error = true;
        InvalidateRect(st.hwnd, nullptr, FALSE);
        return;
    }
    PostMessageW(st.hwnd, WM_CLOSE, 0, 0);
}

LRESULT CALLBACK setup_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    SetupState* st = reinterpret_cast<SetupState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        st = static_cast<SetupState*>(cs->lpCreateParams);
        st->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    if (!st)
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    switch (msg) {
    case WM_PAINT:
        paint_setup(*st);
        return 0;
    case WM_PRINT:
    case WM_PRINTCLIENT:
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        POINT pt{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        auto in = [&](RECT r) { return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom; };
        st->hover_primary = in(st->rc_primary);
        st->hover_secondary = in(st->rc_secondary);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        POINT pt{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
        auto in = [&](RECT r) { return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom; };
        auto in_row = [&](RECT r) {
            return pt.x >= r.left && pt.x < r.right && pt.y >= r.top - st->s(3) && pt.y < r.bottom + st->s(3);
        };
        if (st->stage == SetupState::Stage::Done) {
            if (in(st->rc_primary)) {
                if (st->mode == SetupState::Mode::Install && st->install_ok && st->opt_launch)
                    launch_app_unelevated(join_ws(st->install_dir, L"LightAPM.exe"));
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
            return 0;
        }
        if (st->stage != SetupState::Stage::Idle)
            return 0;
        if (st->mode == SetupState::Mode::Uninstall) {
            if (in_row(st->rc_opt1)) {
                st->opt_remove_data = !st->opt_remove_data;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (in(st->rc_primary)) {
                do_uninstall(*st);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        } else {
            if (in_row(st->rc_opt1)) {
                st->opt_desktop = !st->opt_desktop;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (in_row(st->rc_opt2)) {
                st->opt_start_menu = !st->opt_start_menu;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (in_row(st->rc_opt3)) {
                st->opt_launch = !st->opt_launch;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (in(st->rc_primary)) {
                if (!g_opt.elevated && !g_opt.no_system) {
                    std::wstring extra = L"--continue";
                    if (!st->opt_desktop)
                        extra += L" --no-desktop";
                    if (!st->opt_start_menu)
                        extra += L" --no-startmenu";
                    if (!st->opt_launch)
                        extra += L" --no-launch";
                    if (!g_opt.dir_override.empty())
                        extra += L" --dir \"" + g_opt.dir_override + L"\"";
                    if (!elevate_and_relaunch(extra)) {
                        st->status = L"Administrator rights are required to install for all users.";
                        st->status_error = true;
                        InvalidateRect(hwnd, nullptr, FALSE);
                    } else {
                        PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    }
                    return 0;
                }
                do_install(*st);
                return 0;
            }
        }
        if (in(st->rc_secondary)) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void enable_dpi_awareness()
{
    using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32)
        return;
    auto fn = reinterpret_cast<SetProcessDpiAwarenessContextFn>(
        reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
    if (fn && fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        return;
    using SetProcessDPIAwareFn = BOOL(WINAPI*)();
    auto aware = reinterpret_cast<SetProcessDPIAwareFn>(
        reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDPIAware")));
    if (aware)
        aware();
}

Options parse_options()
{
    Options o;
    for (const std::wstring& a : split_args(GetCommandLineW())) {
        if (a == L"--uninstall")
            o.uninstall_mode = true;
        else if (a == L"--elevated")
            o.elevated = true;
        else if (a == L"--continue")
            o.auto_continue = true;
        else if (a == L"--unattended")
            o.unattended = true;
        else if (a == L"--no-system")
            o.no_system = true;
        else if (a == L"--no-shortcuts")
            o.no_shortcuts = true;
        else if (a == L"--no-desktop")
            o.no_desktop = true;
        else if (a == L"--no-startmenu")
            o.no_startmenu = true;
        else if (a == L"--no-launch")
            o.no_launch = true;
        else if (a == L"--remove-data")
            o.uninstall_remove_data = true;
        else if (a == L"--uninstall-continue")
            o.uninstall_continue = true;
    }
    // Second pass with index access for value-taking flags.
    std::vector<std::wstring> args = split_args(GetCommandLineW());
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == L"--dir" && i + 1 < args.size())
            o.dir_override = args[++i];
        else if (args[i] == L"--wait-pid" && i + 1 < args.size())
            o.wait_pid = static_cast<DWORD>(wcstoul(args[++i].c_str(), nullptr, 10));
        else if (args[i] == L"--uninstall-continue" && i + 2 < args.size()) {
            o.uninstall_continue = true;
            o.uninstall_dir = args[++i];
            o.uninstall_remove_data = args[++i] == L"1";
        }
    }
    return o;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    enable_dpi_awareness();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    g_opt = parse_options();
    g_opt.elevated = g_opt.elevated || is_elevated();

    if (g_opt.wait_pid) {
        HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, g_opt.wait_pid);
        if (parent) {
            WaitForSingleObject(parent, 10000);
            CloseHandle(parent);
        }
    }

    if (g_opt.uninstall_continue) {
        std::wstring status;
        const bool ok = uninstall_cleanup(g_opt.uninstall_dir, g_opt.uninstall_remove_data, !g_opt.no_system, status);
        // Self-delete the temp copy after this process exits.
        wchar_t cmd[MAX_PATH + 64] = L"";
        swprintf(cmd, std::size(cmd), L"cmd.exe /c ping -n 2 127.0.0.1 >nul & del /f /q \"%ls\"", module_path().c_str());
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> mutable_cmd(cmd, cmd + wcslen(cmd));
        mutable_cmd.push_back(L'\0');
        if (CreateProcessW(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                           &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        return ok ? 0 : 1;
    }

    if (g_opt.unattended) {
        if (g_opt.uninstall_mode) {
            if (!g_opt.elevated && !g_opt.no_system) {
                std::wstring args = L"--uninstall --unattended";
                if (g_opt.uninstall_remove_data)
                    args += L" --remove-data";
                if (!g_opt.dir_override.empty())
                    args += L" --dir \"" + g_opt.dir_override + L"\"";
                return elevate_and_relaunch(args) ? 0 : 1;
            }
            const std::wstring dir = !g_opt.dir_override.empty() ? g_opt.dir_override
                                      : !g_opt.uninstall_dir.empty() ? g_opt.uninstall_dir
                                                                     : default_install_dir();
            close_running_app();
            return spawn_temp_uninstaller(dir, g_opt.uninstall_remove_data, g_opt.no_system) ? 0 : 1;
        }
        const std::wstring dir = g_opt.dir_override.empty() ? default_install_dir() : g_opt.dir_override;
        std::wstring status;
        bool error = false;
        const bool ok = install_product(dir, !g_opt.no_shortcuts && !g_opt.no_desktop,
                                        !g_opt.no_shortcuts && !g_opt.no_startmenu,
                                        !g_opt.no_system && g_opt.elevated, status, error);
        return ok ? 0 : 1;
    }

    // Elevated uninstall continuation: clean up immediately, no second window
    // and no second click.
    if (g_opt.uninstall_mode && g_opt.auto_continue) {
        const std::wstring dir = g_opt.dir_override.empty() ? default_install_dir() : g_opt.dir_override;
        close_running_app();
        return spawn_temp_uninstaller(dir, g_opt.uninstall_remove_data, g_opt.no_system) ? 0 : 1;
    }

    if (!text_init())
        return 1;

    auto* st = new SetupState();
    st->mode = g_opt.uninstall_mode ? SetupState::Mode::Uninstall : SetupState::Mode::Install;
    st->theme = load_theme();
    HDC screen = GetDC(nullptr);
    st->dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(nullptr, screen);
    if (st->dpi < 96)
        st->dpi = 96;
    st->fonts = make_setup_fonts(st->dpi);
    st->icon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON, st->s(44), st->s(44),
                                             LR_DEFAULTCOLOR));
    st->install_dir = g_opt.dir_override.empty() ? default_install_dir() : g_opt.dir_override;
    if (st->mode == SetupState::Mode::Install) {
        st->installed_before = file_exists(join_ws(st->install_dir, L"LightAPM.exe"));
        st->opt_desktop = !g_opt.no_desktop && !g_opt.no_shortcuts;
        st->opt_start_menu = !g_opt.no_startmenu && !g_opt.no_shortcuts;
        st->opt_launch = !g_opt.no_launch;
    }
    st->opt_remove_data = g_opt.uninstall_remove_data;
    if (st->mode == SetupState::Mode::Install)
        detect_hardware(*st);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = setup_proc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"LightAPM.Setup";
    RegisterClassExW(&wc);

    const int cw = st->s(560);
    const int ch = st->s(st->mode == SetupState::Mode::Install ? 520 : 396);
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    RECT wr{ 0, 0, cw, ch };
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    const int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    const int x = work.left + ((work.right - work.left) - ww) / 2;
    const int y = work.top + ((work.bottom - work.top) - wh) / 2;
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName,
                                st->mode == SetupState::Mode::Uninstall ? L"Uninstall LightAPM" : L"LightAPM Setup",
                                style, x, y, ww, wh, nullptr, nullptr, instance, st);
    if (!hwnd) {
        if (st->icon)
            DestroyIcon(st->icon);
        delete st;
        text_shutdown();
        return 1;
    }
    apply_window_theme(hwnd, st->theme);
    // Elevated continuation: run the install right away and land on the Done
    // screen without asking the user to click Install a second time.
    if (st->mode == SetupState::Mode::Install && g_opt.auto_continue)
        do_install(*st);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (st->icon)
        DestroyIcon(st->icon);
    delete st;
    text_shutdown();
    return 0;
}
