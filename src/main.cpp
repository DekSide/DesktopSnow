#include "types.h"
#include "version.h"
#include "window_tracker.h"
#include "snow_sim.h"
#include "renderer.h"
#include "audio_monitor.h"
#include "hw_monitor.h"
#include "media_session.h"
#include "weather_service.h"
#include "device_battery.h"
#include "global_t9.h"
#include "settings_wnd.h"
#include "win_theme.h"
#include "desktop_widgets.h"
#include "dynamic_island.h"
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <psapi.h>
#include <winhttp.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "comdlg32.lib")

namespace {

constexpr wchar_t kWndClassName[] = L"DesktopSnowOverlayClass";
constexpr wchar_t kRegSettingsKey[] = L"Software\\DesktopSnow";
constexpr wchar_t kRegRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRegRunValue[] = L"DesktopSnow";
constexpr UINT kTrayIconId = 1001;
constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT WM_APP_RATE_READY = WM_APP + 2;
constexpr UINT WM_APP_UPDATE_STATUS = WM_APP + 3;

enum MenuId : UINT {
    ID_TRAY_SETTINGS = 2000,
    ID_TRAY_PAUSE = 2001,
    ID_PROFILE_CUSTOM = 2090,
    ID_PROFILE_WORK,
    ID_PROFILE_GAME,
    ID_PROFILE_CHILL,
    ID_TRAY_PLOW_NOW,
    ID_TRAY_CLEAR,
    ID_SEASON_WINTER,
    ID_SEASON_SPRING,
    ID_SEASON_SUMMER,
    ID_SEASON_AUTUMN,
    ID_CHIBI_SPIDERMAN,
    ID_CHIBI_DEADPOOL,
    ID_CHIBI_MOONKNIGHT,
    ID_CHIBI_HOMELANDER,
    ID_CHIBI_SCORPION,
    ID_CHIBI_SUBZERO,
    ID_CHIBI_OMEN,
    ID_CHIBI_GEKKO,
    ID_CHIBI_BATMAN,
    ID_CHIBI_IRONMAN,
    ID_CHIBI_VENOM,
    ID_CHIBI_GOJO,
    ID_CHIBI_NARUTO,
    ID_CHIBI_JETT,
    ID_CHIBI_NOOBSAIBOT,
    ID_CHIBI_PIKACHU,
    ID_CHIBI_CLAUDE,
    ID_CHIBI_GPT,
    ID_CHIBI_GEMINI,
    ID_DET_BASE,
    ID_DET_LAST = ID_DET_BASE + ds::kChibiCount - 1,
    ID_TOGGLE_T9,
    ID_OPACITY_15,
    ID_OPACITY_28,
    ID_OPACITY_45,
    ID_OPACITY_65,
    ID_DENSITY_LIGHT,
    ID_DENSITY_MEDIUM,
    ID_DENSITY_HEAVY,
    ID_THRESH_LOW,
    ID_THRESH_MED,
    ID_THRESH_HIGH,
    ID_FPS_24,
    ID_FPS_30,
    ID_FPS_60,
    ID_TOGGLE_OVER_MAX,
    ID_TOGGLE_HIDE_FULLSCREEN,
    ID_TOGGLE_ISLAND,
    ID_TOGGLE_ISLAND_PIN,
    ID_TOGGLE_ISLAND_LYRICS,
    ID_TOGGLE_LIVE_WEATHER,
    ID_TOGGLE_ADAPTIVE_GLASS,
    ID_TOGGLE_VINYL,
    ID_THEME_AUTO,
    ID_THEME_LIQUID,
    ID_THEME_FROST,
    ID_THEME_SAKURA,
    ID_THEME_EMERALD,
    ID_THEME_AUTUMN,
    ID_THEME_CYBER,
    ID_THEME_OBSIDIAN,
    ID_TOGGLE_HOTKEYS,
    ID_TOGGLE_PERCH,
    ID_TRIGGER_GUEST,
    ID_TOGGLE_AUTOSTART,
    ID_TRAY_EXIT
};

enum HotkeyId : int {
    ID_HOTKEY_PAUSE  = 3001,
    ID_HOTKEY_SEASON = 3002,
    ID_HOTKEY_ISLAND = 3003,
    ID_HOTKEY_PLOW   = 3004,
    ID_HOTKEY_PERCH  = 3005
};

void SyncHotkeys(HWND hwnd, bool enable) {
    if (!hwnd) return;
    for (int id = ID_HOTKEY_PAUSE; id <= ID_HOTKEY_PERCH; ++id) {
        UnregisterHotKey(hwnd, id);
    }
    if (!enable) return;
    const UINT mods = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;
    RegisterHotKey(hwnd, ID_HOTKEY_PAUSE,  mods, 'S');
    RegisterHotKey(hwnd, ID_HOTKEY_SEASON, mods, 'W');
    RegisterHotKey(hwnd, ID_HOTKEY_ISLAND, mods, 'D');
    RegisterHotKey(hwnd, ID_HOTKEY_PLOW,   mods, 'P');
    RegisterHotKey(hwnd, ID_HOTKEY_PERCH,  mods, 'C');
}

struct AppState {
    HWND hwnd = nullptr;
    HICON hTrayIcon = nullptr;
    UINT msgTaskbarCreated = 0;
    ds::AppSettings settings = {};
    ds::WindowTracker tracker;
    ds::SnowSim sim;
    ds::DesktopWidgets widgets;
    ds::Renderer renderer;
    ds::AudioMonitor audio;
    ds::HwMonitor hw;
    ds::MediaSessionMonitor media;
    ds::WeatherService weather;
    ds::DeviceBatteryMonitor battery;
    ds::GlobalT9Hook globalT9;
    ds::SettingsWindow settingsWnd;
    ds::DynamicIsland island;
    DWORD lastInputTick = 0;
    bool hasLastInputTick = false;
    int prevWinCount = 0;
    HWND prevFgHwnd = nullptr;
    RECT prevFgRect = {};
    int lastDragDx = 0;
    int shakeReversals = 0;
    uint64_t lastShakeMs = 0;
    bool hiddenByFullscreen = false;
    bool quitRequested = false;
    bool timerNeedsReset = true;
};

AppState* g_app = nullptr;

void LoadSettings(ds::AppSettings& s) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegSettingsKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return;
    }
    auto readDword = [&](const wchar_t* name, DWORD defVal) -> DWORD {
        DWORD val = defVal;
        DWORD sz = sizeof(val);
        DWORD type = 0;
        if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<BYTE*>(&val), &sz) == ERROR_SUCCESS &&
            type == REG_DWORD) {
            return val;
        }
        return defVal;
    };
    auto readStr = [&](const wchar_t* name, wchar_t* dst, DWORD capChars) {
        DWORD type = 0;
        wchar_t tmp[128] = {};
        DWORD tmpSz = sizeof(tmp);
        if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<BYTE*>(tmp), &tmpSz) == ERROR_SUCCESS &&
            type == REG_SZ && tmp[0]) {
            lstrcpynW(dst, tmp, static_cast<int>(capChars));
        }
    };
    auto readFloatStr = [&](const wchar_t* name, float& val) {
        wchar_t buf[32] = {};
        readStr(name, buf, 32);
        if (buf[0]) {
            wchar_t* endP = nullptr;
            double v = wcstod(buf, &endP);
            if (endP && endP != buf) val = static_cast<float>(v);
        }
    };

    s.paused = readDword(L"Paused", 0) != 0;
    s.snowOverMaximized = readDword(L"SnowOverMaximized", 1) != 0;
    s.hideInFullscreen = readDword(L"HideInFullscreen", 1) != 0;
    s.islandEnabled = readDword(L"IslandEnabled", 1) != 0;
    s.islandPinnedTop = readDword(L"IslandPinnedTop", 0) != 0;
    s.showLyricsOnPill = readDword(L"ShowLyricsOnPill", 1) != 0;
    s.liveWeatherSync = readDword(L"LiveWeatherSync", 0) != 0;
    s.adaptiveCoverGlass = readDword(L"AdaptiveCoverGlass", 1) != 0;
    s.vinylMode = readDword(L"VinylMode", 0) != 0;
    s.hotkeysEnabled = readDword(L"HotkeysEnabled", 1) != 0;
    s.pomodoroMinutes = ds::ClampInt(static_cast<int>(readDword(L"PomodoroMinutes", 25)), 1, 90);
    s.islandOpacity = ds::ClampInt(static_cast<int>(readDword(L"IslandOpacity", 100)), 10, 100);
    s.theme = static_cast<ds::IslandTheme>(ds::ClampInt(static_cast<int>(readDword(L"IslandTheme", static_cast<DWORD>(ds::IslandTheme::Obsidian))), 0, ds::kThemeCount - 1));
    s.chibi = static_cast<ds::ChibiType>(ds::ClampInt(static_cast<int>(readDword(L"Chibi", 0)), 0, ds::kChibiCount - 1));
    s.t9Enabled = readDword(L"T9Enabled", 0) != 0;
    s.showLayoutCapsInd = readDword(L"ShowLayoutCapsInd", 1) != 0;
    s.lowBatteryAlert = readDword(L"LowBatteryAlert", 1) != 0;
    s.breakReminderEnabled = readDword(L"BreakReminderEnabled", 0) != 0;
    s.breakReminderMin = ds::ClampInt(static_cast<int>(readDword(L"BreakReminderMin", 45)), 15, 120);
    s.showMiniEqEdge = readDword(L"ShowMiniEqEdge", 1) != 0;
    s.holidayEasterEggs = readDword(L"HolidayEasterEggs", 1) != 0;
    s.chibiSpeechBubbles = readDword(L"ChibiSpeechBubbles", 1) != 0;
    s.showUptimeCurrency = readDword(L"ShowUptimeCurrency", 1) != 0;
    s.musicVisualizerEnabled = readDword(L"MusicVisualizerEnabled", 1) != 0;
    s.extendedEqEnabled = readDword(L"ExtendedEqEnabled", 0) != 0;
    s.nightTintEnabled = readDword(L"NightTintEnabled", 0) != 0;
    s.usdRubRate = static_cast<float>(readDword(L"UsdRubRateX100", 0)) / 100.0f;
    s.usdRubPrevRate = static_cast<float>(readDword(L"UsdRubPrevX100", 0)) / 100.0f;
    s.usdRubLastDay = static_cast<int>(readDword(L"UsdRubLastDay", 0));
    s.focusTodayDay = static_cast<int>(readDword(L"FocusTodayDay", 0));
    s.focusTodayCycles = static_cast<int>(readDword(L"FocusTodayCycles", 0));
    s.focusTodayMinutes = static_cast<int>(readDword(L"FocusTodayMinutes", 0));
    for (int i = 0; i < ds::kChibiCount; ++i) {
        wchar_t kXp[24] = {}, kMn[24] = {};
        swprintf_s(kXp, L"ChibiXp_%d", i);
        swprintf_s(kMn, L"ChibiMin_%d", i);
        s.heroXp[i] = ds::ClampInt(static_cast<int>(readDword(kXp, 0)), 0, 100000);
        s.heroMin[i] = ds::ClampInt(static_cast<int>(readDword(kMn, 0)), 0, 10000000);
    }
    {
        int curIdx = ds::ClampInt(static_cast<int>(s.chibi), 0, ds::kChibiCount - 1);
        s.chibiFriendshipXp = s.heroXp[curIdx];
        s.chibiCompanionMinutes = s.heroMin[curIdx];
    }
    s.cursorHugEnabled = readDword(L"CursorHugEnabled", 1) != 0;
    s.notchMode = readDword(L"NotchMode", 0) != 0;
    s.notchStyle = ds::ClampInt(static_cast<int>(readDword(L"NotchStyle", 0)), 0, 9);
    s.notchRimStyle = ds::ClampInt(static_cast<int>(readDword(L"NotchRimStyle", 0)), 0, 9);
    s.notchSize = ds::ClampInt(static_cast<int>(readDword(L"NotchSize", 1)), 0, 2);
    s.notchWidthPreset = ds::ClampInt(static_cast<int>(readDword(L"NotchWidthPreset", 1)), 0, 2);
    s.notchEarStyle = ds::ClampInt(static_cast<int>(readDword(L"NotchEarStyle", 1)), 0, 3);
    s.notchCornerStyle = ds::ClampInt(static_cast<int>(readDword(L"NotchCornerStyle", 1)), 0, 2);
    s.notchAudioGlow = readDword(L"NotchAudioGlow", 1) != 0;
    s.notchShowSeconds = readDword(L"NotchShowSeconds", 0) != 0;
    s.notchShowDate = readDword(L"NotchShowDate", 0) != 0;
    s.notchShowSysMini = readDword(L"NotchShowSysMini", 0) != 0;
    s.notchShowWeatherMini = readDword(L"NotchShowWeatherMini", 0) != 0;
    s.notchShowMusicBar = readDword(L"NotchShowMusicBar", 1) != 0;
    s.notchShowCapsDot = readDword(L"NotchShowCapsDot", 1) != 0;
    s.notchChargeGlow = readDword(L"NotchChargeGlow", 1) != 0;
    s.autoCollapseSec = ds::ClampInt(static_cast<int>(readDword(L"AutoCollapseSec", 0)), 0, 60);
    s.scrollAction = ds::ClampInt(static_cast<int>(readDword(L"ScrollAction", 0)), 0, 2);
    s.companionTabMode = ds::ClampInt(static_cast<int>(readDword(L"CompanionTabMode", 0)), 0, 1);
    s.notchShowBattery = readDword(L"NotchShowBattery", 1) != 0;
    s.notchShowColorBtn = readDword(L"NotchShowColorBtn", 1) != 0;
    s.notchShowPinBtn = readDword(L"NotchShowPinBtn", 1) != 0;
    s.notchShowGearBtn = readDword(L"NotchShowGearBtn", 1) != 0;
    s.notchShowDndBadge = readDword(L"NotchShowDndBadge", 1) != 0;
    s.hoverExpandEnabled = readDword(L"HoverExpandEnabled", 0) != 0;
    s.useClassicFigurines = readDword(L"UseClassicFigurines", 0) != 0;
    s.winAccentPreset = ds::ClampInt(static_cast<int>(readDword(L"WinAccentPreset", 0)), 0, ds::kWinAccentCount - 1);
    s.wallDarkMode = readDword(L"WallDarkMode", 1) != 0;
    s.wallAutoSeason = readDword(L"WallAutoSeason", 0) != 0;
    s.wallCurrentIdx = static_cast<int>(readDword(L"WallCurrentIdx", 0xFFFFFFFFu));
    readStr(L"OrigWallpaperPath", s.origWallpaperPath, MAX_PATH);
    s.widgetsEnabled = readDword(L"WidgetsEnabled", 0) != 0;
    s.widgetsLocked = readDword(L"WidgetsLocked", 0) != 0;
    s.widgetMask = readDword(L"WidgetMask", 0x0FFFu);
    s.widgetMaterial = ds::ClampInt(static_cast<int>(readDword(L"WidgetMaterial", 0)), 0, 7);
    s.widgetShadow = ds::ClampInt(static_cast<int>(readDword(L"WidgetShadow", 1)), 0, 2);
    s.widgetBorder = ds::ClampInt(static_cast<int>(readDword(L"WidgetBorder", 1)), 0, 2);
    s.widgetSizePct = ds::ClampInt(static_cast<int>(readDword(L"WidgetSizePct", 100)), 80, 125);
    s.widgetOpacityPct = ds::ClampInt(static_cast<int>(readDword(L"WidgetOpacityPct", 88)), 35, 100);
    s.widgetCornerStyle = ds::ClampInt(static_cast<int>(readDword(L"WidgetCornerStyle", 1)), 0, 2);
    s.widgetAccentPreset = ds::ClampInt(static_cast<int>(readDword(L"WidgetAccentPreset", 0)), 0, 5);
    s.widgetFontStyle = ds::ClampInt(static_cast<int>(readDword(L"WidgetFontStyle", 0)), 0, 3);
    s.widgetClock24h = readDword(L"WidgetClock24h", 1) != 0;
    s.widgetShowSeconds = readDword(L"WidgetShowSeconds", 1) != 0;
    s.widgetShowDate = readDword(L"WidgetShowDate", 1) != 0;
    s.widgetShowCity = readDword(L"WidgetShowCity", 1) != 0;
    s.widgetShowWeatherExtra = readDword(L"WidgetShowWeatherExtra", 1) != 0;
    s.widgetEqStyle = ds::ClampInt(static_cast<int>(readDword(L"WidgetEqStyle", 0)), 0, 2);
    s.widgetDotStyle = ds::ClampInt(static_cast<int>(readDword(L"WidgetDotStyle", 0)), 0, 2);
    s.widgetPaddingMode = ds::ClampInt(static_cast<int>(readDword(L"WidgetPaddingMode", 1)), 0, 2);
    s.widgetShowHeader = readDword(L"WidgetShowHeader", 1) != 0;
    s.widgetShowBorderShine = readDword(L"WidgetShowBorderShine", 1) != 0;
    s.desktopLyricsEnabled = readDword(L"DesktopLyricsEnabled", 0) != 0;
    s.desktopLyricsSize = ds::ClampInt(static_cast<int>(readDword(L"DesktopLyricsSize", 1)), 0, 2);
    s.profile = static_cast<ds::AppProfile>(ds::ClampInt(static_cast<int>(readDword(L"Profile", 0)), 0, 3));
    s.weatherOverride = static_cast<ds::WeatherOverride>(ds::ClampInt(static_cast<int>(readDword(L"WeatherOverride", 0)), 0, ds::kWeatherOverrideCount - 1));
    s.lyricOffsetMs = ds::ClampInt(static_cast<int>(readDword(L"LyricOffsetMs", 3000)) - 3000, -3000, 3000);
    s.season = static_cast<ds::Season>(ds::ClampInt(static_cast<int>(readDword(L"Season", 0)), 0, 3));
    s.density = static_cast<ds::SnowDensity>(ds::ClampInt(static_cast<int>(readDword(L"Density", 1)), 0, 2));
    s.threshold = static_cast<ds::PlowThreshold>(ds::ClampInt(static_cast<int>(readDword(L"Threshold", 1)), 0, 2));
    DWORD fps = readDword(L"TargetFps", 30);
    if (fps != 24 && fps != 30 && fps != 60) fps = 30;
    s.targetFps = static_cast<int>(fps);
    readStr(L"CityName", s.cityName, 64);
    readFloatStr(L"CityLat", s.cityLat);
    readFloatStr(L"CityLon", s.cityLon);
    RegCloseKey(hKey);
}

void SaveSettings(const ds::AppSettings& s) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegSettingsKey, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return;
    }
    auto writeDword = [&](const wchar_t* name, DWORD val) {
        RegSetValueExW(hKey, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    };
    auto writeStr = [&](const wchar_t* name, const wchar_t* val) {
        RegSetValueExW(hKey, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(val),
                       static_cast<DWORD>((lstrlenW(val) + 1) * sizeof(wchar_t)));
    };
    writeDword(L"Paused", s.paused ? 1u : 0u);
    writeDword(L"SnowOverMaximized", s.snowOverMaximized ? 1u : 0u);
    writeDword(L"HideInFullscreen", s.hideInFullscreen ? 1u : 0u);
    writeDword(L"IslandEnabled", s.islandEnabled ? 1u : 0u);
    writeDword(L"IslandPinnedTop", s.islandPinnedTop ? 1u : 0u);
    writeDword(L"ShowLyricsOnPill", s.showLyricsOnPill ? 1u : 0u);
    writeDword(L"LiveWeatherSync", s.liveWeatherSync ? 1u : 0u);
    writeDword(L"AdaptiveCoverGlass", s.adaptiveCoverGlass ? 1u : 0u);
    writeDword(L"VinylMode", s.vinylMode ? 1u : 0u);
    writeDword(L"HotkeysEnabled", s.hotkeysEnabled ? 1u : 0u);
    writeDword(L"PomodoroMinutes", static_cast<DWORD>(s.pomodoroMinutes));
    writeDword(L"IslandOpacity", static_cast<DWORD>(s.islandOpacity));
    writeDword(L"IslandTheme", static_cast<DWORD>(s.theme));
    writeDword(L"Chibi", static_cast<DWORD>(s.chibi));
    writeDword(L"T9Enabled", s.t9Enabled ? 1u : 0u);
    writeDword(L"ShowLayoutCapsInd", s.showLayoutCapsInd ? 1u : 0u);
    writeDword(L"LowBatteryAlert", s.lowBatteryAlert ? 1u : 0u);
    writeDword(L"BreakReminderEnabled", s.breakReminderEnabled ? 1u : 0u);
    writeDword(L"BreakReminderMin", static_cast<DWORD>(s.breakReminderMin));
    writeDword(L"ShowMiniEqEdge", s.showMiniEqEdge ? 1u : 0u);
    writeDword(L"HolidayEasterEggs", s.holidayEasterEggs ? 1u : 0u);
    writeDword(L"ChibiSpeechBubbles", s.chibiSpeechBubbles ? 1u : 0u);
    writeDword(L"ShowUptimeCurrency", s.showUptimeCurrency ? 1u : 0u);
    writeDword(L"MusicVisualizerEnabled", s.musicVisualizerEnabled ? 1u : 0u);
    writeDword(L"ExtendedEqEnabled", s.extendedEqEnabled ? 1u : 0u);
    writeDword(L"NightTintEnabled", s.nightTintEnabled ? 1u : 0u);
    writeDword(L"UsdRubRateX100", static_cast<DWORD>(s.usdRubRate > 0.0f ? s.usdRubRate * 100.0f : 0.0f));
    writeDword(L"UsdRubPrevX100", static_cast<DWORD>(s.usdRubPrevRate > 0.0f ? s.usdRubPrevRate * 100.0f : 0.0f));
    writeDword(L"UsdRubLastDay", static_cast<DWORD>(s.usdRubLastDay));
    writeDword(L"FocusTodayDay", static_cast<DWORD>(s.focusTodayDay));
    writeDword(L"FocusTodayCycles", static_cast<DWORD>(s.focusTodayCycles));
    writeDword(L"FocusTodayMinutes", static_cast<DWORD>(s.focusTodayMinutes));
    for (int i = 0; i < ds::kChibiCount; ++i) {
        wchar_t kXp[24] = {}, kMn[24] = {};
        swprintf_s(kXp, L"ChibiXp_%d", i);
        swprintf_s(kMn, L"ChibiMin_%d", i);
        writeDword(kXp, static_cast<DWORD>(s.heroXp[i]));
        writeDword(kMn, static_cast<DWORD>(s.heroMin[i]));
    }
    writeDword(L"ChibiFriendshipXp", static_cast<DWORD>(s.chibiFriendshipXp));
    writeDword(L"ChibiCompanionMin", static_cast<DWORD>(s.chibiCompanionMinutes));
    writeDword(L"CursorHugEnabled", s.cursorHugEnabled ? 1u : 0u);
    writeDword(L"NotchMode", s.notchMode ? 1u : 0u);
    writeDword(L"NotchStyle", static_cast<DWORD>(ds::ClampInt(s.notchStyle, 0, 9)));
    writeDword(L"NotchRimStyle", static_cast<DWORD>(ds::ClampInt(s.notchRimStyle, 0, 9)));
    writeDword(L"NotchSize", static_cast<DWORD>(ds::ClampInt(s.notchSize, 0, 2)));
    writeDword(L"NotchWidthPreset", static_cast<DWORD>(ds::ClampInt(s.notchWidthPreset, 0, 2)));
    writeDword(L"NotchEarStyle", static_cast<DWORD>(ds::ClampInt(s.notchEarStyle, 0, 3)));
    writeDword(L"NotchCornerStyle", static_cast<DWORD>(ds::ClampInt(s.notchCornerStyle, 0, 2)));
    writeDword(L"NotchAudioGlow", s.notchAudioGlow ? 1u : 0u);
    writeDword(L"NotchShowSeconds", s.notchShowSeconds ? 1u : 0u);
    writeDword(L"NotchShowDate", s.notchShowDate ? 1u : 0u);
    writeDword(L"NotchShowSysMini", s.notchShowSysMini ? 1u : 0u);
    writeDword(L"NotchShowWeatherMini", s.notchShowWeatherMini ? 1u : 0u);
    writeDword(L"NotchShowMusicBar", s.notchShowMusicBar ? 1u : 0u);
    writeDword(L"NotchShowCapsDot", s.notchShowCapsDot ? 1u : 0u);
    writeDword(L"NotchChargeGlow", s.notchChargeGlow ? 1u : 0u);
    writeDword(L"AutoCollapseSec", static_cast<DWORD>(ds::ClampInt(s.autoCollapseSec, 0, 60)));
    writeDword(L"ScrollAction", static_cast<DWORD>(ds::ClampInt(s.scrollAction, 0, 2)));
    writeDword(L"CompanionTabMode", static_cast<DWORD>(ds::ClampInt(s.companionTabMode, 0, 1)));
    writeDword(L"NotchShowBattery", s.notchShowBattery ? 1u : 0u);
    writeDword(L"NotchShowColorBtn", s.notchShowColorBtn ? 1u : 0u);
    writeDword(L"NotchShowPinBtn", s.notchShowPinBtn ? 1u : 0u);
    writeDword(L"NotchShowGearBtn", s.notchShowGearBtn ? 1u : 0u);
    writeDword(L"NotchShowDndBadge", s.notchShowDndBadge ? 1u : 0u);
    writeDword(L"HoverExpandEnabled", s.hoverExpandEnabled ? 1u : 0u);
    writeDword(L"UseClassicFigurines", s.useClassicFigurines ? 1u : 0u);
    writeDword(L"WinAccentPreset", static_cast<DWORD>(ds::ClampInt(s.winAccentPreset, 0, ds::kWinAccentCount - 1)));
    writeDword(L"WallDarkMode", s.wallDarkMode ? 1u : 0u);
    writeDword(L"WallAutoSeason", s.wallAutoSeason ? 1u : 0u);
    writeDword(L"WallCurrentIdx", static_cast<DWORD>(s.wallCurrentIdx));
    writeStr(L"OrigWallpaperPath", s.origWallpaperPath);
    writeDword(L"WidgetsEnabled", s.widgetsEnabled ? 1u : 0u);
    writeDword(L"WidgetsLocked", s.widgetsLocked ? 1u : 0u);
    writeDword(L"WidgetMask", s.widgetMask);
    writeDword(L"WidgetMaterial", static_cast<DWORD>(ds::ClampInt(s.widgetMaterial, 0, 7)));
    writeDword(L"WidgetShadow", static_cast<DWORD>(ds::ClampInt(s.widgetShadow, 0, 2)));
    writeDword(L"WidgetBorder", static_cast<DWORD>(ds::ClampInt(s.widgetBorder, 0, 2)));
    writeDword(L"WidgetSizePct", static_cast<DWORD>(ds::ClampInt(s.widgetSizePct, 80, 125)));
    writeDword(L"WidgetOpacityPct", static_cast<DWORD>(ds::ClampInt(s.widgetOpacityPct, 35, 100)));
    writeDword(L"WidgetCornerStyle", static_cast<DWORD>(ds::ClampInt(s.widgetCornerStyle, 0, 2)));
    writeDword(L"WidgetAccentPreset", static_cast<DWORD>(ds::ClampInt(s.widgetAccentPreset, 0, 5)));
    writeDword(L"WidgetFontStyle", static_cast<DWORD>(ds::ClampInt(s.widgetFontStyle, 0, 3)));
    writeDword(L"WidgetClock24h", s.widgetClock24h ? 1u : 0u);
    writeDword(L"WidgetShowSeconds", s.widgetShowSeconds ? 1u : 0u);
    writeDword(L"WidgetShowDate", s.widgetShowDate ? 1u : 0u);
    writeDword(L"WidgetShowCity", s.widgetShowCity ? 1u : 0u);
    writeDword(L"WidgetShowWeatherExtra", s.widgetShowWeatherExtra ? 1u : 0u);
    writeDword(L"WidgetEqStyle", static_cast<DWORD>(ds::ClampInt(s.widgetEqStyle, 0, 2)));
    writeDword(L"WidgetDotStyle", static_cast<DWORD>(ds::ClampInt(s.widgetDotStyle, 0, 2)));
    writeDword(L"WidgetPaddingMode", static_cast<DWORD>(ds::ClampInt(s.widgetPaddingMode, 0, 2)));
    writeDword(L"WidgetShowHeader", s.widgetShowHeader ? 1u : 0u);
    writeDword(L"WidgetShowBorderShine", s.widgetShowBorderShine ? 1u : 0u);
    writeDword(L"DesktopLyricsEnabled", s.desktopLyricsEnabled ? 1u : 0u);
    writeDword(L"DesktopLyricsSize", static_cast<DWORD>(ds::ClampInt(s.desktopLyricsSize, 0, 2)));
    writeDword(L"Profile", static_cast<DWORD>(s.profile));
    writeDword(L"WeatherOverride", static_cast<DWORD>(s.weatherOverride));
    writeDword(L"LyricOffsetMs", static_cast<DWORD>(ds::ClampInt(s.lyricOffsetMs, -3000, 3000) + 3000));
    writeDword(L"Season", static_cast<DWORD>(s.season));
    writeDword(L"Density", static_cast<DWORD>(s.density));
    writeDword(L"Threshold", static_cast<DWORD>(s.threshold));
    writeDword(L"TargetFps", static_cast<DWORD>(s.targetFps));
    writeStr(L"CityName", s.cityName);
    wchar_t coordBuf[32] = {};
    swprintf_s(coordBuf, L"%.5f", s.cityLat);
    writeStr(L"CityLat", coordBuf);
    swprintf_s(coordBuf, L"%.5f", s.cityLon);
    writeStr(L"CityLon", coordBuf);
    RegCloseKey(hKey);
}

bool IsAutostartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegRunKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD sz = 0;
    bool exists = RegQueryValueExW(hKey, kRegRunValue, nullptr, nullptr, nullptr, &sz) == ERROR_SUCCESS;
    RegCloseKey(hKey);
    return exists;
}

void SetAutostartEnabled(bool enable) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegRunKey, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return;
    }
    if (enable) {
        wchar_t exePath[MAX_PATH] = {};
        DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (len > 0 && len < MAX_PATH - 4) {
            wchar_t quoted[MAX_PATH + 4] = {};
            wsprintfW(quoted, L"\"%s\"", exePath);
            RegSetValueExW(hKey, kRegRunValue, 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(quoted),
                           static_cast<DWORD>((lstrlenW(quoted) + 1) * sizeof(wchar_t)));
        }
    } else {
        RegDeleteValueW(hKey, kRegRunValue);
    }
    RegCloseKey(hKey);
}

HICON CreateSnowflakeTrayIcon() {
    const int sz = 32;
    BITMAPV5HEADER bi = {};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = sz;
    bi.bV5Height = -sz;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    HDC hdc = GetDC(nullptr);
    uint32_t* bits = nullptr;
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS,
                                      reinterpret_cast<void**>(&bits), nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!hColor || !bits) return nullptr;

    float c = (sz - 1) * 0.5f;
    for (int y = 0; y < sz; ++y) {
        for (int x = 0; x < sz; ++x) {
            float dx = x - c;
            float dy = y - c;
            float r = sqrtf(dx * dx + dy * dy);

            uint32_t px = 0;
            if (r <= 14.8f) {
                float edgeA = ds::ClampFloat(14.8f - r, 0.0f, 1.0f);
                float ang = atan2f(dy, dx);
                float s6 = fabsf(cosf(ang * 3.0f));
                float arm = powf(s6, 9.0f);
                float flake = (r < 11.0f && arm > 0.45f) ? 1.0f : 0.0f;
                if (r > 5.0f && r < 8.5f && fabsf(cosf(ang * 6.0f)) > 0.85f && r < 8.2f) {
                    flake = 1.0f;
                }
                if (r < 3.0f) flake = 1.0f;

                uint8_t rr = static_cast<uint8_t>(38 + 217 * flake);
                uint8_t gg = static_cast<uint8_t>(126 + 129 * flake);
                uint8_t bb = static_cast<uint8_t>(224 + 31 * flake);
                uint8_t aa = static_cast<uint8_t>(edgeA * 255.0f);
                px = (static_cast<uint32_t>(aa) << 24) |
                     (static_cast<uint32_t>(rr) << 16) |
                     (static_cast<uint32_t>(gg) << 8) |
                     static_cast<uint32_t>(bb);
            }
            bits[y * sz + x] = px;
        }
    }

    HBITMAP hMask = CreateBitmap(sz, sz, 1, 1, nullptr);
    ICONINFO ii = {};
    ii.fIcon = TRUE;
    ii.hbmMask = hMask;
    ii.hbmColor = hColor;
    HICON hIcon = CreateIconIndirect(&ii);
    DeleteObject(hMask);
    DeleteObject(hColor);
    return hIcon;
}

void AddTrayIcon(AppState& app) {
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = app.hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = app.hTrayIcon;
    lstrcpynW(nid.szTip, L"Desktop Snow \u2014 \u0421\u043d\u0435\u0433 \u0438 Dynamic Island", 128);
    Shell_NotifyIconW(NIM_ADD, &nid);
}

void RemoveTrayIcon(AppState& app) {
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = app.hwnd;
    nid.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

void SyncSimWindows(AppState& app, bool allowCascade) {
    // Only pass real desktop windows — snow passes straight through Dynamic Island
    app.sim.SyncWindows(app.tracker.Windows(), app.tracker.WindowCount(), app.tracker.DpiScale(), allowCascade);
}

void NotifyDesktopWindowEvents(AppState& app, uint64_t nowMs) {
    int count = app.tracker.WindowCount();
    const ds::TrackedWindow* wins = app.tracker.Windows();
    HWND fg = GetForegroundWindow();
    RECT fgRc = {};
    for (int i = 0; i < count; ++i) {
        if (wins[i].isForeground || wins[i].hwnd == fg) {
            fg = wins[i].hwnd;
            fgRc = wins[i].rect;
            break;
        }
    }

    bool countChanged = (count != app.prevWinCount);
    bool fgChanged = (fg != app.prevFgHwnd);
    bool violentShake = false;

    if (!fgChanged && fg != nullptr && app.prevFgHwnd == fg) {
        int dx = fgRc.left - app.prevFgRect.left;
        int dy = fgRc.top - app.prevFgRect.top;
        if (abs(dx) > 10) {
            if ((dx > 0 && app.lastDragDx < -10) || (dx < 0 && app.lastDragDx > 10)) {
                if (nowMs - app.lastShakeMs < 650ULL) {
                    app.shakeReversals++;
                    if (app.shakeReversals >= 1) {
                        violentShake = true;
                        app.shakeReversals = 0;
                    }
                } else {
                    app.shakeReversals = 1;
                }
                app.lastShakeMs = nowMs;
            }
            app.lastDragDx = dx;
        } else if (abs(dx) + abs(dy) > 90) {
            violentShake = true;
        }
    } else {
        app.shakeReversals = 0;
        app.lastDragDx = 0;
    }

    if (violentShake && fg != nullptr && !app.settings.paused) {
        app.sim.OnWindowShaken(fg, 0.85f);
    }
    app.island.Chibi().OnWindowChanged(countChanged || fgChanged, violentShake);
    app.prevWinCount = count;
    app.prevFgHwnd = fg;
    app.prevFgRect = fgRc;
}

void SyncSettingsUi(AppState& app) {
    app.settingsWnd.Sync(app.settings, app.island.IsPerched(), IsAutostartEnabled());
}

void ApplyWidgetConfig(AppState& app) {
    ds::WidgetStyleOptions wo = {};
    wo.widgetsOn        = app.settings.widgetsEnabled;
    wo.locked           = app.settings.widgetsLocked;
    wo.mask             = app.settings.widgetMask;
    wo.material         = app.settings.widgetMaterial;
    wo.shadow           = app.settings.widgetShadow;
    wo.border           = app.settings.widgetBorder;
    wo.sizePct          = app.settings.widgetSizePct;
    wo.opacityPct       = app.settings.widgetOpacityPct;
    wo.cornerStyle      = app.settings.widgetCornerStyle;
    wo.accentPreset     = app.settings.widgetAccentPreset;
    wo.fontStyle        = app.settings.widgetFontStyle;
    wo.clock24h         = app.settings.widgetClock24h;
    wo.showSeconds      = app.settings.widgetShowSeconds;
    wo.showDate         = app.settings.widgetShowDate;
    wo.showCity         = app.settings.widgetShowCity;
    wo.showWeatherExtra = app.settings.widgetShowWeatherExtra;
    wo.eqStyle          = app.settings.widgetEqStyle;
    wo.dotStyle         = app.settings.widgetDotStyle;
    wo.paddingMode      = app.settings.widgetPaddingMode;
    wo.showHeader       = app.settings.widgetShowHeader;
    wo.showBorderShine  = app.settings.widgetShowBorderShine;
    wo.desktopLyricsOn  = app.settings.desktopLyricsEnabled;
    wo.desktopLyricsSize = app.settings.desktopLyricsSize;
    app.widgets.Configure(wo);
}

void SyncIslandExtra(AppState& app) {
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    int today = st.wYear * 400 + st.wMonth * 32 + st.wDay;
    if (app.settings.focusTodayDay != today) {
        app.settings.focusTodayDay = today;
        app.settings.focusTodayCycles = 0;
        app.settings.focusTodayMinutes = 0;
    }
    app.island.SetExtraOptions(app.settings.showLayoutCapsInd, app.settings.lowBatteryAlert,
                               app.settings.breakReminderEnabled, app.settings.breakReminderMin,
                               app.settings.showMiniEqEdge, app.settings.holidayEasterEggs,
                               app.settings.chibiSpeechBubbles, app.settings.showUptimeCurrency,
                               app.settings.chibiFriendshipXp);
    app.island.SetAudioVisualOptions(app.settings.musicVisualizerEnabled, app.settings.extendedEqEnabled, app.settings.nightTintEnabled);
    app.island.SetCursorHugEnabled(app.settings.cursorHugEnabled);
    app.island.SetNotchMode(app.settings.notchMode);
    app.island.SetNotchOptions(app.settings.notchStyle, app.settings.notchSize,
                               app.settings.notchShowBattery, app.settings.notchShowColorBtn,
                               app.settings.notchShowPinBtn, app.settings.notchShowGearBtn,
                               app.settings.notchShowDndBadge, app.settings.hoverExpandEnabled);
    app.island.SetNotchAdvanced(app.settings.notchRimStyle, app.settings.notchWidthPreset,
                                app.settings.notchEarStyle, app.settings.notchCornerStyle,
                                app.settings.notchAudioGlow, app.settings.notchShowSeconds,
                                app.settings.notchShowDate, app.settings.notchShowSysMini,
                                app.settings.notchShowWeatherMini, app.settings.notchShowMusicBar,
                                app.settings.notchShowCapsDot, app.settings.notchChargeGlow,
                                app.settings.autoCollapseSec, app.settings.scrollAction);
    app.sim.SetUseClassicFigurines(app.settings.useClassicFigurines);
    ApplyWidgetConfig(app);
    app.island.SetCompanionMinutes(app.settings.chibiCompanionMinutes);
    app.island.SetFocusStats(app.settings.focusTodayCycles, app.settings.focusTodayMinutes);
    if (app.settings.usdRubRate > 1.0f) {
        app.island.SetUsdRubRate(app.settings.usdRubRate, app.settings.usdRubPrevRate);
    }
}

int CurrentDayStamp() {
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    return st.wYear * 400 + st.wMonth * 32 + st.wDay;
}

void ApplyProfile(AppState& app, ds::AppProfile prof) {
    app.settings.profile = prof;
    switch (prof) {
    case ds::AppProfile::Work:
        app.settings.t9Enabled = true;
        app.settings.breakReminderEnabled = true;
        app.settings.breakReminderMin = 45;
        app.settings.targetFps = 24;
        app.settings.paused = false;
        app.settings.density = ds::SnowDensity::Light;
        app.settings.showMiniEqEdge = false;
        app.island.ShowSpeechBubble(L"\u041f\u0440\u043e\u0444\u0438\u043b\u044c: \u0420\u0430\u0431\u043e\u0442\u0430", 3.0f);
        break;
    case ds::AppProfile::Game:
        app.settings.t9Enabled = false;
        app.settings.paused = true;
        app.settings.hideInFullscreen = true;
        app.settings.targetFps = 24;
        app.settings.chibiSpeechBubbles = false;
        {
            POINT pt = { app.tracker.MonitorLeft(), app.tracker.MonitorTop() };
            app.renderer.ClearAndPresentEmpty(app.hwnd, pt);
        }
        break;
    case ds::AppProfile::Chill:
        app.settings.paused = false;
        app.settings.targetFps = 30;
        app.settings.showMiniEqEdge = true;
        app.settings.vinylMode = true;
        app.settings.holidayEasterEggs = true;
        app.settings.chibiSpeechBubbles = true;
        app.island.SetVinylMode(true);
        app.island.ShowSpeechBubble(L"\u041f\u0440\u043e\u0444\u0438\u043b\u044c: \u041e\u0442\u0434\u044b\u0445", 3.0f);
        break;
    default:
        break;
    }
    app.island.SetT9Enabled(app.settings.t9Enabled);
    app.globalT9.SetEnabled(app.settings.t9Enabled);
    SyncIslandExtra(app);
    SaveSettings(app.settings);
    app.timerNeedsReset = true;
}

bool GetAppDataPath(const wchar_t* name, wchar_t* out, DWORD cap) {
    wchar_t dir[MAX_PATH] = {};
    if (SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, dir) != S_OK || !dir[0]) return false;
    swprintf_s(out, cap, L"%s\\DesktopSnow\\%s", dir, name);
    return true;
}

bool ExportBackup(HWND owner, const ds::AppSettings& s) {
    wchar_t fileBuf[MAX_PATH] = L"DesktopSnow-backup.dsnow";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"DesktopSnow Backup (*.dsnow)\0*.dsnow\0All files\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrDefExt = L"dsnow";
    if (!GetSaveFileNameW(&ofn)) return false;

    HANDLE h = CreateFileW(fileBuf, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    auto writeLine = [&](const char* line) {
        DWORD wr = 0;
        WriteFile(h, line, static_cast<DWORD>(strlen(line)), &wr, nullptr);
        WriteFile(h, "\n", 1, &wr, nullptr);
    };
    char buf[256] = {};
    writeLine("DSNOW_BACKUP_V1");
    sprintf_s(buf, "season=%d\ndensity=%d\nthreshold=%d\nfps=%d\ntheme=%d\nopacity=%d\nchibi=%d\nt9=%d\nxp=%d\nprofile=%d\nwxOverride=%d",
              static_cast<int>(s.season), static_cast<int>(s.density), static_cast<int>(s.threshold),
              s.targetFps, static_cast<int>(s.theme), s.islandOpacity, static_cast<int>(s.chibi),
              s.t9Enabled ? 1 : 0, s.chibiFriendshipXp, static_cast<int>(s.profile),
              static_cast<int>(s.weatherOverride));
    writeLine(buf);
    auto appendFile = [&](const char* tag, const wchar_t* fn) {
        wchar_t fp[MAX_PATH] = {};
        if (!GetAppDataPath(fn, fp, MAX_PATH)) return;
        HANDLE hf = CreateFileW(fp, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf == INVALID_HANDLE_VALUE) return;
        DWORD fsz = GetFileSize(hf, nullptr);
        if (fsz > 0 && fsz < 64000) {
            char* fb = static_cast<char*>(HeapAlloc(GetProcessHeap(), 0, fsz + 1));
            if (fb) {
                DWORD rd = 0;
                if (ReadFile(hf, fb, fsz, &rd, nullptr) && rd > 0) {
                    writeLine(tag);
                    DWORD wr = 0;
                    WriteFile(h, fb, rd, &wr, nullptr);
                    writeLine("");
                }
                HeapFree(GetProcessHeap(), 0, fb);
            }
        }
        CloseHandle(hf);
    };
    appendFile("---NOTES---", L"notes.txt");
    appendFile("---T9---", L"t9_words.txt");
    CloseHandle(h);
    return true;
}

bool ImportBackup(HWND owner, AppState& app) {
    wchar_t fileBuf[MAX_PATH] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"DesktopSnow Backup (*.dsnow)\0*.dsnow\0All files\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return false;

    HANDLE h = CreateFileW(fileBuf, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD fsz = GetFileSize(h, nullptr);
    if (fsz == 0 || fsz > 130000) { CloseHandle(h); return false; }
    char* raw = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, fsz + 2));
    if (!raw) { CloseHandle(h); return false; }
    DWORD rd = 0;
    ReadFile(h, raw, fsz, &rd, nullptr);
    CloseHandle(h);
    if (strncmp(raw, "DSNOW_BACKUP_V1", 15) != 0) { HeapFree(GetProcessHeap(), 0, raw); return false; }

    auto readInt = [&](const char* key, int defVal) -> int {
        const char* p = strstr(raw, key);
        if (!p) return defVal;
        return atoi(p + strlen(key));
    };
    app.settings.season = static_cast<ds::Season>(ds::ClampInt(readInt("season=", static_cast<int>(app.settings.season)), 0, 3));
    app.settings.density = static_cast<ds::SnowDensity>(ds::ClampInt(readInt("density=", 1), 0, 2));
    app.settings.threshold = static_cast<ds::PlowThreshold>(ds::ClampInt(readInt("threshold=", 1), 0, 2));
    int fps = readInt("fps=", 30);
    app.settings.targetFps = (fps == 24 || fps == 60) ? fps : 30;
    app.settings.theme = static_cast<ds::IslandTheme>(ds::ClampInt(readInt("theme=", 0), 0, ds::kThemeCount - 1));
    app.settings.islandOpacity = ds::ClampInt(readInt("opacity=", 100), 10, 100);
    app.settings.chibi = static_cast<ds::ChibiType>(ds::ClampInt(readInt("chibi=", 0), 0, ds::kChibiCount - 1));
    app.settings.t9Enabled = readInt("t9=", 0) != 0;
    app.settings.chibiFriendshipXp = ds::ClampInt(readInt("xp=", 0), 0, 100000);
    app.settings.profile = static_cast<ds::AppProfile>(ds::ClampInt(readInt("profile=", 0), 0, 3));
    app.settings.weatherOverride = static_cast<ds::WeatherOverride>(ds::ClampInt(readInt("wxOverride=", 0), 0, ds::kWeatherOverrideCount - 1));

    auto restoreSection = [&](const char* startTag, const char* endTag, const wchar_t* outFn) {
        const char* st = strstr(raw, startTag);
        if (!st) return;
        st += strlen(startTag);
        if (*st == '\n') ++st;
        const char* en = endTag ? strstr(st, endTag) : nullptr;
        size_t len = en ? static_cast<size_t>(en - st) : strlen(st);
        while (len > 0 && (st[len - 1] == '\n' || st[len - 1] == '\r')) --len;
        wchar_t fp[MAX_PATH] = {};
        if (!GetAppDataPath(outFn, fp, MAX_PATH)) return;
        HANDLE hf = CreateFileW(fp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            DWORD wr = 0;
            WriteFile(hf, st, static_cast<DWORD>(len), &wr, nullptr);
            CloseHandle(hf);
        }
    };
    restoreSection("---NOTES---", "---T9---", L"notes.txt");
    restoreSection("---T9---", nullptr, L"t9_words.txt");
    HeapFree(GetProcessHeap(), 0, raw);

    SaveSettings(app.settings);
    app.sim.OnSeasonChanged(app.settings.season);
    app.sim.SetActiveChibi(app.settings.chibi);
    app.island.SetSeason(app.settings.season);
    app.island.SetTheme(app.settings.theme);
    app.island.SetOpacity(app.settings.islandOpacity);
    app.island.SetChibi(app.settings.chibi);
    app.island.SetT9Enabled(app.settings.t9Enabled);
    app.globalT9.SetEnabled(app.settings.t9Enabled);
    app.island.T9().LoadUserWords();
    SyncIslandExtra(app);
    return true;
}

DWORD WINAPI FetchUsdRubProc(LPVOID param) {
    HWND target = static_cast<HWND>(param);
    float rate = 0.0f;
    auto tryFetch = [&](const wchar_t* host, const wchar_t* path, const char* key, bool isCbr) {
        if (rate > 1.0f) return;
        HINTERNET hSess = WinHttpOpen(L"DesktopSnow/2.3", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
        if (!hSess) hSess = WinHttpOpen(L"DesktopSnow/2.3", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
        if (!hSess) return;
        WinHttpSetTimeouts(hSess, 4000, 4000, 4000, 5000);
        HINTERNET hConn = WinHttpConnect(hSess, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (hConn) {
            HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE);
            if (hReq && WinHttpSendRequest(hReq, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(hReq, nullptr)) {
                char buf[32768] = {};
                DWORD rd = 0, total = 0;
                while (total + 1024 < sizeof(buf) && WinHttpReadData(hReq, buf + total, 1024, &rd) && rd > 0) total += rd;
                buf[total] = 0;
                const char* p = isCbr ? strstr(buf, "\"USD\"") : strstr(buf, key);
                if (p) {
                    const char* v = isCbr ? strstr(p, "\"Value\":") : p;
                    if (v) {
                        float r = static_cast<float>(atof(v + (isCbr ? 8 : strlen(key))));
                        if (r > 10.0f && r < 500.0f) rate = r;
                    }
                }
            }
            if (hReq) WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConn);
        }
        WinHttpCloseHandle(hSess);
    };
    // Primary: CBR daily official rate (fast & reliable in Russia), Fallback: open.er-api.com
    tryFetch(L"www.cbr-xml-daily.ru", L"/daily_json.js", "\"Value\":", true);
    tryFetch(L"open.er-api.com", L"/v6/latest/USD", "\"RUB\":", false);
    if (rate > 1.0f) {
        PostMessageW(target, WM_APP_RATE_READY, static_cast<WPARAM>(rate * 100.0f + 0.5f), 0);
    }
    return 0;
}

static int g_updateRemoteMaj = 0, g_updateRemoteMin = 0, g_updateRemotePat = 0;

static bool ParseSemverTag(const char* tag, int& maj, int& min, int& pat) {
    maj = min = pat = 0;
    if (!tag || !tag[0]) return false;
    const char* p = tag;
    if (*p == 'v' || *p == 'V') ++p;
    int got = sscanf_s(p, "%d.%d.%d", &maj, &min, &pat);
    return got >= 2;
}

DWORD WINAPI CheckUpdateProc(LPVOID param) {
    HWND target = static_cast<HWND>(param);
    HINTERNET hSess = WinHttpOpen(DS_USER_AGENT_W, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    int code = 0; // 0=offline/error, 1=up-to-date, 2=update available
    g_updateRemoteMaj = g_updateRemoteMin = g_updateRemotePat = 0;
    if (hSess) {
        WinHttpSetTimeouts(hSess, 4000, 4000, 4000, 5000);
        HINTERNET hConn = WinHttpConnect(hSess, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (hConn) {
            HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", L"/repos/DekSide/DesktopSnow/releases/latest",
                                                nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE);
            if (hReq && WinHttpSendRequest(hReq, L"User-Agent: " DS_USER_AGENT_W L"\r\nAccept: application/vnd.github+json\r\n",
                                           static_cast<DWORD>(-1), nullptr, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, nullptr)) {
                DWORD status = 0, sz = sizeof(status);
                WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
                if (status == 200) {
                    char body[4096] = {};
                    DWORD total = 0, rd = 0;
                    while (total + 1 < sizeof(body) && WinHttpReadData(hReq, body + total, sizeof(body) - 1 - total, &rd) && rd > 0) {
                        total += rd;
                    }
                    body[total] = 0;
                    char tag[48] = {};
                    if (ds::JsonFindStringFieldUtf8(body, "tag_name", tag, sizeof(tag))) {
                        int rm = 0, rn = 0, rp = 0;
                        if (ParseSemverTag(tag, rm, rn, rp)) {
                            g_updateRemoteMaj = rm; g_updateRemoteMin = rn; g_updateRemotePat = rp;
                            bool newer = (rm > DS_VERSION_MAJOR) ||
                                         (rm == DS_VERSION_MAJOR && rn > DS_VERSION_MINOR) ||
                                         (rm == DS_VERSION_MAJOR && rn == DS_VERSION_MINOR && rp > DS_VERSION_PATCH);
                            code = newer ? 2 : 1;
                        } else {
                            code = 1;
                        }
                    } else {
                        code = 1;
                    }
                } else if (status == 404) {
                    code = 1;
                }
            }
            if (hReq) WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConn);
        }
        WinHttpCloseHandle(hSess);
    }
    PostMessageW(target, WM_APP_UPDATE_STATUS, static_cast<WPARAM>(code), 0);
    return 0;
}

void HandleSettingsAction(void* ctx, ds::SettingsAction act, int val) {
    if (!ctx) return;
    AppState& app = *static_cast<AppState*>(ctx);
    switch (act) {
    case ds::SettingsAction::TogglePause:
        app.settings.paused = !app.settings.paused;
        SaveSettings(app.settings);
        if (app.settings.paused) {
            POINT pt = { app.tracker.MonitorLeft(), app.tracker.MonitorTop() };
            app.renderer.ClearAndPresentEmpty(app.hwnd, pt);
        }
        app.timerNeedsReset = true;
        break;
    case ds::SettingsAction::PlowNow:
        app.settings.paused = false;
        app.sim.TriggerPlowNow(false, -1, app.settings.chibi);
        app.timerNeedsReset = true;
        break;
    case ds::SettingsAction::ClearScreen:
        app.sim.ClearAll();
        if (app.settings.paused) {
            POINT pt = { app.tracker.MonitorLeft(), app.tracker.MonitorTop() };
            app.renderer.ClearAndPresentEmpty(app.hwnd, pt);
        }
        break;
    case ds::SettingsAction::SetSeason:
        app.settings.season = static_cast<ds::Season>(val);
        SaveSettings(app.settings);
        app.sim.OnSeasonChanged(app.settings.season);
        app.island.SetSeason(app.settings.season);
        if (app.settings.wallAutoSeason) {
            ds::WinTheme::SaveOriginalWallpaperIfEmpty(app.settings.origWallpaperPath, MAX_PATH);
            int wIdx = ds::WinTheme::GetSeasonWallpaperIdx(app.settings.season);
            wchar_t saved[MAX_PATH] = {};
            if (ds::WinTheme::GenerateAndApplyWallpaper(wIdx, app.settings.wallDarkMode,
                                                        GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                                                        app.settings.origWallpaperPath, saved, MAX_PATH)) {
                app.settings.wallCurrentIdx = wIdx;
                SaveSettings(app.settings);
            }
        }
        break;
    case ds::SettingsAction::SetDensity:
        app.settings.density = static_cast<ds::SnowDensity>(val);
        SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetThreshold:
        app.settings.threshold = static_cast<ds::PlowThreshold>(val);
        SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetFps:
        app.settings.targetFps = val;
        SaveSettings(app.settings);
        app.timerNeedsReset = true;
        break;
    case ds::SettingsAction::SetWeatherOverride:
        app.settings.weatherOverride = static_cast<ds::WeatherOverride>(val);
        SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleOverMax:
        app.settings.snowOverMaximized = !app.settings.snowOverMaximized;
        SaveSettings(app.settings);
        app.tracker.MarkDirty();
        break;
    case ds::SettingsAction::ToggleHideFullscreen:
        app.settings.hideInFullscreen = !app.settings.hideInFullscreen;
        SaveSettings(app.settings);
        app.tracker.MarkDirty();
        break;
    case ds::SettingsAction::ToggleLiveWeather:
        app.settings.liveWeatherSync = !app.settings.liveWeatherSync;
        SaveSettings(app.settings);
        app.island.SetLiveWeatherSync(app.settings.liveWeatherSync);
        if (app.settings.liveWeatherSync) app.weather.RequestRefresh();
        break;
    case ds::SettingsAction::ToggleIsland:
        app.settings.islandEnabled = !app.settings.islandEnabled;
        SaveSettings(app.settings);
        app.island.SetEnabled(app.settings.islandEnabled);
        app.timerNeedsReset = true;
        break;
    case ds::SettingsAction::ToggleIslandPin:
        app.settings.islandPinnedTop = !app.settings.islandPinnedTop;
        SaveSettings(app.settings);
        app.island.SetPinnedTop(app.settings.islandPinnedTop);
        break;
    case ds::SettingsAction::SetOpacity:
        app.settings.islandOpacity = val;
        SaveSettings(app.settings);
        app.island.SetOpacity(val);
        break;
    case ds::SettingsAction::SetTheme:
        app.settings.theme = static_cast<ds::IslandTheme>(val);
        SaveSettings(app.settings);
        app.island.SetTheme(app.settings.theme);
        break;
    case ds::SettingsAction::ToggleLyrics:
        app.settings.showLyricsOnPill = !app.settings.showLyricsOnPill;
        SaveSettings(app.settings);
        app.island.SetShowLyricsOnPill(app.settings.showLyricsOnPill);
        break;
    case ds::SettingsAction::ToggleAdaptiveGlass:
        app.settings.adaptiveCoverGlass = !app.settings.adaptiveCoverGlass;
        SaveSettings(app.settings);
        app.island.SetAdaptiveCoverGlass(app.settings.adaptiveCoverGlass);
        break;
    case ds::SettingsAction::ToggleVinyl:
        app.settings.vinylMode = !app.settings.vinylMode;
        SaveSettings(app.settings);
        app.island.SetVinylMode(app.settings.vinylMode);
        break;
    case ds::SettingsAction::ToggleMusicViz:
        app.settings.musicVisualizerEnabled = !app.settings.musicVisualizerEnabled;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleExtendedEq:
        app.settings.extendedEqEnabled = !app.settings.extendedEqEnabled;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNightTint:
        app.settings.nightTintEnabled = !app.settings.nightTintEnabled;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::RandomTheme: {
        int next = static_cast<int>(GetTickCount64() % ds::kThemeCount);
        if (next == static_cast<int>(app.settings.theme)) next = (next + 1) % ds::kThemeCount;
        app.settings.theme = static_cast<ds::IslandTheme>(next);
        app.island.SetTheme(app.settings.theme);
        SaveSettings(app.settings);
        break;
    }
    case ds::SettingsAction::SetChibi: {
        int curIdx = ds::ClampInt(val, 0, ds::kChibiCount - 1);
        app.settings.chibi = static_cast<ds::ChibiType>(curIdx);
        app.settings.chibiFriendshipXp = app.settings.heroXp[curIdx];
        app.settings.chibiCompanionMinutes = app.settings.heroMin[curIdx];
        app.island.SetChibi(app.settings.chibi);
        app.sim.SetActiveChibi(app.settings.chibi);
        SyncIslandExtra(app);
        SaveSettings(app.settings);
        break;
    }
    case ds::SettingsAction::RandomChibi: {
        int next = static_cast<int>(GetTickCount64() % ds::kChibiCount);
        if (next == static_cast<int>(app.settings.chibi)) next = (next + 1) % ds::kChibiCount;
        app.settings.chibi = static_cast<ds::ChibiType>(next);
        app.settings.chibiFriendshipXp = app.settings.heroXp[next];
        app.settings.chibiCompanionMinutes = app.settings.heroMin[next];
        app.island.SetChibi(app.settings.chibi);
        app.sim.SetActiveChibi(app.settings.chibi);
        SyncIslandExtra(app);
        SaveSettings(app.settings);
        break;
    }
    case ds::SettingsAction::DisablePrecip: {
        app.settings.paused = !app.settings.paused;
        if (app.settings.paused) {
            app.sim.ClearAll();
            POINT pt = { app.tracker.MonitorLeft(), app.tracker.MonitorTop() };
            app.renderer.ClearAndPresentEmpty(app.hwnd, pt);
        } else {
            app.tracker.MarkDirty();
        }
        SaveSettings(app.settings);
        app.timerNeedsReset = true;
        break;
    }
    case ds::SettingsAction::ToggleCursorHug:
        app.settings.cursorHugEnabled = !app.settings.cursorHugEnabled;
        app.island.SetCursorHugEnabled(app.settings.cursorHugEnabled);
        SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchMode:
        app.settings.notchMode = !app.settings.notchMode;
        app.island.SetNotchMode(app.settings.notchMode);
        SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetNotchStyle:
        app.settings.notchStyle = ds::ClampInt(val, 0, 9);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetNotchRimStyle:
        app.settings.notchRimStyle = ds::ClampInt(val, 0, 9);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetNotchSize:
        app.settings.notchSize = ds::ClampInt(val, 0, 2);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetNotchWidth:
        app.settings.notchWidthPreset = ds::ClampInt(val, 0, 2);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetNotchEar:
        app.settings.notchEarStyle = ds::ClampInt(val, 0, 3);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetNotchCorner:
        app.settings.notchCornerStyle = ds::ClampInt(val, 0, 2);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetAutoCollapse:
        app.settings.autoCollapseSec = ds::ClampInt(val, 0, 60);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetScrollAction:
        app.settings.scrollAction = ds::ClampInt(val, 0, 2);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchAudioGlow:
        app.settings.notchAudioGlow = !app.settings.notchAudioGlow;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchSeconds:
        app.settings.notchShowSeconds = !app.settings.notchShowSeconds;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchDate:
        app.settings.notchShowDate = !app.settings.notchShowDate;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchSysMini:
        app.settings.notchShowSysMini = !app.settings.notchShowSysMini;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchWeatherMini:
        app.settings.notchShowWeatherMini = !app.settings.notchShowWeatherMini;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchMusicBar:
        app.settings.notchShowMusicBar = !app.settings.notchShowMusicBar;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchCapsDot:
        app.settings.notchShowCapsDot = !app.settings.notchShowCapsDot;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchChargeGlow:
        app.settings.notchChargeGlow = !app.settings.notchChargeGlow;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::EmptyTrash:
        SHEmptyRecycleBinW(app.hwnd, nullptr, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND);
        app.island.ShowSpeechBubble(L"\u041a\u043e\u0440\u0437\u0438\u043d\u0430 \u043e\u0447\u0438\u0449\u0435\u043d\u0430!", 2.6f);
        break;
    case ds::SettingsAction::LockPc:
        LockWorkStation();
        break;
    case ds::SettingsAction::SetCompanionTab:
        app.settings.companionTabMode = ds::ClampInt(val, 0, 1);
        SaveSettings(app.settings);
        break;
    case ds::SettingsAction::WinApplyIosPreset:
        ds::WinTheme::ApplyIosLiquidGlassPreset();
        app.settings.winAccentPreset = 0;
        SaveSettings(app.settings);
        app.island.ShowSpeechBubble(L"iOS Liquid Glass \u043f\u0440\u0438\u043c\u0435\u043d\u0451\u043d!", 3.0f);
        break;
    case ds::SettingsAction::WinResetDefaults:
        ds::WinTheme::ResetWindowsDefaults();
        SaveSettings(app.settings);
        app.island.ShowSpeechBubble(L"\u0421\u0442\u0430\u043d\u0434\u0430\u0440\u0442 Windows \u0432\u043e\u0441\u0441\u0442\u0430\u043d\u043e\u0432\u043b\u0435\u043d", 2.8f);
        break;
    case ds::SettingsAction::WinSetTaskbarGlass:
        break;
    case ds::SettingsAction::WinOpenWindhawk:
        ds::WinTheme::OpenWindhawk();
        break;
    case ds::SettingsAction::WinCopyWindhawkGuide:
        if (ds::WinTheme::CopyLiquidGlassPresetGuide()) {
            app.settingsWnd.SetUpdateStatus(L"\u041f\u0440\u0435\u0441\u0435\u0442 Liquid Glass \u0441\u043a\u043e\u043f\u0438\u0440\u043e\u0432\u0430\u043d \u0432 \u0431\u0443\u0444\u0435\u0440 \u0438 \u0441\u043e\u0445\u0440\u0430\u043d\u0451\u043d!");
        }
        break;
    case ds::SettingsAction::WinToggleTransparency:
        ds::WinTheme::SetTransparency(!ds::WinTheme::ReadState().transparencyOn);
        break;
    case ds::SettingsAction::WinToggleAppsDark:
        ds::WinTheme::SetAppsDarkTheme(!ds::WinTheme::ReadState().appsDark);
        break;
    case ds::SettingsAction::WinToggleSystemDark:
        ds::WinTheme::SetSystemDarkTheme(!ds::WinTheme::ReadState().systemDark);
        break;
    case ds::SettingsAction::WinToggleTitlebarAccent:
        ds::WinTheme::SetTitlebarAccent(!ds::WinTheme::ReadState().titlebarAccent);
        break;
    case ds::SettingsAction::WinSetAccentPreset:
        app.settings.winAccentPreset = ds::ClampInt(val, 0, ds::kWinAccentCount - 1);
        ds::WinTheme::SetAccentPreset(app.settings.winAccentPreset);
        SaveSettings(app.settings);
        break;
    case ds::SettingsAction::WinToggleTaskbarCenter:
        ds::WinTheme::SetTaskbarCenter(!ds::WinTheme::ReadState().taskbarCenter);
        break;
    case ds::SettingsAction::WinToggleTaskbarAutoHide:
        ds::WinTheme::SetTaskbarAutoHide(!ds::WinTheme::ReadState().taskbarAutoHide);
        break;
    case ds::SettingsAction::WinToggleTaskbarMinimal:
        ds::WinTheme::SetTaskbarMinimal(!ds::WinTheme::ReadState().taskbarMinimal);
        app.island.ShowSpeechBubble(L"\u0414\u043b\u044f \u043e\u0431\u043d\u043e\u0432\u043b\u0435\u043d\u0438\u044f \u043f\u0430\u043d\u0435\u043b\u0438: \u043f\u0435\u0440\u0435\u0437\u0430\u043f\u0443\u0441\u0442\u0438\u0442\u0435 \u041f\u0440\u043e\u0432\u043e\u0434\u043d\u0438\u043a", 3.4f);
        break;
    case ds::SettingsAction::WinToggleAnimations:
        ds::WinTheme::SetWindowAnimations(!ds::WinTheme::ReadState().winAnimations);
        break;
    case ds::SettingsAction::WinToggleFastMenus:
        ds::WinTheme::SetFastMenus(!ds::WinTheme::ReadState().fastMenus);
        break;
    case ds::SettingsAction::WinRestartExplorer:
        ds::WinTheme::RestartExplorer();
        break;
    case ds::SettingsAction::WinOpenColorsSettings:
        ds::WinTheme::OpenPersonalizationSettings(0);
        break;
    case ds::SettingsAction::WallApply: {
        int idx = ds::ClampInt(val, 0, ds::kMacWallpaperCount - 1);
        ds::WinTheme::SaveOriginalWallpaperIfEmpty(app.settings.origWallpaperPath, MAX_PATH);
        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        wchar_t saved[MAX_PATH] = {};
        app.settingsWnd.SetUpdateStatus(L"\u0413\u0435\u043d\u0435\u0440\u0438\u0440\u0443\u044e HD-\u043e\u0431\u043e\u0438...");
        if (ds::WinTheme::GenerateAndApplyWallpaper(idx, app.settings.wallDarkMode, sw, sh,
                                                    app.settings.origWallpaperPath, saved, MAX_PATH)) {
            app.settings.wallCurrentIdx = idx;
            SaveSettings(app.settings);
            wchar_t okMsg[96] = {};
            swprintf_s(okMsg, L"\u0423\u0441\u0442\u0430\u043d\u043e\u0432\u043b\u0435\u043d\u044b \u043e\u0431\u043e\u0438: %s", ds::WinTheme::GetWallpaperName(idx));
            app.settingsWnd.SetUpdateStatus(okMsg);
            app.island.ShowSpeechBubble(okMsg, 2.8f);
        } else {
            app.settingsWnd.SetUpdateStatus(L"\u041d\u0435 \u0443\u0434\u0430\u043b\u043e\u0441\u044c \u0441\u043e\u0445\u0440\u0430\u043d\u0438\u0442\u044c \u043e\u0431\u043e\u0438.");
        }
        break;
    }
    case ds::SettingsAction::WallToggleDarkMode:
        app.settings.wallDarkMode = (val != 0);
        SaveSettings(app.settings);
        break;
    case ds::SettingsAction::WallToggleAutoSeason:
        app.settings.wallAutoSeason = !app.settings.wallAutoSeason;
        SaveSettings(app.settings);
        if (app.settings.wallAutoSeason) {
            ds::WinTheme::SaveOriginalWallpaperIfEmpty(app.settings.origWallpaperPath, MAX_PATH);
            int idx = ds::WinTheme::GetSeasonWallpaperIdx(app.settings.season);
            wchar_t saved[MAX_PATH] = {};
            if (ds::WinTheme::GenerateAndApplyWallpaper(idx, app.settings.wallDarkMode,
                                                        GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                                                        app.settings.origWallpaperPath, saved, MAX_PATH)) {
                app.settings.wallCurrentIdx = idx;
                SaveSettings(app.settings);
            }
        }
        break;
    case ds::SettingsAction::WallRestoreOriginal:
        if (ds::WinTheme::RestoreWallpaper(app.settings.origWallpaperPath)) {
            app.settings.wallCurrentIdx = -1;
            SaveSettings(app.settings);
            app.settingsWnd.SetUpdateStatus(L"\u041f\u0440\u0435\u0436\u043d\u0438\u0435 \u043e\u0431\u043e\u0438 \u0432\u043e\u0441\u0441\u0442\u0430\u043d\u043e\u0432\u043b\u0435\u043d\u044b.");
        } else {
            app.settingsWnd.SetUpdateStatus(L"\u0420\u0435\u0437\u0435\u0440\u0432\u043d\u044b\u0439 \u043f\u0443\u0442\u044c \u043e\u0431\u043e\u0435\u0432 \u043f\u0443\u0441\u0442.");
        }
        break;
    case ds::SettingsAction::WallOpenFolder:
        ds::WinTheme::OpenWallpapersFolder();
        break;
    case ds::SettingsAction::ToggleWidgets:
        app.settings.widgetsEnabled = !app.settings.widgetsEnabled;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleWidgetsLock:
        app.settings.widgetsLocked = !app.settings.widgetsLocked;
        SyncIslandExtra(app); SaveSettings(app.settings);
        app.island.ShowSpeechBubble(app.settings.widgetsLocked
            ? L"\u041f\u043e\u0437\u0438\u0446\u0438\u0438 \u0432\u0438\u0434\u0436\u0435\u0442\u043e\u0432 \u0437\u0430\u0431\u043b\u043e\u043a\u0438\u0440\u043e\u0432\u0430\u043d\u044b"
            : L"\u0412\u0438\u0434\u0436\u0435\u0442\u044b \u0440\u0430\u0437\u0431\u043b\u043e\u043a\u0438\u0440\u043e\u0432\u0430\u043d\u044b", 2.2f);
        break;
    case ds::SettingsAction::ToggleWidgetItem:
        app.settings.widgetMask ^= (1u << ds::ClampInt(val, 0, ds::kWidgetCount - 1));
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::WidgetsEnableAll:
        app.settings.widgetMask = (val != 0) ? ((1u << ds::kWidgetCount) - 1u) : 0u;
        if (val != 0) app.settings.widgetsEnabled = true;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::WidgetsResetPos:
        app.widgets.ResetPositions();
        app.island.ShowSpeechBubble(L"\u041f\u043e\u0437\u0438\u0446\u0438\u0438 \u0441\u0431\u0440\u043e\u0448\u0435\u043d\u044b", 2.0f);
        break;
    case ds::SettingsAction::SetWidgetMaterial:
        app.settings.widgetMaterial = ds::ClampInt(val, 0, 7);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetWidgetShadow:
        app.settings.widgetShadow = ds::ClampInt(val, 0, 2);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetWidgetBorder:
        app.settings.widgetBorder = ds::ClampInt(val, 0, 2);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetWidgetSize:
        app.settings.widgetSizePct = ds::ClampInt(val, 80, 125);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetWidgetOpacity:
        app.settings.widgetOpacityPct = ds::ClampInt(val, 35, 100);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetWidgetCorner:
        app.settings.widgetCornerStyle = ds::ClampInt(val, 0, 2);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetWidgetAccent:
        app.settings.widgetAccentPreset = ds::ClampInt(val, 0, 5);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetWidgetFontStyle:
        app.settings.widgetFontStyle = ds::ClampInt(val, 0, 3);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleWidgetClock24h:
        app.settings.widgetClock24h = !app.settings.widgetClock24h;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleWidgetSeconds:
        app.settings.widgetShowSeconds = !app.settings.widgetShowSeconds;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleWidgetDate:
        app.settings.widgetShowDate = !app.settings.widgetShowDate;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleWidgetCity:
        app.settings.widgetShowCity = !app.settings.widgetShowCity;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleWidgetWeatherExtra:
        app.settings.widgetShowWeatherExtra = !app.settings.widgetShowWeatherExtra;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetWidgetEqStyle:
        app.settings.widgetEqStyle = ds::ClampInt(val, 0, 2);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetWidgetDotStyle:
        app.settings.widgetDotStyle = ds::ClampInt(val, 0, 2);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetWidgetPaddingMode:
        app.settings.widgetPaddingMode = ds::ClampInt(val, 0, 2);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleWidgetHeader:
        app.settings.widgetShowHeader = !app.settings.widgetShowHeader;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleWidgetBorderShine:
        app.settings.widgetShowBorderShine = !app.settings.widgetShowBorderShine;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleDesktopLyrics:
        app.settings.desktopLyricsEnabled = !app.settings.desktopLyricsEnabled;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::SetDesktopLyricsSize:
        app.settings.desktopLyricsSize = ds::ClampInt(val, 0, 2);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchBattery:
        app.settings.notchShowBattery = !app.settings.notchShowBattery;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchColor:
        app.settings.notchShowColorBtn = !app.settings.notchShowColorBtn;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchPin:
        app.settings.notchShowPinBtn = !app.settings.notchShowPinBtn;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchGear:
        app.settings.notchShowGearBtn = !app.settings.notchShowGearBtn;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleNotchDndBadge:
        app.settings.notchShowDndBadge = !app.settings.notchShowDndBadge;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleHoverExpand:
        app.settings.hoverExpandEnabled = !app.settings.hoverExpandEnabled;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleClassicFigurines:
        app.settings.useClassicFigurines = !app.settings.useClassicFigurines;
        app.sim.SetUseClassicFigurines(app.settings.useClassicFigurines);
        ApplyWidgetConfig(app);
        SaveSettings(app.settings);
        app.island.ShowSpeechBubble(app.settings.useClassicFigurines
            ? L"\u041a\u043b\u0430\u0441\u0441\u0438\u0447\u0435\u0441\u043a\u0438\u0435 \u0444\u0438\u0433\u0443\u0440\u043a\u0438!"
            : L"HD-\u0444\u0438\u0433\u0443\u0440\u043a\u0438 \u0432\u043a\u043b\u044e\u0447\u0435\u043d\u044b", 2.8f);
        break;
    case ds::SettingsAction::ToggleDesktopIcons: {
        HWND hProg = FindWindowW(L"Progman", nullptr);
        HWND hView = hProg ? FindWindowExW(hProg, nullptr, L"SHELLDLL_DefView", nullptr) : nullptr;
        if (!hView) {
            HWND hWork = nullptr;
            while ((hWork = FindWindowExW(nullptr, hWork, L"WorkerW", nullptr)) != nullptr) {
                HWND v = FindWindowExW(hWork, nullptr, L"SHELLDLL_DefView", nullptr);
                if (v) { hView = v; break; }
            }
        }
        if (hView) {
            BOOL vis = IsWindowVisible(hView);
            ShowWindow(hView, vis ? SW_HIDE : SW_SHOW);
            app.island.ShowSpeechBubble(vis
                ? L"\u0418\u043a\u043e\u043d\u043a\u0438 \u0441\u0442\u043e\u043b\u0430 \u0441\u043a\u0440\u044b\u0442\u044b"
                : L"\u0418\u043a\u043e\u043d\u043a\u0438 \u0441\u0442\u043e\u043b\u0430 \u043f\u043e\u043a\u0430\u0437\u0430\u043d\u044b", 2.4f);
        } else {
            app.island.ShowSpeechBubble(L"\u0420\u0430\u0431\u043e\u0447\u0438\u0439 \u0441\u0442\u043e\u043b \u043d\u0435 \u043d\u0430\u0439\u0434\u0435\u043d", 2.4f);
        }
        break;
    }
    case ds::SettingsAction::ToggleLayoutInd:
        app.settings.showLayoutCapsInd = !app.settings.showLayoutCapsInd;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleSpeechBubbles:
        app.settings.chibiSpeechBubbles = !app.settings.chibiSpeechBubbles;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleHolidays:
        app.settings.holidayEasterEggs = !app.settings.holidayEasterEggs;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::T9RemoveWord:
        app.island.T9().RemoveUserWord(val);
        break;
    case ds::SettingsAction::T9ResetDict:
        app.island.T9().ResetUserWords();
        break;
    case ds::SettingsAction::T9AddSampleShortcut:
        app.island.T9().SetShortcut(L"\u0434\u043f", L"\u0434\u043e\u0431\u0440\u043e \u043f\u043e\u0436\u0430\u043b\u043e\u0432\u0430\u0442\u044c");
        app.island.ShowSpeechBubble(L"\u0421\u043e\u043a\u0440\u0430\u0449\u0435\u043d\u0438\u0435 \u0434\u043e\u0431\u0430\u0432\u043b\u0435\u043d\u043e!", 3.0f);
        break;
    case ds::SettingsAction::SetProfile:
        ApplyProfile(app, static_cast<ds::AppProfile>(val));
        break;
    case ds::SettingsAction::ToggleLowBatAlert:
        app.settings.lowBatteryAlert = !app.settings.lowBatteryAlert;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleBreakReminder:
        app.settings.breakReminderEnabled = !app.settings.breakReminderEnabled;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::CycleBreakMin:
        app.settings.breakReminderMin = (app.settings.breakReminderMin == 30) ? 45 : (app.settings.breakReminderMin == 45 ? 60 : 30);
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleUptimeCurrency:
        app.settings.showUptimeCurrency = !app.settings.showUptimeCurrency;
        SyncIslandExtra(app); SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ExportData:
        if (ExportBackup(app.settingsWnd.Hwnd(), app.settings)) {
            app.settingsWnd.SetUpdateStatus(L"\u0411\u044d\u043a\u0430\u043f \u0441\u043e\u0445\u0440\u0430\u043d\u0451\u043d (.dsnow).");
        }
        break;
    case ds::SettingsAction::ImportData:
        if (ImportBackup(app.settingsWnd.Hwnd(), app)) {
            app.settingsWnd.SetUpdateStatus(L"\u041d\u0430\u0441\u0442\u0440\u043e\u0439\u043a\u0438 \u0438 \u0437\u0430\u043c\u0435\u0442\u043a\u0438 \u0432\u043e\u0441\u0441\u0442\u0430\u043d\u043e\u0432\u043b\u0435\u043d\u044b!");
        }
        break;
    case ds::SettingsAction::CheckUpdates:
        app.settingsWnd.SetUpdateStatus(L"\u041f\u0440\u043e\u0432\u0435\u0440\u043a\u0430 \u043e\u0431\u043d\u043e\u0432\u043b\u0435\u043d\u0438\u0439...");
        CloseHandle(CreateThread(nullptr, 0, CheckUpdateProc, app.hwnd, 0, nullptr));
        break;
    case ds::SettingsAction::TogglePerch:
        app.island.TogglePerch(app.tracker.Windows(), app.tracker.WindowCount());
        break;
    case ds::SettingsAction::TriggerGuest:
        app.island.TriggerGuestNow();
        break;
    case ds::SettingsAction::ToggleT9:
        app.settings.t9Enabled = !app.settings.t9Enabled;
        app.island.SetT9Enabled(app.settings.t9Enabled);
        app.globalT9.SetEnabled(app.settings.t9Enabled);
        SaveSettings(app.settings);
        break;
    case ds::SettingsAction::ToggleHotkeys:
        app.settings.hotkeysEnabled = !app.settings.hotkeysEnabled;
        SaveSettings(app.settings);
        SyncHotkeys(app.hwnd, app.settings.hotkeysEnabled);
        break;
    case ds::SettingsAction::ToggleAutostart:
        SetAutostartEnabled(!IsAutostartEnabled());
        break;
    case ds::SettingsAction::ExitApp:
        app.quitRequested = true;
        PostQuitMessage(0);
        return;
    default:
        break;
    }
    SyncSettingsUi(app);
}

void OpenSettingsUi(AppState& app) {
    app.settingsWnd.OpenOrFocus(GetModuleHandleW(nullptr), app.hwnd, &app.settings,
                                app.island.IsPerched(), IsAutostartEnabled(),
                                app.tracker.DpiScale(), &app.island.T9(), HandleSettingsAction, &app);
}

void ShowTrayMenu(AppState& app) {
    HMENU hMenu = CreatePopupMenu();
    HMENU hProf = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_SETTINGS, L"\u041e\u0442\u043a\u0440\u044b\u0442\u044c \u043d\u0430\u0441\u0442\u0440\u043e\u0439\u043a\u0438");
    SetMenuDefaultItem(hMenu, ID_TRAY_SETTINGS, FALSE);

    AppendMenuW(hProf, MF_STRING | (app.settings.profile == ds::AppProfile::Work ? MF_CHECKED : 0), ID_PROFILE_WORK, L"\u0420\u0430\u0431\u043e\u0442\u0430");
    AppendMenuW(hProf, MF_STRING | (app.settings.profile == ds::AppProfile::Game ? MF_CHECKED : 0), ID_PROFILE_GAME, L"\u0418\u0433\u0440\u0430");
    AppendMenuW(hProf, MF_STRING | (app.settings.profile == ds::AppProfile::Chill ? MF_CHECKED : 0), ID_PROFILE_CHILL, L"\u041e\u0442\u0434\u044b\u0445");
    AppendMenuW(hProf, MF_STRING | (app.settings.profile == ds::AppProfile::Custom ? MF_CHECKED : 0), ID_PROFILE_CUSTOM, L"\u0421\u0432\u043e\u0439");
    AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hProf), L"\u041f\u0440\u043e\u0444\u0438\u043b\u044c");

    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_PAUSE,
                app.settings.paused ? L"\u0412\u043e\u0437\u043e\u0431\u043d\u043e\u0432\u0438\u0442\u044c"
                                    : L"\u041f\u0430\u0443\u0437\u0430 / \u0412\u043e\u0437\u043e\u0431\u043d\u043e\u0432\u0438\u0442\u044c");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_PLOW_NOW, L"\u0412\u044b\u0437\u0432\u0430\u0442\u044c \u0443\u0431\u043e\u0440\u0449\u0438\u043a\u0430 \u0441\u0435\u0439\u0447\u0430\u0441");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_CLEAR, L"\u0423\u0431\u0440\u0430\u0442\u044c \u0432\u0441\u0451 \u0441 \u044d\u043a\u0440\u0430\u043d\u0430");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_EXIT, L"\u0412\u044b\u0445\u043e\u0434");

    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(app.hwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_LEFTBUTTON, pt.x, pt.y, 0, app.hwnd, nullptr);
    PostMessageW(app.hwnd, WM_NULL, 0, 0);

    DestroyMenu(hMenu);
}

void HandleResizeAndMetrics(AppState& app) {
    app.tracker.UpdateMonitorMetrics(app.hwnd);
    SetWindowPos(app.hwnd, HWND_TOPMOST,
                 app.tracker.MonitorLeft(), app.tracker.MonitorTop(),
                 app.tracker.ScreenWidth(), app.tracker.ScreenHeight(),
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    app.renderer.Resize(app.tracker.ScreenWidth(), app.tracker.ScreenHeight(), app.tracker.DpiScale());
    app.sim.Resize(app.tracker.ScreenWidth(), app.tracker.ScreenHeight(), app.tracker.GroundY(), app.tracker.DpiScale());
    app.island.OnDisplayMetrics(app.tracker.MonitorLeft(), app.tracker.MonitorTop(),
                                app.tracker.ScreenWidth(), app.tracker.DpiScale());
    app.tracker.MarkDirty();
}

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!g_app) return DefWindowProcW(hwnd, msg, wParam, lParam);
    AppState& app = *g_app;

    if (app.msgTaskbarCreated != 0 && msg == app.msgTaskbarCreated) {
        AddTrayIcon(app);
        return 0;
    }

    switch (msg) {
    case ds::WM_GLOBAL_T9_APPLY:
        app.globalT9.OnApplyMessage();
        return 0;

    case WM_APP_RATE_READY: {
        float newRate = static_cast<float>(wParam) / 100.0f;
        int today = CurrentDayStamp();
        if (app.settings.usdRubRate > 1.0f && app.settings.usdRubLastDay != today) {
            app.settings.usdRubPrevRate = app.settings.usdRubRate;
        }
        app.settings.usdRubRate = newRate;
        app.settings.usdRubLastDay = today;
        app.island.SetUsdRubRate(app.settings.usdRubRate, app.settings.usdRubPrevRate);
        SaveSettings(app.settings);
        return 0;
    }

    case WM_APP_UPDATE_STATUS:
        if (wParam == 2) {
            wchar_t updMsg[128] = {};
            swprintf_s(updMsg, L"\u0414\u043e\u0441\u0442\u0443\u043f\u043d\u043e \u043e\u0431\u043d\u043e\u0432\u043b\u0435\u043d\u0438\u0435 v%d.%d.%d! (\u0441\u0435\u0439\u0447\u0430\u0441 v" DS_VERSION_W L")",
                       g_updateRemoteMaj, g_updateRemoteMin, g_updateRemotePat);
            app.settingsWnd.SetUpdateStatus(updMsg);
        } else if (wParam == 1) {
            app.settingsWnd.SetUpdateStatus(L"\u0423 \u0432\u0430\u0441 \u0430\u043a\u0442\u0443\u0430\u043b\u044c\u043d\u0430\u044f \u0432\u0435\u0440\u0441\u0438\u044f DesktopSnow v" DS_VERSION_W L"!");
        } else {
            app.settingsWnd.SetUpdateStatus(L"\u041d\u0435 \u0443\u0434\u0430\u043b\u043e\u0441\u044c \u043f\u0440\u043e\u0432\u0435\u0440\u0438\u0442\u044c \u043e\u0431\u043d\u043e\u0432\u043b\u0435\u043d\u0438\u044f (v" DS_VERSION_W L").");
        }
        return 0;

    case WM_TRAYICON:
        if (lParam == WM_LBUTTONUP) {
            OpenSettingsUi(app);
        } else if (lParam == WM_RBUTTONUP) {
            ShowTrayMenu(app);
        } else if (lParam == WM_LBUTTONDBLCLK) {
            OpenSettingsUi(app);
        }
        return 0;

    case WM_COMMAND: {
        UINT id = LOWORD(wParam);
        switch (id) {
        case ID_TRAY_SETTINGS:
            OpenSettingsUi(app);
            break;
        case ID_PROFILE_CUSTOM: ApplyProfile(app, ds::AppProfile::Custom); break;
        case ID_PROFILE_WORK:   ApplyProfile(app, ds::AppProfile::Work); break;
        case ID_PROFILE_GAME:   ApplyProfile(app, ds::AppProfile::Game); break;
        case ID_PROFILE_CHILL:  ApplyProfile(app, ds::AppProfile::Chill); break;
        case ID_TRAY_PAUSE:
            app.settings.paused = !app.settings.paused;
            SaveSettings(app.settings);
            if (app.settings.paused) {
                POINT pt = { app.tracker.MonitorLeft(), app.tracker.MonitorTop() };
                app.renderer.ClearAndPresentEmpty(app.hwnd, pt);
            }
            app.timerNeedsReset = true;
            break;
        case ID_TRAY_PLOW_NOW:
            app.settings.paused = false;
            app.sim.TriggerPlowNow(false, -1, app.settings.chibi);
            app.timerNeedsReset = true;
            break;
        case ID_TRAY_CLEAR:
            app.sim.ClearAll();
            if (app.settings.paused) {
                POINT pt = { app.tracker.MonitorLeft(), app.tracker.MonitorTop() };
                app.renderer.ClearAndPresentEmpty(app.hwnd, pt);
            }
            break;
        case ID_SEASON_WINTER:
            app.settings.season = ds::Season::Winter;
            SaveSettings(app.settings);
            app.sim.OnSeasonChanged(app.settings.season);
            app.island.SetSeason(app.settings.season);
            break;
        case ID_SEASON_SPRING:
            app.settings.season = ds::Season::Spring;
            SaveSettings(app.settings);
            app.sim.OnSeasonChanged(app.settings.season);
            app.island.SetSeason(app.settings.season);
            break;
        case ID_SEASON_SUMMER:
            app.settings.season = ds::Season::Summer;
            SaveSettings(app.settings);
            app.sim.OnSeasonChanged(app.settings.season);
            app.island.SetSeason(app.settings.season);
            break;
        case ID_SEASON_AUTUMN:
            app.settings.season = ds::Season::Autumn;
            SaveSettings(app.settings);
            app.sim.OnSeasonChanged(app.settings.season);
            app.island.SetSeason(app.settings.season);
            break;
        case ID_CHIBI_SPIDERMAN:
        case ID_CHIBI_DEADPOOL:
        case ID_CHIBI_MOONKNIGHT:
        case ID_CHIBI_HOMELANDER:
        case ID_CHIBI_SCORPION:
        case ID_CHIBI_SUBZERO:
        case ID_CHIBI_OMEN:
        case ID_CHIBI_GEKKO:
        case ID_CHIBI_BATMAN:
        case ID_CHIBI_IRONMAN:
        case ID_CHIBI_VENOM:
        case ID_CHIBI_GOJO:
        case ID_CHIBI_NARUTO:
        case ID_CHIBI_JETT:
        case ID_CHIBI_NOOBSAIBOT:
        case ID_CHIBI_PIKACHU:
        case ID_CHIBI_CLAUDE:
        case ID_CHIBI_GPT:
        case ID_CHIBI_GEMINI:
            app.settings.chibi = static_cast<ds::ChibiType>(id - ID_CHIBI_SPIDERMAN);
            SaveSettings(app.settings);
            app.island.SetChibi(app.settings.chibi);
            app.sim.SetActiveChibi(app.settings.chibi);
            break;
        case ID_TOGGLE_T9:
            app.settings.t9Enabled = !app.settings.t9Enabled;
            app.island.SetT9Enabled(app.settings.t9Enabled);
            app.globalT9.SetEnabled(app.settings.t9Enabled);
            SaveSettings(app.settings);
            break;
        case ID_THEME_AUTO:
        case ID_THEME_LIQUID:
        case ID_THEME_FROST:
        case ID_THEME_SAKURA:
        case ID_THEME_EMERALD:
        case ID_THEME_AUTUMN:
        case ID_THEME_CYBER:
        case ID_THEME_OBSIDIAN:
            app.settings.theme = static_cast<ds::IslandTheme>(id - ID_THEME_AUTO);
            SaveSettings(app.settings);
            app.island.SetTheme(app.settings.theme);
            break;
        case ID_TOGGLE_ISLAND_PIN:
            app.settings.islandPinnedTop = !app.settings.islandPinnedTop;
            SaveSettings(app.settings);
            app.island.SetPinnedTop(app.settings.islandPinnedTop);
            break;
        case ID_OPACITY_15:
            app.settings.islandOpacity = 15; SaveSettings(app.settings); app.island.SetOpacity(15); break;
        case ID_OPACITY_28:
            app.settings.islandOpacity = 40; SaveSettings(app.settings); app.island.SetOpacity(40); break;
        case ID_OPACITY_45:
            app.settings.islandOpacity = 75; SaveSettings(app.settings); app.island.SetOpacity(75); break;
        case ID_OPACITY_65:
            app.settings.islandOpacity = 100; SaveSettings(app.settings); app.island.SetOpacity(100); break;
        case ID_TOGGLE_ISLAND:
            app.settings.islandEnabled = !app.settings.islandEnabled;
            SaveSettings(app.settings);
            app.island.SetEnabled(app.settings.islandEnabled);
            app.timerNeedsReset = true;
            break;
        case ID_TOGGLE_ISLAND_LYRICS:
            app.settings.showLyricsOnPill = !app.settings.showLyricsOnPill;
            SaveSettings(app.settings);
            app.island.SetShowLyricsOnPill(app.settings.showLyricsOnPill);
            break;
        case ID_TOGGLE_LIVE_WEATHER:
            app.settings.liveWeatherSync = !app.settings.liveWeatherSync;
            SaveSettings(app.settings);
            app.island.SetLiveWeatherSync(app.settings.liveWeatherSync);
            if (app.settings.liveWeatherSync) app.weather.RequestRefresh();
            break;
        case ID_TOGGLE_ADAPTIVE_GLASS:
            app.settings.adaptiveCoverGlass = !app.settings.adaptiveCoverGlass;
            SaveSettings(app.settings);
            app.island.SetAdaptiveCoverGlass(app.settings.adaptiveCoverGlass);
            break;
        case ID_TOGGLE_VINYL:
            app.settings.vinylMode = !app.settings.vinylMode;
            SaveSettings(app.settings);
            app.island.SetVinylMode(app.settings.vinylMode);
            break;
        case ID_TOGGLE_PERCH:
            app.island.TogglePerch(app.tracker.Windows(), app.tracker.WindowCount());
            break;
        case ID_TRIGGER_GUEST:
            app.island.TriggerGuestNow();
            break;
        case ID_TOGGLE_HOTKEYS:
            app.settings.hotkeysEnabled = !app.settings.hotkeysEnabled;
            SaveSettings(app.settings);
            SyncHotkeys(app.hwnd, app.settings.hotkeysEnabled);
            break;
        case ID_DENSITY_LIGHT:  app.settings.density = ds::SnowDensity::Light;  SaveSettings(app.settings); break;
        case ID_DENSITY_MEDIUM: app.settings.density = ds::SnowDensity::Medium; SaveSettings(app.settings); break;
        case ID_DENSITY_HEAVY:  app.settings.density = ds::SnowDensity::Heavy;  SaveSettings(app.settings); break;
        case ID_THRESH_LOW:     app.settings.threshold = ds::PlowThreshold::Low;    SaveSettings(app.settings); break;
        case ID_THRESH_MED:     app.settings.threshold = ds::PlowThreshold::Medium; SaveSettings(app.settings); break;
        case ID_THRESH_HIGH:    app.settings.threshold = ds::PlowThreshold::High;   SaveSettings(app.settings); break;
        case ID_FPS_24:         app.settings.targetFps = 24; SaveSettings(app.settings); app.timerNeedsReset = true; break;
        case ID_FPS_30:         app.settings.targetFps = 30; SaveSettings(app.settings); app.timerNeedsReset = true; break;
        case ID_FPS_60:         app.settings.targetFps = 60; SaveSettings(app.settings); app.timerNeedsReset = true; break;
        case ID_TOGGLE_OVER_MAX:
            app.settings.snowOverMaximized = !app.settings.snowOverMaximized;
            SaveSettings(app.settings);
            app.tracker.MarkDirty();
            break;
        case ID_TOGGLE_HIDE_FULLSCREEN:
            app.settings.hideInFullscreen = !app.settings.hideInFullscreen;
            SaveSettings(app.settings);
            app.tracker.MarkDirty();
            break;
        case ID_TOGGLE_AUTOSTART:
            SetAutostartEnabled(!IsAutostartEnabled());
            break;
        case ID_TRAY_EXIT:
            app.quitRequested = true;
            PostQuitMessage(0);
            break;
        default:
            break;
        }
        SyncSettingsUi(app);
        return 0;
    }

    case WM_HOTKEY:
        switch (static_cast<int>(wParam)) {
        case ID_HOTKEY_PAUSE:
            SendMessageW(hwnd, WM_COMMAND, ID_TRAY_PAUSE, 0);
            break;
        case ID_HOTKEY_SEASON: {
            int next = (static_cast<int>(app.settings.season) + 1) % 4;
            SendMessageW(hwnd, WM_COMMAND, ID_SEASON_WINTER + next, 0);
            break;
        }
        case ID_HOTKEY_ISLAND:
            SendMessageW(hwnd, WM_COMMAND, ID_TOGGLE_ISLAND, 0);
            break;
        case ID_HOTKEY_PLOW:
            SendMessageW(hwnd, WM_COMMAND, ID_TRAY_PLOW_NOW, 0);
            break;
        case ID_HOTKEY_PERCH:
            app.island.TogglePerch(app.tracker.Windows(), app.tracker.WindowCount());
            SyncSettingsUi(app);
            break;
        }
        return 0;

    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        HandleResizeAndMetrics(app);
        return 0;

    case WM_SETTINGCHANGE:
        if (wParam == SPI_SETWORKAREA) {
            HandleResizeAndMetrics(app);
        }
        return 0;

    case WM_ENDSESSION:
        if (wParam) {
            RemoveTrayIcon(app);
        }
        return 0;

    case WM_DESTROY:
        SyncHotkeys(hwnd, false);
        RemoveTrayIcon(app);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int RunSelfTest() {
    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);

    int w = 2560, h = 1600, gy = 1528;
    float dpi = 1.5f;

    ds::AudioMonitor audio;
    audio.Init();

    ds::HwMonitor hw;
    hw.Init();
    Sleep(40);
    hw.Update(GetTickCount64(), 0);
    const auto& hwT = hw.Telemetry();

    ds::MediaSessionMonitor media;
    media.Init();
    // Verify frozen-SMTC timeline progression + multi-tag LRC parser regression fixes
    bool timelineProgressOk = true;
    {
        int64_t p0 = ds::MediaSessionMonitor::ResolveVirtualPosMs(false, true, false, true, 0, 0, 0, 0, 0, 0, 180000, 1000, 150, 10000);
        int64_t p1 = ds::MediaSessionMonitor::ResolveVirtualPosMs(true, false, true, true, p0, 10000, 0, 180000, 1000, 0, 180000, 1000, 600, 10450);
        int64_t p2 = ds::MediaSessionMonitor::ResolveVirtualPosMs(true, false, true, true, p1, 10450, 0, 180000, 1000, 0, 180000, 1000, 1050, 10900);
        // Verify SMTC browser buffer jitter (-1300ms with same rawUpd) does NOT pull clock backwards, while real 25s seek does
        int64_t pNoLag = ds::MediaSessionMonitor::ResolveVirtualPosMs(true, false, true, true, p2, 10900, 0, 180000, 1000, 200, 180000, 1000, 1200, 11500);
        int64_t pAgeOver12 = ds::MediaSessionMonitor::ResolveVirtualPosMs(true, false, true, true, 25000, 35000, 10000, 180000, 2000, 10500, 180000, 3000, 15000, 35450);
        int64_t pSeek = ds::MediaSessionMonitor::ResolveVirtualPosMs(true, false, true, true, p2, 10900, 0, 180000, 1000, 45000, 180000, 2000, 50, 11350);
        timelineProgressOk = (p1 > p0 + 400) && (p2 > p1 + 400) && (pNoLag >= p2 + 500) && (pAgeOver12 >= 25400) && (pSeek >= 45000);

        ds::LrcLine lines[8] = {};
        int lrcCnt = ds::ParseLrcLyrics("[00:02.00][00:40.00]<00:02.10>First chorus\r\n[00:10.50]Second line", lines, 8);
        ds::LrcLine wordLines[2] = {};
        int wlCnt = ds::ParseLrcLyrics("[00:05.00]<00:05.00>Hello <00:05.60>world", wordLines, 2);
        timelineProgressOk = timelineProgressOk && (lrcCnt == 3) && (lines[0].timeMs == 2000) &&
                             (lines[1].timeMs == 10500) && (lines[2].timeMs == 40000) &&
                             (lstrcmpW(lines[0].text, L"First chorus") == 0) &&
                             (wlCnt == 1) && (wordLines[0].wordTagCount == 2) &&
                             (wordLines[0].wordTagRelMs[1] == 600);
    }
    ds::WeatherService weather;
    weather.Init(L"\u041c\u043e\u0441\u043a\u0432\u0430", 55.7558f, 37.6173f);

    ds::DynamicIsland island;
    island.Init(GetModuleHandleW(nullptr), 0, 0, w, dpi, 28, ds::ChibiType::SpiderMan, true);
    ds::IslandUiCommand cmd = {};
    island.Update(1.0f / 60.0f, audio.Telemetry(), hwT, media, weather, false, &cmd);

    // Switch through all 19 Chibis, Duo encounters, emotions, stopwatch mode, and long-idle tricks
    bool namesOk = true;
    for (int ci = 0; ci < ds::kChibiCount; ++ci) {
        auto ct = static_cast<ds::ChibiType>(ci);
        if (!ds::ChibiEngine::GetChibiDisplayName(ct) || !ds::ChibiEngine::GetChibiDisplayName(ct)[0]) namesOk = false;
        island.SetChibi(ct);
        island.Chibi().OnChibiClicked();
        if (ci % 4 == 0) island.TriggerGuestNow();
        island.Update(1.0f / 60.0f, audio.Telemetry(), hwT, media, weather, false, &cmd, &audio);
    }
    // Verify smooth return-to-island animation
    bool returnAnimOk = false;
    {
        island.TestBeginReturn(static_cast<float>(w) * 0.5f + 220.0f, 520.0f);
        bool perched = true, returning = true;
        float prog = 0.0f, yPrev = 520.0f, yMid = 520.0f;
        for (int f = 0; f < 10; ++f) island.TestStepReturn(1.0f / 60.0f, &perched, &returning, &prog, &yMid);
        for (int f = 0; f < 80; ++f) island.TestStepReturn(1.0f / 60.0f, &perched, &returning, &prog, &yPrev);
        returnAnimOk = (yMid < 520.0f) && !perched && !returning;
    }
    // Verify Wireless battery probe + Notes tab + T9 engine (RU<->EN layout fix, typo fix, prefix suggestions)
    ds::WirelessBatterySnapshot wBatSnap;
    int wBatCount = ds::DeviceBatteryMonitor::ProbeCountOnce(&wBatSnap);
    bool wirelessBatOk = (wBatCount >= 0);
    int prevNotes = island.NoteCount();
    island.TestAddNote(L"Тестовая заметка DesktopSnow");
    island.TestSelectTab(ds::IslandTab::Notes);
    bool notesOk = (island.NoteCount() == prevNotes + 1) && island.TestNotesEditing();
    island.TestSelectTab(ds::IslandTab::Telemetry);
    bool t9Ok = false;
    {
        ds::T9Engine t9;
        wchar_t out1[40] = {}, out2[40] = {}, out3[40] = {}, out4[40] = {}, out5[40] = {}, out6[40] = {}, out7[40] = {};
        bool f1 = t9.AutoCorrect(L"ghbdtn", out1, 40) && wcscmp(out1, L"привет") == 0;
        bool f2 = t9.AutoCorrect(L"превет", out2, 40) && wcscmp(out2, L"привет") == 0;
        bool f3 = t9.AutoCorrect(L"vjcrdf", out3, 40) && wcscmp(out3, L"москва") == 0;
        bool f4 = t9.AutoCorrect(L"жызнь", out4, 40) && wcscmp(out4, L"жизнь") == 0;
        bool f5 = t9.AutoCorrect(L"пРИВЕТ", out5, 40) && wcscmp(out5, L"Привет") == 0;
        bool f6 = t9.AutoCorrect(L"потомучто", out6, 40) && wcscmp(out6, L"потому что") == 0;
        bool f7 = t9.AutoCorrect(L"впринципе", out7, 40) && wcscmp(out7, L"в принципе") == 0;
        bool p1 = ds::T9Engine::NeedsCommaBefore(L"но") && ds::T9Engine::NeedsCommaBefore(L"чтобы") && ds::T9Engine::NeedsCommaBefore(L"поскольку");
        bool p2 = ds::T9Engine::NeedsCommaAfterIntro(L"привет", true) && ds::T9Engine::NeedsCommaAfterIntro(L"кстати", false) && ds::T9Engine::NeedsCommaAfterIntro(L"например", false);
        bool p3 = (ds::T9Engine::SentenceEndPunct(L"как дела") == L'?') &&
                  (ds::T9Engine::SentenceEndPunct(L"сегодня тепло") == L'.');
        ds::T9Suggestions sugs;
        t9.Suggest(L"прив", &sugs);
        // Test custom user shortcut (Idea 4)
        bool scOk = t9.SetShortcut(L"тст", L"тест-замена");
        wchar_t scOut[48] = {};
        scOk = scOk && t9.AutoCorrect(L"тст", scOut, 48) && wcscmp(scOut, L"тест-замена") == 0;
        t9.RemoveShortcut(t9.ShortcutCount() - 1);
        t9Ok = f1 && f2 && f3 && f4 && f5 && f6 && f7 && p1 && p2 && p3 && (sugs.count >= 1) && scOk;
    }
    island.SetStopwatchModeForTest(true);
    for (int f = 0; f < 4; ++f) {
        island.Update(1.0f / 60.0f, audio.Telemetry(), hwT, media, weather, false, &cmd, &audio);
    }
    bool stopwatchOk = island.IsStopwatchRunning() && (island.StopwatchSec() > 0.04f);
    island.SetStopwatchModeForTest(false);
    ds::ChibiType aiPartner = ds::ChibiEngine::GetGuestPartner(ds::ChibiType::Claude, 0);
    bool aiDuoOk = (aiPartner == ds::ChibiType::Gpt || aiPartner == ds::ChibiType::Gemini) &&
                   (ds::ChibiEngine::GetDuoRelation(ds::ChibiType::Claude, ds::ChibiType::Gemini) == ds::DuoRelation::PowerCombo ||
                    ds::ChibiEngine::GetDuoRelation(ds::ChibiType::Claude, ds::ChibiType::Gpt) == ds::DuoRelation::Rivals);
    bool duoCheckOk = namesOk && stopwatchOk && aiDuoOk &&
                      (ds::ChibiEngine::GetDuoRelation(ds::ChibiType::Scorpion, ds::ChibiType::SubZero) == ds::DuoRelation::Rivals) &&
                      (ds::ChibiEngine::GetDuoRelation(ds::ChibiType::SpiderMan, ds::ChibiType::IronMan) == ds::DuoRelation::PowerCombo) &&
                      (ds::ChibiEngine::GetDuoRelation(ds::ChibiType::Naruto, ds::ChibiType::Pikachu) == ds::DuoRelation::Friends);

    bool wxParseOk = false;
    bool ok1 = false, ok2 = false, ok3 = false, ok4 = false;
    {
        ds::CitySearchState omSearch = {};
        const char* omSearchJson = R"({"results":[{"name":"Moscow","country":"Russia","admin1":"Moscow","latitude":55.7558,"longitude":37.6173}]})";
        ok1 = ds::WeatherService::ParseOpenMeteoSearch(omSearchJson, omSearch) && omSearch.count == 1 && omSearch.items[0].lat > 55.0f;

        ds::CitySearchState nomSearch = {};
        const char* nomJson = R"([{"name":"Moscow","lat":"55.7505","lon":"37.6175","display_name":"Moscow, Central Federal District, Russia","address":{"city":"Moscow","state":"Moscow","country":"Russia"}}])";
        ok2 = ds::WeatherService::ParseNominatimSearch(nomJson, nomSearch) && nomSearch.count == 1 && nomSearch.items[0].lon > 37.0f;

        ds::WeatherSnapshot omFx = {};
        const char* omFxJson = R"({"current":{"temperature_2m":-4.5,"apparent_temperature":-9.2,"relative_humidity_2m":82,"wind_speed_10m":18.4,"weather_code":73},"daily":{"time":["2026-12-17","2026-12-18"],"weather_code":[73,3],"temperature_2m_max":[-2.0,0.5],"temperature_2m_min":[-7.0,-4.0]}})";
        ok3 = ds::WeatherService::ParseOpenMeteoForecast(omFxJson, omFx) && omFx.hasData && omFx.dayCount == 2 && omFx.weatherCode == 73;

        ds::WeatherSnapshot wtFx = {};
        const char* wtJson = R"({"current_condition":[{"temp_C":"-5","FeelsLikeC":"-10","humidity":"80","windspeedKmph":"22","weatherCode":"338"}],"weather":[{"date":"2026-12-17","maxtempC":"-2","mintempC":"-8","hourly":[{"weatherCode":"338"}]}]})";
        ok4 = ds::WeatherService::ParseWttrForecast(wtJson, wtFx) && wtFx.hasData && wtFx.dayCount >= 1 && wtFx.weatherCode == 73;
        wxParseOk = ok1 && ok2 && ok3 && ok4 && duoCheckOk;
    }
    island.Chibi().OnWindowChanged(true, true);
    island.Chibi().OnPlowEvent(true, false);
    island.Chibi().OnPlowEvent(false, true);
    island.Chibi().OnSnowmanSpawned();

    ds::ChibiEngine idleCheck;
    idleCheck.Reset();
    for (int f = 0; f < 190; ++f) {
        idleCheck.Update(0.1f, false, false, false, 0.0f, 45.0f);
    }
    bool idleTriggeredOk = idleCheck.IsIdlePerforming();

    bool glowOk = island.SelfTestKaraokeGlow(audio.Telemetry(), hwT);

    SendMessageW(island.Hwnd(), WM_LBUTTONUP, 0, 0);
    for (int f = 0; f < 40; ++f) {
        island.Update(1.0f / 60.0f, audio.Telemetry(), hwT, media, weather, false, &cmd);
    }
    bool islandExpandedOk = island.IsExpanded();
    island.ForceCollapse();
    for (int f = 0; f < 40; ++f) {
        island.Update(1.0f / 60.0f, audio.Telemetry(), hwT, media, weather, false, &cmd);
    }

    ds::SnowSim sim;
    sim.Init(w, h, gy, dpi);

    // Only 2 desktop windows (Island NOT in obstacle list -> snow passes right through Island!)
    ds::TrackedWindow wins[2] = {};
    wins[0].hwnd = reinterpret_cast<HWND>(1);
    wins[0].rect = { 400, 350, 900, 800 };
    wins[0].rawLeft = 400;

    wins[1].hwnd = reinterpret_cast<HWND>(2);
    wins[1].rect = { 600, 400, 1300, 900 };
    wins[1].rawLeft = 600;
    sim.SyncWindows(wins, 2, dpi, true);

    ds::AppSettings s;
    s.density = ds::SnowDensity::Heavy;
    s.threshold = ds::PlowThreshold::Low;

    for (int f = 0; f < 600; ++f) {
        sim.Step(1.0f / 30.0f, s);
    }

    int frontSum = 0, backOccludedSum = 0, backVisibleSum = 0;
    for (int b = 0; b < sim.Piles()[0].binCount; ++b) {
        frontSum += sim.Piles()[0].heights[b];
    }
    for (int b = 0; b < sim.Piles()[1].binCount; ++b) {
        if (sim.Piles()[1].occluded[b]) backOccludedSum += sim.Piles()[1].heights[b];
        else backVisibleSum += sim.Piles()[1].heights[b];
    }

    int insideFlakes = 0;
    for (int i = 0; i < sim.SnowflakeCount(); ++i) {
        const ds::Snowflake& fl = sim.Snowflakes()[i];
        if (!fl.active) continue;
        if (fl.x >= 400 && fl.x < 900 && fl.y >= 350 && fl.y < 800) insideFlakes++;
    }

    wins[0].rect.left += 60;
    wins[0].rect.right += 60;
    wins[0].rawLeft += 60;
    sim.SyncWindows(wins, 2, dpi, true);
    int dragFrontSum = 0;
    for (int b = 0; b < sim.Piles()[0].binCount; ++b) {
        dragFrontSum += sim.Piles()[0].heights[b];
    }
    sim.BrushWindowSpot(wins[0].hwnd, 650, 14.0f * dpi);
    sim.OnWindowShaken(wins[0].hwnd, 0.85f);

    sim.SyncWindows(wins, 1, dpi, true);
    int cascadeActive = 0;
    for (int i = 0; i < ds::kMaxParticles; ++i) {
        if (sim.Particles()[i].active) cascadeActive++;
    }
    // Cycle themes + pin check
    bool themesOk = true;
    for (int ti = 0; ti < ds::kThemeCount; ++ti) {
        auto th = static_cast<ds::IslandTheme>(ti);
        if (!ds::DynamicIsland::GetThemeDisplayName(th)[0]) themesOk = false;
        island.SetTheme(th);
    }
    island.SetTheme(ds::IslandTheme::AutoSeason);
    island.SetPinnedTop(true);
    island.SetPinnedTop(false);

    // Normal plow sweep (make sure both Truck and Walker complete cleanly back to Idle)
    sim.TriggerPlowNow(false, -1, ds::ChibiType::Naruto);
    bool sawPlowActive = false;
    for (int f = 0; f < 900; ++f) {
        sim.Step(1.0f / 30.0f, s);
        if (sim.Plow().phase != ds::PlowPhase::Idle) sawPlowActive = true;
    }
    bool snowmanCreated = sim.Snowman().present;
    bool plowFinished = (sim.Plow().phase == ds::PlowPhase::Idle);

    // Let fresh snow settle briefly, then run Giant Plow until completion + verify growing rolling ball
    for (int f = 0; f < 240; ++f) {
        sim.Step(1.0f / 30.0f, s);
    }
    sim.TriggerPlowNow(true, -1, ds::ChibiType::SpiderMan);
    bool sawGiantPlow = false;
    float maxBall = 0.0f;
    for (int f = 0; f < 1000; ++f) {
        sim.Step(1.0f / 30.0f, s);
        if (sim.Plow().isGiant) sawGiantPlow = true;
        if (sim.Plow().carriedSnow > maxBall) maxBall = sim.Plow().carriedSnow;
    }

    // Re-seed ground snow, then force Homelander mid-screen ambush & verify untouched right snow stays!
    for (int f = 0; f < 240; ++f) sim.Step(1.0f / 30.0f, s);
    sim.TriggerPlowNow(false, static_cast<int>(ds::PlowSpecialEvent::HomelanderLaser));
    bool sawHlAttack = false;
    bool sawExplosion = false;
    for (int f = 0; f < 750; ++f) {
        sim.Step(1.0f / 30.0f, s);
        if (sim.Plow().phase == ds::PlowPhase::HomelanderAttack) sawHlAttack = true;
        if (sim.ConsumeExplosion() || sim.Plow().truckDestroyed) sawExplosion = true;
    }
    bool slopedStopOk = false;
    {
        int rightRemain = 0;
        const uint16_t* gs = sim.GroundSnow();
        int gb = sim.GroundBins();
        for (int b = (gb * 3) / 4; b < gb; ++b) rightRemain += gs[b];
        slopedStopOk = themesOk && (rightRemain > 0);
    }

    // Verify Live Weather classification + storm lightning + cursor snowball throw + overhangs
    bool liveWxOk = (ds::WeatherService::ClassifyWeather(63, 18.0f) == ds::LiveWeatherKind::Rain) &&
                    (ds::WeatherService::ClassifyWeather(95, 32.0f) == ds::LiveWeatherKind::Storm) &&
                    (ds::WeatherService::ClassifyWeather(0, 8.0f) == ds::LiveWeatherKind::Clear);
    sim.SetLiveWeather(true, ds::LiveWeatherKind::Storm, 36.0f);
    for (int f = 0; f < 180; ++f) sim.Step(1.0f / 30.0f, s);
    sim.SetLiveWeather(false, ds::LiveWeatherKind::None, 0.0f);

    float tx = 0.0f, ty = 0.0f;
    island.GetChibiOverlayTarget(&tx, &ty);
    sim.LaunchThrowAtChibi(static_cast<float>(w) * 0.5f, static_cast<float>(h) * 0.4f, tx, ty);
    bool sawProjHit = false;
    for (int f = 0; f < 60; ++f) {
        sim.Step(1.0f / 30.0f, s);
        if (sim.ConsumeProjectileHit()) {
            sawProjHit = true;
            island.Chibi().OnProjectileReact(s.chibi);
        }
    }
    island.SetPomodoroMinutes(15);
    island.SetVinylMode(true);
    island.TogglePerch(wins, 1);
    island.TogglePerch(wins, 1);

    ds::Renderer renderer;
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"DesktopSnowTestWnd";
    RegisterClassExW(&wc);
    HWND testWnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                   L"DesktopSnowTestWnd", L"", WS_POPUP,
                                   0, 0, w, h, nullptr, nullptr, wc.hInstance, nullptr);
    renderer.Init(testWnd, w, h, dpi);

    ds::AudioTelemetry fakeAudio = {};
    fakeAudio.active = true;
    fakeAudio.bass = 0.7f;
    fakeAudio.mid = 0.5f;
    fakeAudio.high = 0.4f;
    for (int b = 0; b < 8; ++b) fakeAudio.bands[b] = 0.3f + 0.08f * b;

    // 1) Benchmark standalone Island at 60 FPS (collapsed + music + chibi)
    QueryPerformanceCounter(&t0);
    for (int f = 0; f < 120; ++f) {
        island.Update(1.0f / 60.0f, fakeAudio, hwT, media, weather, false, &cmd);
    }
    QueryPerformanceCounter(&t1);
    double islandMs = static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / (freq.QuadPart * 120);

    // 2) Benchmark full Snow + Island combined frame cost
    s.density = ds::SnowDensity::Medium;
    POINT ptZero = { 0, 0 };
    QueryPerformanceCounter(&t0);
    for (int f = 0; f < 120; ++f) {
        island.Update(1.0f / 30.0f, fakeAudio, hwT, media, weather, false, &cmd);
        sim.Step(1.0f / 30.0f, s);
        renderer.RenderAndPresent(testWnd, sim, ptZero);
    }
    QueryPerformanceCounter(&t1);
    double totalFrameMs = static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / (freq.QuadPart * 120);

    const ds::Season testSeasons[4] = { ds::Season::Winter, ds::Season::Spring, ds::Season::Summer, ds::Season::Autumn };
    const ds::PlowSpecialEvent testSpec[4] = {
        ds::PlowSpecialEvent::HomelanderLaser,
        ds::PlowSpecialEvent::ScorpionHarpoon,
        ds::PlowSpecialEvent::SubZeroFreeze,
        ds::PlowSpecialEvent::OmenPortal
    };
    for (int si = 0; si < 4; ++si) {
        s.season = testSeasons[si];
        sim.OnSeasonChanged(s.season);
        sim.TriggerPlowNow(false, static_cast<int>(testSpec[si]));
        for (int f = 0; f < 60; ++f) {
            sim.Step(1.0f / 30.0f, s);
            renderer.RenderAndPresent(testWnd, sim, ptZero);
        }
    }

    // Verify all 25 embedded PNG chibi sprites, real 16-band EQ DSP, cursor hug, and non-topmost default!
    int spritesLoaded = island.Chibi().PreloadAllSprites();
    bool topmostOffOk = (!island.IsPinnedTop()) &&
                        ((GetWindowLongPtrW(island.Hwnd(), GWL_EXSTYLE) & WS_EX_TOPMOST) == 0);
    bool hugOk = island.TestCursorHugCycle();
    bool eqDspOk = false;
    {
        ds::AudioEqEngine testEq;
        testEq.Init();
        testEq.ApplyPreset(0); // Flat
        float buf[512 * 2];
        double energyFlat = 0.0, energyBoost = 0.0;
        for (int i = 0; i < 512; ++i) {
            float v = sinf(2.0f * 3.14159265f * 64.0f * static_cast<float>(i) / 48000.0f) * 0.25f;
            buf[i * 2] = v; buf[i * 2 + 1] = v;
        }
        testEq.ProcessStereoInPlace(buf, 512, 48000.0f);
        for (int i = 256; i < 512; ++i) energyFlat += static_cast<double>(buf[i * 2]) * buf[i * 2];
        testEq.SetBandGainDb(2, 9.0f); // 64 Hz +9 dB
        for (int i = 0; i < 512; ++i) {
            float v = sinf(2.0f * 3.14159265f * 64.0f * static_cast<float>(i) / 48000.0f) * 0.25f;
            buf[i * 2] = v; buf[i * 2 + 1] = v;
        }
        testEq.ProcessStereoInPlace(buf, 512, 48000.0f);
        for (int i = 256; i < 512; ++i) energyBoost += static_cast<double>(buf[i * 2]) * buf[i * 2];
        eqDspOk = (energyBoost > energyFlat * 2.0);
        testEq.Shutdown();
    }

    PROCESS_MEMORY_COUNTERS_EX pmc = {};
    pmc.cb = sizeof(pmc);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));

    wchar_t report[1024] = {};
    swprintf_s(report,
               L"SELF_TEST: frontSnow=%d dragSnow=%d backOcc=%d backVis=%d cascade=%d insideFlakes=%d "
               L"plowRan=%d snowman=%d plowDone=%d giant=%d hlAttack=%d explosion=%d slopeOk=%d maxBall=%.1f "
               L"liveWxOk=%d wxParseOk=%d projHit=%d islandExp=%d idleTrick=%d timelineOk=%d glowOk=%d "
               L"chibis=%d sprites=%d topmostOffOk=%d eqDspOk=%d hugOk=%d "
               L"returnAnimOk=%d notesOk=%d t9Ok=%d wirelessBat=%d aiDuoOk=%d "
               L"cpuTemp=%.0f gpuTemp=%.0f ramGB=%.1f/%.0f "
               L"island60Ms=%.3f totalMs=%.3f WorkingSetKB=%llu PrivateKB=%llu\n",
               frontSum, dragFrontSum, backOccludedSum, backVisibleSum, cascadeActive, insideFlakes,
               sawPlowActive ? 1 : 0, snowmanCreated ? 1 : 0, plowFinished ? 1 : 0,
               sawGiantPlow ? 1 : 0, sawHlAttack ? 1 : 0, sawExplosion ? 1 : 0, slopedStopOk ? 1 : 0, maxBall,
               liveWxOk ? 1 : 0, wxParseOk ? 1 : 0, sawProjHit ? 1 : 0,
               islandExpandedOk ? 1 : 0, idleTriggeredOk ? 1 : 0, timelineProgressOk ? 1 : 0, glowOk ? 1 : 0,
               ds::kChibiCount, spritesLoaded, topmostOffOk ? 1 : 0, eqDspOk ? 1 : 0, hugOk ? 1 : 0,
               returnAnimOk ? 1 : 0, notesOk ? 1 : 0, t9Ok ? 1 : 0, wBatCount, aiDuoOk ? 1 : 0,
               hwT.cpuTempC, hwT.gpuTempC, hwT.ramUsedGb, hwT.ramTotalGb,
               islandMs, totalFrameMs,
               static_cast<unsigned long long>(pmc.WorkingSetSize / 1024),
               static_cast<unsigned long long>(pmc.PrivateUsage / 1024));

    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut && hOut != INVALID_HANDLE_VALUE) {
        char utf8[1024] = {};
        int len = WideCharToMultiByte(CP_UTF8, 0, report, -1, utf8, sizeof(utf8), nullptr, nullptr);
        DWORD written = 0;
        if (len > 1) WriteFile(hOut, utf8, static_cast<DWORD>(len - 1), &written, nullptr);
    }

    renderer.Shutdown();
    if (testWnd) DestroyWindow(testWnd);
    sim.Shutdown();
    island.Shutdown();
    weather.Shutdown();
    media.Shutdown();
    hw.Shutdown();
    audio.Shutdown();

    bool ok = (frontSum > 0) && (dragFrontSum == frontSum) && (backOccludedSum == 0) &&
              (backVisibleSum > 0) && (cascadeActive > 0) && (insideFlakes == 0) &&
              sawPlowActive && snowmanCreated && plowFinished && sawGiantPlow &&
              sawHlAttack && sawExplosion && slopedStopOk && liveWxOk && wxParseOk && sawProjHit &&
              islandExpandedOk && idleTriggeredOk && timelineProgressOk && glowOk &&
              returnAnimOk && notesOk && t9Ok && wirelessBatOk && aiDuoOk &&
              (hwT.ramTotalGb > 0.5f);
    return ok ? 0 : 1;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    if (lpCmdLine && wcsstr(lpCmdLine, L"--self-test") != nullptr) {
        return RunSelfTest();
    }

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\DesktopSnow_SingleInstance_v1");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return 0;
    }

    AppState app;
    g_app = &app;
    LoadSettings(app.settings);
    app.msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OverlayWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kWndClassName;
    if (!RegisterClassExW(&wc)) {
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    app.tracker.UpdateMonitorMetrics(nullptr);
    app.hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kWndClassName, L"DesktopSnow",
        WS_POPUP | WS_VISIBLE,
        app.tracker.MonitorLeft(), app.tracker.MonitorTop(),
        app.tracker.ScreenWidth(), app.tracker.ScreenHeight(),
        nullptr, nullptr, hInstance, nullptr);

    if (!app.hwnd) {
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    app.tracker.Init(app.hwnd);
    app.hTrayIcon = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                  GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                                  LR_DEFAULTCOLOR));
    if (!app.hTrayIcon) app.hTrayIcon = CreateSnowflakeTrayIcon();
    AddTrayIcon(app);

    app.audio.Init();
    app.hw.Init();
    app.media.Init();
    app.weather.Init(app.settings.cityName, app.settings.cityLat, app.settings.cityLon);
    app.battery.Start();
    app.island.Init(hInstance, app.tracker.MonitorLeft(), app.tracker.MonitorTop(),
                    app.tracker.ScreenWidth(), app.tracker.DpiScale(),
                    app.settings.islandOpacity,
                    app.settings.chibi, app.settings.showLyricsOnPill,
                    app.settings.liveWeatherSync, app.settings.adaptiveCoverGlass,
                    app.settings.vinylMode, app.settings.pomodoroMinutes);
    app.island.SetEnabled(app.settings.islandEnabled);
    app.island.SetT9Enabled(app.settings.t9Enabled);
    app.globalT9.Init(app.hwnd, &app.island.T9());
    app.globalT9.SetEnabled(app.settings.t9Enabled);
    app.island.SetTheme(app.settings.theme);
    app.island.SetSeason(app.settings.season);
    app.island.SetPinnedTop(app.settings.islandPinnedTop);
    app.island.SetLyricOffsetMs(app.settings.lyricOffsetMs);
    SyncIslandExtra(app);
    SyncHotkeys(app.hwnd, app.settings.hotkeysEnabled);
    if (app.settings.showUptimeCurrency && app.settings.usdRubLastDay != CurrentDayStamp()) {
        HANDLE hRate = CreateThread(nullptr, 0, FetchUsdRubProc, app.hwnd, 0, nullptr);
        if (hRate) CloseHandle(hRate);
    }

    app.renderer.Init(app.hwnd, app.tracker.ScreenWidth(), app.tracker.ScreenHeight(), app.tracker.DpiScale());
    app.sim.Init(app.tracker.ScreenWidth(), app.tracker.ScreenHeight(), app.tracker.GroundY(), app.tracker.DpiScale());
    app.sim.SetActiveChibi(app.settings.chibi);
    app.sim.OnSeasonChanged(app.settings.season);
    app.widgets.Init(hInstance, app.tracker.MonitorLeft(), app.tracker.MonitorTop(),
                     app.tracker.ScreenWidth(), app.tracker.ScreenHeight(), app.tracker.DpiScale(),
                     [](void* ctx, int act) { static_cast<AppState*>(ctx)->island.ControlMedia(act); }, &app);
    SyncIslandExtra(app);

    app.tracker.Update(GetTickCount64(), app.settings.snowOverMaximized, app.settings.hideInFullscreen);
    ds::IslandUiCommand initCmd = {};
    app.island.Update(0.016f, app.audio.Telemetry(), app.hw.Telemetry(),
                      app.media, app.weather, false, &initCmd, &app.audio, &app.battery);
    SyncSimWindows(app, false);
    app.prevWinCount = app.tracker.WindowCount();
    app.prevFgHwnd = GetForegroundWindow();

    HANDLE hTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!hTimer) {
        hTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    }

    LARGE_INTEGER qpcFreq, lastTick, nextFrameTick;
    QueryPerformanceFrequency(&qpcFreq);
    QueryPerformanceCounter(&lastTick);
    nextFrameTick = lastTick;
    float snowAccumDt = 0.0f;

    auto armTimerMs = [&](int delayMs) {
        if (!hTimer || delayMs <= 0) return;
        LARGE_INTEGER due = {};
        due.QuadPart = -static_cast<LONGLONG>(delayMs) * 10000LL;
        SetWaitableTimer(hTimer, &due, 0, nullptr, nullptr, FALSE);
    };

    MSG msg = {};
    while (!app.quitRequested) {
        bool snowActive = !app.settings.paused && !app.hiddenByFullscreen;
        bool islandActive = app.settings.islandEnabled && !app.hiddenByFullscreen;
        bool widgetsActive = app.widgets.HasAnyActive() && !app.hiddenByFullscreen;

        if (!snowActive && !islandActive && !widgetsActive && !app.hiddenByFullscreen) {
            if (hTimer) CancelWaitableTimer(hTimer);
            MsgWaitForMultipleObjectsEx(0, nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        } else {
            if (app.timerNeedsReset) {
                QueryPerformanceCounter(&lastTick);
                nextFrameTick = lastTick;
                snowAccumDt = 0.0f;
                app.timerNeedsReset = false;
            }
            LARGE_INTEGER nowQpc;
            QueryPerformanceCounter(&nowQpc);
            LONGLONG remTicks = nextFrameTick.QuadPart - nowQpc.QuadPart;
            int waitMs = remTicks > 0 ? static_cast<int>((remTicks * 1000LL + qpcFreq.QuadPart - 1) / qpcFreq.QuadPart) : 0;
            if (waitMs > 0) {
                armTimerMs(waitMs);
                MsgWaitForMultipleObjectsEx(hTimer ? 1 : 0, hTimer ? &hTimer : nullptr,
                                            static_cast<DWORD>(waitMs + 50), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            }
        }

        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                app.quitRequested = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (app.quitRequested) break;

        if (app.settings.paused && !app.settings.islandEnabled && !app.widgets.HasAnyActive()) {
            continue;
        }

        LARGE_INTEGER nowTick;
        QueryPerformanceCounter(&nowTick);
        bool forceImmediate = app.island.ConsumeExpandJustTriggered();
        if (nowTick.QuadPart < nextFrameTick.QuadPart && !forceImmediate) {
            continue;
        }

        float dt = static_cast<float>(nowTick.QuadPart - lastTick.QuadPart) / static_cast<float>(qpcFreq.QuadPart);
        lastTick = nowTick;
        if (dt <= 0.0f) dt = 1.0f / 60.0f;
        if (dt > 0.2f) dt = 0.05f;

        uint64_t nowMs = GetTickCount64();
        static uint64_t lastRateCheckMs = nowMs;
        static uint64_t lastCompanionTickMs = nowMs;
        if (app.settings.islandEnabled && (nowMs - lastCompanionTickMs) >= 60000ULL) {
            lastCompanionTickMs = nowMs;
            int curIdx = ds::ClampInt(static_cast<int>(app.settings.chibi), 0, ds::kChibiCount - 1);
            app.settings.heroMin[curIdx] += 1;
            app.settings.chibiCompanionMinutes = app.settings.heroMin[curIdx];
            app.island.SetCompanionMinutes(app.settings.chibiCompanionMinutes);
            int fLvlNow = ds::ChibiEngine::FriendshipLevelFromXp(app.settings.heroXp[curIdx]);
            int xpPeriodMin = (fLvlNow >= 3) ? 4 : 5; // Lv 3+ perk: faster XP gain!
            if ((app.settings.heroMin[curIdx] % xpPeriodMin) == 0) {
                app.island.AddFriendshipXp(1);
                app.settings.heroXp[curIdx] += 1;
                app.settings.chibiFriendshipXp = app.settings.heroXp[curIdx];
                SaveSettings(app.settings);
                SyncSettingsUi(app);
            } else if ((app.settings.heroMin[curIdx] % 5) == 0) {
                SaveSettings(app.settings);
            }
        }
        if (nowMs - lastRateCheckMs >= 1800000ULL) {
            lastRateCheckMs = nowMs;
            int today = CurrentDayStamp();
            if (app.settings.showUptimeCurrency && app.settings.usdRubLastDay != today) {
                HANDLE hRate = CreateThread(nullptr, 0, FetchUsdRubProc, app.hwnd, 0, nullptr);
                if (hRate) CloseHandle(hRate);
            }
            if (app.settings.focusTodayDay != today) {
                app.settings.focusTodayDay = today;
                app.settings.focusTodayCycles = 0;
                app.settings.focusTodayMinutes = 0;
                app.island.SetFocusStats(0, 0);
            }
        }
        bool windowsChanged = app.tracker.Update(nowMs, app.settings.snowOverMaximized, app.settings.hideInFullscreen);

        if (app.settings.hideInFullscreen && app.tracker.IsFullscreenAppActive()) {
            if (!app.hiddenByFullscreen) {
                app.hiddenByFullscreen = true;
                POINT pt = { app.tracker.MonitorLeft(), app.tracker.MonitorTop() };
                app.renderer.ClearAndPresentEmpty(app.hwnd, pt);
                app.island.Update(dt, app.audio.Telemetry(), app.hw.Telemetry(),
                                  app.media, app.weather, !app.settings.islandPinnedTop, nullptr, &app.audio, &app.battery);
            }
            if (!app.settings.islandPinnedTop || !app.settings.islandEnabled) {
                nextFrameTick.QuadPart = nowTick.QuadPart + (qpcFreq.QuadPart / 2);
                continue;
            }
            // Keep pinned Island responsive right above fullscreen windows/apps!
            app.audio.Update(dt);
            app.hw.Update(nowMs, app.island.IsExpanded() && app.island.ActiveTab() == ds::IslandTab::Telemetry ? 900 : 5000,
                          app.island.IsExpanded() && app.island.ActiveTab() == ds::IslandTab::Telemetry);
            ds::IslandUiCommand pinCmd = {};
            app.island.Update(dt, app.audio.Telemetry(), app.hw.Telemetry(), app.media, app.weather, false, &pinCmd, &app.audio, &app.battery);
            if (pinCmd.savePinnedTop) {
                app.settings.islandPinnedTop = pinCmd.pinnedTop;
                SaveSettings(app.settings);
            }
            int pinHz = app.island.NeedsFastFrame(app.audio.Telemetry()) ? 60 : 12;
            nextFrameTick.QuadPart = nowTick.QuadPart + (qpcFreq.QuadPart / pinHz);
            continue;
        } else if (app.hiddenByFullscreen) {
            app.hiddenByFullscreen = false;
            windowsChanged = true;
            snowAccumDt = 0.0f;
        }

        // Track global keyboard/mouse activity for long-idle Chibi behaviors & 6s cursor hug!
        LASTINPUTINFO lii = { sizeof(lii) };
        if (GetLastInputInfo(&lii)) {
            DWORD idleMs = GetTickCount() - lii.dwTime;
            app.island.NotifyIdleState(static_cast<float>(idleMs) * 0.001f);
            if (!app.hasLastInputTick) {
                app.lastInputTick = lii.dwTime;
                app.hasLastInputTick = true;
            } else if (lii.dwTime != app.lastInputTick) {
                app.lastInputTick = lii.dwTime;
                app.island.Chibi().NotifyUserActivity();
            }
        }
        if (windowsChanged) {
            NotifyDesktopWindowEvents(app, nowMs);
            app.island.NotifyForegroundApp(GetForegroundWindow());
        }
        app.island.UpdatePerchTarget(app.tracker.Windows(), app.tracker.WindowCount());

        // Track whether any active surface needs real-time CPU/GPU/RAM/Battery telemetry
        bool widgetsNeedHw = app.settings.widgetsEnabled && !app.hiddenByFullscreen &&
                             ((app.settings.widgetMask & ((1u << ds::W_TELEMETRY) | (1u << ds::W_BATTERY))) != 0);
        bool islandNeedsHw = app.settings.islandEnabled &&
                             ((app.island.IsExpanded() && app.island.ActiveTab() == ds::IslandTab::Telemetry) ||
                              (app.settings.notchMode && app.settings.notchShowSysMini));
        if (forceImmediate) {
            app.hw.Update(nowMs, 0, true);
            app.battery.RequestRefresh();
        } else if (widgetsNeedHw || islandNeedsHw) {
            app.hw.Update(nowMs, 850, true);
        } else if (app.settings.islandEnabled) {
            // Thermal-only fast check when collapsed and telemetry widget is off
            app.hw.Update(nowMs, 5000, false);
        }

        // Island runs up to 60 FPS whenever animating, near cursor, expanded, perched, or music/timer is playing
        if (app.settings.islandEnabled) {
            app.audio.Update(dt);
            ds::IslandUiCommand uiCmd = {};
            app.island.Update(dt, app.audio.Telemetry(), app.hw.Telemetry(),
                              app.media, app.weather, false, &uiCmd, &app.audio, &app.battery);
            bool needSave = false;
            if (uiCmd.saveCity && uiCmd.cityName[0]) {
                lstrcpynW(app.settings.cityName, uiCmd.cityName, 64);
                app.settings.cityLat = uiCmd.cityLat;
                app.settings.cityLon = uiCmd.cityLon;
                needSave = true;
            }
            if (uiCmd.saveLiveWeatherSync) {
                app.settings.liveWeatherSync = uiCmd.liveWeatherSync;
                if (app.settings.liveWeatherSync) app.weather.RequestRefresh();
                needSave = true;
            }
            if (uiCmd.saveVinyl) {
                app.settings.vinylMode = uiCmd.vinylMode;
                needSave = true;
            }
            if (uiCmd.savePomodoro) {
                app.settings.pomodoroMinutes = uiCmd.pomodoroMinutes;
                needSave = true;
            }
            if (uiCmd.saveChibi) {
                int cIdx = ds::ClampInt(static_cast<int>(uiCmd.chibi), 0, ds::kChibiCount - 1);
                app.settings.chibi = uiCmd.chibi;
                app.settings.chibiFriendshipXp = app.settings.heroXp[cIdx];
                app.settings.chibiCompanionMinutes = app.settings.heroMin[cIdx];
                app.sim.SetActiveChibi(app.settings.chibi);
                SyncIslandExtra(app);
                needSave = true;
            }
            if (uiCmd.saveLyricOffset) {
                app.settings.lyricOffsetMs = uiCmd.lyricOffsetMs;
                needSave = true;
            }
            if (uiCmd.saveTheme) {
                app.settings.theme = uiCmd.theme;
                needSave = true;
            }
            if (uiCmd.savePinnedTop) {
                app.settings.islandPinnedTop = uiCmd.pinnedTop;
                needSave = true;
            }
            if (uiCmd.saveT9) {
                app.settings.t9Enabled = uiCmd.t9Enabled;
                app.globalT9.SetEnabled(app.settings.t9Enabled);
                needSave = true;
            }
            if (uiCmd.saveXp) {
                int cIdx = ds::ClampInt(static_cast<int>(app.settings.chibi), 0, ds::kChibiCount - 1);
                app.settings.heroXp[cIdx] += uiCmd.xpDelta;
                app.settings.chibiFriendshipXp = app.settings.heroXp[cIdx];
                needSave = true;
            }
            if (uiCmd.triggerHolidayBurst) {
                app.sim.TriggerHolidayBurst();
            }
            if (uiCmd.saveFocus) {
                app.settings.focusTodayDay = CurrentDayStamp();
                app.settings.focusTodayCycles += uiCmd.focusCyclesDelta;
                app.settings.focusTodayMinutes += uiCmd.focusMinutesDelta;
                needSave = true;
            }
            if (uiCmd.saveAudioFx) {
                app.settings.musicVisualizerEnabled = uiCmd.musicVisualizerEnabled;
                app.settings.extendedEqEnabled = uiCmd.extendedEqEnabled;
                needSave = true;
            }
            if (uiCmd.openSettings) {
                OpenSettingsUi(app);
            }
            if (needSave) {
                SaveSettings(app.settings);
                SyncSettingsUi(app);
            }
        }

        const ds::WeatherSnapshot& wSnap = app.island.CurrentWeather();
        ds::LiveWeatherKind wxKind = (app.settings.liveWeatherSync && wSnap.hasData)
            ? ds::WeatherService::ClassifyWeather(wSnap.weatherCode, wSnap.windKmh)
            : ds::LiveWeatherKind::None;
        app.sim.SetLiveWeather(app.settings.liveWeatherSync, wxKind, wSnap.windKmh);

        if (!app.settings.paused) {
            float snowTargetDt = 1.0f / static_cast<float>(app.settings.targetFps);
            if (windowsChanged) {
                SyncSimWindows(app, true);
                app.renderer.ForceCleanPresent();
                snowAccumDt = snowTargetDt;
            }
            HWND brushHwnd = nullptr;
            int brushScrX = 0;
            float brushRad = 0.0f;
            if (app.island.ConsumePerchBrush(&brushHwnd, &brushScrX, &brushRad)) {
                app.sim.BrushWindowSpot(brushHwnd, brushScrX - app.tracker.MonitorLeft(), brushRad);
            }
            snowAccumDt += dt;
            if (snowAccumDt >= snowTargetDt - 0.002f) {
                float stepDt = snowAccumDt;
                if (stepDt > 0.08f) stepDt = snowTargetDt;
                snowAccumDt = 0.0f;

                POINT ptCur = {};
                const POINT* pCurClient = nullptr;
                if (GetCursorPos(&ptCur)) {
                    ptCur.x -= app.tracker.MonitorLeft();
                    ptCur.y -= app.tracker.MonitorTop();
                    pCurClient = &ptCur;
                }
                float chibiX = 0.0f, chibiY = 0.0f;
                app.island.GetChibiOverlayTarget(&chibiX, &chibiY);
                app.sim.Step(stepDt, app.settings, pCurClient, chibiX, chibiY, app.settings.islandEnabled);

                bool plowGiant = false;
                if (app.sim.ConsumePlowStarted(&plowGiant)) {
                    app.island.Chibi().OnPlowEvent(plowGiant, false);
                    app.island.ShowSpeechBubble(plowGiant ? L"\u041e\u0433\u043e! \u041c\u0435\u0433\u0430-\u0443\u0431\u043e\u0440\u0449\u0438\u043a!" : L"\u0423\u0431\u043e\u0440\u043a\u0430!", 3.2f);
                    app.island.AddFriendshipXp(1);
                }
                if (app.sim.ConsumeExplosion()) {
                    app.island.Chibi().OnPlowEvent(false, true);
                    app.island.ShowSpeechBubble(L"\u0411\u0423\u041c!", 2.8f);
                    app.island.AddFriendshipXp(2);
                }
                if (app.sim.ConsumeFigurineSpawned()) {
                    app.island.Chibi().OnSnowmanSpawned();
                    app.island.AddFriendshipXp(2);
                }
                if (app.sim.ConsumeProjectileHit()) {
                    app.island.Chibi().OnProjectileReact(app.settings.chibi);
                    app.island.AddFriendshipXp(1);
                }
                if (app.sim.ConsumeIcicleBroken()) {
                    app.island.Chibi().OnWindowChanged(true, false);
                    app.island.AddFriendshipXp(1);
                }
                if (app.sim.ConsumeLightning()) {
                    app.island.Chibi().OnLightning();
                }
                POINT winPos = { app.tracker.MonitorLeft(), app.tracker.MonitorTop() };
                app.renderer.RenderAndPresent(app.hwnd, app.sim, winPos);
            }
        }

        // Schedule next tick: 60 Hz when Island needs fast motion, targetFps when snow active, 20 Hz widgets, 12 Hz calm idle
        if (app.widgets.HasAnyActive()) {
            ds::DesktopWidgetFeed wf = {};
            app.island.GetDesktopLyrics(wf.prev2, wf.prev1, wf.cur, wf.next1, wf.next2, 128,
                                        &wf.playing, &wf.hasLrc, wf.title, wf.artist,
                                        &wf.posMs, &wf.durMs, &wf.cover56);
            app.weather.CopyWeather(&wf.weather);
            wf.usdRub = app.settings.usdRubRate;
            wf.usdRubPrev = app.settings.usdRubPrevRate;
            wf.dndActive = app.island.IsDndActive();
            app.widgets.Update(dt, app.audio.Telemetry(), app.hw.Telemetry(), wf, app.hiddenByFullscreen);
        }
        bool islandNeeds60 = app.settings.islandEnabled && app.island.NeedsFastFrame(app.audio.Telemetry());
        int masterHz = islandNeeds60 ? 60 : (!app.settings.paused ? app.settings.targetFps : (app.widgets.HasAnyActive() ? 20 : 12));
        nextFrameTick.QuadPart = nowTick.QuadPart + (qpcFreq.QuadPart / masterHz);
    }

    if (hTimer) CloseHandle(hTimer);
    RemoveTrayIcon(app);
    if (app.hTrayIcon) DestroyIcon(app.hTrayIcon);
    app.settingsWnd.Close();
    app.widgets.Shutdown();
    ds::WinTheme::ReleaseWallpaperCache();
    app.globalT9.Shutdown();
    app.battery.Shutdown();
    app.island.Shutdown();
    app.weather.Shutdown();
    app.media.Shutdown();
    app.hw.Shutdown();
    app.audio.Shutdown();
    app.renderer.Shutdown();
    app.sim.Shutdown();
    app.tracker.Shutdown();
    if (app.hwnd) DestroyWindow(app.hwnd);
    if (hMutex) CloseHandle(hMutex);
    g_app = nullptr;
    return 0;
}
