#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>

namespace ds {

struct HardwareTelemetry {
    float cpuLoadPct = 0.0f;
    float cpuTempC   = -1.0f;  // < 0 if sensor unavailable
    int   cpuClockMhz = 0;
    float cpuPowerW  = -1.0f;

    float gpuLoadPct = -1.0f;
    float gpuTempC   = -1.0f;
    int   gpuClockMhz = 0;
    float gpuPowerW  = -1.0f;

    float socTempC   = -1.0f;
    float acpiTempC  = -1.0f;

    float ramUsedGb  = 0.0f;
    float ramTotalGb = 0.0f;
    float ramLoadPct = 0.0f;

    bool  hasBattery = false;
    bool  acOnline   = true;
    int   batteryPct = 100;

    wchar_t cpuName[48] = {};
    wchar_t gpuName[48] = {};
};

class HwMonitor {
public:
    void Init();
    void Shutdown();

    // Polls at most once per intervalMs; fullOsMetrics=false skips RAM/power/clock queries for thermal-only checks
    bool Update(uint64_t nowMs, uint64_t intervalMs, bool fullOsMetrics = true);
    const HardwareTelemetry& Telemetry() const { return m_data; }

private:
    void DetectNames();
    void InitAdl();
    void PollAdl();
    void InitNvml();
    void PollNvml();
    void InitPdhFallback();
    void PollPdhFallback();
    void PollOsMetrics();

    HardwareTelemetry m_data = {};
    uint64_t m_lastPollMs = 0;

    // CPU load state via GetSystemTimes
    uint64_t m_prevIdle = 0;
    uint64_t m_prevKernel = 0;
    uint64_t m_prevUser = 0;
    bool m_hasPrevCpuTimes = false;
    int m_logicalCpuCount = 1;

    // powrprof.dll
    HMODULE m_hPowrProf = nullptr;
    void* m_fnCallNtPowerInfo = nullptr;

    // AMD ADL2 (atiadlxx.dll)
    HMODULE m_hAdl = nullptr;
    void* m_adlCtx = nullptr;
    int m_adlAdapterIdx = -1;
    void* m_fnAdlDestroy = nullptr;
    void* m_fnAdlPmLog = nullptr;
    void* m_fnAdlOd5Temp = nullptr;

    // NVIDIA NVML (nvml.dll)
    HMODULE m_hNvml = nullptr;
    void* m_nvmlDevice = nullptr;
    void* m_fnNvmlShutdown = nullptr;
    void* m_fnNvmlGetTemp = nullptr;
    void* m_fnNvmlGetUtil = nullptr;
    void* m_fnNvmlGetClock = nullptr;
    void* m_fnNvmlGetPower = nullptr;

    // PDH fallback (Thermal Zone + GPU Engine)
    HMODULE m_hPdh = nullptr;
    HANDLE m_pdhQuery = nullptr;
    HANDLE m_pdhThermal = nullptr;
    HANDLE m_pdhGpu = nullptr;
    void* m_fnPdhCollect = nullptr;
    void* m_fnPdhGetFmtArray = nullptr;
    void* m_fnPdhClose = nullptr;
    bool m_pdhInitAttempted = false;
    BYTE* m_pdhScratch = nullptr;
    DWORD m_pdhScratchCap = 0;
};

} // namespace ds
