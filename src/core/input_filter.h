#pragma once

#include <cstdint>

// Tracks key up/down transitions so holding a key (OS auto-repeat) counts as
// one press, not a stream of repeated keydown events.
class KeyEdgeFilter {
public:
    // Returns true only on the up -> down transition for this virtual key.
    bool press(uint32_t vk);
    void release(uint32_t vk);
    void reset();

private:
    bool down_[256] = {};
};
