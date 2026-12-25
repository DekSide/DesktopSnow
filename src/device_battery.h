#pragma once
#include "types.h"
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <thread>

namespace ds {

struct WirelessDeviceBattery {
    wchar_t name[40] = {};
    int pct = -1;          // 0..100
    uint8_t kind = 0;      // 0=generic, 1=headphones, 2=mouse, 3=keyboard, 4=gamepad
};

struct WirelessBatterySnapshot {
    WirelessDeviceBattery items[6] = {};
    int count = 0;
};

class DeviceBatteryMonitor {
public:
    DeviceBatteryMonitor() = default;
    ~DeviceBatteryMonitor() { Shutdown(); }

    void Start();
    void Shutdown();
    void RequestRefresh();
    void CopySnapshot(WirelessBatterySnapshot* out) const;

    static int ProbeCountOnce(WirelessBatterySnapshot* out);

private:
    void WorkerLoop();
    static void ScanAll(WirelessBatterySnapshot& out);

    mutable std::mutex m_dataMutex;
    WirelessBatterySnapshot m_data = {};

    std::mutex m_cvMutex;
    std::condition_variable m_cv;
    bool m_refresh = false;
    bool m_stop = false;
    std::thread m_worker;
};

} // namespace ds
