#include "pawnio_sensor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <cpuid.h>

#include "sensors.h"

namespace {

constexpr wchar_t kPawnioDevicePath[] = L"\\\\?\\GLOBALROOT\\Device\\PawnIO";
constexpr DWORD kPawnioDeviceType = 41394u << 16;
constexpr DWORD kIoctlLoadBinary = kPawnioDeviceType | (0x821u << 2);
constexpr DWORD kIoctlExecute = kPawnioDeviceType | (0x841u << 2);
constexpr size_t kFunctionNameLength = 32;

constexpr int kResourcePawnIoSetup = 201;
constexpr int kResourceAmdFamily17 = 202;
constexpr int kResourceIntelMsr = 203;

constexpr wchar_t kPawnioUninstallKey[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PawnIO";

// AMD Zen (family 17h-1Ah): SMN thermal control register (Tctl/Tdie).
constexpr std::uint32_t kAmdSmnCurTemp = 0x00059800u;
constexpr std::uint32_t kAmdTempOffsetFlag = 0x00080000u;

// Intel digital thermal sensors.
constexpr std::uint32_t kIntelMsrTemperatureTarget = 0x1A2u;
constexpr std::uint32_t kIntelMsrThermStatus = 0x19Cu;
constexpr std::uint32_t kIntelMsrPackageThermStatus = 0x1B1u;

std::string cpu_vendor()
{
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(0, &eax, &ebx, &ecx, &edx))
        return std::string();
    char vendor[13] = {};
    std::memcpy(vendor + 0, &ebx, 4);
    std::memcpy(vendor + 4, &edx, 4);
    std::memcpy(vendor + 8, &ecx, 4);
    return std::string(vendor);
}

std::string cpu_brand()
{
    unsigned int max_extended = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(0x80000000u, &max_extended, &ebx, &ecx, &edx) ||
        max_extended < 0x80000004u)
        return std::string();
    char brand[49] = {};
    for (unsigned int i = 0; i < 3; ++i) {
        unsigned int eax = 0, b = 0, c = 0, d = 0;
        if (!__get_cpuid(0x80000002u + i, &eax, &b, &c, &d))
            return std::string();
        std::memcpy(brand + i * 16 + 0, &eax, 4);
        std::memcpy(brand + i * 16 + 4, &b, 4);
        std::memcpy(brand + i * 16 + 8, &c, 4);
        std::memcpy(brand + i * 16 + 12, &d, 4);
    }
    std::string text(brand);
    size_t begin = 0;
    while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t'))
        ++begin;
    size_t end = text.size();
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t'))
        --end;
    return text.substr(begin, end - begin);
}

bool cpu_is_amd_zen()
{
    if (cpu_vendor() != "AuthenticAMD")
        return false;
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx))
        return false;
    const unsigned int base_family = (eax >> 8) & 0xFu;
    const unsigned int family =
        base_family == 0xFu ? base_family + ((eax >> 20) & 0xFFu) : base_family;
    return family >= 0x17u && family <= 0x1Au;
}

bool cpu_is_intel()
{
    return cpu_vendor() == "GenuineIntel";
}

bool intel_has_package_thermal()
{
    unsigned int max_leaf = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(0, &max_leaf, &ebx, &ecx, &edx) || max_leaf < 6)
        return false;
    unsigned int eax = 0, b = 0, c = 0, d = 0;
    if (!__get_cpuid(6, &eax, &b, &c, &d))
        return false;
    return (eax & 0x40u) != 0; // CPUID.06H:EAX[6] package thermal status MSR
}

float tdie_offset_for_brand(const std::string& brand)
{
    auto has = [&](const char* text) { return brand.find(text) != std::string::npos; };
    if (has("1600X") || has("1700X") || has("1800X"))
        return -20.0f;
    if (has("2700X"))
        return -10.0f;
    if (has("Threadripper 19") || has("Threadripper 29"))
        return -27.0f;
    return 0.0f;
}

bool load_resource(int id, const void*& data, DWORD& size)
{
    data = nullptr;
    size = 0;
    HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!resource)
        return false;
    HGLOBAL loaded = LoadResource(nullptr, resource);
    if (!loaded)
        return false;
    data = LockResource(loaded);
    size = SizeofResource(nullptr, resource);
    return data && size > 0;
}

bool process_is_elevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const bool elevated =
        GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) &&
        elevation.TokenIsElevated != 0;
    CloseHandle(token);
    return elevated;
}

int registry_pawnio_major()
{
    const DWORD views[] = { KEY_READ | KEY_WOW64_64KEY, KEY_READ };
    for (DWORD view : views) {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kPawnioUninstallKey, 0, view, &key) !=
            ERROR_SUCCESS)
            continue;
        wchar_t value[64] = {};
        DWORD size = sizeof(value);
        DWORD type = 0;
        const LSTATUS status = RegQueryValueExW(key, L"DisplayVersion", nullptr, &type,
                                                reinterpret_cast<BYTE*>(value), &size);
        RegCloseKey(key);
        if (status == ERROR_SUCCESS && type == REG_SZ && value[0] != L'\0')
            return static_cast<int>(wcstoul(value, nullptr, 10));
    }
    return 0;
}

bool device_can_open()
{
    HANDLE device = CreateFileW(kPawnioDevicePath, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (device == INVALID_HANDLE_VALUE)
        return false;
    CloseHandle(device);
    return true;
}

bool driver_ready_uncached()
{
    const int major = registry_pawnio_major();
    if (major > 0)
        return major >= 2;
    return device_can_open();
}

/* pawnio_driver_ready() is polled at UI refresh and on the LightLink path
   (4 Hz); the registry/device probe behind it is cached for 30 s. A
   successful install refreshes the cache explicitly below. */
constexpr ULONGLONG kDriverReadyCacheMs = 30000;
bool g_driver_ready_cache = false;
bool g_driver_ready_cache_valid = false;
ULONGLONG g_driver_ready_cache_tick_ms = 0;

bool driver_ready_refresh()
{
    g_driver_ready_cache = driver_ready_uncached();
    g_driver_ready_cache_tick_ms = GetTickCount64();
    g_driver_ready_cache_valid = true;
    return g_driver_ready_cache;
}

bool write_resource_to_file(int id, const std::wstring& path)
{
    const void* data = nullptr;
    DWORD size = 0;
    if (!load_resource(id, data, size))
        return false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(file, data, size, &written, nullptr);
    CloseHandle(file);
    if (!ok || written != size) {
        DeleteFileW(path.c_str());
        return false;
    }
    return true;
}

bool file_matches_resource(int id, const std::wstring& path)
{
    const void* data = nullptr;
    DWORD size = 0;
    if (!load_resource(id, data, size))
        return false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER file_size{};
    bool ok = GetFileSizeEx(file, &file_size) &&
              file_size.QuadPart == static_cast<LONGLONG>(size);
    std::vector<unsigned char> buffer;
    if (ok) {
        buffer.resize(size);
        DWORD read = 0;
        ok = ReadFile(file, buffer.data(), size, &read, nullptr) && read == size &&
             std::memcmp(buffer.data(), data, size) == 0;
    }
    CloseHandle(file);
    return ok;
}

bool run_installer(const std::wstring& path, bool elevate, std::wstring* error)
{
    DWORD exit_code = 1;
    bool waited = false;
    if (elevate) {
        SHELLEXECUTEINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        info.lpVerb = L"runas";
        info.lpFile = path.c_str();
        info.lpParameters = L"-install -silent";
        info.nShow = SW_HIDE;
        if (!ShellExecuteExW(&info) || !info.hProcess) {
            const DWORD err = GetLastError();
            if (error) {
                *error = err == ERROR_CANCELLED
                             ? L"PawnIO installation was cancelled."
                             : L"Could not start the PawnIO installer.";
            }
            return false;
        }
        if (WaitForSingleObject(info.hProcess, 180000) == WAIT_OBJECT_0) {
            GetExitCodeProcess(info.hProcess, &exit_code);
            waited = true;
        }
        CloseHandle(info.hProcess);
    } else {
        std::wstring command = L"\"" + path + L"\" -install -silent";
        std::vector<wchar_t> mutable_command(command.begin(), command.end());
        mutable_command.push_back(L'\0');
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(path.c_str(), mutable_command.data(), nullptr, nullptr, FALSE,
                            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
            if (error)
                *error = L"Could not start the PawnIO installer.";
            return false;
        }
        if (WaitForSingleObject(process.hProcess, 180000) == WAIT_OBJECT_0) {
            GetExitCodeProcess(process.hProcess, &exit_code);
            waited = true;
        }
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
    }
    const bool ok = waited && (exit_code == 0 || exit_code == 3010);
    if (!ok) {
        if (error) {
            *error = waited ? L"The PawnIO installer failed (code " +
                                  std::to_wstring(exit_code) + L")."
                            : L"The PawnIO installer did not finish.";
        }
    }
    return ok;
}

bool install_driver_impl(bool allow_elevate, std::wstring* error)
{
    if (pawnio_driver_ready())
        return true;
    if (!pawnio_cpu_supported()) {
        if (error)
            *error = L"This processor does not expose a supported PawnIO CPU temperature sensor.";
        return false;
    }
    if (!process_is_elevated() && !allow_elevate) {
        if (error)
            *error = L"Administrator rights are required to install PawnIO.";
        return false;
    }
    wchar_t temp_dir[MAX_PATH] = {};
    const DWORD length = GetTempPathW(MAX_PATH, temp_dir);
    if (!length || length >= MAX_PATH) {
        if (error)
            *error = L"Could not locate the temporary folder.";
        return false;
    }
    wchar_t temp_file[MAX_PATH] = {};
    if (!GetTempFileNameW(temp_dir, L"LAPM", 0, temp_file)) {
        if (error)
            *error = L"Could not extract the PawnIO installer.";
        return false;
    }
    const std::wstring path = temp_file;
    if (!write_resource_to_file(kResourcePawnIoSetup, path) ||
        !file_matches_resource(kResourcePawnIoSetup, path)) {
        DeleteFileW(path.c_str());
        if (error)
            *error = L"Could not extract the PawnIO installer.";
        return false;
    }
    const bool ok = run_installer(path, !process_is_elevated(), error);
    DeleteFileW(path.c_str());
    /* Bypass (and refresh) the 30 s cache: the installer just ran. */
    return ok && driver_ready_refresh();
}

} // namespace

bool pawnio_cpu_supported()
{
    return cpu_is_amd_zen() || cpu_is_intel();
}

bool pawnio_driver_ready()
{
    if (g_driver_ready_cache_valid &&
        GetTickCount64() - g_driver_ready_cache_tick_ms < kDriverReadyCacheMs)
        return g_driver_ready_cache;
    return driver_ready_refresh();
}

bool pawnio_device_openable()
{
    return device_can_open();
}

bool pawnio_install_driver(std::wstring* error_out)
{
    return install_driver_impl(true, error_out);
}

bool pawnio_ensure_driver()
{
    if (pawnio_driver_ready())
        return true;
    if (!pawnio_cpu_supported() || !process_is_elevated())
        return false;
    if (!install_driver_impl(false, nullptr))
        return false;
    return pawnio_driver_ready();
}

PawnIoCpu::PawnIoCpu()
{
    if (cpu_is_amd_zen())
        vendor_ = Vendor::AmdZen;
    else if (cpu_is_intel())
        vendor_ = Vendor::Intel;
}

PawnIoCpu::~PawnIoCpu()
{
    close();
}

void PawnIoCpu::close()
{
    if (device_) {
        CloseHandle(static_cast<HANDLE>(device_));
        device_ = nullptr;
    }
    if (pci_mutex_) {
        CloseHandle(static_cast<HANDLE>(pci_mutex_));
        pci_mutex_ = nullptr;
    }
    initialized_ = false;
}

bool PawnIoCpu::read_temperature(std::uint64_t now_ms, int& deci_celsius)
{
    if (vendor_ == Vendor::Unsupported)
        return false;
    if (!initialized_) {
        if (now_ms < next_retry_ms_)
            return false;
        next_retry_ms_ = now_ms + 3000;
        if (!initialize())
            return false;
    }
    float celsius = 0.0f;
    const bool ok = vendor_ == Vendor::AmdZen ? read_amd(celsius) : read_intel(celsius);
    if (!ok)
        return false;
    const int deci = static_cast<int>(std::lround(static_cast<double>(celsius) * 10.0));
    if (!temperature_plausible(deci))
        return false;
    deci_celsius = deci;
    return true;
}

bool PawnIoCpu::initialize()
{
    close();
    const HANDLE device = CreateFileW(kPawnioDevicePath, GENERIC_READ | GENERIC_WRITE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (device == INVALID_HANDLE_VALUE)
        return false;
    device_ = device;

    const int resource_id = vendor_ == Vendor::Intel ? kResourceIntelMsr : kResourceAmdFamily17;
    const void* blob = nullptr;
    DWORD blob_size = 0;
    DWORD returned = 0;
    if (!load_resource(resource_id, blob, blob_size) ||
        !DeviceIoControl(device, kIoctlLoadBinary, const_cast<void*>(blob), blob_size, nullptr,
                         0, &returned, nullptr)) {
        close();
        return false;
    }

    if (vendor_ == Vendor::Intel) {
        tjmax_ = 100;
        std::uint64_t target = 0;
        if (read_msr(kIntelMsrTemperatureTarget, target)) {
            const int value = static_cast<int>((target >> 16) & 0xFFu);
            if (value >= 60 && value <= 130)
                tjmax_ = value;
        }
        intel_package_ = intel_has_package_thermal();
    } else {
        pci_mutex_ = CreateMutexW(nullptr, FALSE, L"Global\\Access_PCI");
        if (!pci_mutex_) {
            pci_mutex_ = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE,
                                    L"Global\\Access_PCI");
        }
        tdie_offset_ = tdie_offset_for_brand(cpu_brand());
    }
    initialized_ = true;
    return true;
}

bool PawnIoCpu::execute(const char* function_name, std::uint64_t input, std::uint64_t& output)
{
    if (!device_)
        return false;
    std::uint8_t buffer[kFunctionNameLength + sizeof(std::uint64_t)] = {};
    const size_t length = std::min(std::strlen(function_name), kFunctionNameLength - 1);
    std::memcpy(buffer, function_name, length);
    std::memcpy(buffer + kFunctionNameLength, &input, sizeof(input));
    std::uint64_t value = 0;
    DWORD returned = 0;
    if (!DeviceIoControl(static_cast<HANDLE>(device_), kIoctlExecute, buffer, sizeof(buffer),
                         &value, sizeof(value), &returned, nullptr) ||
        returned < sizeof(value))
        return false;
    output = value;
    return true;
}

bool PawnIoCpu::read_smn(std::uint32_t address, std::uint32_t& value)
{
    bool locked = false;
    if (pci_mutex_) {
        const DWORD wait = WaitForSingleObject(static_cast<HANDLE>(pci_mutex_), 20);
        if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED)
            locked = true;
        else
            return false;
    }
    std::uint64_t output = 0;
    const bool ok = execute("ioctl_read_smn", address, output);
    if (locked)
        ReleaseMutex(static_cast<HANDLE>(pci_mutex_));
    if (!ok)
        return false;
    value = static_cast<std::uint32_t>(output & 0xFFFFFFFFu);
    return true;
}

bool PawnIoCpu::read_msr(std::uint32_t msr, std::uint64_t& value)
{
    return execute("ioctl_read_msr", msr, value);
}

bool PawnIoCpu::read_amd(float& celsius)
{
    std::uint32_t raw = 0;
    if (!read_smn(kAmdSmnCurTemp, raw))
        return false;
    float temperature = static_cast<float>(raw >> 21) * 0.125f;
    if ((raw & kAmdTempOffsetFlag) != 0)
        temperature -= 49.0f;
    temperature += tdie_offset_;
    celsius = temperature;
    return true;
}

bool PawnIoCpu::read_intel(float& celsius)
{
    std::uint64_t raw = 0;
    if (intel_package_) {
        if (!read_msr(kIntelMsrPackageThermStatus, raw))
            return false;
    } else {
        if (!read_msr(kIntelMsrThermStatus, raw))
            return false;
    }
    if ((raw & (1ull << 31)) == 0)
        return false;
    const int delta = static_cast<int>((raw >> 16) & 0x7Fu);
    celsius = static_cast<float>(tjmax_ - delta);
    return true;
}
