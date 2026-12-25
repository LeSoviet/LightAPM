#pragma once

#include <cstddef>
#include <cstdint>

// Timestamp ring used for ETW present events. Timestamps are QPC ticks; fps()
// returns the rate over the newest 1 s span and 0 when the newest sample is
// stale or fewer than two samples are available.
class FpsStampRing {
public:
    static constexpr size_t kCapacity = 2048;
    static constexpr double kWindowSeconds = 1.0;
    static constexpr double kStaleSeconds = 4.0;

    void clear()
    {
        count_ = 0;
        next_ = 0;
    }

    void push(uint64_t ts)
    {
        stamps_[next_] = ts;
        next_ = (next_ + 1) % kCapacity;
        if (count_ < kCapacity)
            ++count_;
    }

    double fps(uint64_t now, uint64_t freq) const
    {
        if (count_ < 2 || freq == 0)
            return 0.0;

        // Timestamps are monotonic in insertion order: the newest sample is
        // the last one pushed, no full scan needed.
        const size_t newest_idx = (next_ + kCapacity - 1) % kCapacity;
        const uint64_t newest = stamps_[newest_idx];
        if (newest == 0)
            return 0.0;

        const uint64_t stale_ticks =
            static_cast<uint64_t>(kStaleSeconds * static_cast<double>(freq));
        if (now > newest && now - newest > stale_ticks)
            return 0.0;

        const uint64_t window_ticks =
            static_cast<uint64_t>(kWindowSeconds * static_cast<double>(freq));
        const uint64_t lower_bound = newest > window_ticks ? newest - window_ticks : 0;

        // Walk backward from the newest sample (insertion order is
        // monotonic) and stop at the window edge instead of scanning all
        // 2048 slots on every call.
        size_t in_window = 0;
        uint64_t oldest = newest;
        for (size_t k = 0; k < count_; ++k) {
            const size_t idx = (newest_idx + kCapacity - k) % kCapacity;
            const uint64_t ts = stamps_[idx];
            if (ts < lower_bound)
                break;
            if (ts > newest)
                continue;
            oldest = ts;
            ++in_window;
        }
        if (in_window < 2 || newest <= oldest)
            return 0.0;

        const double span_seconds =
            static_cast<double>(newest - oldest) / static_cast<double>(freq);
        if (span_seconds <= 0.0)
            return 0.0;
        return static_cast<double>(in_window - 1) / span_seconds;
    }

private:
    uint64_t stamps_[kCapacity]{};
    size_t count_ = 0;
    size_t next_ = 0;
};
