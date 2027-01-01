#pragma once
#include "types.h"
#include "t9_engine.h"

namespace ds {

enum class SettingsAction : int {
    None = 0,
    TogglePause,
    DisablePrecip,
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
    ToggleLayoutInd,
    ToggleSpeechBubbles,
    ToggleHolidays,
    SetChibi,
    RandomChibi,
    ToggleCursorHug,
    ToggleNotchMode,
    SetNotchStyle,
    SetNotchRimStyle,
    SetNotchSize,
    SetNotchWidth,
    SetNotchEar,
    SetNotchCorner,
    SetAutoCollapse,
    SetScrollAction,
    ToggleNotchAudioGlow,
    ToggleNotchSeconds,
    ToggleNotchDate,
    ToggleNotchSysMini,
    ToggleNotchWeatherMini,
    ToggleNotchMusicBar,
    ToggleNotchCapsDot,
    ToggleNotchChargeGlow,
    ToggleNotchBattery,
    ToggleNotchColor,
    ToggleNotchPin,
    ToggleNotchGear,
    ToggleNotchDndBadge,
    ToggleHoverExpand,
    ToggleClassicFigurines,
    ToggleDesktopIcons,
    EmptyTrash,
    LockPc,
    SetCompanionTab,
    SetNotchSubTab,
    // Tab 6: Windows Liquid Glass customization
    WinApplyIosPreset,
    WinResetDefaults,
    WinSetTaskbarGlass,
    WinToggleTransparency,
    WinToggleAppsDark,
    WinToggleSystemDark,
    WinToggleTitlebarAccent,
    WinSetAccentPreset,
    WinToggleTaskbarCenter,
    WinToggleTaskbarAutoHide,
    WinToggleTaskbarMinimal,
    WinToggleAnimations,
    WinToggleFastMenus,
    WinRestartExplorer,
    WinOpenColorsSettings,
    WinOpenWindhawk,
    WinCopyWindhawkGuide,
    // Tab 7: Custom macOS Wallpapers
    WallApply,
    WallToggleDarkMode,
    WallToggleAutoSeason,
    WallRestoreOriginal,
    WallOpenFolder,
    // Tab 8: 14 Desktop Widgets + Lock + Full Internal/External Styles + 5-Line Karaoke
    ToggleWidgets,
    ToggleWidgetsLock,
    ToggleWidgetItem,
    WidgetsEnableAll,
    WidgetsResetPos,
    SetWidgetMaterial,
    SetWidgetShadow,
    SetWidgetBorder,
    SetWidgetSize,
    SetWidgetOpacity,
    SetWidgetCorner,
    SetWidgetAccent,
    SetWidgetFontStyle,
    ToggleWidgetClock24h,
    ToggleWidgetSeconds,
    ToggleWidgetDate,
    ToggleWidgetCity,
    ToggleWidgetWeatherExtra,
    SetWidgetEqStyle,
    SetWidgetDotStyle,
    SetWidgetPaddingMode,
    ToggleWidgetHeader,
    ToggleWidgetBorderShine,
    ToggleDesktopLyrics,
    SetDesktopLyricsSize,
    SetWidgetSubTab,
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

    // Anti-aliased software 32-bit ARGB canvas helpers
    void EnsureCanvas(int w, int h);
    void ReleaseCanvas();
    void FillRectGrad(int x0, int y0, int x1, int y1, uint32_t colTop, uint32_t colBot);
    void DrawRadialGlow(float cx, float cy, float rx, float ry, uint8_t r, uint8_t g, uint8_t b, uint8_t maxA);
    void FillRRect(float x0, float y0, float x1, float y1, float rad,
                   uint32_t fillTop, uint32_t fillBot,
                   uint32_t borderTop, uint32_t borderBot, float borderW = 1.0f);
    void DrawAAEl(float cx, float cy, float rx, float ry, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void DrawAALine(float x0, float y0, float x1, float y1, float halfW, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void DrawChibiSprite(ChibiType type, float cx, float cy, float size, uint8_t alpha = 255);
    void DrawNavIcon(int idx, float cx, float cy, float sz, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void DrawWallpaperThumb(int idx, bool dark, int x0, int y0, int x1, int y1, bool active, bool hovered, uint8_t acR, uint8_t acG, uint8_t acB);
    void DrawSeasonEmblem(int seasonIdx, float cx, float cy, float sz, uint8_t a);
    void DrawThemePillArt(float x0, float y0, float x1, float y1, IslandTheme th, uint8_t opacityPct = 60, bool showPreviewClock = false);

    // High-level crafted controls
    void DrawControlPill(HDC hdc, int x0, int y0, int x1, int y1, const wchar_t* label,
                         bool active, bool hovered, float rad, uint8_t acR, uint8_t acG, uint8_t acB, bool tintLabel = false);
    void DrawToggleCard(HDC hdc, int x, int y, int w, const wchar_t* title, const wchar_t* desc,
                        bool on, SettingsAction act, int idx, uint8_t acR, uint8_t acG, uint8_t acB);
    void DrawStyleSwatch(HDC hdc, int x0, int y0, int x1, int y1, IslandTheme th, bool active, bool hovered, uint8_t acR, uint8_t acG, uint8_t acB);
    void DrawLiveIslandStage(HDC hdc, int x0, int y0, int x1, int y1);
    void DrawTextFit(HDC hdc, HFONT f, const wchar_t* text, int x0, int y0, int x1, int y1, COLORREF col, UINT flags);

    HWND m_hwnd = nullptr;
    HINSTANCE m_hInst = nullptr;
    AppSettings m_state = {};
    T9Engine* m_t9 = nullptr;
    bool m_isPerched = false;
    bool m_isAutostart = false;
    float m_dpi = 1.0f;
    int m_tab = 0; // 0=Осадки, 1=Остров, 2=Чёлка, 3=Персонажи/Питомцы, 4=Т9, 5=Система, 6=Жидкое стекло, 7=Обои macOS, 8=Виджеты и фон
    int m_notchSubTab = 0; // 0=Стиль, 1=Форма, 2=Опции
    int m_widgetSubTab = 0; // 0=Набор (14), 1=Внешний вид, 2=Внутри, 3=Караоке
    int m_glassSubTab = 0;
    bool m_searchFocused = false;
    wchar_t m_search[36] = L"";
    int m_hoverIdx = -1;
    int m_hitCount = 0;
    HitItem m_hits[112] = {};
    wchar_t m_updateStatus[96] = L"";

    HDC m_cvHdc = nullptr;
    HBITMAP m_cvBmp = nullptr;
    HBITMAP m_cvOldBmp = nullptr;
    uint32_t* m_cvPx = nullptr;
    int m_cvW = 0;
    int m_cvH = 0;

    HFONT m_fTitle = nullptr;
    HFONT m_fSub = nullptr;
    HFONT m_fTab = nullptr;
    HFONT m_fSec = nullptr;
    HFONT m_fBtn = nullptr;
    HFONT m_fSmall = nullptr;
    HFONT m_fClock = nullptr;

    SettingsActionCb m_cb = nullptr;
    void* m_cbCtx = nullptr;
};

} // namespace ds
