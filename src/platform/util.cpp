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
