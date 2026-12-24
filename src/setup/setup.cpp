#define _WIN32_WINNT 0x0A00
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <knownfolders.h>
#include <cwchar>
#include <string>
#include <vector>

#include "app_version.h"

#define IDR_PAYLOAD_EXE 101

namespace {

const wchar_t* const kAppName = L"LightAPM";
const wchar_t* const kAppWindowClass = L"LightAPM.MainWindow";
const wchar_t* const kQuitMessage = L"LightAPM.Quit";
const wchar_t* const kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* const kRunValue = L"LightAPM";
const wchar_t* const kUninstallKey =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LightAPM";
const wchar_t* const kTaskName = L"LightAPM FPS";
const wchar_t* const kShortcutName = L"LightAPM.lnk";
const wchar_t* const kSetupClass = L"LightAPMSetupWindow";

const int IDC_DESKTOP = 1001;
const int IDC_START = 1002;
const int IDC_LAUNCH = 1003;
const int IDC_INSTALL = 1004;
const int IDC_CANCEL = 1005;

bool g_quiet = false;        // --quiet: no windows, only the exit code
bool g_no_shortcuts = false; // --no-shortcuts: quiet install skips both shortcuts
std::wstring g_install_dir_override;

struct InstallOptions {
    bool desktop_shortcut = true;
    bool start_shortcut = true;
    bool launch = false;
};

struct UiState {
    bool installed = false;
    bool fresh = false;
    InstallOptions options;
};

UiState g_ui;
HFONT g_ui_font = nullptr;
HFONT g_ui_title_font = nullptr;

std::wstring known_folder(REFKNOWNFOLDERID id, const wchar_t* env_name)
{
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path)) && path) {
        std::wstring result(path);
        CoTaskMemFree(path);
        if (!result.empty())
            return result;
    }
    if (env_name) {
        wchar_t buf[MAX_PATH] = L"";
        const DWORD n = GetEnvironmentVariableW(env_name, buf, MAX_PATH);
        if (n > 0 && n < MAX_PATH)
            return std::wstring(buf, n);
    }
    return std::wstring();
}

std::wstring install_dir()
{
    if (!g_install_dir_override.empty()) {
        std::wstring dir = g_install_dir_override;
        while (dir.size() > 3 && (dir.back() == L'\\' || dir.back() == L'/'))
            dir.pop_back();
        return dir;
    }
    const std::wstring base = known_folder(FOLDERID_LocalAppData, L"LOCALAPPDATA");
    if (base.empty())
        return std::wstring();
    return base + L"\\Programs\\LightAPM";
}

std::wstring install_exe()
{
    return install_dir() + L"\\LightAPM.exe";
}

std::wstring uninstall_exe()
{
    return install_dir() + L"\\Uninstall.exe";
}

std::wstring data_dir()
{
    const std::wstring base = known_folder(FOLDERID_RoamingAppData, L"APPDATA");
    if (base.empty())
        return std::wstring();
    return base + L"\\LightAPM";
}

std::wstring module_path()
{
    std::wstring buffer(1024, L'\0');
    for (;;) {
        const DWORD n =
            GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0)
            return std::wstring();
        if (n < buffer.size()) {
            buffer.resize(n);
            return buffer;
        }
        if (buffer.size() >= 32768)
            return std::wstring();
        buffer.resize(buffer.size() * 2);
    }
}

bool path_is_inside(const std::wstring& path, const std::wstring& dir)
{
    if (path.empty() || dir.empty() || path.size() <= dir.size())
        return false;
    if (_wcsnicmp(path.c_str(), dir.c_str(), dir.size()) != 0)
        return false;
    const wchar_t sep = path[dir.size()];
    return sep == L'\\' || sep == L'/';
}

bool ensure_dir(const std::wstring& dir)
{
    const DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES)
        return (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const size_t pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos && pos > 2) {
        if (!ensure_dir(dir.substr(0, pos)))
            return false;
    }
    return CreateDirectoryW(dir.c_str(), nullptr) != 0 ||
           GetLastError() == ERROR_ALREADY_EXISTS;
}

bool write_payload(UINT id, const std::wstring& path)
{
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
    if (!res)
        return false;
    const DWORD size = SizeofResource(nullptr, res);
    HGLOBAL handle = LoadResource(nullptr, res);
    if (!handle)
        return false;
    const void* data = LockResource(handle);
    if (!data && size)
        return false;

    const std::wstring temp =
        path + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    bool ok = true;
    size_t offset = 0;
    const unsigned char* bytes = static_cast<const unsigned char*>(data);
    while (ok && offset < size) {
        const DWORD chunk =
            static_cast<DWORD>((size - offset) > 0x10000 ? 0x10000 : (size - offset));
        DWORD written = 0;
        if (!WriteFile(file, bytes + offset, chunk, &written, nullptr) || written == 0) {
            ok = false;
            break;
        }
        offset += written;
    }
    if (ok)
        ok = FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(temp.c_str());
        return false;
    }
    if (!MoveFileExW(temp.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

bool copy_self(const std::wstring& dest)
{
    const std::wstring self = module_path();
    if (self.empty())
        return false;
    if (_wcsicmp(self.c_str(), dest.c_str()) == 0)
        return true;
    const std::wstring temp =
        dest + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    if (!CopyFileW(self.c_str(), temp.c_str(), FALSE))
        return false;
    if (!MoveFileExW(temp.c_str(), dest.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

bool remove_tree(const std::wstring& dir)
{
    const DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES)
        return true;
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        SetFileAttributesW(dir.c_str(), FILE_ATTRIBUTE_NORMAL);
        return DeleteFileW(dir.c_str()) != 0 || GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
        SetFileAttributesW(dir.c_str(), FILE_ATTRIBUTE_DIRECTORY);
        return RemoveDirectoryW(dir.c_str()) != 0;
    }
    WIN32_FIND_DATAW fd;
    const std::wstring pattern = dir + L"\\*";
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") != 0 && wcscmp(fd.cFileName, L"..") != 0)
                remove_tree(dir + L"\\" + fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    SetFileAttributesW(dir.c_str(), FILE_ATTRIBUTE_DIRECTORY);
    RemoveDirectoryW(dir.c_str());
    return GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES;
}

bool create_temp_dir(std::wstring& out)
{
    wchar_t temp[MAX_PATH] = L"";
    const DWORD n = GetTempPathW(MAX_PATH, temp);
    if (n == 0 || n >= MAX_PATH)
        return false;
    for (int attempt = 0; attempt < 8; attempt++) {
        GUID guid = {};
        if (CoCreateGuid(&guid) != S_OK)
            return false;
        wchar_t name[96] = L"";
        swprintf_s(name, 96,
                   L"LightAPM-Uninstall-%08lX%04X%04X-%02X%02X%02X%02X%02X%02X%02X%02X",
                   static_cast<unsigned long>(guid.Data1), static_cast<unsigned>(guid.Data2),
                   static_cast<unsigned>(guid.Data3), guid.Data4[0], guid.Data4[1],
                   guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5],
                   guid.Data4[6], guid.Data4[7]);
        const std::wstring path = std::wstring(temp) + name;
        if (CreateDirectoryW(path.c_str(), nullptr)) {
            out = path;
            return true;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS)
            return false;
    }
    return false;
}

bool set_reg_sz(HKEY root, const wchar_t* subkey, const wchar_t* name,
                const std::wstring& value)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subkey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    const LONG rc = RegSetValueExW(key, name, 0, REG_SZ,
                                   reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

bool set_reg_dword(HKEY root, const wchar_t* subkey, const wchar_t* name, DWORD value)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subkey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    const LONG rc = RegSetValueExW(key, name, 0, REG_DWORD,
                                   reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

bool uninstall_key_exists()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegCloseKey(key);
        return true;
    }
    return false;
}

bool already_installed()
{
    return GetFileAttributesW(install_exe().c_str()) != INVALID_FILE_ATTRIBUTES ||
           uninstall_key_exists();
}

std::wstring shortcut_folder(bool desktop)
{
    if (desktop) {
        std::wstring folder = known_folder(FOLDERID_Desktop, nullptr);
        if (!folder.empty())
            return folder;
        wchar_t buf[MAX_PATH] = L"";
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY | CSIDL_FLAG_CREATE,
                                       nullptr, 0, buf)))
            return buf;
        return std::wstring();
    }
    std::wstring folder = known_folder(FOLDERID_Programs, nullptr);
    if (!folder.empty())
        return folder;
    wchar_t buf[MAX_PATH] = L"";
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAMS | CSIDL_FLAG_CREATE, nullptr, 0,
                                   buf)))
        return buf;
    return std::wstring();
}

std::wstring shortcut_path(bool desktop)
{
    const std::wstring folder = shortcut_folder(desktop);
    if (folder.empty())
        return std::wstring();
    return folder + L"\\" + kShortcutName;
}

bool shortcut_exists(bool desktop)
{
    const std::wstring path = shortcut_path(desktop);
    return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool create_shortcut(bool desktop)
{
    const std::wstring lnk = shortcut_path(desktop);
    if (lnk.empty())
        return false;
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IShellLinkW, reinterpret_cast<void**>(&link))))
        return false;
    const std::wstring exe = install_exe();
    const std::wstring dir = install_dir();
    link->SetPath(exe.c_str());
    link->SetWorkingDirectory(dir.c_str());
    link->SetIconLocation(exe.c_str(), 0);
    link->SetDescription(kAppName);
    bool ok = false;
    IPersistFile* file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file)))) {
        ok = SUCCEEDED(file->Save(lnk.c_str(), TRUE));
        file->Release();
    }
    link->Release();
    return ok;
}

bool delete_shortcut(bool desktop)
{
    const std::wstring path = shortcut_path(desktop);
    if (path.empty())
        return false;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        return true;
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(path.c_str());
    return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES;
}

bool apply_shortcut(bool desktop, bool wanted)
{
    return wanted ? create_shortcut(desktop) : delete_shortcut(desktop);
}

void default_shortcut_states(bool& desktop, bool& start)
{
    if (already_installed()) {
        desktop = shortcut_exists(true);
        start = shortcut_exists(false);
    } else {
        desktop = true;
        start = true;
    }
}

bool run_value_exists()
{
    DWORD bytes = 0;
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ,
                                        nullptr, nullptr, &bytes);
    return status == ERROR_SUCCESS || status == ERROR_MORE_DATA;
}

void update_run_value_if_present()
{
    if (!run_value_exists())
        return;
    const std::wstring command = L"\"" + install_exe() + L"\" --minimized";
    set_reg_sz(HKEY_CURRENT_USER, kRunKey, kRunValue, command);
}

void delete_run_value()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, kRunValue);
        RegCloseKey(key);
    }
}

bool register_uninstall()
{
    const std::wstring uninstall = L"\"" + uninstall_exe() + L"\" --uninstall";
    const std::wstring icon = install_exe() + L",0";
    bool ok = true;
    ok = set_reg_sz(HKEY_CURRENT_USER, kUninstallKey, L"DisplayName", kAppName) && ok;
    ok = set_reg_sz(HKEY_CURRENT_USER, kUninstallKey, L"DisplayVersion",
                    LIGHTAPM_VERSION_WIDE) && ok;
    ok = set_reg_sz(HKEY_CURRENT_USER, kUninstallKey, L"Publisher", L"LightSuite") && ok;
    ok = set_reg_sz(HKEY_CURRENT_USER, kUninstallKey, L"InstallLocation", install_dir()) && ok;
    ok = set_reg_sz(HKEY_CURRENT_USER, kUninstallKey, L"DisplayIcon", icon) && ok;
    ok = set_reg_sz(HKEY_CURRENT_USER, kUninstallKey, L"UninstallString", uninstall) && ok;
    ok = set_reg_sz(HKEY_CURRENT_USER, kUninstallKey, L"QuietUninstallString",
                    uninstall + L" --quiet") && ok;
    ok = set_reg_dword(HKEY_CURRENT_USER, kUninstallKey, L"NoModify", 1) && ok;
    ok = set_reg_dword(HKEY_CURRENT_USER, kUninstallKey, L"NoRepair", 1) && ok;
    return ok;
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
    std::wstring cmd = L"\"" + exe + L"\" /Delete /F /TN \"" + kTaskName + L"\"";
    std::vector<wchar_t> buffer(cmd.begin(), cmd.end());
    buffer.push_back(L'\0');
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(exe.c_str(), buffer.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

int show_message(const std::wstring& text, UINT type)
{
    return g_quiet ? IDOK : MessageBoxW(nullptr, text.c_str(), L"LightAPM Setup", type);
}

// Ask the running app to archive its session and quit so the installed exe can
// be replaced or removed. Never force-terminate it.
bool stop_running_app()
{
    HWND hwnd = FindWindowW(kAppWindowClass, nullptr);
    if (!hwnd)
        return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    const UINT quit_message = RegisterWindowMessageW(kQuitMessage);
    if (!quit_message)
        return false;
    if (!PostMessageW(hwnd, quit_message, 0, 0))
        return false;
    HANDLE process = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        const bool window_gone = FindWindowW(kAppWindowClass, nullptr) == nullptr;
        const bool process_gone =
            !process || WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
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

bool launch_installed_app()
{
    const std::wstring exe = install_exe();
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES)
        return false;
    const std::wstring dir = install_dir();
    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    info.lpFile = exe.c_str();
    info.lpDirectory = dir.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info))
        return false;
    if (info.hProcess)
        CloseHandle(info.hProcess);
    return true;
}

bool perform_install(const InstallOptions& opt, std::wstring& error)
{
    const std::wstring dir = install_dir();
    if (dir.empty()) {
        error = L"Could not resolve the install folder.";
        return false;
    }
    if (!stop_running_app()) {
        error = L"LightAPM is still running.\n\n"
                L"Quit LightAPM from its tray icon menu and run the setup again.";
        return false;
    }
    if (!ensure_dir(dir)) {
        error = L"Could not create the install folder:\n" + dir;
        return false;
    }
    if (!write_payload(IDR_PAYLOAD_EXE, install_exe())) {
        error = L"Could not write LightAPM.exe to the install folder.\n\n"
                L"Close LightAPM if it is running and try again.";
        return false;
    }
    if (!copy_self(uninstall_exe())) {
        error = L"Could not write Uninstall.exe to the install folder.\n\n"
                L"Close any running uninstaller and try again.";
        return false;
    }
    if (!apply_shortcut(true, opt.desktop_shortcut) ||
        !apply_shortcut(false, opt.start_shortcut)) {
        error = L"Could not update the desktop or Start menu shortcut.";
        return false;
    }
    update_run_value_if_present();
    if (!register_uninstall()) {
        error = L"Could not register LightAPM in Settings > Apps.";
        return false;
    }
    return true;
}

int do_uninstall(bool remove_data)
{
    if (!g_quiet) {
        const int answer = MessageBoxW(
            nullptr,
            L"Uninstall LightAPM?\n\n"
            L"This removes the program, its Desktop and Start menu shortcuts, the startup entry "
            L"and the LightAPM FPS task.\n\n"
            L"Your settings and history in %APPDATA%\\LightAPM are kept unless --remove-data is used.",
            L"LightAPM Setup", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2);
        if (answer != IDYES)
            return 0;
    }
    if (!stop_running_app()) {
        show_message(L"LightAPM is still running.\n\n"
                     L"Quit LightAPM from its tray icon menu and try again.",
                     MB_ICONERROR | MB_OK);
        return 1;
    }
    delete_shortcut(true);
    delete_shortcut(false);
    delete_run_value();
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallKey);
    delete_scheduled_task();

    bool ok = true;
    const std::wstring dir = install_dir();
    if (dir.empty() || !remove_tree(dir)) {
        show_message(L"Could not remove the LightAPM install folder:\n" + dir +
                     L"\n\nQuit any running LightAPM instance and try again.",
                     MB_ICONERROR | MB_OK);
        ok = false;
    }
    if (remove_data) {
        const std::wstring data = data_dir();
        if (data.empty() || !remove_tree(data)) {
            show_message(L"Could not remove the LightAPM data folder:\n" + data,
                         MB_ICONERROR | MB_OK);
            ok = false;
        }
    }
    if (ok && !g_quiet) {
        MessageBoxW(nullptr, L"LightAPM was uninstalled.", L"LightAPM Setup",
                    MB_ICONINFORMATION | MB_OK);
    }
    return ok ? 0 : 1;
}

void schedule_self_delete(const std::wstring& self)
{
    if (self.empty())
        return;
    wchar_t sys[MAX_PATH] = L"";
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return;
    const std::wstring cmd_exe = std::wstring(sys, n) + L"\\cmd.exe";
    std::wstring self_dir = self;
    const size_t slash = self_dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos)
        self_dir.resize(slash);
    else
        self_dir.clear();
    std::wstring cmd = L"\"" + cmd_exe + L"\" /c ping -n 2 127.0.0.1 >nul & del /f /q \"" +
                       self + L"\"";
    if (!self_dir.empty())
        cmd += L" & rmdir \"" + self_dir + L"\"";
    const std::wstring dir = install_dir();
    if (!dir.empty())
        cmd += L" & rmdir \"" + dir + L"\"";
    std::vector<wchar_t> buffer(cmd.begin(), cmd.end());
    buffer.push_back(L'\0');
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(cmd_exe.c_str(), buffer.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

HFONT create_ui_font(int weight)
{
    NONCLIENTMETRICSW metrics = {};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) {
        LOGFONTW lf = metrics.lfMessageFont;
        lf.lfWeight = weight;
        return CreateFontIndirectW(&lf);
    }
    return CreateFontW(-15, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

HWND add_control(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int x,
                 int y, int width, int height, int id, HFONT font, HINSTANCE inst)
{
    HWND control = CreateWindowExW(
        0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, width, height, parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
    if (control && font)
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return control;
}

LRESULT CALLBACK setup_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        HINSTANCE inst = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(hwnd, GWLP_HINSTANCE));
        const std::wstring title = std::wstring(L"Install LightAPM ") + LIGHTAPM_VERSION_WIDE;
        add_control(hwnd, L"STATIC", title.c_str(), SS_LEFT, 20, 18, 420, 22, 0,
                    g_ui_title_font, inst);
        add_control(hwnd, L"STATIC",
                    L"LightAPM will be installed for your user account only. "
                    L"Administrator rights are not required.",
                    SS_LEFT, 20, 48, 420, 36, 0, g_ui_font, inst);
        add_control(hwnd, L"STATIC", L"Install folder:", SS_LEFT, 20, 94, 420, 18, 0,
                    g_ui_font, inst);
        const std::wstring dir = install_dir();
        add_control(hwnd, L"STATIC", dir.c_str(), SS_PATHELLIPSIS, 20, 112, 420, 20, 0,
                    g_ui_font, inst);
        add_control(hwnd, L"BUTTON", L"Create Desktop shortcut", BS_AUTOCHECKBOX, 20, 150,
                    420, 22, IDC_DESKTOP, g_ui_font, inst);
        add_control(hwnd, L"BUTTON", L"Create Start menu shortcut", BS_AUTOCHECKBOX, 20, 174,
                    420, 22, IDC_START, g_ui_font, inst);
        add_control(hwnd, L"BUTTON", L"Launch LightAPM", BS_AUTOCHECKBOX, 20, 198, 420, 22,
                    IDC_LAUNCH, g_ui_font, inst);
        add_control(hwnd, L"BUTTON", L"Install", BS_DEFPUSHBUTTON, 250, 238, 90, 28,
                    IDC_INSTALL, g_ui_font, inst);
        add_control(hwnd, L"BUTTON", L"Cancel", BS_PUSHBUTTON, 350, 238, 90, 28, IDC_CANCEL,
                    g_ui_font, inst);

        bool desktop = true;
        bool start = true;
        default_shortcut_states(desktop, start);
        SendDlgItemMessageW(hwnd, IDC_DESKTOP, BM_SETCHECK,
                             desktop ? BST_CHECKED : BST_UNCHECKED, 0);
        SendDlgItemMessageW(hwnd, IDC_START, BM_SETCHECK, start ? BST_CHECKED : BST_UNCHECKED,
                            0);
        SendDlgItemMessageW(hwnd, IDC_LAUNCH, BM_SETCHECK, BST_CHECKED, 0);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        if (id == IDC_INSTALL || id == IDOK) {
            InstallOptions opt;
            opt.desktop_shortcut =
                SendDlgItemMessageW(hwnd, IDC_DESKTOP, BM_GETCHECK, 0, 0) == BST_CHECKED;
            opt.start_shortcut =
                SendDlgItemMessageW(hwnd, IDC_START, BM_GETCHECK, 0, 0) == BST_CHECKED;
            opt.launch = SendDlgItemMessageW(hwnd, IDC_LAUNCH, BM_GETCHECK, 0, 0) == BST_CHECKED;
            EnableWindow(GetDlgItem(hwnd, IDC_INSTALL), FALSE);
            EnableWindow(GetDlgItem(hwnd, IDC_CANCEL), FALSE);
            const bool fresh = !already_installed();
            std::wstring error;
            if (!perform_install(opt, error)) {
                EnableWindow(GetDlgItem(hwnd, IDC_INSTALL), TRUE);
                EnableWindow(GetDlgItem(hwnd, IDC_CANCEL), TRUE);
                MessageBoxW(hwnd, error.c_str(), L"LightAPM Setup", MB_ICONERROR | MB_OK);
                return 0;
            }
            g_ui.installed = true;
            g_ui.fresh = fresh;
            g_ui.options = opt;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_CANCEL || id == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN:
        if (wp == VK_RETURN) {
            HWND button = GetDlgItem(hwnd, IDC_INSTALL);
            if (button && IsWindowEnabled(button)) {
                SendMessageW(hwnd, WM_COMMAND,
                             MAKEWPARAM(IDC_INSTALL, BN_CLICKED),
                             reinterpret_cast<LPARAM>(button));
            }
            return 0;
        }
        if (wp == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int run_interactive_install(HINSTANCE inst)
{
    WNDCLASSW wc = {};
    wc.lpfnWndProc = setup_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kSetupClass;
    if (!RegisterClassW(&wc))
        return 1;

    RECT rc = {0, 0, 460, 286};
    const DWORD style = WS_CAPTION | WS_SYSMENU;
    const DWORD ex_style = WS_EX_DLGMODALFRAME;
    AdjustWindowRectEx(&rc, style, FALSE, ex_style);
    RECT work = {};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        work.left = 0;
        work.top = 0;
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const int x = work.left + ((work.right - work.left) - w) / 2;
    const int y = work.top + ((work.bottom - work.top) - h) / 2;

    g_ui_font = create_ui_font(FW_NORMAL);
    g_ui_title_font = create_ui_font(FW_SEMIBOLD);
    HWND hwnd = CreateWindowExW(ex_style, kSetupClass, L"LightAPM Setup", style, x, y, w, h,
                                nullptr, nullptr, inst, nullptr);
    if (!hwnd) {
        if (g_ui_font)
            DeleteObject(g_ui_font);
        if (g_ui_title_font)
            DeleteObject(g_ui_title_font);
        g_ui_font = nullptr;
        g_ui_title_font = nullptr;
        return 1;
    }
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g_ui_font)
        DeleteObject(g_ui_font);
    if (g_ui_title_font)
        DeleteObject(g_ui_title_font);
    g_ui_font = nullptr;
    g_ui_title_font = nullptr;

    if (!g_ui.installed)
        return 0;
    if (g_ui.fresh) {
        std::wstring text = L"LightAPM " LIGHTAPM_VERSION_WIDE L" was installed successfully.\n\n";
        text += L"Desktop shortcut: ";
        text += g_ui.options.desktop_shortcut ? L"created" : L"skipped";
        text += L"\nStart menu shortcut: ";
        text += g_ui.options.start_shortcut ? L"created" : L"skipped";
        MessageBoxW(nullptr, text.c_str(), L"LightAPM Setup", MB_ICONINFORMATION | MB_OK);
    }
    if (g_ui.options.launch)
        launch_installed_app();
    return 0;
}

int run_uninstall_from_install_dir(const std::wstring& self, bool remove_data, DWORD wait_pid)
{
    std::wstring temp_dir;
    if (!create_temp_dir(temp_dir)) {
        show_message(L"Could not create a temporary folder.", MB_ICONERROR | MB_OK);
        return 1;
    }
    const std::wstring copy = temp_dir + L"\\LightAPM-Uninstall.exe";
    bool launched = false;
    if (CopyFileW(self.c_str(), copy.c_str(), FALSE)) {
        std::wstring flags = L"--uninstall";
        if (g_quiet)
            flags += L" --quiet";
        if (remove_data)
            flags += L" --remove-data";
        if (!g_install_dir_override.empty())
            flags += L" --install-dir=\"" + g_install_dir_override + L"\"";
        wchar_t pid_arg[40] = L"";
        swprintf_s(pid_arg, 40, L" --wait-pid %lu",
                   static_cast<unsigned long>(GetCurrentProcessId()));
        const std::wstring cmd = L"\"" + copy + L"\" " + flags + L" " + pid_arg;
        std::vector<wchar_t> buffer(cmd.begin(), cmd.end());
        buffer.push_back(L'\0');
        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi = {};
        if (CreateProcessW(copy.c_str(), buffer.data(), nullptr, nullptr, FALSE, 0, nullptr,
                           nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            launched = true;
        }
    }
    (void)wait_pid;
    if (!launched) {
        remove_tree(temp_dir);
        show_message(L"Could not start the uninstaller.", MB_ICONERROR | MB_OK);
        return 1;
    }
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    const bool com_ok =
        SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool uninstall = false;
    bool remove_data = false;
    DWORD wait_pid = 0;
    for (int i = 1; argv && i < argc; i++) {
        const wchar_t* arg = argv[i];
        if (wcscmp(arg, L"--uninstall") == 0) {
            uninstall = true;
        } else if (wcscmp(arg, L"--quiet") == 0) {
            g_quiet = true;
        } else if (wcscmp(arg, L"--no-shortcuts") == 0) {
            g_no_shortcuts = true;
        } else if (wcscmp(arg, L"--remove-data") == 0) {
            remove_data = true;
        } else if (wcscmp(arg, L"--wait-pid") == 0 && i + 1 < argc) {
            wait_pid = static_cast<DWORD>(wcstoul(argv[++i], nullptr, 10));
        } else if (wcsncmp(arg, L"--install-dir=", 14) == 0) {
            g_install_dir_override = arg + 14;
        }
    }
    if (argv)
        LocalFree(argv);

    if (wait_pid) {
        HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, wait_pid);
        if (parent) {
            WaitForSingleObject(parent, 10000);
            CloseHandle(parent);
        }
    }

    int rc = 0;
    if (uninstall) {
        const std::wstring self = module_path();
        const std::wstring dir = install_dir();
        if (!self.empty() && !dir.empty() && path_is_inside(self, dir)) {
            rc = run_uninstall_from_install_dir(self, remove_data, wait_pid);
        } else {
            rc = do_uninstall(remove_data);
            if (wait_pid && !self.empty())
                schedule_self_delete(self);
        }
    } else if (g_quiet) {
        bool desktop = true;
        bool start = true;
        default_shortcut_states(desktop, start);
        if (g_no_shortcuts) {
            desktop = false;
            start = false;
        }
        InstallOptions opt;
        opt.desktop_shortcut = desktop;
        opt.start_shortcut = start;
        opt.launch = false;
        std::wstring error;
        rc = perform_install(opt, error) ? 0 : 1;
    } else {
        rc = run_interactive_install(inst);
    }

    if (com_ok)
        CoUninitialize();
    return rc;
}
