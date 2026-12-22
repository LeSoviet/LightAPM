#pragma once

#include <cstdint>

// Monotonic millisecond clock backed by QueryPerformanceCounter.
int64_t wall_now_ms();

// Unix epoch seconds (wall clock, for session timestamps only).
int64_t unix_now_s();
