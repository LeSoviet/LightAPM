#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "settings.h"

constexpr int64_t kSessionIdleTimeoutMs = 300000;
constexpr int64_t kSessionMinDurationMs = 10000;
constexpr int64_t kSessionMinActions = 10;
constexpr size_t kMaxAppNameChars = 32;
constexpr size_t kMaxAppDisplayChars = 18;

// True when a session has enough actions and duration to be worth archiving.
bool session_is_relevant(int64_t keys, int64_t clicks, int64_t duration_ms);

// Archived duration is first-to-last action with a 1 s sanity floor.
int64_t session_archived_duration_ms(int64_t first_action_ms, int64_t last_action_ms);

// Archived average APM uses the archived duration, never live engine elapsed.
int session_archived_average_apm(int64_t keys, int64_t clicks, int64_t duration_ms);

// Normalizes a process image name into a bounded basename safe for CSV.
std::string sanitize_app_name(const std::string& app);

// Display text for a session's app: sanitized, truncated for the history card,
// falling back to "Session" when no meaningful app was recorded.
std::string app_display_text(const std::string& app);

struct HistorySummary {
    int best_peak_apm = 0;
    size_t session_count = 0;
    ptrdiff_t best_index = -1;
};

HistorySummary history_summarize(const std::vector<SessionRecord>& history);
bool history_record_is_best(const SessionRecord& record, const HistorySummary& summary);
std::wstring format_history_summary(const HistorySummary& summary);
