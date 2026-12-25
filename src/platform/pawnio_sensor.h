#pragma once

#include <cstdint>
#include <string>

// Reads CPU package temperature directly through the signed PawnIO driver and
// its official modules (AMDFamily17 for AMD Zen 17h-1Ah, IntelMSR for Intel),
// the same mechanism LibreHardwareMonitor uses. No external monitoring tool
// (HWiNFO, LibreHardwareMonitor, ...) has to be running.
class PawnIoCpu {
public:
    PawnIoCpu();
    ~PawnIoCpu();
    PawnIoCpu(const PawnIoCpu&) = delete;
    PawnIoCpu& operator=(const PawnIoCpu&) = delete;

    // Reads the CPU temperature in tenths of Celsius. Retries opening the
    // driver/module every few seconds when it is not available yet.
    bool read_temperature(std::uint64_t now_ms, int& deci_celsius);
    void close();

private:
    enum class Vendor { Unsupported, AmdZen, Intel };

    bool initialize();
    bool execute(const char* function_name, std::uint64_t input, std::uint64_t& output);
    bool read_smn(std::uint32_t address, std::uint32_t& value);
    bool read_msr(std::uint32_t msr, std::uint64_t& value);
    bool read_amd(float& celsius);
    bool read_intel(float& celsius);

    Vendor vendor_ = Vendor::Unsupported;
    bool initialized_ = false;
    std::uint64_t next_retry_ms_ = 0;
    void* device_ = nullptr; // HANDLE, kept away from windows.h in this header
    void* pci_mutex_ = nullptr;
    float tdie_offset_ = 0.0f;
    int tjmax_ = 100;
    bool intel_package_ = false;
};

// True for processor families with a supported PawnIO sensor path
// (AMD Zen family 17h-1Ah, or Intel with DTS/package thermal MSRs).
bool pawnio_cpu_supported();

// True when PawnIO 2.x is installed or its device can be opened.
bool pawnio_driver_ready();

// True when this (possibly unelevated) process can open the PawnIO device.
// The installed driver's ACL is administrators-only, so this is false for
// standard-user launches even when the driver is present and running.
bool pawnio_device_openable();

// Runs the embedded official PawnIO installer silently (elevating through UAC
// when needed). Returns true once the driver is ready.
bool pawnio_install_driver(std::wstring* error_out);

// Called at elevated startup: installs PawnIO silently only when the driver is
// missing/outdated, the CPU is supported and the process is already elevated.
bool pawnio_ensure_driver();
