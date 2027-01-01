#pragma once
#include "types.h"
#include "audio_monitor.h"
#include "hw_monitor.h"
#include "weather_service.h"

namespace ds {

constexpr int kWidgetCount = 14;

enum WidgetId : int {
    W_DOT_EYE     = 0,
    W_DOT_HEART   = 1,
    W_DOT_SMILE   = 2,
    W_DOT_SATURN  = 3,
    W_ANALOG_CLK  = 4,
    W_FLIP_CLK    = 5,
    W_TELEMETRY   = 6,
    W_POMODORO    = 7,
    W_WEATHER     = 8,
    W_PLAYER      = 9,
    W_CALENDAR    = 10,
    W_CURRENCY    = 11,
    W_EQUALIZER   = 12,
    W_BATTERY     = 13
};

using WidgetMediaCb = void(*)(void* ctx, int action); // 0=Prev, 1=PlayPause, 2=Next

struct WidgetStyleOptions {
    bool widgetsOn          = false;
    bool locked             = false;
    uint32_t mask           = 0x0FFFu;
    int material            = 0;     // 0..7
    int shadow              = 1;     // 0..2
    int border              = 1;     // 0..2
    int sizePct             = 100;   // 85, 100, 120
    int opacityPct          = 88;    // 40, 65, 85, 100
    int cornerStyle         = 1;     // 0=Sharp, 1=Rounded, 2=Soft
    int accentPreset        = 0;     // 0..5
    int fontStyle           = 0;     // 0=Segoe UI Variable, 1=Segoe UI, 2=Bahnschrift, 3=Consolas
    bool clock24h           = true;
    bool showSeconds        = true;
    bool showDate           = true;
    bool showCity           = true;
    bool showWeatherExtra   = true;
    int eqStyle             = 0;     // 0=Bars, 1=Dots, 2=Mirror Wave
    int dotStyle            = 0;     // 0=Round LED, 1=Square Pixel, 2=Soft Glow
    int paddingMode         = 1;     // 0=Compact, 1=Balanced, 2=Airy
    bool showHeader         = true;
    bool showBorderShine    = true;
    bool desktopLyricsOn    = false;
    int desktopLyricsSize   = 1;     // 0..2
};

struct DesktopWidgetFeed {
    wchar_t prev2[128] = {};
    wchar_t prev1[128] = {};
    wchar_t cur[128]   = {};
    wchar_t next1[128] = {};
    wchar_t next2[128] = {};
    wchar_t title[96]  = {};
    wchar_t artist[64] = {};
    bool playing       = false;
    bool hasLrc        = false;
    int64_t posMs      = 0;
    int64_t durMs      = 0;
    const uint32_t* cover56 = nullptr;
    WeatherSnapshot weather = {};
    float usdRub       = 0.0f;
    float usdRubPrev   = 0.0f;
    bool dndActive     = false;
};

class DesktopWidgets {
public:
    bool Init(HINSTANCE hInst, int monLeft, int monTop, int monW, int monH, float dpiScale,
              WidgetMediaCb mediaCb = nullptr, void* cbCtx = nullptr);
    void Shutdown();
    void OnDisplayMetrics(int monLeft, int monTop, int monW, int monH, float dpiScale);

    void Configure(const WidgetStyleOptions& opts);
    void Update(float dt, const AudioTelemetry& audio, const HardwareTelemetry& hw,
                const DesktopWidgetFeed& feed, bool hiddenByFullscreen);
    void ResetPositions();
    void ForceRedraw() { m_forceRedraw = true; m_lastLyrSig[0] = 0; }

    bool HasAnyActive() const { return m_opts.widgetsOn || m_opts.desktopLyricsOn; }
    static const wchar_t* GetWidgetName(int idx);
    static const wchar_t* GetMaterialName(int idx);
    static const wchar_t* GetAccentName(int idx);
    static const wchar_t* GetFontStyleName(int idx);
    static const wchar_t* GetEqStyleName(int idx);
    static const wchar_t* GetDotStyleName(int idx);
    bool SelfTestRender();

private:
    struct CardRect {
        float pad = 0.0f;      // shadow margin around card
        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f; // card outer edge
        float rad = 18.0f;     // clamped corner radius
        float ix0 = 0.0f, iy0 = 0.0f, ix1 = 0.0f, iy1 = 0.0f; // safe adaptive inner content rect
        float iw = 0.0f, ih = 0.0f;
    };

    struct WidgetItem {
        HWND hwnd = nullptr;
        HDC hdc = nullptr;
        HBITMAP bmp = nullptr;
        HBITMAP oldBmp = nullptr;
        uint32_t* px = nullptr;
        int w = 0, h = 0;
        int x = 40, y = 80;
        bool dragging = false;
        POINT dragOff = {};
        RECT mediaBtn[3] = {};
    };

    static LRESULT CALLBACK WidgetWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK LyricsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleWidgetMsg(int idx, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void EnsureWidget(int idx);
    void DestroyWidget(int idx);
    void EnsureScratch(int w, int h);
    void FreeScratch();
    void DrawTextARGB(uint32_t* px, int w, int h, HFONT f, const wchar_t* text, RECT rc,
                      uint8_t tr, uint8_t tg, uint8_t tb, UINT flags, uint8_t alphaMul = 255);

    CardRect ComputeCardRect(int w, int h, float scale) const;
    void DrawMaterialCard(uint32_t* dst, int w, int h, const CardRect& cr);
    void DrawDotCell(uint32_t* dst, int w, int h, float cx, float cy, float cellR,
                     uint8_t r, uint8_t g, uint8_t b, uint8_t a, bool on) const;
    void DrawDotMatrixEye(uint32_t* dst, int w, int h, const CardRect& cr, bool light, float blink, float lookX, float lookY, uint8_t ar, uint8_t ag, uint8_t ab);
    void DrawDotMatrixHeart(uint32_t* dst, int w, int h, const CardRect& cr, bool light, float beat, uint8_t ar, uint8_t ag, uint8_t ab);
    void DrawDotMatrixSmile(uint32_t* dst, int w, int h, const CardRect& cr, bool light, float bounce, uint8_t ar, uint8_t ag, uint8_t ab);
    void DrawDotMatrixSaturn(uint32_t* dst, int w, int h, const CardRect& cr, bool light, float phase, uint8_t ar, uint8_t ag, uint8_t ab);
    void DrawWeatherGlyph(uint32_t* dst, int w, int h, float cx, float cy, float sz, int wmoCode, bool light);
    void DrawEqChart(uint32_t* dst, int w, int h, float x0, float y0, float x1, float y1, float s, uint8_t ar, uint8_t ag, uint8_t ab, uint8_t subR, uint8_t subG, uint8_t subB);
    void GetAccentColor(bool light, uint8_t& r, uint8_t& g, uint8_t& b) const;

    void RenderWidget(int idx, const AudioTelemetry& audio, const HardwareTelemetry& hw, const DesktopWidgetFeed& feed);
    void RecreateFonts();
    void RecreateLyricsFonts();
    void EnsureLyricsWnd();
    void DestroyLyricsWnd();
    void RenderLyrics(const DesktopWidgetFeed& feed, float bass);

    void LoadWidgetPositions();
    void SaveWidgetPositions() const;

    HINSTANCE m_hInst = nullptr;
    WidgetMediaCb m_mediaCb = nullptr;
    void* m_cbCtx = nullptr;
    int m_monLeft = 0, m_monTop = 0, m_monW = 1920, m_monH = 1080;
    float m_dpi = 1.0f;

    WidgetStyleOptions m_opts = {};
    bool m_hiddenFs = false;
    bool m_forceRedraw = false;

    float m_time = 0.0f;
    float m_widgetAccum = 0.0f;
    float m_pomoSec = 25.0f * 60.0f;
    bool m_pomoRunning = false;
    float m_blinkTimer = 3.2f;
    float m_blinkVal = 0.0f;
    float m_eqBars[16] = {};

    WidgetItem m_items[kWidgetCount] = {};

    // Reusable text raster scratch DIB (eliminates per-text CreateDIBSection overhead!)
    HDC m_scratchHdc = nullptr;
    HBITMAP m_scratchBmp = nullptr;
    HBITMAP m_scratchOld = nullptr;
    uint32_t* m_scratchPx = nullptr;
    int m_scratchW = 0, m_scratchH = 0;

    // Fullscreen desktop karaoke lyrics overlay behind windows
    HWND m_lyrHwnd = nullptr;
    HDC m_lyrHdc = nullptr;
    HBITMAP m_lyrBmp = nullptr;
    HBITMAP m_lyrOldBmp = nullptr;
    uint32_t* m_lyrPx = nullptr;
    int m_lyrW = 0, m_lyrH = 0;
    wchar_t m_lastLyrSig[384] = {};

    HFONT m_fLyrBig = nullptr;
    HFONT m_fLyrSub = nullptr;
    HFONT m_fLyrDim = nullptr;
    HFONT m_fClockBig = nullptr;
    HFONT m_fClockMid = nullptr;
    HFONT m_fTitle = nullptr;
    HFONT m_fSmall = nullptr;
    HFONT m_fTiny = nullptr;
};

} // namespace ds
