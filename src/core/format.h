#pragma once

#include <cstdint>
#include <string>

std::wstring format_with_commas(int64_t value);
std::wstring format_duration(int64_t duration_ms);
std::wstring format_local_datetime(int64_t unix_seconds);
std::wstring format_temperature(int deci_celsius);
std::wstring format_percent(int percent);
