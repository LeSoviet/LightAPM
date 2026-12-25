#include "session.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <map>

namespace {

bool is_trim_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

size_t utf8_char_length(unsigned char lead)
{
    if (lead < 0x80)
        return 1;
    if ((lead >> 5) == 0x6)
        return 2;
    if ((lead >> 4) == 0xE)
        return 3;
    if ((lead >> 3) == 0x1E)
        return 4;
    return 1;
}

// Returns the byte offset covering at most max_chars UTF-8 code points.
size_t utf8_prefix_bytes(const std::string& value, size_t max_chars)
{
    size_t offset = 0;
    size_t chars = 0;
    while (offset < value.size() && chars < max_chars) {
        const size_t length = utf8_char_length(static_cast<unsigned char>(value[offset]));
        if (offset + length > value.size())
            break;
        offset += length;
        ++chars;
    }
    return offset;
}

size_t utf8_length(const std::string& value)
{
    size_t offset = 0;
    size_t chars = 0;
    while (offset < value.size()) {
        const size_t length = utf8_char_length(static_cast<unsigned char>(value[offset]));
        if (offset + length > value.size())
            break;
        offset += length;
        ++chars;
    }
    return chars;
}

} // namespace

bool session_is_relevant(int64_t keys, int64_t clicks, int64_t duration_ms)
{
    if (keys < 0 || clicks < 0)
        return false;
    return keys + clicks >= kSessionMinActions && duration_ms >= kSessionMinDurationMs;
}

int64_t session_archived_duration_ms(int64_t first_action_ms, int64_t last_action_ms)
{
    const int64_t span = last_action_ms - first_action_ms;
    return span > 1000 ? span : 1000;
}

int session_archived_average_apm(int64_t keys, int64_t clicks, int64_t duration_ms)
{
    const int64_t actions = std::max<int64_t>(0, keys) + std::max<int64_t>(0, clicks);
    if (actions == 0)
        return 0;
    const int64_t span = duration_ms > 1000 ? duration_ms : 1000;
    const double rate = static_cast<double>(actions) * 60000.0 /
                        static_cast<double>(span);
    return static_cast<int>(std::llround(rate));
}

std::string sanitize_app_name(const std::string& app)
{
    const size_t slash = app.find_last_of("\\/");
    const std::string base = slash == std::string::npos ? app : app.substr(slash + 1);

    std::string cleaned;
    cleaned.reserve(base.size());
    for (unsigned char c : base) {
        if (c < 0x20 || c == 0x7F || c == ',' || c == ';' || c == '"')
            cleaned.push_back('_');
        else
            cleaned.push_back(static_cast<char>(c));
    }

    size_t begin = 0;
    size_t end = cleaned.size();
    while (begin < end && is_trim_space(static_cast<unsigned char>(cleaned[begin])))
        ++begin;
    while (end > begin && is_trim_space(static_cast<unsigned char>(cleaned[end - 1])))
        --end;
    cleaned = cleaned.substr(begin, end - begin);

    const size_t limit = utf8_prefix_bytes(cleaned, kMaxAppNameChars);
    if (limit < cleaned.size())
        cleaned.resize(limit);
    return cleaned;
}

std::string app_display_text(const std::string& app)
{
    const std::string clean = sanitize_app_name(app);
    if (clean.empty())
        return "Session";
    if (utf8_length(clean) <= kMaxAppDisplayChars)
        return clean;
    const size_t keep = kMaxAppDisplayChars > 3 ? kMaxAppDisplayChars - 3 : 0;
    return clean.substr(0, utf8_prefix_bytes(clean, keep)) + "...";
}

RecordsSummary records_summarize(const std::vector<SessionRecord>& history, int64_t now_unix,
                                 size_t max_top_apps)
{
    RecordsSummary summary;
    summary.session_count = history.size();
    if (history.empty())
        return summary;
    summary.has_sessions = true;

    std::tm now_local{};
    const time_t now_time = static_cast<time_t>(now_unix);
    if (const std::tm* local = std::localtime(&now_time))
        now_local = *local;
    std::tm today_noon = now_local;
    today_noon.tm_hour = 12;
    today_noon.tm_min = 0;
    today_noon.tm_sec = 0;
    const time_t today_noon_time = std::mktime(&today_noon);

    for (int i = 0; i < kRecordsActivityDays; ++i) {
        std::tm day = now_local;
        day.tm_mday -= (kRecordsActivityDays - 1 - i);
        day.tm_hour = 12;
        day.tm_min = 0;
        day.tm_sec = 0;
        if (std::mktime(&day) != static_cast<time_t>(-1))
            summary.daily_weekdays[static_cast<size_t>(i)] = day.tm_wday;
    }

    std::map<std::string, AppRecord> grouped;
    int64_t cpu_temp_sum = 0;
    int cpu_temp_count = 0;
    int64_t gpu_temp_sum = 0;
    int gpu_temp_count = 0;
    for (const SessionRecord& record : history) {
        const int64_t actions = std::max<int64_t>(0, record.keys) +
                                std::max<int64_t>(0, record.clicks);
        summary.total_actions += actions;
        summary.total_duration_ms += std::max<int64_t>(0, record.duration_ms);

        if (record.peak_apm >= summary.best_peak_apm) {
            summary.best_peak_apm = record.peak_apm;
            summary.best_peak_app = sanitize_app_name(record.app);
            summary.best_peak_start_unix = record.start_unix;
        }
        summary.best_average_apm = std::max(summary.best_average_apm, record.average_apm);
        summary.best_10s_apm = std::max(summary.best_10s_apm, record.peak_10s_apm);
        summary.best_60s_apm = std::max(summary.best_60s_apm, record.peak_60s_apm);
        if (record.avg_cpu_temp_deci_c > 0) {
            cpu_temp_sum += record.avg_cpu_temp_deci_c;
            ++cpu_temp_count;
            summary.max_cpu_temp_deci_c =
                std::max(summary.max_cpu_temp_deci_c, record.avg_cpu_temp_deci_c);
        }
        if (record.max_cpu_temp_deci_c > 0)
            summary.max_cpu_temp_deci_c =
                std::max(summary.max_cpu_temp_deci_c, record.max_cpu_temp_deci_c);
        if (record.avg_gpu_temp_deci_c > 0) {
            gpu_temp_sum += record.avg_gpu_temp_deci_c;
            ++gpu_temp_count;
            summary.max_gpu_temp_deci_c =
                std::max(summary.max_gpu_temp_deci_c, record.avg_gpu_temp_deci_c);
        }
        if (record.max_gpu_temp_deci_c > 0)
            summary.max_gpu_temp_deci_c =
                std::max(summary.max_gpu_temp_deci_c, record.max_gpu_temp_deci_c);

        if (max_top_apps > 0) {
            const std::string app = sanitize_app_name(record.app);
            AppRecord& entry = grouped[app];
            entry.app = app;
            ++entry.sessions;
            entry.actions += actions;
            entry.best_peak_apm = std::max(entry.best_peak_apm, record.peak_apm);
            entry.best_average_apm = std::max(entry.best_average_apm, record.average_apm);
        }

        if (record.start_unix > 0) {
            std::tm record_local{};
            const time_t record_time = static_cast<time_t>(record.start_unix);
            if (const std::tm* local = std::localtime(&record_time))
                record_local = *local;
            record_local.tm_hour = 12;
            record_local.tm_min = 0;
            record_local.tm_sec = 0;
            const time_t record_noon = std::mktime(&record_local);
            const long long days = std::llround(
                static_cast<double>(today_noon_time - record_noon) / 86400.0);
            if (days >= 0 && days < kRecordsActivityDays) {
                const size_t index = static_cast<size_t>(kRecordsActivityDays - 1 - days);
                summary.daily_actions[index] += actions;
                summary.week_actions += actions;
            }
        }
    }

    if (cpu_temp_count > 0)
        summary.avg_cpu_temp_deci_c =
            static_cast<int>((cpu_temp_sum + cpu_temp_count / 2) / cpu_temp_count);
    if (gpu_temp_count > 0)
        summary.avg_gpu_temp_deci_c =
            static_cast<int>((gpu_temp_sum + gpu_temp_count / 2) / gpu_temp_count);

    summary.top_apps.reserve(grouped.size());
    for (const auto& item : grouped)
        summary.top_apps.push_back(item.second);
    std::sort(summary.top_apps.begin(), summary.top_apps.end(),
              [](const AppRecord& a, const AppRecord& b) {
                  if (a.best_peak_apm != b.best_peak_apm)
                      return a.best_peak_apm > b.best_peak_apm;
                  if (a.actions != b.actions)
                      return a.actions > b.actions;
                  return a.app < b.app;
              });
    if (summary.top_apps.size() > max_top_apps)
        summary.top_apps.resize(max_top_apps);
    return summary;
}
