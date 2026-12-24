#include "storage.h"

#include <algorithm>
#include <cwchar>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

namespace {

constexpr size_t kMaxTextFileBytes = 1024 * 1024;
const wchar_t* const kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* const kRunValue = L"LightAPM";

std::wstring current_exe_path()
{
    std::wstring buffer(1024, L'\0');
    for (;;) {
        const DWORD length =
            GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0)
            return std::wstring();
        if (length < buffer.size()) {
            buffer.resize(length);
            return buffer;
        }
        if (buffer.size() >= 32768)
            return std::wstring();
        buffer.resize(std::min<size_t>(buffer.size() * 2, 32768));
    }
}

std::wstring startup_command()
{
    const std::wstring exe = current_exe_path();
    if (exe.empty())
        return std::wstring();
    return L"\"" + exe + L"\" --minimized";
}

bool read_text_file(const std::wstring& path, std::string& out)
{
    out.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    char buffer[4096];
    bool ok = true;
    for (;;) {
        DWORD read = 0;
        if (!ReadFile(file, buffer, sizeof(buffer), &read, nullptr)) {
            ok = false;
            break;
        }
        if (read == 0)
            break;
        if (out.size() + read > kMaxTextFileBytes) {
            ok = false;
            break;
        }
        out.append(buffer, read);
    }
    CloseHandle(file);
    return ok;
}

bool write_text_file_atomic(const std::wstring& path, const std::string& content)
{
    const std::wstring temp_path =
        path + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE file = CreateFileW(temp_path.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    bool ok = true;
    size_t offset = 0;
    while (offset < content.size()) {
        const DWORD chunk = static_cast<DWORD>(
            (content.size() - offset) > 0x10000 ? 0x10000 : (content.size() - offset));
        DWORD written = 0;
        if (!WriteFile(file, content.data() + offset, chunk, &written, nullptr) || written == 0) {
            ok = false;
            break;
        }
        offset += written;
    }
    if (ok)
        ok = FlushFileBuffers(file) != FALSE;
    CloseHandle(file);

    if (!ok) {
        DeleteFileW(temp_path.c_str());
        return false;
    }
    if (!MoveFileExW(temp_path.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp_path.c_str());
        return false;
    }
    return true;
}

} // namespace

bool storage_init(StoragePaths& paths)
{
    wchar_t appdata[MAX_PATH] = L"";
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA | CSIDL_FLAG_CREATE, nullptr, 0, appdata)))
        return false;

    paths.data_dir = std::wstring(appdata) + L"\\LightAPM";
    const int created = SHCreateDirectoryExW(nullptr, paths.data_dir.c_str(), nullptr);
    if (created != ERROR_SUCCESS && created != ERROR_ALREADY_EXISTS && created != ERROR_FILE_EXISTS)
        return false;

    paths.config_path = paths.data_dir + L"\\config.ini";
    paths.history_path = paths.data_dir + L"\\history.csv";
    return true;
}

void storage_load_settings(const StoragePaths& paths, AppSettings& settings)
{
    std::string text;
    if (!read_text_file(paths.config_path, text))
        return;
    settings = settings_from_text(text);
}

bool storage_save_settings(const StoragePaths& paths, const AppSettings& settings)
{
    if (paths.config_path.empty())
        return false;
    return write_text_file_atomic(paths.config_path, settings_to_text(settings));
}

std::vector<SessionRecord> storage_load_history(const StoragePaths& paths)
{
    std::string text;
    if (!read_text_file(paths.history_path, text))
        return {};
    return history_from_text(text);
}

bool storage_save_history(const StoragePaths& paths, const std::vector<SessionRecord>& history)
{
    if (paths.history_path.empty())
        return false;
    return write_text_file_atomic(paths.history_path, history_to_text(history));
}

bool startup_is_enabled()
{
    const std::wstring expected = startup_command();
    if (expected.empty())
        return false;

    DWORD bytes = 0;
    LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ,
                                  nullptr, nullptr, &bytes);
    if (status != ERROR_SUCCESS && status != ERROR_MORE_DATA)
        return false;
    if (bytes < sizeof(wchar_t))
        return false;
    std::vector<wchar_t> value(bytes / sizeof(wchar_t) + 1, L'\0');
    DWORD size = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    status = RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr,
                          value.data(), &size);
    if (status != ERROR_SUCCESS)
        return false;
    return _wcsicmp(value.data(), expected.c_str()) == 0;
}

bool startup_set(bool enabled)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;

    bool ok = false;
    if (enabled) {
        const std::wstring command = startup_command();
        if (!command.empty()) {
            const DWORD bytes = static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t));
            ok = RegSetValueExW(key, kRunValue, 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(command.c_str()), bytes) == ERROR_SUCCESS;
        }
    } else {
        const LONG result = RegDeleteValueW(key, kRunValue);
        ok = (result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(key);
    return ok;
}
