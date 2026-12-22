#pragma once

#include <cstdint>
#include <string>

// Monotonic millisecond clock backed by QueryPerformanceCounter.
int64_t wall_now_ms();

// Unix epoch seconds (wall clock, for session timestamps only).
int64_t unix_now_s();

// UTF-8 basename of the foreground process image, or empty when unavailable
// (no foreground window, LightAPM itself, or access denied).
std::string foreground_app_name();
