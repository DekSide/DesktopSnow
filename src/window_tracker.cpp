#include "window_tracker.h"
#include <dwmapi.h>
#include <string.h>

namespace ds {

namespace {
WindowTracker* g_trackerInstance = nullptr;

bool StrEqualsW(const wchar_t* a, const wchar_t* b) {
    return lstrcmpW(a, b) == 0;
}

bool IsIgnoredWindowClass(const wchar_t* cls) {
    static const wchar_t* kIgnored[] = {
        L"Progman",
        L"WorkerW",
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"DV2ControlHost",
        L"Windows.UI.Core.CoreWindow",
        L"tooltips_class32",
        L"SysShadow",
        L"IME",
        L"MSCTFIME UI",
        L"MsgrIMEWindowClass",
        L"TaskListThumbnailWnd",
        L"NotifyIconOverflowWindow",
        L"TopLevelWindowForOverflowXamlIsland",
        L"ForegroundStaging",
        L"Shell_Dim",
        L"EdgeUiInputTopWndClass",
        L"EdgeUiInputWndClass",
        L"Shell_InputSwitchTopLevelWindow",
        L"Xaml_WindowedPopupClass",
        L"DummyDWMListenerWindow",
        L"ApplicationManager_DesktopShellWindow",
        L"Ghost"
    };
    for (int i = 0; i < static_cast<int>(sizeof(kIgnored) / sizeof(kIgnored[0])); ++i) {
        if (StrEqualsW(cls, kIgnored[i])) return true;
    }
    return false;
}

bool GetRealWindowRect(HWND hwnd, RECT* outRect) {
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, outRect, sizeof(RECT)))) {
        return true;
    }
    return GetWindowRect(hwnd, outRect) != FALSE;
}
} // namespace

void WindowTracker::Init(HWND overlayHwnd) {
    m_overlayHwnd = overlayHwnd;
    m_ownPid = GetCurrentProcessId();
    g_trackerInstance = this;
    UpdateMonitorMetrics(overlayHwnd);

    m_hookMoveSize = SetWinEventHook(
        EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND,
        nullptr, WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    m_hookForeground = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        nullptr, WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    m_hookMinimize = SetWinEventHook(
        EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND,
        nullptr, WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    m_hookObject = SetWinEventHook(
        EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE,
        nullptr, WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    m_hookLocation = SetWinEventHook(
        EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE,
        nullptr, WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    m_needsRefresh = true;
}

void WindowTracker::Shutdown() {
    if (m_hookMoveSize) { UnhookWinEvent(m_hookMoveSize); m_hookMoveSize = nullptr; }
    if (m_hookForeground) { UnhookWinEvent(m_hookForeground); m_hookForeground = nullptr; }
    if (m_hookMinimize) { UnhookWinEvent(m_hookMinimize); m_hookMinimize = nullptr; }
    if (m_hookObject) { UnhookWinEvent(m_hookObject); m_hookObject = nullptr; }
    if (m_hookLocation) { UnhookWinEvent(m_hookLocation); m_hookLocation = nullptr; }
    g_trackerInstance = nullptr;
}

void WindowTracker::UpdateMonitorMetrics(HWND overlayHwnd) {
    POINT ptOrigin = { 0, 0 };
    HMONITOR hMon = MonitorFromPoint(ptOrigin, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        m_monLeft = mi.rcMonitor.left;
        m_monTop = mi.rcMonitor.top;
        m_screenW = mi.rcMonitor.right - mi.rcMonitor.left;
        m_screenH = mi.rcMonitor.bottom - mi.rcMonitor.top;
        m_workW = mi.rcWork.right - mi.rcWork.left;
        m_workH = mi.rcWork.bottom - mi.rcWork.top;
        m_groundY = mi.rcWork.bottom - mi.rcMonitor.top;
        if (m_groundY <= 0 || m_groundY > m_screenH) {
            m_groundY = m_screenH;
        }
    } else {
        m_monLeft = 0;
        m_monTop = 0;
        m_screenW = GetSystemMetrics(SM_CXSCREEN);
        m_screenH = GetSystemMetrics(SM_CYSCREEN);
        m_workW = m_screenW;
        m_workH = m_screenH;
        m_groundY = m_screenH;
    }

    UINT dpi = 96;
    if (overlayHwnd) {
        dpi = GetDpiForWindow(overlayHwnd);
    } else {
        dpi = GetDpiForSystem();
    }
    if (dpi < 96) dpi = 96;
    m_dpiScale = static_cast<float>(dpi) / 96.0f;
    m_needsRefresh = true;
}

void CALLBACK WindowTracker::WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                          LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!g_trackerInstance) return;
    if (event == EVENT_SYSTEM_MOVESIZESTART) {
        g_trackerInstance->m_isDragging = true;
        g_trackerInstance->m_needsRefresh = true;
        return;
    }
    if (event == EVENT_SYSTEM_MOVESIZEEND) {
        g_trackerInstance->m_isDragging = false;
        g_trackerInstance->m_needsRefresh = true;
        return;
    }
    if (event == EVENT_SYSTEM_FOREGROUND ||
        event == EVENT_SYSTEM_MINIMIZESTART ||
        event == EVENT_SYSTEM_MINIMIZEEND) {
        g_trackerInstance->m_needsRefresh = true;
        return;
    }
    if (idObject == OBJID_WINDOW && idChild == CHILDID_SELF && hwnd != nullptr) {
        if (event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_HIDE ||
            event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_LOCATIONCHANGE) {
            g_trackerInstance->m_needsRefresh = true;
        }
    }
}

BOOL CALLBACK WindowTracker::EnumWindowsCallback(HWND hwnd, LPARAM lParam) {
    auto* self = reinterpret_cast<WindowTracker*>(lParam);
    if (self->m_tmpStopEnum || self->m_count >= kMaxWindows) {
        return FALSE;
    }
    if (hwnd == self->m_overlayHwnd) return TRUE;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == self->m_ownPid) return TRUE;

    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_LAYERED) && (exStyle & WS_EX_TRANSPARENT)) {
        return TRUE; // Click-through overlay
    }
    if (exStyle & WS_EX_LAYERED) {
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags)) {
            if ((flags & LWA_ALPHA) && alpha < 20) return TRUE;
        }
    }

    int cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return TRUE;
    }

    wchar_t cls[96] = {};
    if (GetClassNameW(hwnd, cls, 96) > 0 && IsIgnoredWindowClass(cls)) {
        return TRUE;
    }

    RECT rc = {};
    if (!GetRealWindowRect(hwnd, &rc)) return TRUE;

    // Convert to overlay-local physical coordinates
    rc.left   -= self->m_monLeft;
    rc.top    -= self->m_monTop;
    rc.right  -= self->m_monLeft;
    rc.bottom -= self->m_monTop;

    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int minW = static_cast<int>(50.0f * self->m_dpiScale);
    int minH = static_cast<int>(28.0f * self->m_dpiScale);
    if (w < minW || h < minH) return TRUE;

    // Must intersect our monitor bounds
    if (rc.right <= 0 || rc.left >= self->m_screenW ||
        rc.bottom <= 0 || rc.top >= self->m_screenH) {
        return TRUE;
    }

    // Check fullscreen foreground app (covering whole monitor including taskbar; 6px tolerance for DPI rounding on laptops)
    if (rc.left <= 6 && rc.top <= 6 &&
        rc.right >= self->m_screenW - 6 && rc.bottom >= self->m_screenH - 6) {
        if (self->m_tmpHideFullscreen && hwnd == self->m_tmpForeground) {
            self->m_fullscreenActive = true;
            self->m_tmpStopEnum = true;
            return FALSE;
        }
    }

    // Skip popup tool windows with WS_EX_NOACTIVATE unless they have a real caption
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_CHILD) || !IsWindowEnabled(hwnd)) {
        return TRUE;
    }
    if ((exStyle & WS_EX_TOOLWINDOW) && (exStyle & WS_EX_NOACTIVATE) && !(style & WS_CAPTION)) {
        return TRUE;
    }

    // Check if maximized or effectively covering the work area
    bool isMaximized = (IsZoomed(hwnd) != FALSE) ||
                       (w >= (self->m_workW * 92) / 100 && h >= (self->m_workH * 92) / 100);

    if (isMaximized && self->m_tmpSnowOverMax) {
        // Snow passes over maximized windows, BUT windows behind this maximized window are hidden!
        self->m_tmpStopEnum = true;
        return FALSE;
    }

    int rawLeft = rc.left;

    // Clamp to overlay bounds for clean collision
    if (rc.left < 0) rc.left = 0;
    if (rc.top < 0) rc.top = 0;
    if (rc.right > self->m_screenW) rc.right = self->m_screenW;
    if (rc.bottom > self->m_screenH) rc.bottom = self->m_screenH;

    TrackedWindow& tw = self->m_windows[self->m_count++];
    tw.hwnd = hwnd;
    tw.rect = rc;
    tw.rawLeft = rawLeft;
    tw.isForeground = (hwnd == self->m_tmpForeground);
    return TRUE;
}

bool WindowTracker::Update(uint64_t nowMs, bool snowOverMaximized, bool hideInFullscreen) {
    uint64_t interval = (m_isDragging || nowMs < m_fastPollUntilMs) ? 25 : 140;
    if (!m_needsRefresh && (nowMs - m_lastPollMs) < interval) {
        return false;
    }
    if (m_needsRefresh && (nowMs - m_lastPollMs) < 20) {
        return false; // Rate-limit rapid WinEvent bursts to <= 50 Hz
    }

    m_needsRefresh = false;
    m_lastPollMs = nowMs;

    m_prevCount = m_count;
    if (m_prevCount > 0) {
        memcpy(m_prevSnapshot, m_windows, sizeof(TrackedWindow) * m_prevCount);
    }

    m_count = 0;
    m_fullscreenActive = false;
    m_tmpSnowOverMax = snowOverMaximized;
    m_tmpHideFullscreen = hideInFullscreen;
    m_tmpForeground = GetForegroundWindow();
    m_tmpStopEnum = false;

    EnumWindows(EnumWindowsCallback, reinterpret_cast<LPARAM>(this));

    bool changed = (m_count != m_prevCount) ||
                   (m_count > 0 && memcmp(m_windows, m_prevSnapshot, sizeof(TrackedWindow) * m_count) != 0);
    if (changed) {
        m_fastPollUntilMs = nowMs + 350;
    }
    return changed;
}

} // namespace ds
