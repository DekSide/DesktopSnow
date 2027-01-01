#pragma once
#include "types.h"

namespace ds {

struct WinThemeState {
    bool transparencyOn = true;
    bool appsDark = true;
    bool systemDark = true;
    bool titlebarAccent = false;
    bool taskbarCenter = true;
    bool taskbarAutoHide = false;
    bool taskbarMinimal = false;
    bool winAnimations = true;
    bool fastMenus = false;
    int accentPreset = 0;      // 0..7
};

struct WindhawkModStatus {
    bool installed = false;
    wchar_t theme[48] = {};
};

struct WindhawkStatus {
    bool appInstalled = false;
    wchar_t exePath[MAX_PATH] = {};
    WindhawkModStatus taskbar;
    WindhawkModStatus startMenu;
    WindhawkModStatus explorer;
    WindhawkModStatus notifCenter;
    WindhawkModStatus dockAnim;
    WindhawkModStatus winAnim;
};

constexpr int kWinAccentCount = 8;
constexpr int kMacWallpaperCount = 8;

namespace WinTheme {

WinThemeState ReadState();
WindhawkStatus ReadWindhawkStatus();
bool OpenWindhawk();
bool CopyLiquidGlassPresetGuide();
bool SetTransparency(bool on);
bool SetAppsDarkTheme(bool dark);
bool SetSystemDarkTheme(bool dark);
bool SetTitlebarAccent(bool on);
bool SetAccentPreset(int idx);
bool SetTaskbarCenter(bool center);
bool SetTaskbarAutoHide(bool on);
bool SetTaskbarMinimal(bool minimal);
bool SetWindowAnimations(bool on);
bool SetFastMenus(bool fast);
void ApplyIosLiquidGlassPreset();
void ResetWindowsDefaults();
void RestartExplorer();
void OpenPersonalizationSettings(int page); // 0=Colors, 1=Themes, 2=Taskbar
void ApplyWindowBackdrop(HWND hwnd, int backdropMode); // 0=None, 1=Mica, 2=Acrylic, 3=Tabbed

const wchar_t* GetAccentName(int idx);
void GetAccentRgb(int idx, uint8_t& r, uint8_t& g, uint8_t& b);

const wchar_t* GetWallpaperName(int idx);
const wchar_t* GetWallpaperDesc(int idx);
int GetSeasonWallpaperIdx(Season s);
bool SaveOriginalWallpaperIfEmpty(wchar_t* buf, int cap);
bool GenerateAndApplyWallpaper(int idx, bool darkVariant, int targetW, int targetH,
                               const wchar_t* backupPath, wchar_t* outSavedPath, int outCap);
bool RestoreWallpaper(const wchar_t* backupPath);
bool OpenWallpapersFolder();
const uint32_t* GetWallpaperThumb(int idx, bool darkVariant, int w, int h);
void ReleaseWallpaperCache();

} // namespace WinTheme
} // namespace ds
