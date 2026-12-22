#include "apm_engine.h"

#include <algorithm>
#include <cmath>

ApmEngine::ApmEngine(int64_t window_ms, size_t max_events, size_t max_samples, double tau_ms)
    : window_ms_(window_ms > 0 ? window_ms : kDefaultWindowMs),
      max_events_(max_events > 0 ? max_events : kDefaultMaxEvents),
      max_samples_(max_samples > 0 ? max_samples : kDefaultMaxSamples),
      tau_ms_(tau_ms > 0.0 ? tau_ms : kDefaultTauMs)
{
    reset();
}

void ApmEngine::reset()
{
    events_.clear();
    samples_.clear();
    clock_ms_ = 0;
    next_sample_ms_ = kSampleIntervalMs;
    keys_weight_ = 0.0;
    clicks_weight_ = 0.0;
    keys_in_window_ = 0;
    clicks_in_window_ = 0;
    peak_apm_ = 0;
    peak_10s_apm_ = 0;
    peak_60s_apm_ = 0;
    total_keys_ = 0;
    total_clicks_ = 0;
}

void ApmEngine::decayTo(int64_t t_ms)
{
    if (t_ms <= clock_ms_)
        return;
    const double factor = std::exp(-static_cast<double>(t_ms - clock_ms_) / tau_ms_);
    keys_weight_ *= factor;
    clicks_weight_ *= factor;
    clock_ms_ = t_ms;
}

void ApmEngine::dropFront()
{
    const Event& front = events_.front();
    const double weight = std::exp(-static_cast<double>(clock_ms_ - front.t_ms) / tau_ms_);
    if (front.kind == ActionKind::Key) {
        --keys_in_window_;
        keys_weight_ = std::max(0.0, keys_weight_ - weight);
    } else {
        --clicks_in_window_;
        clicks_weight_ = std::max(0.0, clicks_weight_ - weight);
    }
    events_.pop_front();
}

void ApmEngine::prune()
{
    const int64_t cutoff = clock_ms_ - window_ms_;
    while (!events_.empty() && events_.front().t_ms <= cutoff)
        dropFront();
}

int ApmEngine::currentApm() const
{
    const double actions_per_minute = (60000.0 / tau_ms_) * (keys_weight_ + clicks_weight_);
    if (!(actions_per_minute > 0.0))
        return 0;
    return static_cast<int>(std::llround(actions_per_minute));
}

void ApmEngine::updatePeak()
{
    peak_apm_ = std::max(peak_apm_, currentApm());

    /* Sustained rates: raw action counts in fixed trailing windows, so a
       single fast burst cannot inflate the sustained record. */
    auto sustained = [&](int64_t window) {
        const int64_t span = std::min<int64_t>(window_ms_, window);
        if (span <= 0)
            return 0;
        const int64_t cutoff = clock_ms_ - span;
        int count = 0;
        for (auto it = events_.rbegin(); it != events_.rend() && it->t_ms > cutoff; ++it)
            ++count;
        return static_cast<int>(std::llround(
            static_cast<double>(count) * 60000.0 / static_cast<double>(span)));
    };
    peak_10s_apm_ = std::max(peak_10s_apm_, sustained(kSustained10sMs));
    peak_60s_apm_ = std::max(peak_60s_apm_, sustained(kSustained60sMs));
}

void ApmEngine::record(ActionKind kind, int64_t t_ms)
{
    if (t_ms < clock_ms_)
        t_ms = clock_ms_;
    decayTo(t_ms);

    prune();

    events_.push_back(Event{ t_ms, kind });
    if (kind == ActionKind::Key) {
        ++total_keys_;
        ++keys_in_window_;
        keys_weight_ += 1.0;
    } else {
        ++total_clicks_;
        ++clicks_in_window_;
        clicks_weight_ += 1.0;
    }

    while (events_.size() > max_events_)
        dropFront();

    updatePeak();
}

void ApmEngine::advance(int64_t t_ms)
{
    if (t_ms < clock_ms_)
        t_ms = clock_ms_;
    decayTo(t_ms);

    prune();
    updatePeak();

    if (clock_ms_ < next_sample_ms_)
        return;

    const int current = currentApm();
    const int64_t due = (clock_ms_ - next_sample_ms_) / kSampleIntervalMs + 1;
    const size_t count = static_cast<size_t>(
        std::min<int64_t>(due, static_cast<int64_t>(max_samples_)));

    for (size_t i = 0; i < count; ++i) {
        samples_.push_back(current);
        if (samples_.size() > max_samples_)
            samples_.pop_front();
    }
    next_sample_ms_ += due * kSampleIntervalMs;
}

ApmStats ApmEngine::stats() const
{
    ApmStats out;
    out.current_apm = currentApm();
    out.keys_in_window = keys_in_window_;
    out.clicks_in_window = clicks_in_window_;
    out.peak_apm = peak_apm_;
    out.peak_10s_apm = peak_10s_apm_;
    out.peak_60s_apm = peak_60s_apm_;
    out.total_keys = total_keys_;
    out.total_clicks = total_clicks_;
    out.elapsed_ms = clock_ms_;

    const int64_t total = total_keys_ + total_clicks_;
    if (clock_ms_ > 0) {
        const double rate = static_cast<double>(total) * 60000.0 /
                            static_cast<double>(clock_ms_);
        out.average_apm = static_cast<int>(std::llround(rate));
    }
    return out;
}
