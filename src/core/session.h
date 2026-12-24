#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "settings.h"

constexpr int64_t kSessionIdleTimeoutMs = 90000;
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

constexpr int kRecordsActivityDays = 7;

struct AppRecord {
    std::string app;
    int best_peak_apm = 0;
    int best_average_apm = 0;
    size_t sessions = 0;
    int64_t actions = 0;
};

struct RecordsSummary {
    bool has_sessions = false;
    size_t session_count = 0;
    int best_peak_apm = 0;
    std::string best_peak_app;
    int64_t best_peak_start_unix = 0;
    int best_average_apm = 0;
    int best_10s_apm = 0;
    int best_60s_apm = 0;
    int avg_cpu_temp_deci_c = 0;
    int max_cpu_temp_deci_c = 0;
    int avg_gpu_temp_deci_c = 0;
    int max_gpu_temp_deci_c = 0;
    int64_t total_actions = 0;
    int64_t total_duration_ms = 0;
    std::vector<AppRecord> top_apps;
    std::array<int64_t, kRecordsActivityDays> daily_actions{};
    std::array<int, kRecordsActivityDays> daily_weekdays{};
    int64_t week_actions = 0;
};

// Aggregates every archived session (not just the newest rows) into personal
// records, top apps and a 7-day local-time activity series ending at now_unix.
RecordsSummary records_summarize(const std::vector<SessionRecord>& history, int64_t now_unix,
                                 size_t max_top_apps = 2);
