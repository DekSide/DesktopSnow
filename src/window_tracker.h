#pragma once
#include "types.h"

namespace ds {

class WindowTracker {
public:
    void Init(HWND overlayHwnd);
    void Shutdown();

    void UpdateMonitorMetrics(HWND overlayHwnd);
    void MarkDirty() { m_needsRefresh = true; }
    void SetDraggingWindow(bool dragging) { m_isDragging = dragging; }

    // Polls windows only when dirty, dragging, or interval elapsed.
    // Returns true if the window list/bounds changed since last snapshot.
    bool Update(uint64_t nowMs, bool snowOverMaximized, bool hideInFullscreen);

    int WindowCount() const { return m_count; }
    const TrackedWindow* Windows() const { return m_windows; }

    int ScreenWidth() const { return m_screenW; }
    int ScreenHeight() const { return m_screenH; }
    int MonitorLeft() const { return m_monLeft; }
    int MonitorTop() const { return m_monTop; }
    int GroundY() const { return m_groundY; }
    float DpiScale() const { return m_dpiScale; }
    bool IsFullscreenAppActive() const { return m_fullscreenActive; }
    bool IsDragging() const { return m_isDragging; }

private:
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                      LONG idObject, LONG idChild, DWORD dwEventThread, DWORD dwmsEventTime);
    static BOOL CALLBACK EnumWindowsCallback(HWND hwnd, LPARAM lParam);

    HWND m_overlayHwnd = nullptr;
    DWORD m_ownPid = 0;

    int m_monLeft = 0;
    int m_monTop = 0;
    int m_screenW = 1920;
    int m_screenH = 1080;
    int m_workW = 1920;
    int m_workH = 1040;
    int m_groundY = 1040;
    float m_dpiScale = 1.0f;

    TrackedWindow m_windows[kMaxWindows] = {};
    int m_count = 0;

    TrackedWindow m_prevSnapshot[kMaxWindows] = {};
    int m_prevCount = 0;

    bool m_fullscreenActive = false;
    bool m_needsRefresh = true;
    bool m_isDragging = false;
    uint64_t m_lastPollMs = 0;
    uint64_t m_fastPollUntilMs = 0;

    HWINEVENTHOOK m_hookMoveSize = nullptr;
    HWINEVENTHOOK m_hookForeground = nullptr;
    HWINEVENTHOOK m_hookMinimize = nullptr;
    HWINEVENTHOOK m_hookObject = nullptr;
    HWINEVENTHOOK m_hookLocation = nullptr;

    // Temporary fields during EnumWindows
    bool m_tmpSnowOverMax = true;
    bool m_tmpHideFullscreen = true;
    HWND m_tmpForeground = nullptr;
    bool m_tmpStopEnum = false;
};

} // namespace ds
