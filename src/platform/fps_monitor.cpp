#include "fps_monitor.h"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <evntcons.h>
#include <evntprov.h>
#include <evntrace.h>
#include <objbase.h>

#ifndef EVENT_FILTER_TYPE_EVENT_ID
#define EVENT_FILTER_TYPE_EVENT_ID 0x80000200
#endif
#ifndef EVENT_TRACE_USE_MS_FLUSH_TIMER
#define EVENT_TRACE_USE_MS_FLUSH_TIMER 0x00000010
#endif

namespace {

constexpr wchar_t kSessionStem[] = L"LightAPM-FPS";
constexpr ULONG kMsFlushInterval = kRefreshIntervalMs;
constexpr ULONG kFlushIntervalSeconds = 1;
constexpr size_t kRingCapacity = 2048;
constexpr double kFpsWindowSeconds = 1.0;
constexpr double kStaleSeconds = 4.0;
constexpr ULONG kMaxEventFilterIds = 16;

struct EventFilterEventId {
    BOOLEAN FilterIn;
    UCHAR Reserved;
    USHORT Count;
    USHORT Events[1];
};

// Event IDs from the PresentMon manifests (MIT, GameTechDev/PresentMon).
constexpr USHORT kDxgiPresentStart = 42;
constexpr USHORT kDxgiPresentStop = 43;
constexpr USHORT kDxgiMpoStart = 55;
constexpr USHORT kDxgiMpoStop = 56;
constexpr USHORT kD3d9PresentStart = 1;
constexpr USHORT kD3d9PresentStop = 2;
constexpr USHORT kDxgKrnlPresentHistoryStart = 171;
constexpr USHORT kDxgKrnlPresentHistoryDetailedStart = 215;

const GUID kDxgiProvider = { 0xca11c036, 0x0102, 0x4a2d,
                             { 0xa6, 0xad, 0xf0, 0x3c, 0xfe, 0xd5, 0xd3, 0xc9 } };
const GUID kD3d9Provider = { 0x783aca0a, 0x790e, 0x4d7f,
                             { 0x84, 0x51, 0xaa, 0x85, 0x05, 0x11, 0xc6, 0xb9 } };
const GUID kDxgKrnlProvider = { 0x802ec45a, 0x1e99, 0x4b83,
                                { 0x99, 0x20, 0x87, 0xc9, 0x82, 0x77, 0xba, 0x9d } };

struct TraceProperties {
    EVENT_TRACE_PROPERTIES props;
    wchar_t name[128];
};

void init_trace_properties(TraceProperties& tp, const wchar_t* name, ULONG flush_timer,
                           bool use_ms_timer)
{
    std::memset(&tp, 0, sizeof(tp));
    tp.props.Wnode.BufferSize = static_cast<ULONG>(sizeof(TraceProperties));
    tp.props.Wnode.ClientContext = 1; // QPC ticks
    tp.props.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    tp.props.LogFileMode = EVENT_TRACE_REAL_TIME_MODE |
                           (use_ms_timer ? EVENT_TRACE_USE_MS_FLUSH_TIMER : 0);
    tp.props.BufferSize = 64;
    tp.props.MinimumBuffers = 32;
    tp.props.MaximumBuffers = 64;
    tp.props.FlushTimer = flush_timer;
    tp.props.LoggerNameOffset = static_cast<ULONG>(offsetof(TraceProperties, name));
    if (name) {
        wcsncpy(tp.name, name, 127);
        tp.name[127] = L'\0';
    }
}

bool is_windows_11_or_greater()
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll)
        return false;
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    auto fn = reinterpret_cast<RtlGetVersionFn>(
        reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")));
    if (!fn)
        return false;
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    if (fn(&info) != 0)
        return false;
    return info.dwMajorVersion > 10 ||
           (info.dwMajorVersion == 10 && info.dwBuildNumber >= 22000);
}

struct StampRing {
    uint64_t stamps[kRingCapacity]{};
    size_t count = 0;
    size_t next = 0;

    void clear()
    {
        count = 0;
        next = 0;
    }

    void push(uint64_t ts)
    {
        stamps[next] = ts;
        next = (next + 1) % kRingCapacity;
        if (count < kRingCapacity)
            ++count;
    }

    double fps(uint64_t now, uint64_t freq) const
    {
        if (count < 2 || freq == 0)
            return 0.0;

        uint64_t newest = 0;
        for (size_t i = 0; i < count; ++i) {
            if (stamps[i] > newest)
                newest = stamps[i];
        }
        if (newest == 0)
            return 0.0;

        const uint64_t stale_ticks =
            static_cast<uint64_t>(kStaleSeconds * static_cast<double>(freq));
        if (now > newest && now - newest > stale_ticks)
            return 0.0;

        const uint64_t window_ticks =
            static_cast<uint64_t>(kFpsWindowSeconds * static_cast<double>(freq));
        const uint64_t lower_bound = newest > window_ticks ? newest - window_ticks : 0;

        size_t in_window = 0;
        uint64_t oldest = newest;
        for (size_t i = 0; i < count; ++i) {
            const uint64_t ts = stamps[i];
            if (ts >= lower_bound && ts <= newest) {
                if (ts < oldest)
                    oldest = ts;
                ++in_window;
            }
        }
        if (in_window < 2 || newest <= oldest)
            return 0.0;

        const double span_seconds =
            static_cast<double>(newest - oldest) / static_cast<double>(freq);
        if (span_seconds <= 0.0)
            return 0.0;
        return static_cast<double>(in_window - 1) / span_seconds;
    }
};

struct SharedState {
    std::mutex mutex;
    std::atomic<uint32_t> target_pid{ 0 };
    StampRing runtime_start;
    StampRing runtime_stop;
    StampRing kernel;
    uint64_t last_kernel_ts = 0;
};

SharedState g_shared;

HANDLE g_thread = nullptr;
HANDLE g_ready_event = nullptr;
TRACEHANDLE g_session = 0;
wchar_t g_session_name[128] = {};
bool g_running = false;
DWORD g_last_error = 0;
DWORD g_worker_error = 0;
uint64_t g_qpc_freq = 0;
uint64_t g_kernel_dedup_ticks = 0;

void init_stop_properties(TraceProperties& tp, const wchar_t* name)
{
    std::memset(&tp, 0, sizeof(tp));
    tp.props.Wnode.BufferSize = static_cast<ULONG>(sizeof(TraceProperties));
    tp.props.LoggerNameOffset = static_cast<ULONG>(offsetof(TraceProperties, name));
    if (name) {
        wcsncpy(tp.name, name, 127);
        tp.name[127] = L'\0';
    }
}

ULONG start_trace_session(TRACEHANDLE& handle, const wchar_t* name, const GUID& session_guid,
                          bool use_ms_timer)
{
    const ULONG flush_timer = use_ms_timer ? kMsFlushInterval : kFlushIntervalSeconds;
    TraceProperties tp;
    init_trace_properties(tp, name, flush_timer, use_ms_timer);
    tp.props.Wnode.Guid = session_guid;

    ULONG status = ERROR_SUCCESS;
    /* A real-time ETW session outlives a crashed process, so a stale
       LightAPM-FPS session can still own the name. Stop it and retry until
       Windows releases the name. */
    for (int attempt = 0; attempt < 20; ++attempt) {
        status = StartTraceW(&handle, name, &tp.props);
        if (status != ERROR_ALREADY_EXISTS)
            return status;

        TraceProperties stop_tp;
        init_stop_properties(stop_tp, name);
        const ULONG stop_status =
            ControlTraceW(0, name, &stop_tp.props, EVENT_TRACE_CONTROL_STOP);
        if (stop_status == ERROR_ACCESS_DENIED)
            return ERROR_ACCESS_DENIED; // caller can ask for elevation
        Sleep(50);

        init_trace_properties(tp, name, flush_timer, use_ms_timer);
        tp.props.Wnode.Guid = session_guid;
    }
    return status;
}

void stop_trace_session(TRACEHANDLE session, const wchar_t* name)
{
    TraceProperties tp;
    init_stop_properties(tp, name);
    ULONG status = session != 0
                       ? ControlTraceW(session, nullptr, &tp.props, EVENT_TRACE_CONTROL_STOP)
                       : ERROR_INVALID_PARAMETER;
    if (status != ERROR_SUCCESS && name) {
        init_stop_properties(tp, name);
        ControlTraceW(0, name, &tp.props, EVENT_TRACE_CONTROL_STOP);
    }
}

ULONG enable_provider(TRACEHANDLE session, const GUID& session_guid, const GUID& provider,
                      ULONGLONG keyword, const USHORT* ids, size_t id_count)
{
    if (id_count > 0 && id_count <= kMaxEventFilterIds) {
        alignas(8) unsigned char storage[sizeof(EventFilterEventId) +
                                         sizeof(USHORT) * (kMaxEventFilterIds - 1)]{};
        auto* filter = reinterpret_cast<EventFilterEventId*>(storage);
        filter->FilterIn = TRUE;
        filter->Reserved = 0;
        filter->Count = static_cast<USHORT>(id_count);
        for (size_t i = 0; i < id_count; ++i)
            filter->Events[i] = ids[i];

        EVENT_FILTER_DESCRIPTOR desc{};
        desc.Ptr = reinterpret_cast<ULONGLONG>(filter);
        desc.Size = static_cast<ULONG>(sizeof(EventFilterEventId) + sizeof(USHORT) * (id_count - 1));
        desc.Type = EVENT_FILTER_TYPE_EVENT_ID;

        ENABLE_TRACE_PARAMETERS params{};
        params.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
        params.SourceId = session_guid;
        params.EnableFilterDesc = &desc;
        params.FilterDescCount = 1;

        ULONG status = EnableTraceEx2(session, &provider, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                                      TRACE_LEVEL_VERBOSE, keyword, 0, 0, &params);
        if (status == ERROR_SUCCESS)
            return status;
    }
    return EnableTraceEx2(session, &provider, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                          TRACE_LEVEL_VERBOSE, keyword, 0, 0, nullptr);
}

VOID WINAPI event_record_callback(PEVENT_RECORD record)
{
    if (!record)
        return;
    const EVENT_HEADER& hdr = record->EventHeader;
    const uint32_t target = g_shared.target_pid.load(std::memory_order_relaxed);
    if (target == 0 || hdr.ProcessId != target)
        return;

    const USHORT id = hdr.EventDescriptor.Id;
    int stream = -1;
    if (IsEqualGUID(hdr.ProviderId, kDxgiProvider)) {
        if (id == kDxgiPresentStart || id == kDxgiMpoStart)
            stream = 0;
        else if (id == kDxgiPresentStop || id == kDxgiMpoStop)
            stream = 1;
    } else if (IsEqualGUID(hdr.ProviderId, kD3d9Provider)) {
        if (id == kD3d9PresentStart)
            stream = 0;
        else if (id == kD3d9PresentStop)
            stream = 1;
    } else if (IsEqualGUID(hdr.ProviderId, kDxgKrnlProvider)) {
        if (id == kDxgKrnlPresentHistoryStart || id == kDxgKrnlPresentHistoryDetailedStart)
            stream = 2;
    }
    if (stream < 0)
        return;

    const uint64_t ts = static_cast<uint64_t>(hdr.TimeStamp.QuadPart);
    if (ts == 0)
        return;

    std::lock_guard<std::mutex> lock(g_shared.mutex);
    if (g_shared.target_pid.load(std::memory_order_relaxed) != target)
        return;
    if (stream == 2) {
        /* DXGI/D3D9 presents also emit kernel present-history events, and some
           Windows builds pair PresentHistory_Start with a second detailed
           event. Collapse kernel events closer than 2 ms; runtime providers
           are preferred by fps_monitor_read(). */
        if (g_shared.last_kernel_ts != 0 && ts >= g_shared.last_kernel_ts &&
            ts - g_shared.last_kernel_ts < g_kernel_dedup_ticks)
            return;
        g_shared.last_kernel_ts = ts;
        g_shared.kernel.push(ts);
    } else if (stream == 0) {
        g_shared.runtime_start.push(ts);
    } else {
        g_shared.runtime_stop.push(ts);
    }
}

DWORD WINAPI trace_thread(LPVOID)
{
    EVENT_TRACE_LOGFILEW logfile{};
    logfile.LoggerName = g_session_name;
    logfile.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD |
                               PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    logfile.EventRecordCallback = event_record_callback;
    logfile.Context = &g_shared;

    TRACEHANDLE trace = OpenTraceW(&logfile);
    if (trace == INVALID_PROCESSTRACE_HANDLE || trace == 0) {
        g_worker_error = GetLastError();
        if (g_worker_error == ERROR_SUCCESS)
            g_worker_error = ERROR_GEN_FAILURE;
        if (g_ready_event)
            SetEvent(g_ready_event);
        return 0;
    }
    if (g_ready_event)
        SetEvent(g_ready_event);

    ProcessTrace(&trace, 1, nullptr, nullptr);
    CloseTrace(trace);
    return 0;
}

} // namespace

bool fps_monitor_start()
{
    if (g_running)
        return true;

    g_last_error = 0;
    g_worker_error = 0;

    LARGE_INTEGER freq{};
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) {
        g_last_error = ERROR_NOT_SUPPORTED;
        return false;
    }
    g_qpc_freq = static_cast<uint64_t>(freq.QuadPart);
    g_kernel_dedup_ticks = g_qpc_freq / 500; // 2 ms

    {
        std::lock_guard<std::mutex> lock(g_shared.mutex);
        g_shared.target_pid.store(0, std::memory_order_relaxed);
        g_shared.runtime_start.clear();
        g_shared.runtime_stop.clear();
        g_shared.kernel.clear();
        g_shared.last_kernel_ts = 0;
    }

    DWORD session_id = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session_id))
        session_id = 0;
    const std::wstring name = std::wstring(kSessionStem) + L"-" + std::to_wstring(session_id);
    wcsncpy(g_session_name, name.c_str(), 127);
    g_session_name[127] = L'\0';

    GUID session_guid{};
    if (FAILED(CoCreateGuid(&session_guid))) {
        g_last_error = ERROR_GEN_FAILURE;
        return false;
    }

    TRACEHANDLE session = 0;
    ULONG status = start_trace_session(session, g_session_name, session_guid, true);
    if (status != ERROR_SUCCESS && status != ERROR_ACCESS_DENIED)
        status = start_trace_session(session, g_session_name, session_guid, false);
    if (status != ERROR_SUCCESS) {
        g_last_error = status;
        return false;
    }

    const bool win11 = is_windows_11_or_greater();
    const USHORT dxgi_ids[] = { kDxgiPresentStart, kDxgiMpoStart,
                                kDxgiPresentStop, kDxgiMpoStop };
    const USHORT d3d9_ids[] = { kD3d9PresentStart, kD3d9PresentStop };
    const USHORT dxgkrnl_ids[] = { kDxgKrnlPresentHistoryStart,
                                   kDxgKrnlPresentHistoryDetailedStart };
    struct ProviderSpec {
        const GUID* guid;
        ULONGLONG keyword;
        const USHORT* ids;
        size_t id_count;
    };
    const ProviderSpec specs[] = {
        { &kDxgKrnlProvider, win11 ? 0x0000000008000001ULL : 0x0000000000000001ULL,
          dxgkrnl_ids, sizeof(dxgkrnl_ids) / sizeof(dxgkrnl_ids[0]) },
        { &kDxgiProvider, 0x8000000000000002ULL,
          dxgi_ids, sizeof(dxgi_ids) / sizeof(dxgi_ids[0]) },
        { &kD3d9Provider, 0x8000000000000002ULL,
          d3d9_ids, sizeof(d3d9_ids) / sizeof(d3d9_ids[0]) },
    };
    for (const ProviderSpec& spec : specs) {
        status = enable_provider(session, session_guid, *spec.guid, spec.keyword,
                                 spec.ids, spec.id_count);
        if (status != ERROR_SUCCESS) {
            stop_trace_session(session, g_session_name);
            g_last_error = status;
            return false;
        }
    }

    g_ready_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_ready_event) {
        DWORD error = GetLastError();
        stop_trace_session(session, g_session_name);
        g_last_error = error;
        return false;
    }
    g_thread = CreateThread(nullptr, 0, trace_thread, nullptr, 0, nullptr);
    if (!g_thread) {
        DWORD error = GetLastError();
        CloseHandle(g_ready_event);
        g_ready_event = nullptr;
        stop_trace_session(session, g_session_name);
        g_last_error = error;
        return false;
    }

    const DWORD waited = WaitForSingleObject(g_ready_event, 5000);
    if (waited != WAIT_OBJECT_0 || g_worker_error != 0) {
        stop_trace_session(session, g_session_name);
        if (waited == WAIT_OBJECT_0)
            WaitForSingleObject(g_thread, 3000);
        else
            TerminateThread(g_thread, 0);
        CloseHandle(g_thread);
        g_thread = nullptr;
        if (g_ready_event) {
            CloseHandle(g_ready_event);
            g_ready_event = nullptr;
        }
        g_last_error = g_worker_error != 0 ? g_worker_error : ERROR_GEN_FAILURE;
        return false;
    }

    g_session = session;
    g_running = true;
    return true;
}

void fps_monitor_stop()
{
    if (g_thread) {
        if (g_session != 0)
            stop_trace_session(g_session, g_session_name);
        if (WaitForSingleObject(g_thread, 3000) == WAIT_TIMEOUT) {
            if (g_session_name[0])
                stop_trace_session(0, g_session_name);
            if (WaitForSingleObject(g_thread, 2000) == WAIT_TIMEOUT)
                TerminateThread(g_thread, 0);
        }
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    if (g_ready_event) {
        CloseHandle(g_ready_event);
        g_ready_event = nullptr;
    }
    g_session = 0;
    g_running = false;
    {
        std::lock_guard<std::mutex> lock(g_shared.mutex);
        g_shared.target_pid.store(0, std::memory_order_relaxed);
        g_shared.runtime_start.clear();
        g_shared.runtime_stop.clear();
        g_shared.kernel.clear();
        g_shared.last_kernel_ts = 0;
    }
}

bool fps_monitor_active()
{
    return g_running;
}

unsigned long fps_monitor_last_error()
{
    return g_last_error;
}

void fps_monitor_set_target(std::uint32_t pid)
{
    if (!g_running)
        return;
    if (g_shared.target_pid.load(std::memory_order_relaxed) == pid)
        return;
    std::lock_guard<std::mutex> lock(g_shared.mutex);
    if (g_shared.target_pid.load(std::memory_order_relaxed) == pid)
        return;
    g_shared.runtime_start.clear();
    g_shared.runtime_stop.clear();
    g_shared.kernel.clear();
    g_shared.last_kernel_ts = 0;
    g_shared.target_pid.store(pid, std::memory_order_relaxed);
}

FpsReading fps_monitor_read()
{
    FpsReading reading;
    if (!g_running || g_qpc_freq == 0)
        return reading;
    LARGE_INTEGER counter{};
    if (!QueryPerformanceCounter(&counter) || counter.QuadPart <= 0)
        return reading;
    const uint64_t now = static_cast<uint64_t>(counter.QuadPart);

    std::lock_guard<std::mutex> lock(g_shared.mutex);
    if (g_shared.target_pid.load(std::memory_order_relaxed) == 0)
        return reading;

    double runtime = g_shared.runtime_start.fps(now, g_qpc_freq);
    const double stop = g_shared.runtime_stop.fps(now, g_qpc_freq);
    if (stop > runtime)
        runtime = stop;
    double value = runtime;
    if (value <= 0.0)
        value = g_shared.kernel.fps(now, g_qpc_freq);
    if (value <= 0.0)
        return reading;

    int fps = static_cast<int>(std::lround(value));
    if (fps < 1)
        fps = 1;
    if (fps > 9999)
        fps = 9999;
    reading.available = true;
    reading.fps = fps;
    return reading;
}
