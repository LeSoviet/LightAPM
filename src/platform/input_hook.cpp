#include "input_hook.h"

#include "input_filter.h"
#include "util.h"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

bool InputQueue::push(const InputEvent& event)
{
    const uint32_t head = head_.load(std::memory_order_relaxed);
    const uint32_t next = (head + 1) & (kCapacity - 1);
    if (next == tail_.load(std::memory_order_acquire)) {
        dropped_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    buffer_[head] = event;
    head_.store(next, std::memory_order_release);
    return true;
}

bool InputQueue::pop(InputEvent& out)
{
    const uint32_t tail = tail_.load(std::memory_order_relaxed);
    if (tail == head_.load(std::memory_order_acquire))
        return false;
    out = buffer_[tail];
    tail_.store((tail + 1) & (kCapacity - 1), std::memory_order_release);
    return true;
}

namespace {

std::atomic<InputQueue*> g_queue{ nullptr };
std::atomic<bool> g_count_keyboard{ true };
std::atomic<bool> g_count_mouse{ true };
std::atomic<bool> g_ignore_injected{ true };
KeyEdgeFilter g_key_filter;

HHOOK g_keyboard_hook = nullptr;
HHOOK g_mouse_hook = nullptr;
HANDLE g_thread = nullptr;
HANDLE g_ready_event = nullptr;
std::atomic<DWORD> g_thread_id{ 0 };
std::atomic<bool> g_hooks_ok{ false };

void emit(ActionKind kind)
{
    InputQueue* queue = g_queue.load(std::memory_order_acquire);
    if (!queue)
        return;
    InputEvent event{ wall_now_ms(), kind };
    queue->push(event);
}

LRESULT CALLBACK keyboard_proc(int code, WPARAM wparam, LPARAM lparam)
{
    if (code == HC_ACTION) {
        const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lparam);
        if (wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN) {
            /* Auto-repeat sends repeated keydowns while held; count only the
               first down of each press, and require a keyup before the next. */
            if (g_key_filter.press(info->vkCode) &&
                g_count_keyboard.load(std::memory_order_relaxed)) {
                const bool injected = (info->flags & LLKHF_INJECTED) != 0;
                if (!(injected && g_ignore_injected.load(std::memory_order_relaxed)))
                    emit(ActionKind::Key);
            }
        } else if (wparam == WM_KEYUP || wparam == WM_SYSKEYUP) {
            g_key_filter.release(info->vkCode);
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

LRESULT CALLBACK mouse_proc(int code, WPARAM wparam, LPARAM lparam)
{
    if (code == HC_ACTION && g_count_mouse.load(std::memory_order_relaxed)) {
        const bool is_button = wparam == WM_LBUTTONDOWN || wparam == WM_RBUTTONDOWN ||
                               wparam == WM_MBUTTONDOWN || wparam == WM_XBUTTONDOWN;
        if (is_button) {
            const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lparam);
            const bool injected = (info->flags & LLMHF_INJECTED) != 0;
            if (!(injected && g_ignore_injected.load(std::memory_order_relaxed)))
                emit(ActionKind::Click);
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

DWORD WINAPI hook_thread(LPVOID)
{
    MSG msg{};
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // create the queue first
    g_thread_id.store(GetCurrentThreadId(), std::memory_order_release);
    g_key_filter.reset();

    const HMODULE module = GetModuleHandleW(nullptr);
    g_keyboard_hook = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_proc, module, 0);
    g_mouse_hook = SetWindowsHookExW(WH_MOUSE_LL, mouse_proc, module, 0);
    const bool hooks_ok = g_keyboard_hook != nullptr && g_mouse_hook != nullptr;
    g_hooks_ok.store(hooks_ok, std::memory_order_release);

    if (g_ready_event)
        SetEvent(g_ready_event);

    if (hooks_ok) {
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (g_keyboard_hook) {
        UnhookWindowsHookEx(g_keyboard_hook);
        g_keyboard_hook = nullptr;
    }
    if (g_mouse_hook) {
        UnhookWindowsHookEx(g_mouse_hook);
        g_mouse_hook = nullptr;
    }
    return 0;
}

} // namespace

bool input_hook_start(InputQueue* queue)
{
    if (g_thread)
        return true;

    g_thread_id.store(0, std::memory_order_relaxed);
    g_hooks_ok.store(false, std::memory_order_relaxed);
    g_ready_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_ready_event)
        return false;
    g_queue.store(queue, std::memory_order_release);

    g_thread = CreateThread(nullptr, 0, hook_thread, nullptr, 0, nullptr);
    if (!g_thread) {
        g_queue.store(nullptr, std::memory_order_release);
        CloseHandle(g_ready_event);
        g_ready_event = nullptr;
        return false;
    }

    const DWORD waited = WaitForSingleObject(g_ready_event, 5000);
    const bool ok = waited == WAIT_OBJECT_0 &&
                    g_hooks_ok.load(std::memory_order_acquire);
    if (!ok) {
        const DWORD tid = g_thread_id.load(std::memory_order_acquire);
        if (tid)
            PostThreadMessageW(tid, WM_QUIT, 0, 0);
        if (WaitForSingleObject(g_thread, 2000) == WAIT_TIMEOUT)
            TerminateThread(g_thread, 0);
    }
    if (g_ready_event) {
        CloseHandle(g_ready_event);
        g_ready_event = nullptr;
    }
    if (!ok) {
        CloseHandle(g_thread);
        g_thread = nullptr;
        g_thread_id.store(0, std::memory_order_relaxed);
        g_queue.store(nullptr, std::memory_order_release);
        return false;
    }
    return true;
}

void input_hook_stop()
{
    if (!g_thread)
        return;
    const DWORD tid = g_thread_id.load(std::memory_order_acquire);
    if (tid)
        PostThreadMessageW(tid, WM_QUIT, 0, 0);
    if (WaitForSingleObject(g_thread, 2000) == WAIT_TIMEOUT)
        TerminateThread(g_thread, 0);
    CloseHandle(g_thread);
    g_thread = nullptr;
    g_thread_id.store(0, std::memory_order_relaxed);
    g_queue.store(nullptr, std::memory_order_release);
}

void input_hook_set_flags(bool count_keyboard, bool count_mouse, bool ignore_injected)
{
    g_count_keyboard.store(count_keyboard, std::memory_order_relaxed);
    g_count_mouse.store(count_mouse, std::memory_order_relaxed);
    g_ignore_injected.store(ignore_injected, std::memory_order_relaxed);
}
