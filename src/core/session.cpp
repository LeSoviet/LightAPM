#include "session.h"

#include <algorithm>
#include <cmath>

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

HistorySummary history_summarize(const std::vector<SessionRecord>& history)
{
    HistorySummary summary;
    summary.session_count = history.size();
    for (size_t i = 0; i < history.size(); ++i) {
        if (summary.best_index < 0 || history[i].peak_apm >= summary.best_peak_apm) {
            summary.best_peak_apm = history[i].peak_apm;
            summary.best_index = static_cast<ptrdiff_t>(i);
        }
    }
    return summary;
}

bool history_record_is_best(const SessionRecord& record, const HistorySummary& summary)
{
    return summary.session_count > 0 && summary.best_peak_apm > 0 &&
           record.peak_apm == summary.best_peak_apm;
}

std::wstring format_history_summary(const HistorySummary& summary)
{
    return L"Best " + std::to_wstring(summary.best_peak_apm) + L" \u00B7 " +
           std::to_wstring(summary.session_count) +
           (summary.session_count == 1 ? L" session" : L" sessions");
}
