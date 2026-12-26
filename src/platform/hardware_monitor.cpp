#include "hardware_monitor.h"

#include <algorithm>
#include <string_view>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi.h>
#include <objbase.h>
#include <oleauto.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <wbemcli.h>

#include "pawnio_sensor.h"
#include "sensors.h"
#include "util.h"

namespace {

constexpr DWORD kHardwarePollMs = 250;
constexpr DWORD kRetryGpuMs = 5000;
constexpr DWORD kRetryPdhMs = 5000;
constexpr DWORD kRetryHwinfoMs = 2000;
constexpr DWORD kRetryWmiConnectMs = 30000;
constexpr DWORD kRetryWmiQueryMs = 2000;

/* Minimal D3DKMT surface used to read GPU temperature without a vendor SDK.
   MinGW ships no d3dkmthk.h, so the few structs and the query type are
   declared here matching the Windows SDK layout. */
using D3dkmtHandle = UINT32;

struct D3dkmtAdapterPerfdata {
    UINT32 PhysicalAdapterIndex;
    ULONGLONG MemoryFrequency;
    ULONGLONG MaxMemoryFrequency;
    ULONGLONG MaxMemoryFrequencyOC;
    ULONGLONG MemoryBandwidth;
    ULONGLONG PCIEBandwidth;
    ULONG FanRPM;
    ULONG Power;
    ULONG Temperature;
    UCHAR PowerStateOverride;
};

struct D3dkmtQueryAdapterInfo {
    D3dkmtHandle hAdapter;
    UINT32 Type;
    void* pPrivateDriverData;
    UINT PrivateDriverDataSize;
};

struct D3dkmtOpenAdapterFromLuid {
    LUID AdapterLuid;
    D3dkmtHandle hAdapter;
};

struct D3dkmtCloseAdapter {
    D3dkmtHandle hAdapter;
};

struct D3dkmtAdapterInfo {
    D3dkmtHandle hAdapter;
    LUID AdapterLuid;
    ULONG NumOfSources;
    BOOL bPrecisePresentRegionsPreferred;
};

struct D3dkmtEnumAdapters2 {
    ULONG NumAdapters;
    D3dkmtAdapterInfo* pAdapters;
};

constexpr UINT32 kKmtQueryAdapterPerfdata = 62;

using D3dkmtEnumAdapters2Fn = LONG(WINAPI*)(D3dkmtEnumAdapters2*);
using D3dkmtOpenAdapterFromLuidFn = LONG(WINAPI*)(D3dkmtOpenAdapterFromLuid*);
using D3dkmtQueryAdapterInfoFn = LONG(WINAPI*)(const D3dkmtQueryAdapterInfo*);
using D3dkmtCloseAdapterFn = LONG(WINAPI*)(const D3dkmtCloseAdapter*);

constexpr wchar_t kGpuEngineCounter[] = L"\\GPU Engine(*)\\Utilization Percentage";
constexpr wchar_t kGpuMemoryCounter[] = L"\\GPU Adapter Memory(*)\\Dedicated Usage";

constexpr wchar_t kHwinfoMapNames[][32] = {
    L"Global\\HWiNFO_SENS_SM2",
    L"Local\\HWiNFO_SENS_SM2",
    L"HWiNFO_SENS_SM2",
};
constexpr wchar_t kHwinfoMutexName[] = L"Global\\HWiNFO_SM2_MUTEX";
constexpr std::uint32_t kHwinfoMagic = 0x53695748u; // bytes "HWiS" (FOURCC 'SiWH')
constexpr size_t kHwinfoMinHeader = 44;
constexpr size_t kHwinfoSensorMinSize = 264;
constexpr size_t kHwinfoReadingMinSize = 316;
constexpr size_t kHwinfoReadingValueOffset = 0x11C;
constexpr size_t kHwinfoReadingTypeTemp = 1;

const CLSID kWbemLocatorClsid = { 0x4590f811, 0x1d3a, 0x11d0,
                                  { 0x89, 0x1f, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24 } };
const IID kIwbemLocatorIid = { 0xdc12a687, 0x737f, 0x11cf,
                               { 0x88, 0x4d, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24 } };
const IID kIwbemServicesIid = { 0x9556dc99, 0x828c, 0x11cf,
                                { 0xa3, 0x7e, 0x00, 0xaa, 0x00, 0x32, 0x40, 0xc7 } };

struct HwinfoHeader {
    std::uint32_t version = 0;
    std::int64_t poll_time = 0;
    std::uint32_t sensor_offset = 0;
    std::uint32_t sensor_size = 0;
    std::uint32_t sensor_count = 0;
    std::uint32_t reading_offset = 0;
    std::uint32_t reading_size = 0;
    std::uint32_t reading_count = 0;
};

std::uint64_t filetime_to_u64(const FILETIME& value)
{
    return (static_cast<std::uint64_t>(value.dwHighDateTime) << 32) |
           static_cast<std::uint64_t>(value.dwLowDateTime);
}

std::uint64_t now_monotonic()
{
    const int64_t now = wall_now_ms();
    return now > 0 ? static_cast<std::uint64_t>(now) : 0;
}

std::string bounded_cstr(const std::uint8_t* base, size_t view_size, size_t offset,
                         size_t max_len)
{
    if (offset >= view_size)
        return std::string();
    const char* text = reinterpret_cast<const char*>(base + offset);
    const size_t available = std::min(max_len, view_size - offset);
    size_t length = 0;
    while (length < available && text[length] != '\0')
        ++length;
    return std::string(text, length);
}

bool variant_string(const VARIANT& value, std::string& out)
{
    if (value.vt == VT_BSTR && value.bstrVal) {
        const int length = WideCharToMultiByte(CP_UTF8, 0, value.bstrVal, -1, nullptr, 0,
                                               nullptr, nullptr);
        if (length > 1) {
            std::string text(static_cast<size_t>(length - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, value.bstrVal, -1, &text[0], length, nullptr,
                                nullptr);
            out = std::move(text);
            return true;
        }
        out.clear();
        return true;
    }
    return false;
}

bool variant_number(const VARIANT& value, double& out)
{
    switch (value.vt) {
    case VT_R4:
        out = static_cast<double>(value.fltVal);
        return true;
    case VT_R8:
        out = value.dblVal;
        return true;
    case VT_I4:
        out = static_cast<double>(value.lVal);
        return true;
    case VT_UI4:
        out = static_cast<double>(value.ulVal);
        return true;
    case VT_I2:
        out = static_cast<double>(value.iVal);
        return true;
    case VT_UI2:
        out = static_cast<double>(value.uiVal);
        return true;
    case VT_I1:
        out = static_cast<double>(value.cVal);
        return true;
    case VT_UI1:
        out = static_cast<double>(value.bVal);
        return true;
    case VT_BSTR:
        if (value.bstrVal) {
            wchar_t* end = nullptr;
            const double parsed = std::wcstod(value.bstrVal, &end);
            if (end != value.bstrVal) {
                out = parsed;
                return true;
            }
        }
        return false;
    default:
        return false;
    }
}

bool wmi_read_string(IWbemClassObject* object, const wchar_t* name, std::string& out)
{
    if (!object)
        return false;
    VARIANT value;
    VariantInit(&value);
    const bool ok = SUCCEEDED(object->Get(name, 0, &value, nullptr, nullptr)) &&
                    variant_string(value, out);
    VariantClear(&value);
    return ok;
}

bool wmi_read_number(IWbemClassObject* object, const wchar_t* name, double& out)
{
    if (!object)
        return false;
    VARIANT value;
    VariantInit(&value);
    const bool ok = SUCCEEDED(object->Get(name, 0, &value, nullptr, nullptr)) &&
                    variant_number(value, out);
    VariantClear(&value);
    return ok;
}

IWbemServices* wmi_connect_namespace(const wchar_t* name_space)
{
    IWbemLocator* locator = nullptr;
    HRESULT hr = CoCreateInstance(kWbemLocatorClsid, nullptr, CLSCTX_INPROC_SERVER,
                                  kIwbemLocatorIid,
                                  reinterpret_cast<void**>(&locator));
    if (FAILED(hr) || !locator)
        return nullptr;
    BSTR space = SysAllocString(name_space);
    IWbemServices* services = nullptr;
    hr = locator->ConnectServer(space, nullptr, nullptr, nullptr, 0, nullptr, nullptr,
                                &services);
    SysFreeString(space);
    locator->Release();
    if (FAILED(hr) || !services)
        return nullptr;
    CoSetProxyBlanket(services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                      RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    return services;
}

IEnumWbemClassObject* wmi_exec_query(IWbemServices* services, const wchar_t* query)
{
    if (!services)
        return nullptr;
    BSTR language = SysAllocString(L"WQL");
    BSTR text = SysAllocString(query);
    IEnumWbemClassObject* enumerator = nullptr;
    const HRESULT hr = services->ExecQuery(
        language, text, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
        &enumerator);
    SysFreeString(language);
    SysFreeString(text);
    if (FAILED(hr) || !enumerator) {
        if (enumerator)
            enumerator->Release();
        return nullptr;
    }
    return enumerator;
}

bool parse_hwinfo_header(const std::uint8_t* data, size_t size, HwinfoHeader& out)
{
    if (size < kHwinfoMinHeader)
        return false;
    auto u32 = [&](size_t offset) {
        std::uint32_t value = 0;
        std::memcpy(&value, data + offset, sizeof(value));
        return value;
    };
    auto i64 = [&](size_t offset) {
        std::int64_t value = 0;
        std::memcpy(&value, data + offset, sizeof(value));
        return value;
    };
    const std::uint32_t magic = u32(0);
    if (magic != kHwinfoMagic && magic != 0x48576953u)
        return false;

    const std::uint32_t version = u32(4);
    /* HWiNFO's published header is packed (poll_time at 12); some wrappers
       align the 64-bit timestamp at 16. Accept whichever yields sane bounds. */
    const size_t poll_offsets[] = { 12, 16 };
    for (size_t poll_offset : poll_offsets) {
        const size_t desc = poll_offset + 8;
        if (size < desc + 24)
            continue;
        HwinfoHeader header;
        header.version = version;
        header.poll_time = i64(poll_offset);
        header.sensor_offset = u32(desc);
        header.sensor_size = u32(desc + 4);
        header.sensor_count = u32(desc + 8);
        header.reading_offset = u32(desc + 12);
        header.reading_size = u32(desc + 16);
        header.reading_count = u32(desc + 20);
        if (header.sensor_size < kHwinfoSensorMinSize || header.sensor_size > 4096)
            continue;
        if (header.reading_size < kHwinfoReadingMinSize || header.reading_size > 8192)
            continue;
        if (header.sensor_count > 50000 || header.reading_count > 200000)
            continue;
        if (header.sensor_offset < 24 || header.reading_offset < 24)
            continue;
        const std::uint64_t sensor_bytes =
            static_cast<std::uint64_t>(header.sensor_offset) +
            static_cast<std::uint64_t>(header.sensor_count) * header.sensor_size;
        const std::uint64_t reading_bytes =
            static_cast<std::uint64_t>(header.reading_offset) +
            static_cast<std::uint64_t>(header.reading_count) * header.reading_size;
        if (sensor_bytes > size || reading_bytes > size)
            continue;
        out = header;
        return true;
    }
    return false;
}

class HardwareCollector {
public:
    HardwareCollector() = default;
    ~HardwareCollector() { cleanup(); }
    HardwareCollector(const HardwareCollector&) = delete;
    HardwareCollector& operator=(const HardwareCollector&) = delete;

    void start();
    void sample(HardwareReading& out);
    void reset_sample_baseline();
    void cleanup();

private:
    void close_pdh();
    void init_pdh();
    bool collect_gpu_counters(std::uint64_t now_ms);
    bool fetch_pdh_items(PDH_HCOUNTER counter, PDH_FMT_COUNTERVALUE_ITEM_W** items_out,
                         DWORD* item_count_out);
    bool read_gpu_usage(int& percent_out);
    bool init_vram_total(std::uint64_t now_ms);
    bool read_gpu_vram_usage(std::uint64_t now_ms, int& percent_out);

    bool load_d3dkmt();
    void close_gpu_adapters();
    bool init_gpu_adapters(std::uint64_t now_ms);
    bool sample_gpu_temp(std::uint64_t now_ms, int& deci_out);

    PawnIoCpu pawnio_;

    void close_hwinfo();
    bool open_hwinfo(std::uint64_t now_ms);
    bool sample_hwinfo_cpu_temp(std::uint64_t now_ms, int& deci_out);

    enum class WmiSourceKind { HardwareSensors, AcpiThermalZone, ThermalZoneInfo };
    struct WmiTempSource {
        WmiSourceKind kind = WmiSourceKind::AcpiThermalZone;
        const wchar_t* name_space = nullptr;
        IWbemServices* services = nullptr;
        std::uint64_t next_connect_ms = 0;
        std::uint64_t next_query_ms = 0;
        bool available = false;
        int deci = 0;
    };

    void close_wmi_sources();
    void sample_wmi_cpu_temp(std::uint64_t now_ms, int& deci_out, bool& available_out);

    // CPU usage.
    bool have_cpu_times_ = false;
    std::uint64_t prev_cpu_idle_ = 0;
    std::uint64_t prev_cpu_kernel_ = 0;
    std::uint64_t prev_cpu_user_ = 0;

    // GPU usage and dedicated VRAM (PDH GPU Engine / GPU Adapter Memory).
    PDH_HQUERY pdh_query_ = nullptr;
    PDH_HCOUNTER gpu_usage_counter_ = nullptr;
    PDH_HCOUNTER gpu_memory_counter_ = nullptr;
    bool pdh_has_sample_ = false;
    std::uint64_t next_pdh_retry_ms_ = 0;
    std::vector<std::uint64_t> pdh_buffer_;
    std::uint64_t vram_total_bytes_ = 0;
    std::wstring vram_luid_key_;
    std::uint64_t next_vram_init_ms_ = 0;

    // GPU temperature (D3DKMT adapter performance data).
    HMODULE gdi_module_ = nullptr;
    bool gdi_loaded_ = false;
    D3dkmtEnumAdapters2Fn enum_adapters2_ = nullptr;
    D3dkmtOpenAdapterFromLuidFn open_adapter_ = nullptr;
    D3dkmtQueryAdapterInfoFn query_adapter_info_ = nullptr;
    D3dkmtCloseAdapterFn close_adapter_ = nullptr;
    std::vector<D3dkmtHandle> gpu_adapters_;
    std::uint64_t next_gpu_retry_ms_ = 0;

    // CPU temperature (HWiNFO shared memory, then ACPI WMI thermal zone).
    void* hwinfo_view_ = nullptr;
    size_t hwinfo_view_size_ = 0;
    HANDLE hwinfo_mutex_ = nullptr;
    std::uint64_t next_hwinfo_open_ms_ = 0;

    bool com_initialized_ = false;
    WmiTempSource wmi_sources_[4] = {
        { WmiSourceKind::HardwareSensors, L"ROOT\\LibreHardwareMonitor" },
        { WmiSourceKind::HardwareSensors, L"ROOT\\OpenHardwareMonitor" },
        { WmiSourceKind::AcpiThermalZone, L"ROOT\\WMI" },
        { WmiSourceKind::ThermalZoneInfo, L"ROOT\\CIMV2" },
    };
};

void HardwareCollector::start()
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    com_initialized_ = SUCCEEDED(com);
    if (com_initialized_) {
        CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT,
                             RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE, nullptr);
    }

    FILETIME idle{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetSystemTimes(&idle, &kernel, &user)) {
        prev_cpu_idle_ = filetime_to_u64(idle);
        prev_cpu_kernel_ = filetime_to_u64(kernel);
        prev_cpu_user_ = filetime_to_u64(user);
        have_cpu_times_ = true;
    }

    init_pdh();
    if (!pdh_query_)
        next_pdh_retry_ms_ = now_monotonic() + kRetryPdhMs;
}

void HardwareCollector::reset_sample_baseline()
{
    have_cpu_times_ = false;
    pdh_has_sample_ = false;
}

void HardwareCollector::sample(HardwareReading& out)
{
    out = HardwareReading{};
    const std::uint64_t now = now_monotonic();

    FILETIME idle{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetSystemTimes(&idle, &kernel, &user)) {
        const std::uint64_t idle_now = filetime_to_u64(idle);
        const std::uint64_t kernel_now = filetime_to_u64(kernel);
        const std::uint64_t user_now = filetime_to_u64(user);
        if (have_cpu_times_) {
            const std::uint64_t idle_delta = idle_now >= prev_cpu_idle_ ? idle_now - prev_cpu_idle_ : 0;
            const std::uint64_t kernel_delta =
                kernel_now >= prev_cpu_kernel_ ? kernel_now - prev_cpu_kernel_ : 0;
            const std::uint64_t user_delta = user_now >= prev_cpu_user_ ? user_now - prev_cpu_user_ : 0;
            const int percent = cpu_usage_from_deltas(idle_delta, kernel_delta + user_delta);
            if (percent >= 0) {
                out.cpu_usage_available = true;
                out.cpu_usage_percent = percent;
            }
        }
        prev_cpu_idle_ = idle_now;
        prev_cpu_kernel_ = kernel_now;
        prev_cpu_user_ = user_now;
        have_cpu_times_ = true;
    }

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) {
        out.ram_usage_available = true;
        out.ram_usage_percent = std::clamp<int>(static_cast<int>(memory.dwMemoryLoad), 0, 100);
    }

    int value = 0;
    if (collect_gpu_counters(now)) {
        if (read_gpu_usage(value)) {
            out.gpu_usage_available = true;
            out.gpu_usage_percent = value;
        }
        if (read_gpu_vram_usage(now, value)) {
            out.vram_usage_available = true;
            out.vram_usage_percent = value;
        }
    }
    if (sample_gpu_temp(now, value)) {
        out.gpu_temp_available = true;
        out.gpu_temp_deci_c = value;
    }

    value = 0;
    if (pawnio_.read_temperature(now, value)) {
        out.cpu_temp_available = true;
        out.cpu_temp_deci_c = value;
    } else if (sample_hwinfo_cpu_temp(now, value)) {
        out.cpu_temp_available = true;
        out.cpu_temp_deci_c = value;
    } else {
        bool available = false;
        sample_wmi_cpu_temp(now, value, available);
        if (available) {
            out.cpu_temp_available = true;
            out.cpu_temp_deci_c = value;
        }
    }
}

void HardwareCollector::close_wmi_sources()
{
    for (WmiTempSource& source : wmi_sources_) {
        if (source.services) {
            source.services->Release();
            source.services = nullptr;
        }
        source.next_connect_ms = 0;
        source.next_query_ms = 0;
        source.available = false;
    }
}

void HardwareCollector::cleanup()
{
    close_pdh();
    close_gpu_adapters();
    if (gdi_loaded_ && gdi_module_)
        FreeLibrary(gdi_module_);
    gdi_module_ = nullptr;
    gdi_loaded_ = false;
    enum_adapters2_ = nullptr;
    open_adapter_ = nullptr;
    query_adapter_info_ = nullptr;
    close_adapter_ = nullptr;
    close_hwinfo();
    close_wmi_sources();
    if (com_initialized_) {
        CoUninitialize();
        com_initialized_ = false;
    }
}

void HardwareCollector::close_pdh()
{
    if (pdh_query_) {
        PdhCloseQuery(pdh_query_);
        pdh_query_ = nullptr;
        gpu_usage_counter_ = nullptr;
        gpu_memory_counter_ = nullptr;
        pdh_has_sample_ = false;
    }
}

void HardwareCollector::init_pdh()
{
    close_pdh();
    if (PdhOpenQueryW(nullptr, 0, &pdh_query_) != ERROR_SUCCESS) {
        pdh_query_ = nullptr;
        return;
    }
    if (PdhAddEnglishCounterW(pdh_query_, kGpuEngineCounter, 0, &gpu_usage_counter_) !=
        ERROR_SUCCESS)
        gpu_usage_counter_ = nullptr;
    if (PdhAddEnglishCounterW(pdh_query_, kGpuMemoryCounter, 0, &gpu_memory_counter_) !=
        ERROR_SUCCESS)
        gpu_memory_counter_ = nullptr;
    if (!gpu_usage_counter_ && !gpu_memory_counter_)
        close_pdh();
}

bool HardwareCollector::collect_gpu_counters(std::uint64_t now_ms)
{
    if (!pdh_query_) {
        if (now_ms < next_pdh_retry_ms_)
            return false;
        init_pdh();
        next_pdh_retry_ms_ = now_ms + kRetryPdhMs;
        if (!pdh_query_)
            return false;
    }
    if (PdhCollectQueryData(pdh_query_) != ERROR_SUCCESS) {
        close_pdh();
        next_pdh_retry_ms_ = now_ms + kRetryPdhMs;
        return false;
    }
    if (!pdh_has_sample_) {
        pdh_has_sample_ = true;
        return false;
    }
    return true;
}

bool HardwareCollector::fetch_pdh_items(PDH_HCOUNTER counter,
                                        PDH_FMT_COUNTERVALUE_ITEM_W** items_out,
                                        DWORD* item_count_out)
{
    if (!counter)
        return false;
    const DWORD format = PDH_FMT_DOUBLE | PDH_FMT_NOCAP100;
    /* Reuse pdh_buffer_ across samples: only the sizing call on the first
       use (or a PDH_MORE_DATA growth) touches the allocation, and resize()
       value-initializes just the new words instead of zero-filling the
       whole buffer on every sample. Callers must finish with the returned
       items before the next fetch (entries are views into this buffer). */
    for (int attempt = 0; attempt < 3; ++attempt) {
        DWORD buffer_size = static_cast<DWORD>(pdh_buffer_.size() * sizeof(std::uint64_t));
        DWORD item_count = 0;
        PDH_STATUS status = ERROR_SUCCESS;
        if (buffer_size == 0) {
            status = PdhGetFormattedCounterArrayW(counter, format, &buffer_size, &item_count,
                                                   nullptr);
            if (status != static_cast<PDH_STATUS>(PDH_MORE_DATA) || buffer_size == 0)
                return false;
        } else {
            auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(pdh_buffer_.data());
            status = PdhGetFormattedCounterArrayW(counter, format, &buffer_size, &item_count,
                                                   items);
            if (status == ERROR_SUCCESS && item_count > 0) {
                *items_out = items;
                *item_count_out = item_count;
                return true;
            }
            if (status != static_cast<PDH_STATUS>(PDH_MORE_DATA) || buffer_size == 0)
                return false;
        }
        const size_t words = (static_cast<size_t>(buffer_size) + sizeof(std::uint64_t) - 1) /
                             sizeof(std::uint64_t);
        if (words <= pdh_buffer_.size())
            return false;
        pdh_buffer_.resize(words);
    }
    return false;
}

bool HardwareCollector::read_gpu_usage(int& percent_out)
{
    if (!gpu_usage_counter_)
        return false;
    PDH_FMT_COUNTERVALUE_ITEM_W* items = nullptr;
    DWORD item_count = 0;
    if (!fetch_pdh_items(gpu_usage_counter_, &items, &item_count))
        return false;

    /* Distinct engine types are few (3D, Copy, VideoDecode, ...): sum them
       in a small stack array keyed by views into pdh_buffer_ instead of
       allocating a std::map node + string key per instance per sample. */
    struct EngineSum {
        std::wstring_view key;
        double total = 0.0;
    };
    EngineSum engines[64];
    size_t engine_count = 0;
    std::map<std::wstring, double> overflow; // only past 64 distinct engines
    for (DWORD i = 0; i < item_count; ++i) {
        const PDH_FMT_COUNTERVALUE_ITEM_W& item = items[i];
        if (!item.szName)
            continue;
        const DWORD cstatus = item.FmtValue.CStatus;
        if (cstatus != static_cast<DWORD>(PDH_CSTATUS_VALID_DATA) &&
            cstatus != static_cast<DWORD>(PDH_CSTATUS_NEW_DATA))
            continue;
        const double value = item.FmtValue.doubleValue;
        if (!std::isfinite(value) || value < 0.0)
            continue;
        /* Instances are pid_<pid>_luid_<hi>_<lo>_phys_<n>_eng_<n>_engtype_<name>.
           Sum each engine across processes, then report the busiest engine. */
        const wchar_t* raw = item.szName;
        const size_t length = wcslen(raw);
        const std::wstring_view name(raw, length);
        std::wstring_view key = name;
        if (name.substr(0, 4) == L"pid_") {
            const size_t after_pid = name.find(L'_', 4);
            if (after_pid != std::wstring_view::npos) {
                const size_t engtype = name.find(L"_engtype_", after_pid + 1);
                const size_t key_start = after_pid + 1;
                const size_t key_length =
                    engtype == std::wstring_view::npos ? length - key_start
                                                       : engtype - key_start;
                key = name.substr(key_start, key_length);
            }
        }
        bool merged = false;
        for (size_t j = 0; j < engine_count; ++j) {
            if (engines[j].key == key) {
                engines[j].total += value;
                merged = true;
                break;
            }
        }
        if (merged)
            continue;
        if (engine_count < sizeof(engines) / sizeof(engines[0])) {
            engines[engine_count].key = key;
            engines[engine_count].total = value;
            ++engine_count;
        } else {
            overflow[std::wstring(key)] += value;
        }
    }
    if (engine_count == 0 && overflow.empty())
        return false;
    double busiest = 0.0;
    for (size_t j = 0; j < engine_count; ++j)
        busiest = std::max(busiest, engines[j].total);
    for (const auto& entry : overflow)
        busiest = std::max(busiest, entry.second);
    if (!std::isfinite(busiest))
        return false;
    percent_out = static_cast<int>(std::clamp<long>(std::lround(busiest), 0L, 100L));
    return true;
}

bool HardwareCollector::init_vram_total(std::uint64_t now_ms)
{
    if (vram_total_bytes_ > 0 && !vram_luid_key_.empty())
        return true;
    if (now_ms < next_vram_init_ms_)
        return false;
    next_vram_init_ms_ = now_ms + 10000;

    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_IDXGIFactory1,
                                  reinterpret_cast<void**>(&factory))) ||
        !factory)
        return false;

    bool found = false;
    DXGI_ADAPTER_DESC1 best{};
    for (UINT index = 0;; ++index) {
        IDXGIAdapter1* adapter = nullptr;
        const HRESULT hr = factory->EnumAdapters1(index, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND || !adapter)
            break;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) &&
            !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && desc.VendorId != 0x1414 &&
            desc.DedicatedVideoMemory > 0 &&
            (!found || desc.DedicatedVideoMemory > best.DedicatedVideoMemory)) {
            best = desc;
            found = true;
        }
        adapter->Release();
    }
    factory->Release();
    if (!found)
        return false;

    wchar_t key[64] = {};
    if (std::swprintf(key, 64, L"luid_0x%08X_0x%08X",
                      static_cast<unsigned>(best.AdapterLuid.HighPart),
                      static_cast<unsigned>(best.AdapterLuid.LowPart)) <= 0)
        return false;
    vram_luid_key_ = key;
    vram_total_bytes_ = static_cast<std::uint64_t>(best.DedicatedVideoMemory);
    return true;
}

bool HardwareCollector::read_gpu_vram_usage(std::uint64_t now_ms, int& percent_out)
{
    if (!gpu_memory_counter_ || !init_vram_total(now_ms))
        return false;
    PDH_FMT_COUNTERVALUE_ITEM_W* items = nullptr;
    DWORD item_count = 0;
    if (!fetch_pdh_items(gpu_memory_counter_, &items, &item_count))
        return false;

    double used_bytes = 0.0;
    bool matched = false;
    const size_t key_length = vram_luid_key_.size();
    for (DWORD i = 0; i < item_count; ++i) {
        const PDH_FMT_COUNTERVALUE_ITEM_W& item = items[i];
        if (!item.szName)
            continue;
        const DWORD cstatus = item.FmtValue.CStatus;
        if (cstatus != static_cast<DWORD>(PDH_CSTATUS_VALID_DATA) &&
            cstatus != static_cast<DWORD>(PDH_CSTATUS_NEW_DATA))
            continue;
        if (_wcsnicmp(item.szName, vram_luid_key_.c_str(), key_length) != 0)
            continue;
        const double value = item.FmtValue.doubleValue;
        if (!std::isfinite(value) || value < 0.0)
            continue;
        used_bytes += value;
        matched = true;
    }
    if (!matched || vram_total_bytes_ == 0)
        return false;
    const double percent = used_bytes * 100.0 / static_cast<double>(vram_total_bytes_);
    percent_out = static_cast<int>(std::clamp<long>(std::lround(percent), 0L, 100L));
    return true;
}

bool HardwareCollector::load_d3dkmt()
{
    if (enum_adapters2_ && open_adapter_ && query_adapter_info_ && close_adapter_)
        return true;
    if (!gdi_module_) {
        gdi_module_ = GetModuleHandleW(L"gdi32.dll");
        if (!gdi_module_) {
            gdi_module_ = LoadLibraryW(L"gdi32.dll");
            gdi_loaded_ = gdi_module_ != nullptr;
        }
    }
    if (!gdi_module_)
        return false;
    enum_adapters2_ = reinterpret_cast<D3dkmtEnumAdapters2Fn>(
        reinterpret_cast<void*>(GetProcAddress(gdi_module_, "D3DKMTEnumAdapters2")));
    open_adapter_ = reinterpret_cast<D3dkmtOpenAdapterFromLuidFn>(
        reinterpret_cast<void*>(GetProcAddress(gdi_module_, "D3DKMTOpenAdapterFromLuid")));
    query_adapter_info_ = reinterpret_cast<D3dkmtQueryAdapterInfoFn>(
        reinterpret_cast<void*>(GetProcAddress(gdi_module_, "D3DKMTQueryAdapterInfo")));
    close_adapter_ = reinterpret_cast<D3dkmtCloseAdapterFn>(
        reinterpret_cast<void*>(GetProcAddress(gdi_module_, "D3DKMTCloseAdapter")));
    return enum_adapters2_ && open_adapter_ && query_adapter_info_ && close_adapter_;
}

void HardwareCollector::close_gpu_adapters()
{
    if (close_adapter_) {
        for (D3dkmtHandle handle : gpu_adapters_) {
            D3dkmtCloseAdapter close{ handle };
            close_adapter_(&close);
        }
    }
    gpu_adapters_.clear();
}

bool HardwareCollector::init_gpu_adapters(std::uint64_t now_ms)
{
    close_gpu_adapters();
    next_gpu_retry_ms_ = now_ms + kRetryGpuMs;
    if (!load_d3dkmt())
        return false;
    D3dkmtAdapterInfo infos[16]{};
    D3dkmtEnumAdapters2 args{};
    args.NumAdapters = 16;
    args.pAdapters = infos;
    if (enum_adapters2_(&args) != 0)
        return false;
    const ULONG count = std::min<ULONG>(args.NumAdapters, 16);
    for (ULONG i = 0; i < count; ++i) {
        D3dkmtOpenAdapterFromLuid open{};
        open.AdapterLuid = infos[i].AdapterLuid;
        if (open_adapter_(&open) == 0 && open.hAdapter != 0)
            gpu_adapters_.push_back(open.hAdapter);
    }
    return !gpu_adapters_.empty();
}

bool HardwareCollector::sample_gpu_temp(std::uint64_t now_ms, int& deci_out)
{
    if (gpu_adapters_.empty()) {
        if (now_ms < next_gpu_retry_ms_)
            return false;
        if (!init_gpu_adapters(now_ms))
            return false;
    }
    bool found = false;
    int best = 0;
    for (size_t i = 0; i < gpu_adapters_.size();) {
        D3dkmtAdapterPerfdata perf{};
        D3dkmtQueryAdapterInfo query{};
        query.hAdapter = gpu_adapters_[i];
        query.Type = kKmtQueryAdapterPerfdata;
        query.pPrivateDriverData = &perf;
        query.PrivateDriverDataSize = sizeof(perf);
        if (query_adapter_info_(&query) == 0) {
            const int deci = static_cast<int>(perf.Temperature);
            if (temperature_plausible(deci)) {
                if (!found || deci > best)
                    best = deci;
                found = true;
            }
            ++i;
        } else {
            if (close_adapter_) {
                D3dkmtCloseAdapter close{ gpu_adapters_[i] };
                close_adapter_(&close);
            }
            gpu_adapters_.erase(gpu_adapters_.begin() + static_cast<ptrdiff_t>(i));
        }
    }
    if (found) {
        deci_out = best;
        return true;
    }
    if (gpu_adapters_.empty())
        next_gpu_retry_ms_ = now_ms + kRetryGpuMs;
    return false;
}

void HardwareCollector::close_hwinfo()
{
    if (hwinfo_view_) {
        UnmapViewOfFile(hwinfo_view_);
        hwinfo_view_ = nullptr;
    }
    hwinfo_view_size_ = 0;
    if (hwinfo_mutex_) {
        CloseHandle(hwinfo_mutex_);
        hwinfo_mutex_ = nullptr;
    }
}

bool HardwareCollector::open_hwinfo(std::uint64_t now_ms)
{
    close_hwinfo();
    next_hwinfo_open_ms_ = now_ms + kRetryHwinfoMs;
    for (const wchar_t* name : kHwinfoMapNames) {
        HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
        if (!mapping)
            continue;
        void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        if (!view) {
            CloseHandle(mapping);
            continue;
        }
        MEMORY_BASIC_INFORMATION info{};
        SIZE_T region = 0;
        if (VirtualQuery(view, &info, sizeof(info)) == sizeof(info))
            region = info.RegionSize;
        if (region < kHwinfoMinHeader) {
            UnmapViewOfFile(view);
            CloseHandle(mapping);
            continue;
        }
        hwinfo_view_ = view;
        hwinfo_view_size_ = static_cast<size_t>(region);
        hwinfo_mutex_ = OpenMutexW(SYNCHRONIZE, FALSE, kHwinfoMutexName);
        CloseHandle(mapping);
        HwinfoHeader header;
        if (parse_hwinfo_header(static_cast<const std::uint8_t*>(view), hwinfo_view_size_,
                                header))
            return true;
        close_hwinfo();
    }
    return false;
}

bool HardwareCollector::sample_hwinfo_cpu_temp(std::uint64_t now_ms, int& deci_out)
{
    if (!hwinfo_view_) {
        if (now_ms < next_hwinfo_open_ms_)
            return false;
        if (!open_hwinfo(now_ms))
            return false;
    }

    bool locked = false;
    if (!hwinfo_mutex_)
        hwinfo_mutex_ = OpenMutexW(SYNCHRONIZE, FALSE, kHwinfoMutexName);
    if (hwinfo_mutex_) {
        const DWORD wait = WaitForSingleObject(hwinfo_mutex_, 20);
        if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) {
            locked = true;
        } else if (wait == WAIT_TIMEOUT) {
            return false;
        }
    }

    const std::uint8_t* data = static_cast<const std::uint8_t*>(hwinfo_view_);
    const size_t view_size = hwinfo_view_size_;
    HwinfoHeader header;
    bool valid = parse_hwinfo_header(data, view_size, header);
    if (valid) {
        const std::int64_t now_unix = static_cast<std::int64_t>(std::time(nullptr));
        const std::int64_t age = now_unix - header.poll_time;
        if (header.poll_time > 0 && (age < -5 || age > 15))
            valid = false;
    }
    if (!valid) {
        if (locked)
            ReleaseMutex(hwinfo_mutex_);
        close_hwinfo();
        next_hwinfo_open_ms_ = now_ms + kRetryHwinfoMs;
        return false;
    }

    bool found = false;
    int best_score = 0;
    int best_deci = 0;
    for (std::uint32_t i = 0; i < header.reading_count; ++i) {
        const size_t base = static_cast<size_t>(header.reading_offset) +
                            static_cast<size_t>(i) * header.reading_size;
        std::uint32_t type = 0;
        std::uint32_t sensor_index = 0;
        std::memcpy(&type, data + base, sizeof(type));
        if (type != kHwinfoReadingTypeTemp)
            continue;
        std::memcpy(&sensor_index, data + base + 4, sizeof(sensor_index));
        if (sensor_index >= header.sensor_count)
            continue;
        double value = 0.0;
        std::memcpy(&value, data + base + kHwinfoReadingValueOffset, sizeof(value));
        if (!std::isfinite(value) || value <= 0.0 || value >= 150.0)
            continue;
        const size_t sensor_base = static_cast<size_t>(header.sensor_offset) +
                                   static_cast<size_t>(sensor_index) * header.sensor_size;
        std::string label = bounded_cstr(data, view_size, base + 12, 128);
        if (label.empty())
            label = bounded_cstr(data, view_size, base + 140, 128);
        std::string sensor = bounded_cstr(data, view_size, sensor_base + 8, 128);
        if (sensor.empty())
            sensor = bounded_cstr(data, view_size, sensor_base + 136, 128);
        const int score = cpu_temp_sensor_score(label, sensor);
        if (score <= best_score)
            continue;
        const int deci = static_cast<int>(std::lround(value * 10.0));
        if (!temperature_plausible(deci))
            continue;
        best_score = score;
        best_deci = deci;
        found = true;
    }
    if (locked)
        ReleaseMutex(hwinfo_mutex_);
    if (found)
        deci_out = best_deci;
    return found;
}

void HardwareCollector::sample_wmi_cpu_temp(std::uint64_t now_ms, int& deci_out,
                                             bool& available_out)
{
    available_out = false;
    if (!com_initialized_)
        return;

    /* Generic fallback chain, independent of any specific vendor or machine:
       1. LibreHardwareMonitor / OpenHardwareMonitor WMI sensor namespaces
          (when the user runs one of those tools; die sensors via their driver).
       2. ACPI thermal zones via ROOT\WMI MSAcpi_ThermalZoneTemperature.
       3. ACPI thermal zones via ROOT\CIMV2 ThermalZoneInformation counters
          (HighPrecisionTemperature / Temperature).
       HWiNFO shared memory is tried before this chain. Missing sources are
       retried periodically so starting a sensor tool is picked up live. */
    for (WmiTempSource& source : wmi_sources_) {
        if (!source.services) {
            if (now_ms < source.next_connect_ms)
                continue;
            source.services = wmi_connect_namespace(source.name_space);
            source.next_connect_ms = now_ms + kRetryWmiConnectMs;
            if (!source.services) {
                source.available = false;
                continue;
            }
            source.next_query_ms = 0;
        }
        if (now_ms >= source.next_query_ms) {
            source.next_query_ms = now_ms + kRetryWmiQueryMs;
            const wchar_t* query = nullptr;
            if (source.kind == WmiSourceKind::HardwareSensors) {
                query = L"SELECT * FROM Sensor WHERE SensorType='Temperature'";
            } else if (source.kind == WmiSourceKind::AcpiThermalZone) {
                query = L"SELECT CurrentTemperature FROM MSAcpi_ThermalZoneTemperature";
            } else {
                query = L"SELECT HighPrecisionTemperature, Temperature FROM "
                        L"Win32_PerfFormattedData_Counters_ThermalZoneInformation";
            }
            IEnumWbemClassObject* enumerator = wmi_exec_query(source.services, query);
            if (!enumerator) {
                source.services->Release();
                source.services = nullptr;
                source.next_connect_ms = now_ms + kRetryWmiConnectMs;
                source.available = false;
                continue;
            }

            bool found = false;
            int best = 0;
            int best_score = 0;
            for (;;) {
                IWbemClassObject* object = nullptr;
                ULONG returned = 0;
                const HRESULT hr = enumerator->Next(1500, 1, &object, &returned);
                if (FAILED(hr) || returned == 0 || !object)
                    break;

                if (source.kind == WmiSourceKind::HardwareSensors) {
                    std::string label;
                    double value = 0.0;
                    if (wmi_read_string(object, L"Name", label) &&
                        wmi_read_number(object, L"Value", value) &&
                        std::isfinite(value) && value > 0.0 && value < 150.0) {
                        std::string context;
                        std::string part;
                        if (wmi_read_string(object, L"Parent", part))
                            context += part;
                        if (wmi_read_string(object, L"Identifier", part)) {
                            context += ' ';
                            context += part;
                        }
                        if (wmi_read_string(object, L"Hardware", part)) {
                            context += ' ';
                            context += part;
                        }
                        if (wmi_read_string(object, L"HardwareId", part)) {
                            context += ' ';
                            context += part;
                        }
                        const int score = cpu_temp_sensor_score(label, context);
                        const int deci =
                            static_cast<int>(std::lround(value * 10.0));
                        if (score > best_score && temperature_plausible(deci) &&
                            deci <= 1200) {
                            best_score = score;
                            best = deci;
                            found = true;
                        }
                    }
                } else if (source.kind == WmiSourceKind::AcpiThermalZone) {
                    double raw = 0.0;
                    if (wmi_read_number(object, L"CurrentTemperature", raw)) {
                        /* ACPI reports tenths of Kelvin. */
                        const int deci = static_cast<int>(
                            std::lround(raw - 2731.5));
                        if (temperature_plausible(deci) && deci <= 1200 &&
                            (!found || deci > best)) {
                            best = deci;
                            found = true;
                        }
                    }
                } else {
                    double high = 0.0;
                    double plain = 0.0;
                    double raw = 0.0;
                    bool have = false;
                    if (wmi_read_number(object, L"HighPrecisionTemperature", high) &&
                        high > 0.0) {
                        raw = high; // tenths of Kelvin
                        have = true;
                    } else if (wmi_read_number(object, L"Temperature", plain) &&
                               plain > 0.0) {
                        raw = plain;
                        have = true;
                    }
                    if (have) {
                        /* Temperature may be whole Kelvin or tenths of Kelvin. */
                        const double kelvin_deci = raw > 500.0 ? raw : raw * 10.0;
                        const int deci = static_cast<int>(
                            std::lround(kelvin_deci - 2731.5));
                        if (temperature_plausible(deci) && deci <= 1200 &&
                            (!found || deci > best)) {
                            best = deci;
                            found = true;
                        }
                    }
                }
                object->Release();
            }
            enumerator->Release();
            source.available = found;
            if (found)
                source.deci = best;
        }
        if (source.available) {
            deci_out = source.deci;
            available_out = true;
            return;
        }
    }
}

std::mutex g_snapshot_mutex;
HardwareReading g_snapshot;
HANDLE g_thread = nullptr;
HANDLE g_stop_event = nullptr;
std::atomic<bool> g_running{ false };
std::atomic<bool> g_active{ true };

DWORD WINAPI monitor_worker(LPVOID)
{
    HardwareCollector collector;
    collector.start();
    bool was_active = true;
    for (;;) {
        if (g_active.load(std::memory_order_relaxed)) {
            if (!was_active) {
                collector.reset_sample_baseline();
                was_active = true;
            }
            HardwareReading reading;
            collector.sample(reading);
            reading.sampled_tick_ms = GetTickCount64();
            {
                std::lock_guard<std::mutex> lock(g_snapshot_mutex);
                g_snapshot = reading;
            }
        } else {
            was_active = false;
        }
        if (WaitForSingleObject(g_stop_event, kHardwarePollMs) == WAIT_OBJECT_0)
            break;
    }
    collector.cleanup();
    return 0;
}

} // namespace

bool hardware_monitor_start()
{
    if (g_thread)
        return true;
    {
        std::lock_guard<std::mutex> lock(g_snapshot_mutex);
        g_snapshot = HardwareReading{};
    }
    g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stop_event)
        return false;
    g_thread = CreateThread(nullptr, 0, monitor_worker, nullptr, 0, nullptr);
    if (!g_thread) {
        CloseHandle(g_stop_event);
        g_stop_event = nullptr;
        return false;
    }
    g_running.store(true);
    return true;
}

void hardware_monitor_stop()
{
    if (!g_thread)
        return;
    SetEvent(g_stop_event);
    WaitForSingleObject(g_thread, INFINITE);
    CloseHandle(g_thread);
    g_thread = nullptr;
    CloseHandle(g_stop_event);
    g_stop_event = nullptr;
    g_running.store(false);
}

bool hardware_monitor_active()
{
    return g_running.load();
}

void hardware_monitor_set_active(bool active)
{
    g_active.store(active, std::memory_order_relaxed);
}

HardwareReading hardware_monitor_read()
{
    std::lock_guard<std::mutex> lock(g_snapshot_mutex);
    return g_snapshot;
}
