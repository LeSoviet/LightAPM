#include "format.h"

#include <ctime>

std::wstring format_with_commas(int64_t value)
{
    bool negative = value < 0;
    uint64_t magnitude = negative ? static_cast<uint64_t>(-(value + 1)) + 1
                                   : static_cast<uint64_t>(value);

    std::wstring digits = std::to_wstring(magnitude);
    std::wstring out;
    out.reserve(digits.size() + digits.size() / 3 + (negative ? 1 : 0));

    if (negative)
        out.push_back(L'-');

    for (size_t i = 0; i < digits.size(); ++i) {
        if (i != 0 && (digits.size() - i) % 3 == 0)
            out.push_back(L',');
        out.push_back(digits[i]);
    }
    return out;
}

std::wstring format_duration(int64_t duration_ms)
{
    if (duration_ms < 0)
        duration_ms = 0;
    int64_t total_seconds = duration_ms / 1000;
    int64_t hours = total_seconds / 3600;
    int64_t minutes = (total_seconds / 60) % 60;
    int64_t seconds = total_seconds % 60;

    auto two = [](int64_t v) {
        std::wstring s = std::to_wstring(v);
        return s.size() < 2 ? L"0" + s : s;
    };

    if (hours > 0)
        return std::to_wstring(hours) + L":" + two(minutes) + L":" + two(seconds);
    return std::to_wstring(total_seconds / 60) + L":" + two(seconds);
}

std::wstring format_local_datetime(int64_t unix_seconds)
{
    time_t t = static_cast<time_t>(unix_seconds);
    std::tm tm_value{};
    std::tm* local = std::localtime(&t);
    if (local)
        tm_value = *local;
    else
        tm_value.tm_year = 70;

    auto two = [](int v) {
        std::wstring s = std::to_wstring(v);
        return s.size() < 2 ? L"0" + s : s;
    };

    std::wstring out = std::to_wstring(tm_value.tm_year + 1900) + L"-" +
                       two(tm_value.tm_mon + 1) + L"-" + two(tm_value.tm_mday) + L" " +
                       two(tm_value.tm_hour) + L":" + two(tm_value.tm_min);
    return out;
}

std::wstring format_temperature(int deci_celsius)
{
    const int celsius = deci_celsius >= 0 ? (deci_celsius + 5) / 10 : (deci_celsius - 5) / 10;
    return std::to_wstring(celsius) + L"\u00B0C";
}

std::wstring format_percent(int percent)
{
    return std::to_wstring(percent) + L"%";
}
