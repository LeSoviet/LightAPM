#pragma once

#include <atomic>
#include <cstdint>

#include "apm_engine.h"

struct InputEvent {
    int64_t time_ms;
    ActionKind kind;
};

// Single-producer (hook thread) / single-consumer (UI thread) lock-free ring.
class InputQueue {
public:
    static constexpr uint32_t kCapacity = 8192; // must be a power of two

    bool push(const InputEvent& event);
    bool pop(InputEvent& out);
    uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }

private:
    InputEvent buffer_[kCapacity];
    std::atomic<uint32_t> head_{0};
    std::atomic<uint32_t> tail_{0};
    std::atomic<uint64_t> dropped_{0};
};

// Starts a dedicated hook thread with its own message loop. Returns false and
// leaves nothing running when Windows rejects either hook.
bool input_hook_start(InputQueue* queue);
void input_hook_stop();
void input_hook_set_flags(bool count_keyboard, bool count_mouse, bool ignore_injected);
