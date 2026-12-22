#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>

enum class ActionKind : uint8_t {
    Key = 0,
    Click = 1,
};

struct ApmStats {
    int current_apm = 0;
    int keys_in_window = 0;
    int clicks_in_window = 0;
    int peak_apm = 0;
    int peak_10s_apm = 0;
    int peak_60s_apm = 0;
    int average_apm = 0;
    int64_t total_keys = 0;
    int64_t total_clicks = 0;
    int64_t elapsed_ms = 0;
};

// Session-local APM math. All timestamps are monotonic milliseconds relative to
// the start of the session; the engine has no knowledge of wall-clock time.
//
// current_apm is an exponentially smoothed rate over the trailing 60 s window:
// each action adds 60000/tau_ms APM and old actions decay continuously by
// exp(-dt/tau_ms). With tau = 6 s a sustained rate of R actions/second settles
// at 60*R APM, and a single press (10 APM) fades out within a few seconds.
class ApmEngine {
public:
    static constexpr int64_t kDefaultWindowMs = 60000;
    static constexpr int64_t kSampleIntervalMs = 1000;
    static constexpr size_t kDefaultMaxEvents = 20000;
    static constexpr size_t kDefaultMaxSamples = 300;
    static constexpr double kDefaultTauMs = 6000.0;
    static constexpr int64_t kSustained10sMs = 10000;
    static constexpr int64_t kSustained60sMs = 60000;

    explicit ApmEngine(int64_t window_ms = kDefaultWindowMs,
                       size_t max_events = kDefaultMaxEvents,
                       size_t max_samples = kDefaultMaxSamples,
                       double tau_ms = kDefaultTauMs);

    void reset();
    void record(ActionKind kind, int64_t t_ms);
    void advance(int64_t t_ms);

    ApmStats stats() const;
    int64_t now_ms() const { return clock_ms_; }
    int64_t window_ms() const { return window_ms_; }
    const std::deque<int>& samples() const { return samples_; }

private:
    struct Event {
        int64_t t_ms;
        ActionKind kind;
    };

    void decayTo(int64_t t_ms);
    void prune();
    void dropFront();
    int currentApm() const;
    void updatePeak();

    std::deque<Event> events_;
    std::deque<int> samples_;
    int64_t window_ms_;
    size_t max_events_;
    size_t max_samples_;
    double tau_ms_;
    int64_t clock_ms_ = 0;
    int64_t next_sample_ms_ = 0;
    double keys_weight_ = 0.0;
    double clicks_weight_ = 0.0;
    int keys_in_window_ = 0;
    int clicks_in_window_ = 0;
    int peak_apm_ = 0;
    int peak_10s_apm_ = 0;
    int peak_60s_apm_ = 0;
    int64_t total_keys_ = 0;
    int64_t total_clicks_ = 0;
};
