#pragma once
#include "types.h"
#include "t9_engine.h"

namespace ds {

enum class SettingsAction : int {
    None = 0,
    TogglePause,
    PlowNow,
    ClearScreen,
    SetSeason,
    SetDensity,
    SetThreshold,
    SetFps,
    SetWeatherOverride,
    ToggleOverMax,
    ToggleHideFullscreen,
    ToggleLiveWeather,
    ToggleIsland,
    ToggleIslandPin,
    SetOpacity,
    SetTheme,
    ToggleLyrics,
    ToggleAdaptiveGlass,
    ToggleVinyl,
    ToggleMusicViz,
    ToggleExtendedEq,
    ToggleNightTint,
    RandomTheme,
    ToggleMiniEq,
    ToggleLayoutInd,
    ToggleSpeechBubbles,
    ToggleHolidays,
    SetChibi,
    RandomChibi,
    TogglePerch,
    TriggerGuest,
    ToggleT9,
    T9RemoveWord,
    T9ResetDict,
    T9AddSampleShortcut,
    SetProfile,
    ToggleLowBatAlert,
    ToggleBreakReminder,
    CycleBreakMin,
    ToggleUptimeCurrency,
    ToggleHotkeys,
    ToggleAutostart,
    ExportData,
    ImportData,
    CheckUpdates,
    ExitApp
};

using SettingsActionCb = void(*)(void* ctx, SettingsAction action, int value);

class SettingsWindow {
public:
    void OpenOrFocus(HINSTANCE hInst, HWND owner, AppSettings* settings,
                     bool isPerched, bool isAutostart, float dpiScale,
                     T9Engine* t9Ref, SettingsActionCb cb, void* cbCtx);
    void Sync(const AppSettings& settings, bool isPerched, bool isAutostart);
    void SetUpdateStatus(const wchar_t* status);
    void Close();
    bool IsOpen() const { return m_hwnd != nullptr; }
    HWND Hwnd() const { return m_hwnd; }

private:
    struct HitItem {
        RECT rc = {};
        SettingsAction act = SettingsAction::None;
        int val = 0;
        int tabSwitch = -1;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMsg(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void Paint(HDC hdc);
    void AddHit(int x0, int y0, int x1, int y1, SettingsAction act, int val = 0, int tabSw = -1);
    void DrawPill(HDC hdc, int x0, int y0, int x1, int y1, const wchar_t* label,
                  bool active, bool hovered, int rad, COLORREF accent, bool isAccentText = false);
    void DrawToggleRow(HDC hdc, int x, int y, int w, const wchar_t* title, const wchar_t* desc,
                       bool on, SettingsAction act, int idx);
    void DrawStylePreview(HDC hdc, int x0, int y0, int x1, int y1, IslandTheme th, bool active, bool hovered);

    HWND m_hwnd = nullptr;
    HINSTANCE m_hInst = nullptr;
    AppSettings m_state = {};
    T9Engine* m_t9 = nullptr;
    bool m_isPerched = false;
    bool m_isAutostart = false;
    float m_dpi = 1.0f;
    int m_tab = 0; // 0=Осадки, 1=Остров, 2=Персонажи, 3=Т9, 4=Система
    int m_hoverIdx = -1;
    int m_hitCount = 0;
    HitItem m_hits[72] = {};
    wchar_t m_updateStatus[96] = L"";

    HFONT m_fTitle = nullptr;
    HFONT m_fSub = nullptr;
    HFONT m_fTab = nullptr;
    HFONT m_fSec = nullptr;
    HFONT m_fBtn = nullptr;
    HFONT m_fSmall = nullptr;

    SettingsActionCb m_cb = nullptr;
    void* m_cbCtx = nullptr;
};

} // namespace ds
