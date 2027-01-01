#pragma once
#include "types.h"
#include "audio_monitor.h"
#include "hw_monitor.h"
#include "media_session.h"
#include "weather_service.h"
#include "chibi_engine.h"
#include "t9_engine.h"
#include "device_battery.h"
#include "audio_eq.h"

namespace ds {

struct TextCacheEntry {
    uint64_t hash = 0;
    uint32_t lastUsedTick = 0;
    int16_t width = 0;
    int16_t height = 0;
    uint8_t* alpha = nullptr;
    bool valid = false;
};

struct IslandUiCommand {
    bool saveCity = false;
    wchar_t cityName[64] = {};
    float cityLat = 0.0f;
    float cityLon = 0.0f;

    bool saveLiveWeatherSync = false;
    bool liveWeatherSync = false;

    bool saveVinyl = false;
    bool vinylMode = false;

    bool savePomodoro = false;
    int pomodoroMinutes = 25;

    bool saveChibi = false;
    ChibiType chibi = ChibiType::SpiderMan;

    bool saveLyricOffset = false;
    int lyricOffsetMs = 0;

    bool saveTheme = false;
    IslandTheme theme = IslandTheme::AutoSeason;

    bool savePinnedTop = false;
    bool pinnedTop = false;

    bool saveT9 = false;
    bool t9Enabled = false;

    bool saveXp = false;
    int xpDelta = 0;

    bool triggerHolidayBurst = false;

    bool saveFocus = false;
    int focusCyclesDelta = 0;
    int focusMinutesDelta = 0;

    bool saveAudioFx = false;
    bool musicVisualizerEnabled = true;
    bool extendedEqEnabled = false;

    bool openSettings = false;
};

struct PinnedAppItem {
    wchar_t path[MAX_PATH] = {};
    wchar_t label[24] = {};
    uint32_t iconPixels[28 * 28] = {};
    bool hasIcon = false;
};

struct IslandNote {
    wchar_t title[20] = {};
    wchar_t body[512] = {};
    bool pinned = false;
};

struct WordSpan {
    float x0 = 0.0f;
    float x1 = 0.0f;
    float t0Frac = 0.0f;
    float t1Frac = 1.0f;
    int64_t relStartMs = -1;
    int64_t relEndMs = -1;
};

class DynamicIsland {
public:
    bool Init(HINSTANCE hInst, int monLeft, int monTop, int screenW, float dpiScale,
              int opacityPct, ChibiType chibi, bool showLyricsOnPill,
              bool liveWeatherSync = false, bool adaptiveCoverGlass = true,
              bool vinylMode = false, int pomodoroMinutes = 25);
    void Shutdown();

    void OnDisplayMetrics(int monLeft, int monTop, int screenW, float dpiScale);
    void SetEnabled(bool enabled);
    void SetOpacity(int opacityPct);
    void SetChibi(ChibiType chibi);
    void SetShowLyricsOnPill(bool show);
    void SetT9Enabled(bool enabled);
    bool IsT9Enabled() const { return m_t9Enabled; }
    T9Engine& T9() { return m_t9; }
    void NotifyForegroundApp(HWND fg);
    bool AddPinnedApp(const wchar_t* path);
    int PinnedAppCount() const { return m_pinCount; }
    int NoteCount() const { return m_noteCount; }
    void TestAddNote(const wchar_t* body);
    void TestSelectTab(IslandTab tab) { m_activeTab = tab; m_forceRedraw = true; }
    bool TestNotesEditing();
    void SetLiveWeatherSync(bool on);
    void SetAdaptiveCoverGlass(bool on);
    void SetVinylMode(bool on);
    void SetPomodoroMinutes(int mins);
    void SetLyricOffsetMs(int offsetMs);
    void SetTheme(IslandTheme theme);
    void SetSeason(Season s);
    void SetPinnedTop(bool pinned);
    void SetExtraOptions(bool layoutCapsInd, bool lowBatAlert, bool breakRem, int breakMin,
                         bool miniEq, bool holidays, bool speechBubbles, bool uptimeCurrency, int friendshipXp);
    void SetAudioVisualOptions(bool visualizerOn, bool extEqOn, bool nightTintOn);
    void SetCursorHugEnabled(bool enabled);
    bool IsCursorHugEnabled() const { return m_cursorHugEnabled; }
    void SetNotchMode(bool enabled);
    bool IsNotchMode() const { return m_notchMode; }
    void SetNotchOptions(int style, int size, bool showBat, bool showColor, bool showPin, bool showGear, bool showDnd, bool hoverExpand);
    void SetNotchAdvanced(int rimStyle, int widthPreset, int earStyle, int cornerStyle,
                          bool audioGlow, bool showSeconds, bool showDate, bool showSysMini,
                          bool showWeatherMini, bool showMusicBar, bool showCapsDot, bool chargeGlow,
                          int autoCollapseSec, int scrollAction);
    static const wchar_t* GetNotchStyleName(int idx);
    static const wchar_t* GetNotchRimStyleName(int idx);
    bool IsDndActive() const;
    void SetDndMinutes(int mins);
    void SetCompanionMinutes(int mins) { m_companionMinutes = mins > 0 ? mins : 0; }
    int CompanionMinutes() const { return m_companionMinutes; }
    void SetFocusStats(int cycles, int minutes) { m_focusTodayCycles = cycles; m_focusTodayMinutes = minutes; m_forceRedraw = true; }
    void SetUsdRubRate(float rate, float prevRate = 0.0f) { m_usdRubRate = rate; m_usdRubPrevRate = prevRate; m_forceRedraw = true; }
    void ShowSpeechBubble(const wchar_t* text, float durationSec = 4.2f);
    void AddFriendshipXp(int delta);
    int FriendshipXp() const { return m_friendshipXp; }
    bool IsPinnedTop() const { return m_pinnedTop; }
    static const wchar_t* GetThemeDisplayName(IslandTheme theme);

    bool IsEnabled() const { return m_enabled; }
    bool IsExpanded() const { return m_expanded; }
    IslandTab ActiveTab() const { return m_activeTab; }
    bool IsAnimatingOrActive() const;
    bool NeedsFastFrame(const AudioTelemetry& audio) const;
    bool IsNearCursor() const { return m_nearCursor; }
    bool IsPerched() const { return m_perched; }
    const WeatherSnapshot& CurrentWeather() const { return m_weather; }
    HWND Hwnd() const { return m_hwnd; }

    void TogglePerch(const TrackedWindow* wins, int count);
    void StartReturnToIsland();
    void TestBeginReturn(float startX, float startY);
    bool TestStepReturn(float dt, bool* outPerched, bool* outReturning, float* outProgress, float* outY);
    bool IsReturning() const { return m_retActive; }
    void UpdatePerchTarget(const TrackedWindow* wins, int count);
    void GetChibiOverlayTarget(float* outX, float* outY) const;
    void TriggerGuestNow();
    bool ConsumePerchBrush(HWND* outHwnd, int* outScreenX, float* outRadiusPx);
    void SetStopwatchModeForTest(bool on) { m_stopwatchMode = on; m_stopwatchSec = 0.0f; m_timerRunning = on; }
    bool IsStopwatchRunning() const { return m_stopwatchMode && m_timerRunning; }
    float StopwatchSec() const { return m_stopwatchSec; }
    void GetDesktopLyrics(wchar_t* prev2Out, wchar_t* prevOut, wchar_t* curOut, wchar_t* nextOut, wchar_t* next2Out,
                          int cap, bool* playingOut, bool* hasLrcOut, wchar_t* titleOut = nullptr, wchar_t* artistOut = nullptr,
                          int64_t* posOut = nullptr, int64_t* durOut = nullptr, const uint32_t** coverOut = nullptr) const;
    void ControlMedia(int action); // 0=Prev, 1=PlayPause, 2=Next

    ChibiEngine& Chibi() { return m_chibiEngine; }
    AudioEqEngine& EqEngine() { return m_eqEngine; }
    void NotifyIdleState(float idleSec);
    bool IsCursorHugging() const { return m_hugActive; }
    bool TestCursorHugCycle();

    void Update(float dt, const AudioTelemetry& audio, const HardwareTelemetry& hw,
                MediaSessionMonitor& media, WeatherService& weather,
                bool hiddenByFullscreen, IslandUiCommand* outCmd,
                AudioMonitor* audioCtrl = nullptr, DeviceBatteryMonitor* batteryCtrl = nullptr);
    void ForceCollapse();
    bool SelfTestKaraokeGlow(const AudioTelemetry& audio, const HardwareTelemetry& hw);

    bool ConsumeExpandJustTriggered() {
        bool v = m_expandJustTriggered;
        m_expandJustTriggered = false;
        return v;
    }

private:
    enum HitKind : int {
        HIT_NONE = 0,
        HIT_TAB_SYSTEM,
        HIT_TAB_MUSIC,
        HIT_TAB_WEATHER,
        HIT_TAB_TIMER,
        HIT_TAB_NOTES,
        HIT_TAB_HOME,
        HIT_HOME_REGION,
        HIT_HOME_FULLSCREEN,
        HIT_HOME_OCR,
        HIT_HOME_QR,
        HIT_HOME_COLOR,
        HIT_HOME_PLAIN,
        HIT_HOME_REC,
        HIT_HOME_CMD,
        HIT_HOME_TRASH,
        HIT_HOME_LOCK,
        HIT_HOME_FOCUS25,
        HIT_SYS_DISCORD_MIC,
        HIT_SYS_DISCORD_DEAF,
        HIT_SYS_DND_30,
        HIT_SYS_DND_60,
        HIT_SYS_DND_120,
        HIT_SYS_DND_OFF,
        HIT_SYS_PRIVACY_OPEN,
        HIT_SYS_BATTERY_REFRESH,
        HIT_NOTCH_SETTINGS,
        HIT_CHIBI,
        HIT_GUEST_CHIBI,
        HIT_CHIBI_NEXT,
        HIT_CHIBI_DUO,
        HIT_THEME_NEXT,
        HIT_PIN_TOP,
        HIT_T9_TOGGLE,
        HIT_T9_SUG_0,
        HIT_T9_SUG_3 = HIT_T9_SUG_0 + 3,
        HIT_PIN_APP_0,
        HIT_PIN_APP_7 = HIT_PIN_APP_0 + 7,
        HIT_PIN_APP_ADD,
        HIT_PIN_APP_ACTIVE,
        HIT_NOTE_TAB_0,
        HIT_NOTE_TAB_11 = HIT_NOTE_TAB_0 + 11,
        HIT_NOTE_ADD,
        HIT_NOTE_DEL,
        HIT_NOTE_EDITOR,
        HIT_NOTE_COPY,
        HIT_NOTE_PIN,
        HIT_NOTE_CLIP,
        HIT_NOTE_CHECK_0,
        HIT_NOTE_CHECK_7 = HIT_NOTE_CHECK_0 + 7,
        HIT_CLIP_ITEM_0,
        HIT_CLIP_ITEM_7 = HIT_CLIP_ITEM_0 + 7,
        HIT_MEDIA_COVER,
        HIT_MEDIA_PREV,
        HIT_MEDIA_PLAYPAUSE,
        HIT_MEDIA_NEXT,
        HIT_MEDIA_VOL_MUTE,
        HIT_MEDIA_VOL_ROLLER,
        HIT_MEDIA_SYNC_MINUS,
        HIT_MEDIA_SYNC_PLUS,
        HIT_MEDIA_SEEK,
        HIT_MEDIA_VIZ_TOGGLE,
        HIT_MEDIA_EQ_TOGGLE,
        HIT_MEDIA_EQ_PRESET_0,
        HIT_MEDIA_EQ_PRESET_4 = HIT_MEDIA_EQ_PRESET_0 + 4,
        HIT_MEDIA_EQ_STATUS,
        HIT_WEATHER_SEARCH_BOX,
        HIT_WEATHER_REFRESH,
        HIT_WEATHER_LIVE_TOGGLE,
        HIT_WEATHER_RESULT_0,
        HIT_WEATHER_RESULT_4 = HIT_WEATHER_RESULT_0 + 4,
        HIT_WEATHER_PRESET_0,
        HIT_WEATHER_PRESET_3 = HIT_WEATHER_PRESET_0 + 3,
        HIT_TIMER_START_PAUSE,
        HIT_TIMER_RESET,
        HIT_TIMER_MINUS1,
        HIT_TIMER_PLUS1,
        HIT_TIMER_MODE,
        HIT_TIMER_PRESET_0,
        HIT_TIMER_PRESET_3 = HIT_TIMER_PRESET_0 + 3,
        HIT_CLOSE_AREA
    };

    struct HitRect {
        RECT rc = {};
        int kind = HIT_NONE;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK PerchWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandlePerchMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool EnsurePerchSurface();
    void DestroyPerchSurface();
    void AdvanceReturnAnimation(float dt);
    void RenderAndPresentPerch(const AudioTelemetry& audio);
    void AttachPerchToPoint(POINT screenPt);

    void InitCosLut();
    inline float FastCos(float rad) const;
    inline float FastSin(float rad) const;

    void RecreateSurfaceAndFonts();
    void FreeSurface();
    void FreeFontsAndTextCache();

    const TextCacheEntry* GetOrRenderText(int fontIdx, const wchar_t* text);
    void DrawTextStr(int fontIdx, float x, float y, const wchar_t* text,
                     uint8_t r, uint8_t g, uint8_t b, uint8_t a,
                     int maxClipW = 0, int minScreenX = -1, int minScreenY = -1, int maxScreenY = -1);
    float MeasurePrefixPx(int fontIdx, const wchar_t* text, int charCount);
    void ComputeLineWordSpans(int lineIdx, int fontIdx);
    void ComputeGlowState(int lineIdx, int64_t livePosMs, float* outGlowX, float* outWord0, float* outWord1) const;
    void DrawKaraokeGlowLine(int fontIdx, float x, float y, const wchar_t* text,
                             float glowX, float activeW0, float activeW1,
                             uint8_t alpha, int maxClipW, int minScreenX, int minScreenY, int maxScreenY);
    int MeasureTextWidth(int fontIdx, const wchar_t* text);

    void BlendPixel(int x, int y, uint32_t premul);
    void FillAACircle(float cx, float cy, float r, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC);
    void DrawAACapsule(float x0, float y0, float x1, float y1, float halfThick, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC);
    void FillAARoundRect(float x0, float y0, float x1, float y1, float rad, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC);
    void FillTriangle(float x0, float y0, float x1, float y1, float x2, float y2, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC);
    void DrawRoundedCover(const uint32_t* src56x56, float x0, float y0, float size, float rad, uint8_t alpha);
    void DrawIcon28(const uint32_t* src28x28, float x0, float y0, float size, uint8_t alpha);
    void DrawBatteryGlyph(float x, float y, float w, float h, int pct, uint8_t alpha);
    void LoadPinnedApps();
    void SavePinnedApps() const;
    void ExtractAppIcon(PinnedAppItem& item);
    void PickAndPinApp();
    void PinActiveForegroundApp();
    void LaunchPinnedApp(int idx);
    void RemovePinnedApp(int idx);
    void LoadNotes();
    void SaveNotes() const;
    void RefreshT9Suggestions();
    bool ApplyT9Suggestion(int idx);
    bool TryT9AutoCorrectBuffer(wchar_t* buf, int cap);
    bool TryT9AutoCorrectAtCaret(wchar_t* buf, int cap);
    bool HasNoteSelection() const { return m_noteSelStart >= 0 && m_noteSelEnd >= 0 && m_noteSelStart != m_noteSelEnd; }
    void ClearNoteSelection() { m_noteSelStart = -1; m_noteSelEnd = -1; }
    void ClampNoteCaret();
    bool DeleteNoteSelection(wchar_t* body);
    void InsertNoteTextAtCaret(wchar_t* body, int cap, const wchar_t* ins, int insLen);
    void MoveNoteCaret(int newPos, bool extendSel);
    int NoteWordLeft(const wchar_t* body, int pos) const;
    int NoteWordRight(const wchar_t* body, int pos) const;
    int NoteLineMove(const wchar_t* body, int pos, int dir) const;
    void DrawMultilineText(float x, float y, float maxW, float maxH, const wchar_t* text,
                           uint8_t r, uint8_t g, uint8_t b, uint8_t alpha, bool showCaret);
    void DrawVinylCover(const uint32_t* src56x56, float cx, float cy, float rad, float angleRad, uint8_t alpha);
    void DrawTimerArc(float cx, float cy, float rad, float frac, uint8_t alpha);
    void DrawWeatherIcon(int code, float cx, float cy, float size, uint8_t alpha);

    void UpdateCursorPull(float dt, float cx, float cy, float hw, float hh, float rad);
    void FillRoundedGlass(float cx, float cy, float hw, float hh, float rad,
                          const AudioTelemetry& audio, float timeSec, float hoverT);
    void FillInnerTile(float x0, float y0, float x1, float y1, float rad, uint8_t bgAlpha, bool highlight = false);
    void GetEffectiveThemeColors(uint8_t& baseR, uint8_t& baseG, uint8_t& baseB,
                                 uint8_t& accR, uint8_t& accG, uint8_t& accB,
                                 uint8_t& altR, uint8_t& altG, uint8_t& altB,
                                 uint8_t& rimR, uint8_t& rimG, uint8_t& rimB) const;
    void FillProgressBar(float x0, float y0, float x1, float y1, float pct,
                         uint8_t r0, uint8_t g0, uint8_t b0,
                         uint8_t r1, uint8_t g1, uint8_t b1);

    void AddHit(float x0, float y0, float x1, float y1, int kind);
    void RenderAndPresent(const AudioTelemetry& audio, const HardwareTelemetry& hw);

    HWND m_hwnd = nullptr;
    HINSTANCE m_hInst = nullptr;

    int m_monLeft = 0;
    int m_monTop = 0;
    int m_screenW = 1920;
    float m_dpiScale = 1.0f;
    bool m_enabled = true;
    bool m_showLyricsOnPill = true;
    bool m_liveWeatherSync = false;
    bool m_adaptiveCoverGlass = true;
    bool m_vinylMode = false;
    float m_vinylAngle = 0.0f;
    int m_pomodoroMinutes = 25;
    int m_opacityPct = 28;
    ChibiType m_chibi = ChibiType::SpiderMan;
    IslandTheme m_theme = IslandTheme::AutoSeason;
    Season m_season = Season::Winter;
    bool m_pinnedTop = false;
    uint64_t m_lastTopReassertMs = 0;
    bool m_hiddenFullscreen = false;

    int m_canvasW = 456;
    int m_canvasH = 280;
    int m_wndLeft = 0;
    int m_wndTop = 0;

    HDC m_hdcMem = nullptr;
    HBITMAP m_hbmp = nullptr;
    HBITMAP m_hbmpOld = nullptr;
    uint32_t* m_pixels = nullptr;

    HDC m_ssHdc = nullptr;
    HBITMAP m_ssBmp = nullptr;
    HBITMAP m_ssBmpOld = nullptr;
    uint32_t* m_ssPixels = nullptr;
    int m_ssW = 720;
    int m_ssH = 112;
    HFONT m_fonts3x[4] = {};
    HFONT m_ssOldFont = nullptr;

    static constexpr int kTextCacheCap = 48;
    TextCacheEntry m_textCache[kTextCacheCap] = {};
    uint32_t m_cacheCounter = 0;
    float m_cosLut[256] = {};

    ChibiEngine m_chibiEngine;

    // Interactive states
    bool m_expanded = false;
    bool m_expandJustTriggered = false;
    bool m_prevOutsideLBtn = false;
    bool m_prevOutsideRBtn = false;
    uint64_t m_lastEqRescanMs = 0;
    bool m_notchMode = false;
    int m_notchStyle = 0;
    int m_notchRimStyle = 0;
    int m_notchSize = 1;
    int m_notchWidthPreset = 1;
    int m_notchEarStyle = 1;
    int m_notchCornerStyle = 1;
    bool m_notchAudioGlow = true;
    bool m_notchShowSeconds = false;
    bool m_notchShowDate = false;
    bool m_notchShowSysMini = false;
    bool m_notchShowWeatherMini = false;
    bool m_notchShowMusicBar = true;
    bool m_notchShowCapsDot = true;
    bool m_notchChargeGlow = true;
    int m_autoCollapseSec = 0;
    float m_autoCollapseAccum = 0.0f;
    int m_scrollAction = 0;
    bool m_notchShowBattery = true;
    bool m_notchShowColorBtn = true;
    bool m_notchShowPinBtn = true;
    bool m_notchShowGearBtn = true;
    bool m_notchShowDndBadge = true;
    bool m_hoverExpandEnabled = false;
    float m_hoverExpandAccum = 0.0f;
    uint64_t m_dndUntilMs = 0;
    bool m_discordRunning = false;
    bool m_discordAudioFound = false;
    bool m_discordMuted = false;
    bool m_micAvailable = false;
    bool m_micMuted = false;
    int m_dndSelectedMin = 0;
    wchar_t m_privacyStatus[64] = L"\u041d\u0435 \u0438\u0441\u043f\u043e\u043b\u044c\u0437\u0443\u044e\u0442\u0441\u044f";
    bool m_privacyActive = false;
    bool m_privacyCamActive = false;
    uint64_t m_lastPrivacyScanMs = 0;
    bool m_colorPickerArmed = false;
    bool m_colorPickerWaitRelease = false;
    IslandTab m_activeTab = IslandTab::Telemetry;
    bool m_hovered = false;
    bool m_hoveringChibi = false;
    float m_hoverT = 0.0f;
    float m_expandT = 0.0f;
    float m_expandVel = 0.0f;
    float m_curW = 182.0f;
    float m_curH = 38.0f;
    float m_curRad = 19.0f;
    float m_targetW = 182.0f;
    float m_targetH = 38.0f;
    float m_targetRad = 19.0f;

    float m_pullAmt = 0.0f;
    float m_dropX = 0.0f;
    float m_dropY = 0.0f;
    float m_shiftX = 0.0f;
    float m_shiftY = 0.0f;
    float m_lookX = 0.0f;
    float m_lookY = 0.0f;
    bool m_nearCursor = false;
    POINT m_lastGlobalCursor = {};
    bool m_hasGlobalCursor = false;

    float m_animTime = 0.0f;
    float m_iridPhase = 0.0f;

    // Cached media state
    bool m_hasMedia = false;
    bool m_isPlaying = false;
    wchar_t m_trackTitle[96] = {};
    wchar_t m_trackArtist[64] = {};
    int64_t m_posMs = 0;
    int64_t m_durMs = 0;
    uint64_t m_tlStampMs = 0;
    uint32_t m_coverVer = 0;
    bool m_hasCover = false;
    uint32_t m_coverPixels[kCoverSize * kCoverSize] = {};
    uint8_t m_coverAccRGB[3] = { 95, 224, 255 };
    uint8_t m_coverAltRGB[3] = { 175, 148, 255 };
    uint32_t m_lyricsVer = 0;
    int m_lyricCount = 0;
    LrcLine m_lyrics[kMaxLrcLines] = {};
    int m_prevLyricIdx = -2;
    float m_lyricLineTime = 0.0f;
    int m_lyricSwapDir = 1;
    wchar_t m_curPillText[128] = {};
    wchar_t m_prevPillText[128] = {};
    float m_lineTransT = 1.0f;

    static constexpr int kMaxWordSpans = 24;
    WordSpan m_wordSpans[kMaxWordSpans] = {};
    int m_wordSpanCount = 0;
    static constexpr int kMaxCharSpans = 128;
    float m_charX0[kMaxCharSpans] = {};
    float m_charX1[kMaxCharSpans] = {};
    float m_charT0[kMaxCharSpans] = {};
    float m_charT1[kMaxCharSpans] = {};
    int m_charCount = 0;
    int m_cachedWordLineIdx = -99;
    int m_cachedWordFontIdx = -1;
    uint32_t m_cachedWordVer = 0;
    int m_lyricOffsetMs = 0;
    int m_vocalLineIdx = -99;
    float m_vocalLineNorm = 0.0f;
    MediaSessionMonitor* m_mediaPtr = nullptr;
    AudioMonitor* m_audioPtr = nullptr;
    float m_volRollerPhase = 0.0f;
    float m_lastVolVal = -1.0f;
    bool m_volDragging = false;

    // Wireless batteries & T9 smart typing assistant
    DeviceBatteryMonitor* m_batteryPtr = nullptr;
    WirelessBatterySnapshot m_wireless = {};
    T9Engine m_t9;
    bool m_t9Enabled = false;
    T9Suggestions m_t9Sugs = {};

    // Pinned Apps Quick Launch Dock (up to 8 apps)
    static constexpr int kMaxPinnedApps = 8;
    PinnedAppItem m_pinnedApps[kMaxPinnedApps] = {};
    int m_pinCount = 0;
    RECT m_pinRects[kMaxPinnedApps] = {};
    HWND m_lastFgApp = nullptr;

    // Separate Notes tab (up to 12 notes + checklists + clipboard history)
    static constexpr int kMaxNotes = 12;
    IslandNote m_notes[kMaxNotes] = {};
    int m_noteCount = 1;
    int m_activeNoteIdx = 0;
    bool m_noteEditMode = false;
    int m_noteCaret = 0;
    int m_noteSelStart = -1;
    int m_noteSelEnd = -1;
    bool m_clipViewMode = false;
    static constexpr int kMaxClips = 10;
    wchar_t m_clips[kMaxClips][128] = {};
    int m_clipCount = 0;
    int m_checklistLineIdx[8] = {};
    int m_checklistCount = 0;

    // Extra UX toggles & HUD state (Ideas 5, 6, 7, 8, 9, 10, 12, 13)
    bool m_showLayoutCapsInd = true;
    bool m_lowBatteryAlert = true;
    bool m_breakReminderEnabled = false;
    int m_breakReminderMin = 45;
    bool m_showMiniEqEdge = true;
    bool m_holidayEasterEggs = true;
    bool m_chibiSpeechBubbles = true;
    bool m_showUptimeCurrency = true;
    int m_friendshipXp = 0;
    float m_usdRubRate = 0.0f;
    float m_usdRubPrevRate = 0.0f;
    bool m_musicVisualizerEnabled = true;
    bool m_extendedEqEnabled = false;
    bool m_nightTintEnabled = false;
    int m_focusTodayCycles = 0;
    int m_focusTodayMinutes = 0;
    float m_eq16Smooth[16] = {};
    float m_eq16Peak[16] = {};
    AudioEqEngine m_eqEngine;
    RECT m_eqAreaRect = {};
    bool m_eqDragging = false;
    int m_eqActiveBand = -1;
    void UpdateEqBandFromPoint(POINT pt);

    // Cursor-hug idle behavior (>6s idle -> chibi leaps onto cursor & hugs; shake to release!)
    bool m_cursorHugEnabled = true;
    int m_companionMinutes = 0;
    float m_companionSecAccum = 0.0f;
    float m_userIdleSec = 0.0f;
    bool m_hugActive = false;
    float m_hugPhase = 0.0f;
    float m_hugLeapT = 1.0f;
    float m_hugLeapStartX = 0.0f, m_hugLeapStartY = 0.0f;
    float m_hugCooldown = 0.0f;
    POINT m_hugPrevCursor = {};
    bool m_hugHasPrevCursor = false;
    float m_hugLastVelX = 0.0f;
    float m_hugShakeScore = 0.0f;
    void StartCursorHug();
    void UpdateCursorHug(float dt);
    void ReleaseCursorHug();
    WORD m_lastLangId = 0;
    bool m_lastCaps = false;
    float m_indBadgeTimer = 0.0f;
    wchar_t m_indBadgeText[8] = {};
    float m_lowBatPulseTimer = 0.0f;
    bool m_lowBatNotified[4] = {};
    float m_breakElapsedSec = 0.0f;
    float m_hotCpuCooldown = 0.0f;
    float m_speechTimer = 0.0f;
    wchar_t m_speechText[64] = {};
    int m_lastMidnightBurstDay = -1;

    // Ghosting prevention tracking
    float m_prevCurW = 0.0f;
    float m_prevCurH = 0.0f;
    bool m_prevHadPull = false;
    bool m_wasExpanded = false;

    // Weather UI & Search state
    WeatherSnapshot m_weather = {};
    CitySearchState m_citySearch = {};
    WeatherService* m_weatherPtr = nullptr;
    bool m_citySearchMode = false;
    wchar_t m_searchQuery[48] = {};
    uint64_t m_lastSearchInputMs = 0;
    bool m_searchPendingSend = false;
    IslandUiCommand m_pendingCmd = {};

    // Pomodoro focus timer + Stopwatch state
    bool m_timerRunning = false;
    bool m_stopwatchMode = false;
    float m_stopwatchSec = 0.0f;
    float m_timerRemainSec = 25.0f * 60.0f;
    int m_timerTotalSec = 25 * 60;
    float m_timerFinishTimer = 0.0f;
    float m_chibiBannerTimer = 0.0f;
    wchar_t m_chibiBannerText[48] = {};
    float m_eqSmooth[8] = {};

    // Guest chibi cameo & mini-duel state
    bool m_guestActive = false;
    ChibiType m_guestType = ChibiType::Deadpool;
    float m_guestTimer = 0.0f;
    float m_guestCooldown = 48.0f;
    int m_guestSeed = 0;

    // Perched chibi on open desktop windows ("Сбежавший чиби") + window patrol
    bool m_perched = false;
    HWND m_hwndPerch = nullptr;
    HDC m_perchHdc = nullptr;
    HBITMAP m_perchBmp = nullptr;
    HBITMAP m_perchOldBmp = nullptr;
    uint32_t* m_perchPixels = nullptr;
    int m_perchSize = 76;
    HWND m_perchedHwnd = nullptr;
    float m_perchRelX = 0.72f;
    float m_perchCurScreenX = 0.0f;
    float m_perchCurScreenY = 0.0f;
    float m_perchWaitTimer = 10.0f;
    bool m_perchWalking = false;
    float m_perchWalkPhase = 0.0f;
    float m_perchWalkDir = 1.0f;
    float m_perchWalkTargetRel = 0.72f;
    float m_perchBrushAccum = 0.0f;
    bool m_perchBrushPending = false;
    HWND m_perchBrushHwnd = nullptr;
    int m_perchBrushScreenX = 0;
    void ShowChibiBanner(const wchar_t* name);
    bool m_chibiPressed = false;
    POINT m_chibiPressScreen = {};
    bool m_perchDragging = false;
    POINT m_perchDragOffset = {};
    bool m_retActive = false;
    float m_retStartX = 0.0f, m_retStartY = 0.0f;
    float m_retProgress = 0.0f, m_retDuration = 0.6f;
    ReturnAnimKind m_retKind = ReturnAnimKind::ArcLeap;
    const TrackedWindow* m_latestWins = nullptr;
    int m_latestWinCount = 0;

    // Hitboxes rebuilt each render
    HitRect m_hits[48] = {};
    int m_hitCount = 0;
    RECT m_chibiHitRect = {};
    RECT m_guestHitRect = {};
    RECT m_seekHitRect = {};
    RECT m_volHitRect = {};
    void SetSearchInputFocus(bool enable);

    bool m_forceRedraw = true;
    WORD m_lastClockMin = 0xFFFFu;
    float m_calmRedrawAccum = 0.0f;
    RECT m_prevDirty = {};
};

} // namespace ds
