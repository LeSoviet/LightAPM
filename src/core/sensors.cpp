#include "sensors.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace {

std::string lowercase_ascii(std::string value)
{
    for (char& c : value) {
        const unsigned char u = static_cast<unsigned char>(c);
        c = static_cast<char>(u < 0x80 ? std::tolower(u) : u);
    }
    return value;
}

bool contains(const std::string& haystack, const char* needle)
{
    return haystack.find(needle) != std::string::npos;
}

bool describes_gpu(const std::string& text)
{
    return contains(text, "gpu") || contains(text, "graphics") || contains(text, "nvidia") ||
           contains(text, "radeon") || contains(text, "geforce") || contains(text, "arc ");
}

} // namespace

int cpu_usage_from_deltas(std::uint64_t idle_delta, std::uint64_t total_delta)
{
    if (total_delta == 0)
        return -1;
    if (idle_delta > total_delta)
        idle_delta = total_delta;
    const double busy = static_cast<double>(total_delta - idle_delta);
    long percent = std::lround(busy * 100.0 / static_cast<double>(total_delta));
    percent = std::clamp(percent, 0L, 100L);
    return static_cast<int>(percent);
}

bool temperature_plausible(int deci_celsius)
{
    return deci_celsius > 0 && deci_celsius <= 1500;
}

int cpu_temp_sensor_score(const std::string& raw_label, const std::string& raw_context)
{
    const std::string label = lowercase_ascii(raw_label);
    const std::string context = lowercase_ascii(raw_context);
    const bool label_gpu = describes_gpu(label);
    const bool context_gpu = describes_gpu(context);
    const bool context_cpu = contains(context, "cpu") || contains(context, "ryzen") ||
                             contains(context, "threadripper") || contains(context, "epyc") ||
                             contains(context, "core i") || contains(context, "intel") ||
                             contains(context, "processor") || contains(context, "amdcpu") ||
                             contains(context, "intelcpu");
    if (label_gpu || (context_gpu && !context_cpu))
        return 0;

    const bool label_cpu = contains(label, "cpu");
    const bool known_cpu_sensor = contains(label, "tctl") || contains(label, "tdie") ||
                                  contains(label, "package") || contains(label, "ccd");
    if (!context_cpu && !label_cpu && !known_cpu_sensor)
        return 0;

    if (contains(label, "tctl/tdie"))
        return 100;
    if (contains(label, "cpu package"))
        return 95;
    if (contains(label, "tdie"))
        return 85;
    if (contains(label, "package"))
        return 80;
    if (contains(label, "tctl"))
        return 75;
    if (contains(label, "ccd"))
        return 70;
    if (contains(label, "core max"))
        return 65;
    if (contains(label, "core average"))
        return 64;
    if (label_cpu)
        return 60;
    if (contains(label, "core"))
        return 55;
    if (context_cpu)
        return 40;
    return 0;
}
