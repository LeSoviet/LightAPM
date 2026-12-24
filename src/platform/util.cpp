#include "util.h"

#include <algorithm>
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
    if (freq <= 0)
        return static_cast<int64_t>(GetTickCount64());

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
    std::wstring buffer(1024, L'\0');
    for (;;) {
        DWORD size = static_cast<DWORD>(buffer.size());
        if (!QueryFullProcessImageNameW(process, 0, &buffer[0], &size)) {
            if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && buffer.size() < 32768) {
                buffer.resize(std::min<size_t>(buffer.size() * 2, 32768));
                continue;
            }
            break;
        }
        if (size == 0)
            break;
        const wchar_t* base = buffer.data();
        size_t base_length = size;
        for (size_t i = size; i > 0; --i) {
            if (buffer[i - 1] == L'\\' || buffer[i - 1] == L'/') {
                base = buffer.data() + i;
                base_length = size - i;
                break;
            }
        }
        if (base_length > 0) {
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, base,
                                                  static_cast<int>(base_length),
                                                  nullptr, 0, nullptr, nullptr);
            if (bytes > 0) {
                result.resize(static_cast<size_t>(bytes));
                WideCharToMultiByte(CP_UTF8, 0, base, static_cast<int>(base_length),
                                    &result[0], bytes, nullptr, nullptr);
            }
        }
        break;
    }
    CloseHandle(process);
    return result;
}
