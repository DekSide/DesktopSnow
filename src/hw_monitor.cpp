#include "hw_monitor.h"
#include "types.h"
#include <string.h>

namespace ds {

namespace {

// Minimal PowrProf struct
struct ProcPowerInfo {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
};
using FnCallNtPowerInformation = LONG(WINAPI*)(int, PVOID, ULONG, PVOID, ULONG);

// Minimal AMD ADL2 ABI definitions
using AdlMallocCb = void*(__stdcall*)(int);
using FnAdl2MainCreate = int(__cdecl*)(AdlMallocCb, int, void**);
using FnAdl2MainDestroy = int(__cdecl*)(void*);
using FnAdl2NumAdapters = int(__cdecl*)(void*, int*);
using FnAdl2QueryPmLog = int(__cdecl*)(void*, int, void*);
using FnAdl2Od5Temp = int(__cdecl*)(void*, int, int, void*);

struct AdlSingleSensor {
    int supported;
    int value;
};
struct AdlPmLogOutput {
    int size;
    AdlSingleSensor sensors[256];
};
struct AdlTemperature {
    int iSize;
    int iTemperature;
};

constexpr int kAdlSensorClkGfx     = 1;
constexpr int kAdlSensorTempEdge   = 8;
constexpr int kAdlSensorActGfx     = 19;
constexpr int kAdlSensorTempHot    = 27;
constexpr int kAdlSensorTempGfx    = 28;
constexpr int kAdlSensorTempSoc    = 29;
constexpr int kAdlSensorGfxPower   = 30;
constexpr int kAdlSensorTempCpu    = 32;
constexpr int kAdlSensorCpuPower   = 33;
constexpr int kAdlSensorClkCpu     = 34;

void* __stdcall AdlAlloc(int size) {
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size > 0 ? static_cast<SIZE_T>(size) : 1);
}

// Minimal NVIDIA NVML ABI definitions
struct NvmlUtilization {
    unsigned int gpu;
    unsigned int memory;
};
using FnNvmlInit = int(__cdecl*)();
using FnNvmlShutdown = int(__cdecl*)();
using FnNvmlGetHandle = int(__cdecl*)(unsigned int, void**);
using FnNvmlGetTemp = int(__cdecl*)(void*, int, unsigned int*);
using FnNvmlGetUtil = int(__cdecl*)(void*, NvmlUtilization*);
using FnNvmlGetClock = int(__cdecl*)(void*, int, unsigned int*);
using FnNvmlGetPower = int(__cdecl*)(void*, unsigned int*);

// Minimal PDH ABI definitions
constexpr DWORD kPdhFmtDouble = 0x00000200;
struct PdhFmtCounterValue {
    DWORD CStatus;
    double doubleValue;
};
struct PdhFmtCounterValueItemW {
    LPWSTR szName;
    PdhFmtCounterValue FmtValue;
};
using FnPdhOpenQueryW = LONG(WINAPI*)(LPCWSTR, DWORD_PTR, HANDLE*);
using FnPdhAddEnglishCounterW = LONG(WINAPI*)(HANDLE, LPCWSTR, DWORD_PTR, HANDLE*);
using FnPdhCollectQueryData = LONG(WINAPI*)(HANDLE);
using FnPdhGetFormattedCounterArrayW = LONG(WINAPI*)(HANDLE, DWORD, DWORD*, DWORD*, PdhFmtCounterValueItemW*);
using FnPdhCloseQuery = LONG(WINAPI*)(HANDLE);

uint64_t FileTimeToU64(const FILETIME& ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return u.QuadPart;
}

void ShortenDeviceName(const wchar_t* src, wchar_t* dst, int maxChars) {
    // Strip noisy prefixes like "AMD " or "NVIDIA GeForce " only if long, or keep clean short label
    const wchar_t* p = src;
    if (wcsncmp(p, L"AMD ", 4) == 0) p += 4;
    else if (wcsncmp(p, L"NVIDIA GeForce ", 15) == 0) p += 15;
    else if (wcsncmp(p, L"Intel(R) ", 9) == 0) p += 9;

    int out = 0;
    while (*p && out < maxChars - 1) {
        if (wcsncmp(p, L" w/ Radeon", 10) == 0) break;
        if (wcsncmp(p, L" Graphics", 9) == 0 && out > 6) break;
        if (wcsncmp(p, L" Processor", 10) == 0) break;
        if (wcsncmp(p, L"(TM)", 4) == 0) { p += 4; continue; }
        if (wcsncmp(p, L"(R)", 3) == 0)  { p += 3; continue; }
        dst[out++] = *p++;
    }
    while (out > 0 && dst[out - 1] == L' ') --out;
    dst[out] = 0;
}

} // namespace

void HwMonitor::Init() {
    SYSTEM_INFO si = {};
    GetSystemInfo(&si);
    m_logicalCpuCount = si.dwNumberOfProcessors > 0 ? static_cast<int>(si.dwNumberOfProcessors) : 1;

    m_hPowrProf = LoadLibraryW(L"powrprof.dll");
    if (m_hPowrProf) {
        m_fnCallNtPowerInfo = reinterpret_cast<void*>(GetProcAddress(m_hPowrProf, "CallNtPowerInformation"));
    }

    DetectNames();
    InitAdl();
    if (m_adlAdapterIdx < 0) {
        InitNvml();
    }

    // Baseline CPU times
    FILETIME ftIdle, ftKern, ftUser;
    if (GetSystemTimes(&ftIdle, &ftKern, &ftUser)) {
        m_prevIdle = FileTimeToU64(ftIdle);
        m_prevKernel = FileTimeToU64(ftKern);
        m_prevUser = FileTimeToU64(ftUser);
        m_hasPrevCpuTimes = true;
    }

    Update(GetTickCount64(), 0, true);
}

void HwMonitor::Shutdown() {
    if (m_adlCtx && m_fnAdlDestroy) {
        reinterpret_cast<FnAdl2MainDestroy>(m_fnAdlDestroy)(m_adlCtx);
        m_adlCtx = nullptr;
    }
    if (m_hAdl) { FreeLibrary(m_hAdl); m_hAdl = nullptr; }

    if (m_fnNvmlShutdown) {
        reinterpret_cast<FnNvmlShutdown>(m_fnNvmlShutdown)();
        m_fnNvmlShutdown = nullptr;
    }
    if (m_hNvml) { FreeLibrary(m_hNvml); m_hNvml = nullptr; }

    if (m_pdhQuery && m_fnPdhClose) {
        reinterpret_cast<FnPdhCloseQuery>(m_fnPdhClose)(m_pdhQuery);
        m_pdhQuery = nullptr;
    }
    if (m_pdhScratch) {
        HeapFree(GetProcessHeap(), 0, m_pdhScratch);
        m_pdhScratch = nullptr;
        m_pdhScratchCap = 0;
    }
    if (m_hPdh) { FreeLibrary(m_hPdh); m_hPdh = nullptr; }

    if (m_hPowrProf) { FreeLibrary(m_hPowrProf); m_hPowrProf = nullptr; }
}

void HwMonitor::DetectNames() {
    lstrcpynW(m_data.cpuName, L"\u041f\u0440\u043e\u0446\u0435\u0441\u0441\u043e\u0440", 48);
    lstrcpynW(m_data.gpuName, L"\u0412\u0438\u0434\u0435\u043e\u043a\u0430\u0440\u0442\u0430", 48);

    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                        L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                        0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t rawCpu[128] = {};
        DWORD sz = sizeof(rawCpu);
        if (RegQueryValueExW(hKey, L"ProcessorNameString", nullptr, nullptr,
                             reinterpret_cast<BYTE*>(rawCpu), &sz) == ERROR_SUCCESS) {
            ShortenDeviceName(rawCpu, m_data.cpuName, 48);
        }
        RegCloseKey(hKey);
    }

    DISPLAY_DEVICEW dd = {};
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
        if ((dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) || i == 0) {
            if (dd.DeviceString[0] != 0) {
                ShortenDeviceName(dd.DeviceString, m_data.gpuName, 48);
            }
            if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) break;
        }
    }
}

void HwMonitor::InitAdl() {
    m_hAdl = LoadLibraryW(L"atiadlxx.dll");
    if (!m_hAdl) return;

    auto fnCreate = reinterpret_cast<FnAdl2MainCreate>(GetProcAddress(m_hAdl, "ADL2_Main_Control_Create"));
    auto fnNum = reinterpret_cast<FnAdl2NumAdapters>(GetProcAddress(m_hAdl, "ADL2_Adapter_NumberOfAdapters_Get"));
    m_fnAdlDestroy = reinterpret_cast<void*>(GetProcAddress(m_hAdl, "ADL2_Main_Control_Destroy"));
    m_fnAdlPmLog = reinterpret_cast<void*>(GetProcAddress(m_hAdl, "ADL2_New_QueryPMLogData_Get"));
    m_fnAdlOd5Temp = reinterpret_cast<void*>(GetProcAddress(m_hAdl, "ADL2_Overdrive5_Temperature_Get"));

    if (!fnCreate || !fnNum || !m_fnAdlDestroy) {
        FreeLibrary(m_hAdl);
        m_hAdl = nullptr;
        return;
    }

    if (fnCreate(AdlAlloc, 1, &m_adlCtx) != 0 || !m_adlCtx) {
        FreeLibrary(m_hAdl);
        m_hAdl = nullptr;
        return;
    }

    int count = 0;
    if (fnNum(m_adlCtx, &count) != 0 || count <= 0) return;

    int probeLimit = count < 16 ? count : 16;
    if (m_fnAdlPmLog) {
        auto fnPm = reinterpret_cast<FnAdl2QueryPmLog>(m_fnAdlPmLog);
        AdlPmLogOutput out = {};
        for (int i = 0; i < probeLimit; ++i) {
            memset(&out, 0, sizeof(out));
            out.size = sizeof(out);
            if (fnPm(m_adlCtx, i, &out) == 0) {
                if (out.sensors[kAdlSensorTempGfx].supported ||
                    out.sensors[kAdlSensorTempEdge].supported ||
                    out.sensors[kAdlSensorTempCpu].supported) {
                    m_adlAdapterIdx = i;
                    return;
                }
            }
        }
    }
    m_adlAdapterIdx = 0;
}

void HwMonitor::PollAdl() {
    if (!m_adlCtx || m_adlAdapterIdx < 0) return;
    if (m_fnAdlPmLog) {
        auto fnPm = reinterpret_cast<FnAdl2QueryPmLog>(m_fnAdlPmLog);
        AdlPmLogOutput out = {};
        out.size = sizeof(out);
        if (fnPm(m_adlCtx, m_adlAdapterIdx, &out) == 0) {
            if (out.sensors[kAdlSensorTempCpu].supported && out.sensors[kAdlSensorTempCpu].value > 0) {
                m_data.cpuTempC = static_cast<float>(out.sensors[kAdlSensorTempCpu].value);
            }
            if (out.sensors[kAdlSensorTempSoc].supported && out.sensors[kAdlSensorTempSoc].value > 0) {
                m_data.socTempC = static_cast<float>(out.sensors[kAdlSensorTempSoc].value);
            }
            if (out.sensors[kAdlSensorTempGfx].supported && out.sensors[kAdlSensorTempGfx].value > 0) {
                m_data.gpuTempC = static_cast<float>(out.sensors[kAdlSensorTempGfx].value);
            } else if (out.sensors[kAdlSensorTempEdge].supported && out.sensors[kAdlSensorTempEdge].value > 0) {
                m_data.gpuTempC = static_cast<float>(out.sensors[kAdlSensorTempEdge].value);
            } else if (out.sensors[kAdlSensorTempHot].supported && out.sensors[kAdlSensorTempHot].value > 0) {
                m_data.gpuTempC = static_cast<float>(out.sensors[kAdlSensorTempHot].value);
            }

            if (out.sensors[kAdlSensorActGfx].supported) {
                m_data.gpuLoadPct = ClampFloat(static_cast<float>(out.sensors[kAdlSensorActGfx].value), 0.0f, 100.0f);
            }
            if (out.sensors[kAdlSensorClkGfx].supported) {
                m_data.gpuClockMhz = out.sensors[kAdlSensorClkGfx].value;
            }
            if (out.sensors[kAdlSensorClkCpu].supported && out.sensors[kAdlSensorClkCpu].value > 0) {
                m_data.cpuClockMhz = out.sensors[kAdlSensorClkCpu].value;
            }
            if (out.sensors[kAdlSensorGfxPower].supported) {
                m_data.gpuPowerW = static_cast<float>(out.sensors[kAdlSensorGfxPower].value);
            }
            if (out.sensors[kAdlSensorCpuPower].supported) {
                m_data.cpuPowerW = static_cast<float>(out.sensors[kAdlSensorCpuPower].value);
            }
        }
    }

    if (m_data.gpuTempC < 0.0f && m_fnAdlOd5Temp) {
        auto fnOd5 = reinterpret_cast<FnAdl2Od5Temp>(m_fnAdlOd5Temp);
        AdlTemperature t = {};
        t.iSize = sizeof(t);
        if (fnOd5(m_adlCtx, m_adlAdapterIdx, 0, &t) == 0 && t.iTemperature > 0) {
            m_data.gpuTempC = static_cast<float>(t.iTemperature) * 0.001f;
        }
    }
}

void HwMonitor::InitNvml() {
    m_hNvml = LoadLibraryW(L"nvml.dll");
    if (!m_hNvml) {
        wchar_t path[MAX_PATH] = {};
        if (ExpandEnvironmentStringsW(L"%ProgramW6432%\\NVIDIA Corporation\\NVSMI\\nvml.dll", path, MAX_PATH) > 0) {
            m_hNvml = LoadLibraryW(path);
        }
    }
    if (!m_hNvml) return;

    auto fnInit = reinterpret_cast<FnNvmlInit>(GetProcAddress(m_hNvml, "nvmlInit_v2"));
    auto fnHandle = reinterpret_cast<FnNvmlGetHandle>(GetProcAddress(m_hNvml, "nvmlDeviceGetHandleByIndex_v2"));
    m_fnNvmlShutdown = reinterpret_cast<void*>(GetProcAddress(m_hNvml, "nvmlShutdown"));
    m_fnNvmlGetTemp = reinterpret_cast<void*>(GetProcAddress(m_hNvml, "nvmlDeviceGetTemperature"));
    m_fnNvmlGetUtil = reinterpret_cast<void*>(GetProcAddress(m_hNvml, "nvmlDeviceGetUtilizationRates"));
    m_fnNvmlGetClock = reinterpret_cast<void*>(GetProcAddress(m_hNvml, "nvmlDeviceGetClockInfo"));
    m_fnNvmlGetPower = reinterpret_cast<void*>(GetProcAddress(m_hNvml, "nvmlDeviceGetPowerUsage"));

    if (!fnInit || !fnHandle || fnInit() != 0 || fnHandle(0, &m_nvmlDevice) != 0) {
        m_fnNvmlShutdown = nullptr;
        FreeLibrary(m_hNvml);
        m_hNvml = nullptr;
        m_nvmlDevice = nullptr;
    }
}

void HwMonitor::PollNvml() {
    if (!m_nvmlDevice) return;
    if (m_fnNvmlGetTemp) {
        unsigned int t = 0;
        if (reinterpret_cast<FnNvmlGetTemp>(m_fnNvmlGetTemp)(m_nvmlDevice, 0, &t) == 0) {
            m_data.gpuTempC = static_cast<float>(t);
        }
    }
    if (m_fnNvmlGetUtil) {
        NvmlUtilization u = {};
        if (reinterpret_cast<FnNvmlGetUtil>(m_fnNvmlGetUtil)(m_nvmlDevice, &u) == 0) {
            m_data.gpuLoadPct = ClampFloat(static_cast<float>(u.gpu), 0.0f, 100.0f);
        }
    }
    if (m_fnNvmlGetClock) {
        unsigned int mhz = 0;
        if (reinterpret_cast<FnNvmlGetClock>(m_fnNvmlGetClock)(m_nvmlDevice, 0, &mhz) == 0) {
            m_data.gpuClockMhz = static_cast<int>(mhz);
        }
    }
    if (m_fnNvmlGetPower) {
        unsigned int mw = 0;
        if (reinterpret_cast<FnNvmlGetPower>(m_fnNvmlGetPower)(m_nvmlDevice, &mw) == 0) {
            m_data.gpuPowerW = static_cast<float>(mw) * 0.001f;
        }
    }
}

void HwMonitor::InitPdhFallback() {
    if (m_pdhInitAttempted) return;
    m_pdhInitAttempted = true;
    m_hPdh = LoadLibraryW(L"pdh.dll");
    if (!m_hPdh) return;

    auto fnOpen = reinterpret_cast<FnPdhOpenQueryW>(GetProcAddress(m_hPdh, "PdhOpenQueryW"));
    auto fnAdd = reinterpret_cast<FnPdhAddEnglishCounterW>(GetProcAddress(m_hPdh, "PdhAddEnglishCounterW"));
    m_fnPdhCollect = reinterpret_cast<void*>(GetProcAddress(m_hPdh, "PdhCollectQueryData"));
    m_fnPdhGetFmtArray = reinterpret_cast<void*>(GetProcAddress(m_hPdh, "PdhGetFormattedCounterArrayW"));
    m_fnPdhClose = reinterpret_cast<void*>(GetProcAddress(m_hPdh, "PdhCloseQuery"));

    if (!fnOpen || !fnAdd || !m_fnPdhCollect || !m_fnPdhGetFmtArray || !m_fnPdhClose) {
        FreeLibrary(m_hPdh);
        m_hPdh = nullptr;
        return;
    }

    if (fnOpen(nullptr, 0, &m_pdhQuery) != 0 || !m_pdhQuery) {
        FreeLibrary(m_hPdh);
        m_hPdh = nullptr;
        return;
    }

    fnAdd(m_pdhQuery, L"\\Thermal Zone Information(*)\\Temperature", 0, &m_pdhThermal);
    if (m_data.gpuLoadPct < 0.0f) {
        fnAdd(m_pdhQuery, L"\\GPU Engine(*)\\Utilization Percentage", 0, &m_pdhGpu);
    }
    reinterpret_cast<FnPdhCollectQueryData>(m_fnPdhCollect)(m_pdhQuery);
}

void HwMonitor::PollPdhFallback() {
    if (!m_pdhQuery || !m_fnPdhCollect || !m_fnPdhGetFmtArray) return;
    if (reinterpret_cast<FnPdhCollectQueryData>(m_fnPdhCollect)(m_pdhQuery) != 0) return;

    auto fnArr = reinterpret_cast<FnPdhGetFormattedCounterArrayW>(m_fnPdhGetFmtArray);

    if (m_pdhThermal) {
        DWORD bufSize = 0, itemCount = 0;
        fnArr(m_pdhThermal, kPdhFmtDouble, &bufSize, &itemCount, nullptr);
        if (bufSize > 0 && bufSize < 65536) {
            if (bufSize > m_pdhScratchCap) {
                HANDLE h = GetProcessHeap();
                if (m_pdhScratch) HeapFree(h, 0, m_pdhScratch);
                m_pdhScratch = static_cast<BYTE*>(HeapAlloc(h, 0, bufSize));
                m_pdhScratchCap = m_pdhScratch ? bufSize : 0;
            }
            if (m_pdhScratch) {
                auto* items = reinterpret_cast<PdhFmtCounterValueItemW*>(m_pdhScratch);
                if (fnArr(m_pdhThermal, kPdhFmtDouble, &bufSize, &itemCount, items) == 0) {
                    float maxC = -1.0f;
                    for (DWORD i = 0; i < itemCount; ++i) {
                        if (items[i].FmtValue.CStatus == 0) {
                            double val = items[i].FmtValue.doubleValue;
                            float c = val > 1000.0 ? static_cast<float>(val * 0.1 - 273.15)
                                                   : static_cast<float>(val - 273.15);
                            if (c > 15.0f && c < 115.0f && c > maxC) maxC = c;
                        }
                    }
                    if (maxC > 0.0f) {
                        m_data.acpiTempC = maxC;
                        if (m_data.cpuTempC < 0.0f) m_data.cpuTempC = maxC;
                    }
                }
            }
        }
    }

    if (m_pdhGpu && m_data.gpuLoadPct < 0.0f) {
        DWORD bufSize = 0, itemCount = 0;
        fnArr(m_pdhGpu, kPdhFmtDouble, &bufSize, &itemCount, nullptr);
        if (bufSize > 0 && bufSize < 524288) {
            if (bufSize > m_pdhScratchCap) {
                HANDLE h = GetProcessHeap();
                if (m_pdhScratch) HeapFree(h, 0, m_pdhScratch);
                m_pdhScratch = static_cast<BYTE*>(HeapAlloc(h, 0, bufSize));
                m_pdhScratchCap = m_pdhScratch ? bufSize : 0;
            }
            if (m_pdhScratch) {
                auto* items = reinterpret_cast<PdhFmtCounterValueItemW*>(m_pdhScratch);
                if (fnArr(m_pdhGpu, kPdhFmtDouble, &bufSize, &itemCount, items) == 0) {
                    double sum3d = 0.0;
                    double maxEng = 0.0;
                    for (DWORD i = 0; i < itemCount; ++i) {
                        if (items[i].FmtValue.CStatus == 0 && items[i].FmtValue.doubleValue > 0.0) {
                            double v = items[i].FmtValue.doubleValue;
                            if (v > maxEng) maxEng = v;
                            if (items[i].szName && wcsstr(items[i].szName, L"engtype_3D") != nullptr) {
                                sum3d += v;
                            }
                        }
                    }
                    double pick = sum3d > maxEng ? sum3d : maxEng;
                    m_data.gpuLoadPct = ClampFloat(static_cast<float>(pick), 0.0f, 100.0f);
                }
            }
        }
    }
}

void HwMonitor::PollOsMetrics() {
    FILETIME ftIdle, ftKern, ftUser;
    if (GetSystemTimes(&ftIdle, &ftKern, &ftUser)) {
        uint64_t idle = FileTimeToU64(ftIdle);
        uint64_t kern = FileTimeToU64(ftKern);
        uint64_t user = FileTimeToU64(ftUser);
        if (m_hasPrevCpuTimes) {
            uint64_t dIdle = idle - m_prevIdle;
            uint64_t dTotal = (kern - m_prevKernel) + (user - m_prevUser);
            if (dTotal > 0 && dTotal >= dIdle) {
                m_data.cpuLoadPct = ClampFloat(static_cast<float>(dTotal - dIdle) * 100.0f / static_cast<float>(dTotal), 0.0f, 100.0f);
            }
        }
        m_prevIdle = idle;
        m_prevKernel = kern;
        m_prevUser = user;
        m_hasPrevCpuTimes = true;
    }

    if (m_fnCallNtPowerInfo && m_data.cpuClockMhz == 0) {
        ProcPowerInfo ppi[64] = {};
        int n = m_logicalCpuCount < 64 ? m_logicalCpuCount : 64;
        if (reinterpret_cast<FnCallNtPowerInformation>(m_fnCallNtPowerInfo)(
                11 /*ProcessorInformation*/, nullptr, 0, ppi, static_cast<ULONG>(sizeof(ProcPowerInfo) * n)) == 0) {
            ULONG sumMhz = 0;
            for (int i = 0; i < n; ++i) sumMhz += ppi[i].CurrentMhz;
            if (n > 0) m_data.cpuClockMhz = static_cast<int>(sumMhz / n);
        }
    }

    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        double totalGb = static_cast<double>(ms.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0);
        double availGb = static_cast<double>(ms.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0);
        m_data.ramTotalGb = static_cast<float>(totalGb);
        m_data.ramUsedGb = static_cast<float>(totalGb - availGb);
        m_data.ramLoadPct = static_cast<float>(ms.dwMemoryLoad);
    }

    SYSTEM_POWER_STATUS sps = {};
    if (GetSystemPowerStatus(&sps)) {
        m_data.hasBattery = (sps.BatteryFlag != 128 && sps.BatteryFlag != 255);
        m_data.acOnline = (sps.ACLineStatus == 1);
        m_data.batteryPct = sps.BatteryLifePercent <= 100 ? sps.BatteryLifePercent : 100;
    }
}

bool HwMonitor::Update(uint64_t nowMs, uint64_t intervalMs, bool fullOsMetrics) {
    if (m_lastPollMs != 0 && (nowMs - m_lastPollMs) < intervalMs) {
        return false;
    }
    m_lastPollMs = nowMs;

    m_data.cpuClockMhz = 0; // Allow ADL/PowrProf refresh
    PollAdl();
    PollNvml();
    if (m_data.cpuTempC < 0.0f || m_data.gpuLoadPct < 0.0f) {
        InitPdhFallback(); // Lazy init only if vendor driver didn't report CPU temp / GPU load
        PollPdhFallback();
    }
    if (fullOsMetrics) {
        PollOsMetrics();
    }
    return true;
}

} // namespace ds
