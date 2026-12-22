#include "util.h"

#include <ctime>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

int64_t wall_now_ms()
{
    static const int64_t freq = [] {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return static_cast<int64_t>(value.QuadPart);
    }();

    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    const int64_t ticks = static_cast<int64_t>(counter.QuadPart);
    return (ticks / freq) * 1000 + ((ticks % freq) * 1000) / freq;
}

int64_t unix_now_s()
{
    return static_cast<int64_t>(std::time(nullptr));
}

std::string foreground_app_name()
{
    HWND foreground = GetForegroundWindow();
    if (!foreground)
        return std::string();

    DWORD pid = 0;
    GetWindowThreadProcessId(foreground, &pid);
    if (pid == 0 || pid == GetCurrentProcessId())
        return std::string();

    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return std::string();

    std::string result;
    std::wstring buffer(32768, L'\0');
    DWORD size = static_cast<DWORD>(buffer.size());
    if (QueryFullProcessImageNameW(process, 0, &buffer[0], &size) && size > 0) {
        buffer.resize(size);
        const size_t slash = buffer.find_last_of(L"\\/");
        const std::wstring base = slash == std::wstring::npos ? buffer : buffer.substr(slash + 1);
        if (!base.empty()) {
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, base.c_str(),
                                                  static_cast<int>(base.size()),
                                                  nullptr, 0, nullptr, nullptr);
            if (bytes > 0) {
                result.resize(static_cast<size_t>(bytes));
                WideCharToMultiByte(CP_UTF8, 0, base.c_str(), static_cast<int>(base.size()),
                                    &result[0], bytes, nullptr, nullptr);
            }
        }
    }
    CloseHandle(process);
    return result;
}
