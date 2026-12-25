#include "device_battery.h"
#include <setupapi.h>
#include <devpkey.h>
#include <initguid.h>
#include <xinput.h>
#include <cwchar>
#include <cwctype>

#pragma comment(lib, "setupapi.lib")

namespace ds {

namespace {
// DEVPKEY_Device_BatteryPercentage: {104EA319-6EE2-4701-BD47-8DDBF425BBE5}, pid 2
static const DEVPROPKEY kPropBatteryPct = {
    { 0x104EA319, 0x6EE2, 0x4701, { 0xBD, 0x47, 0x8D, 0xDB, 0xF4, 0x25, 0xBB, 0xE5 } }, 2
};

// DEVPKEY_NAME
static const DEVPROPKEY kPropName = {
    { 0xB725F130, 0x47EF, 0x101A, { 0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC } }, 10
};

// DEVPKEY_Device_FriendlyName
static const DEVPROPKEY kPropFriendlyName = {
    { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 14
};

// DEVPKEY_Device_DeviceDesc
static const DEVPROPKEY kPropDesc = {
    { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 2
};

// DEVPKEY_Device_Class
static const DEVPROPKEY kPropClass = {
    { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 9
};

bool ContainsCaseInsensitive(const wchar_t* hay, const wchar_t* needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nLen = wcslen(needle);
    for (const wchar_t* p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nLen && p[i] && towlower(p[i]) == towlower(needle[i])) ++i;
        if (i == nLen) return true;
    }
    return false;
}

uint8_t GuessDeviceKind(const wchar_t* name, const wchar_t* cls) {
    if (ContainsCaseInsensitive(name, L"mouse") || ContainsCaseInsensitive(name, L"мышь") ||
        ContainsCaseInsensitive(name, L"superlight") || ContainsCaseInsensitive(name, L"viper") ||
        ContainsCaseInsensitive(name, L"mx master") || ContainsCaseInsensitive(name, L"basilisk") ||
        ContainsCaseInsensitive(cls, L"mouse")) {
        return 2;
    }
    if (ContainsCaseInsensitive(name, L"keyb") || ContainsCaseInsensitive(name, L"клав") ||
        ContainsCaseInsensitive(cls, L"keyboard")) {
        return 3;
    }
    if (ContainsCaseInsensitive(name, L"xbox") || ContainsCaseInsensitive(name, L"controller") ||
        ContainsCaseInsensitive(name, L"dualsense") || ContainsCaseInsensitive(name, L"dualshock") ||
        ContainsCaseInsensitive(name, L"gamepad") || ContainsCaseInsensitive(name, L"геймпад")) {
        return 4;
    }
    if (ContainsCaseInsensitive(name, L"airpods") || ContainsCaseInsensitive(name, L"buds") ||
        ContainsCaseInsensitive(name, L"head") || ContainsCaseInsensitive(name, L"audio") ||
        ContainsCaseInsensitive(name, L"hands-free") || ContainsCaseInsensitive(name, L"науш") ||
        ContainsCaseInsensitive(name, L"wh-") || ContainsCaseInsensitive(name, L"wf-") ||
        ContainsCaseInsensitive(name, L"jbl") || ContainsCaseInsensitive(name, L"sound") ||
        ContainsCaseInsensitive(name, L"beats") || ContainsCaseInsensitive(name, L"bose") ||
        ContainsCaseInsensitive(name, L"marshall") || ContainsCaseInsensitive(name, L"sennheiser") ||
        ContainsCaseInsensitive(name, L"hyperx") || ContainsCaseInsensitive(name, L"cloud") ||
        ContainsCaseInsensitive(cls, L"media") || ContainsCaseInsensitive(cls, L"audioendpoint")) {
        return 1;
    }
    return 0;
}

void CleanDeviceName(wchar_t* s) {
    if (!s || !s[0]) return;
    // Trim common noisy Bluetooth suffixes like "Hands-Free AG Audio" or "Stereo"
    const wchar_t* strip[] = {
        L" Hands-Free AG Audio", L" Hands-Free", L" Stereo", L" Avrcp Transport",
        L" Battery Service", L" (Bluetooth)"
    };
    for (const wchar_t* suf : strip) {
        size_t sl = wcslen(s);
        size_t tl = wcslen(suf);
        if (sl > tl && _wcsicmp(s + sl - tl, suf) == 0) {
            s[sl - tl] = 0;
        }
    }
}

void AddOrUpdate(WirelessBatterySnapshot& out, const wchar_t* rawName, int pct, uint8_t kind) {
    if (pct < 0 || pct > 100 || !rawName || !rawName[0]) return;
    wchar_t name[40] = {};
    wcsncpy_s(name, rawName, _TRUNCATE);
    CleanDeviceName(name);
    if (!name[0]) return;
    // Skip internal laptop ACPI battery nodes (already shown in Power tile)
    if (ContainsCaseInsensitive(name, L"microsoft acpi") ||
        ContainsCaseInsensitive(name, L"control method battery") ||
        ContainsCaseInsensitive(name, L"ac adapter") ||
        ContainsCaseInsensitive(name, L"battery #")) {
        return;
    }

    for (int i = 0; i < out.count; ++i) {
        if (_wcsicmp(out.items[i].name, name) == 0) {
            out.items[i].pct = pct;
            if (out.items[i].kind == 0) out.items[i].kind = kind;
            return;
        }
    }
    if (out.count >= 6) return;
    WirelessDeviceBattery& d = out.items[out.count++];
    wcsncpy_s(d.name, name, _TRUNCATE);
    d.pct = pct;
    d.kind = kind;
}

using XInputGetBatFn = DWORD(WINAPI*)(DWORD, BYTE, XINPUT_BATTERY_INFORMATION*);
} // namespace

void DeviceBatteryMonitor::ScanAll(WirelessBatterySnapshot& out) {
    out = {};

    // 1. SetupAPI DEVPKEY_Device_BatteryPercentage (Windows Bluetooth/HID wireless devices)
    HDEVINFO hDev = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (hDev != INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA did = {};
        did.cbSize = sizeof(did);
        for (DWORD idx = 0; SetupDiEnumDeviceInfo(hDev, idx, &did); ++idx) {
            DEVPROPTYPE pType = 0;
            BYTE batBuf[8] = {};
            DWORD reqSz = 0;
            if (!SetupDiGetDevicePropertyW(hDev, &did, &kPropBatteryPct, &pType, batBuf, sizeof(batBuf), &reqSz, 0)) {
                continue;
            }
            int pct = -1;
            if (pType == DEVPROP_TYPE_BYTE && reqSz >= 1) pct = batBuf[0];
            else if (pType == DEVPROP_TYPE_UINT32 && reqSz >= 4) pct = static_cast<int>(*reinterpret_cast<uint32_t*>(batBuf));
            else if (pType == DEVPROP_TYPE_INT32 && reqSz >= 4) pct = *reinterpret_cast<int32_t*>(batBuf);
            if (pct < 0 || pct > 100) continue;

            wchar_t nameBuf[128] = {};
            wchar_t clsBuf[48] = {};
            DEVPROPTYPE nt = 0;
            if (!SetupDiGetDevicePropertyW(hDev, &did, &kPropFriendlyName, &nt, reinterpret_cast<BYTE*>(nameBuf), sizeof(nameBuf), &reqSz, 0) || !nameBuf[0]) {
                if (!SetupDiGetDevicePropertyW(hDev, &did, &kPropName, &nt, reinterpret_cast<BYTE*>(nameBuf), sizeof(nameBuf), &reqSz, 0) || !nameBuf[0]) {
                    SetupDiGetDevicePropertyW(hDev, &did, &kPropDesc, &nt, reinterpret_cast<BYTE*>(nameBuf), sizeof(nameBuf), &reqSz, 0);
                }
            }
            SetupDiGetDevicePropertyW(hDev, &did, &kPropClass, &nt, reinterpret_cast<BYTE*>(clsBuf), sizeof(clsBuf), &reqSz, 0);
            uint8_t kind = GuessDeviceKind(nameBuf, clsBuf);
            AddOrUpdate(out, nameBuf, pct, kind);
        }
        SetupDiDestroyDeviceInfoList(hDev);
    }

    // 2. XInput wireless gamepads (dynamic LoadLibrary — works whether installed or not)
    HMODULE hXi = LoadLibraryW(L"xinput1_4.dll");
    if (!hXi) hXi = LoadLibraryW(L"xinput1_3.dll");
    if (hXi) {
        auto fnBat = reinterpret_cast<XInputGetBatFn>(GetProcAddress(hXi, "XInputGetBatteryInformation"));
        if (fnBat) {
            for (DWORD u = 0; u < 4; ++u) {
                XINPUT_BATTERY_INFORMATION bi = {};
                if (fnBat(u, BATTERY_DEVTYPE_GAMEPAD, &bi) == ERROR_SUCCESS &&
                    bi.BatteryType != BATTERY_TYPE_DISCONNECTED &&
                    bi.BatteryType != BATTERY_TYPE_WIRED &&
                    bi.BatteryType != BATTERY_TYPE_UNKNOWN) {
                    int pct = -1;
                    switch (bi.BatteryLevel) {
                    case BATTERY_LEVEL_EMPTY:  pct = 5; break;
                    case BATTERY_LEVEL_LOW:    pct = 25; break;
                    case BATTERY_LEVEL_MEDIUM: pct = 60; break;
                    case BATTERY_LEVEL_FULL:   pct = 100; break;
                    default: break;
                    }
                    if (pct >= 0) {
                        wchar_t nm[40] = {};
                        swprintf_s(nm, L"Xbox \u0433\u0435\u0439\u043c\u043f\u0430\u0434 #%lu", u + 1);
                        AddOrUpdate(out, nm, pct, 4);
                    }
                }
            }
        }
        FreeLibrary(hXi);
    }
}

int DeviceBatteryMonitor::ProbeCountOnce(WirelessBatterySnapshot* out) {
    WirelessBatterySnapshot snap;
    ScanAll(snap);
    if (out) *out = snap;
    return snap.count;
}

void DeviceBatteryMonitor::Start() {
    if (m_worker.joinable()) return;
    m_stop = false;
    m_worker = std::thread(&DeviceBatteryMonitor::WorkerLoop, this);
}

void DeviceBatteryMonitor::Shutdown() {
    {
        std::lock_guard<std::mutex> lock(m_cvMutex);
        m_stop = true;
        m_cv.notify_all();
    }
    if (m_worker.joinable()) m_worker.join();
}

void DeviceBatteryMonitor::RequestRefresh() {
    std::lock_guard<std::mutex> lock(m_cvMutex);
    m_refresh = true;
    m_cv.notify_one();
}

void DeviceBatteryMonitor::CopySnapshot(WirelessBatterySnapshot* out) const {
    if (!out) return;
    std::lock_guard<std::mutex> lock(m_dataMutex);
    *out = m_data;
}

void DeviceBatteryMonitor::WorkerLoop() {
    while (true) {
        WirelessBatterySnapshot fresh;
        ScanAll(fresh);
        {
            std::lock_guard<std::mutex> lock(m_dataMutex);
            m_data = fresh;
        }
        std::unique_lock<std::mutex> lock(m_cvMutex);
        m_cv.wait_for(lock, std::chrono::seconds(25), [this]() { return m_stop || m_refresh; });
        if (m_stop) break;
        m_refresh = false;
    }
}

} // namespace ds
