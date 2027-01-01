#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>

namespace ds {

constexpr int kMaxWindows        = 64;
constexpr int kMaxSnowflakes     = 450;
constexpr int kMaxParticles      = 320;
constexpr int kTileSize          = 64;
constexpr int kBinWidth          = 2;
constexpr int kHeightScale       = 16;
constexpr int kMaxWindowSnowPx   = 20;
constexpr int kMaxGroundSnowPx   = 56;

enum class SnowDensity : int {
    Light  = 0,
    Medium = 1,
    Heavy  = 2
};

enum class PlowThreshold : int {
    Low    = 0,
    Medium = 1,
    High   = 2
};

enum class Season : int {
    Winter = 0,
    Spring = 1,
    Summer = 2,
    Autumn = 3
};

enum class ChibiType : int {
    SpiderMan  = 0,
    Deadpool   = 1,
    MoonKnight = 2,
    Homelander = 3,
    Scorpion   = 4,
    SubZero    = 5,
    Omen       = 6,
    Gekko      = 7,
    Batman     = 8,
    IronMan    = 9,
    Venom      = 10,
    Gojo       = 11,
    Naruto     = 12,
    Jett       = 13,
    NoobSaibot = 14,
    Pikachu    = 15,
    Claude     = 16,
    Gpt        = 17,
    Gemini     = 18,
    Pudge      = 19,
    Invoker    = 20,
    AntiMage   = 21,
    Juggernaut = 22,
    ShadowFiend = 23,
    CrystalMaiden = 24,
    // Desktop Pets (25..40)
    PetShiba     = 25,
    PetGingerCat = 26,
    PetCorgi     = 27,
    PetBlackCat  = 28,
    PetRedPanda  = 29,
    PetCapybara  = 30,
    PetAxolotl   = 31,
    PetHedgehog  = 32,
    PetPenguin   = 33,
    PetOwl       = 34,
    PetBunny     = 35,
    PetHamster   = 36,
    PetDragon    = 37,
    PetFox       = 38,
    PetFrog      = 39,
    PetPanda     = 40
};
constexpr int kHeroCount  = 25;
constexpr int kPetCount   = 16;
constexpr int kChibiCount = 41;

enum class ChibiEmotion : int {
    Calm = 0,
    Happy,
    Affection,
    Angry,
    Surprised,
    Sleepy,
    Vibing,
    Curious
};

enum class IslandTab : int {
    Telemetry = 0,
    Music     = 1,
    Weather   = 2,
    Timer     = 3,
    Notes     = 4,
    Home      = 5
};

enum class LiveWeatherKind : int {
    None   = 0,
    Clear  = 1,
    Cloudy = 2,
    Rain   = 3,
    Snow   = 4,
    Storm  = 5
};

enum class PlowSpecialEvent : int {
    None            = 0,
    HomelanderLaser = 1,
    ScorpionHarpoon = 2,
    SubZeroFreeze   = 3,
    OmenPortal      = 4
};

enum class IslandTheme : int {
    AutoSeason  = 0,
    LiquidGlass = 1,
    FrostBreeze = 2,
    SakuraGlow  = 3,
    EmeraldSun  = 4,
    AutumnAmber = 5,
    CyberNeon   = 6,
    Obsidian    = 7,
    WinterSnowFrame = 8,
    SpringBonsai    = 9,
    SummerSunflower = 10,
    AutumnPumpkin   = 11,
    // Solid Flat Matte (Non-Glass, Non-Blur) Island Styles
    MatteCharcoal   = 12,
    MatteSlate      = 13,
    MatteNavy       = 14,
    MatteForest     = 15,
    MatteBurgundy   = 16
};
constexpr int kThemeCount = 17;

enum class AppProfile : int {
    Custom = 0,
    Work   = 1,
    Game   = 2,
    Chill  = 3
};

enum class WeatherOverride : int {
    Auto          = 0,
    Clear         = 1,
    Rain          = 2,
    Blizzard      = 3,
    Storm         = 4,
    ShootingStars = 5
};
constexpr int kWeatherOverrideCount = 6;

enum class CleanerKind : uint8_t {
    Truck  = 0,
    Walker = 1
};

struct AppSettings {
    bool paused                = false;
    bool snowOverMaximized     = true;
    bool hideInFullscreen      = true;
    bool islandEnabled         = true;
    bool islandPinnedTop       = false;
    bool showLyricsOnPill      = true;
    bool liveWeatherSync       = false;
    bool adaptiveCoverGlass    = true;
    bool hotkeysEnabled        = true;
    bool vinylMode             = false;
    int islandOpacity          = 100;
    int pomodoroMinutes        = 25;
    int lyricOffsetMs          = 0;
    bool t9Enabled             = false;
    bool showLayoutCapsInd     = true;
    bool lowBatteryAlert       = true;
    bool breakReminderEnabled  = false;
    int breakReminderMin       = 45;
    bool showMiniEqEdge        = true;
    bool holidayEasterEggs     = true;
    bool chibiSpeechBubbles    = true;
    bool showUptimeCurrency    = true;
    bool musicVisualizerEnabled = true;
    bool extendedEqEnabled     = false;
    bool nightTintEnabled      = false;
    bool cursorHugEnabled      = true;
    bool notchMode             = false;
    int notchStyle             = 0;     // 0..9 Body styles (Black, Obsidian, Carbon, Winter, Spring, Summer, Autumn, Synthwave, Navy, Volcanic)
    int notchRimStyle          = 0;     // 0..9 Outline styles (None, Graphite, Chrome, Aurora, Neon, Audio, Season, Gold, Crimson, Lime)
    int notchSize              = 1;     // 0=Slim, 1=Standard, 2=Tall
    int notchWidthPreset       = 1;     // 0=Compact, 1=Standard, 2=Wide
    int notchEarStyle          = 1;     // 0=Soft, 1=Classic, 2=Sharp, 3=Flat
    int notchCornerStyle       = 1;     // 0=Pill, 1=Rounded, 2=Crisp
    bool notchAudioGlow        = true;
    bool notchShowSeconds      = false;
    bool notchShowDate         = false;
    bool notchShowSysMini      = false;
    bool notchShowWeatherMini  = false;
    bool notchShowMusicBar     = true;
    bool notchShowCapsDot      = true;
    bool notchChargeGlow       = true;
    int autoCollapseSec        = 0;     // 0=Off, 10, 20, 30
    int scrollAction           = 0;     // 0=Default, 1=Volume, 2=Companions
    int companionTabMode       = 0;     // 0=Heroes(25), 1=Pets(16)
    bool notchShowBattery      = true;
    bool notchShowColorBtn     = true;
    bool notchShowPinBtn       = true;
    bool notchShowGearBtn      = true;
    bool notchShowDndBadge     = true;
    bool hoverExpandEnabled    = false;
    bool useClassicFigurines   = false;
    int winTaskbarGlassStyle   = 0;     // 0=Default, 1=Clear, 2=AcrylicBlur, 3=DarkGlass
    int winAccentPreset        = 0;     // 0..7 iOS/macOS palettes
    bool wallDarkMode          = true;
    bool wallAutoSeason        = false;
    int wallCurrentIdx         = -1;
    wchar_t origWallpaperPath[MAX_PATH] = {};
    // Desktop Widgets (14) + Full Internal/External Styles + Lock + 5-Line Karaoke
    bool widgetsEnabled        = false;
    bool widgetsLocked         = false;
    uint32_t widgetMask        = 0x0FFFu; // bits 0..13 for 14 widgets
    int widgetMaterial         = 0;       // 0=macOS Liquid, 1=Graphite, 2=OLED, 3=Porcelain, 4=Frost Light, 5=Floating, 6=Glass, 7=Tint
    int widgetShadow           = 1;       // 0=None, 1=Soft, 2=Deep
    int widgetBorder           = 1;       // 0=None, 1=Thin, 2=Bright
    int widgetSizePct          = 100;     // 85, 100, 120
    int widgetOpacityPct       = 88;      // 40, 65, 85, 100
    int widgetCornerStyle      = 1;       // 0=Sharp, 1=Rounded, 2=Soft
    int widgetAccentPreset     = 0;       // 0=White, 1=Cyan, 2=Sakura, 3=Emerald, 4=Amber, 5=Indigo
    int widgetFontStyle        = 0;       // 0=Segoe UI Variable, 1=Segoe UI, 2=Bahnschrift, 3=Consolas
    bool widgetClock24h        = true;
    bool widgetShowSeconds     = true;
    bool widgetShowDate        = true;
    bool widgetShowCity        = true;
    bool widgetShowWeatherExtra = true;
    int widgetEqStyle          = 0;       // 0=Bars, 1=Dots, 2=Mirror Wave
    int widgetDotStyle         = 0;       // 0=Round LED, 1=Square Pixel, 2=Soft Glow
    int widgetPaddingMode      = 1;       // 0=Compact, 1=Balanced, 2=Airy
    bool widgetShowHeader      = true;
    bool widgetShowBorderShine = true;
    bool desktopLyricsEnabled  = false;
    int desktopLyricsSize      = 1;       // 0=Compact, 1=Large, 2=Cinema
    float usdRubRate           = 0.0f;
    float usdRubPrevRate       = 0.0f;
    int usdRubLastDay          = 0;
    int focusTodayDay          = 0;
    int focusTodayCycles       = 0;
    int focusTodayMinutes      = 0;
    int chibiFriendshipXp      = 0;
    int chibiCompanionMinutes  = 0;
    int heroXp[kChibiCount]    = {};
    int heroMin[kChibiCount]   = {};
    AppProfile profile         = AppProfile::Custom;
    WeatherOverride weatherOverride = WeatherOverride::Auto;
    IslandTheme theme          = IslandTheme::Obsidian;
    ChibiType chibi            = ChibiType::SpiderMan;
    Season season              = Season::Winter;
    SnowDensity density        = SnowDensity::Medium;
    PlowThreshold threshold    = PlowThreshold::Medium;
    int targetFps              = 30;
    wchar_t cityName[64]       = L"\u041c\u043e\u0441\u043a\u0432\u0430";
    float cityLat              = 55.7558f;
    float cityLon              = 37.6173f;
};

struct TrackedWindow {
    HWND hwnd = nullptr;
    RECT rect = {};
    int rawLeft = 0;
    bool isForeground = false;
};

struct WindowSnowPile {
    HWND hwnd = nullptr;
    RECT rect = {};
    int rawLeft = 0;
    int width = 0;
    int binCount = 0;
    uint16_t* heights = nullptr;
    uint8_t* occluded = nullptr;
    int capacityBins = 0;
    bool aliveThisFrame = false;
    int ageFrames = 0;
    uint16_t overhangLevel = 0; // Growing window-edge icicles / vines / leaf garlands
    uint64_t overhangMask = ~0ULL; // Individual intact overhang slot bits (0..63)
    uint32_t visualSeed = 0;
};

struct Snowflake {
    float x;
    float y;
    float prevX;
    float prevY;
    float vx;
    float vy;
    float swayPhase;
    float swaySpeed;
    float swayAmp;
    uint8_t spriteIdx;
    uint8_t alpha;
    bool active;
};

struct Particle {
    float x;
    float y;
    float vx;
    float vy;
    float life;
    float maxLife;
    uint8_t size;
    uint8_t alpha;
    uint8_t kind;     // 0=season flake/leaf, 1=exhaust smoke, 2=fire/explosion, 3=frost/icicle crystal, 4=rain/splash, 5=violet shadow/magic, 6=firefly/butterfly sparkle
    uint8_t variant;
    bool active;
};

struct AmbientSkyEvent {
    bool active = false;
    float x = 0.0f;
    float y = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float timer = 0.0f;
    float duration = 1.6f;
    uint8_t kind = 0; // 0=shooting star, 1=firefly pair / warm orb
};

enum class PlowPhase : int {
    Idle = 0,
    EnteringAndClearing,
    BuildingSnowman,
    ReversingOut,
    HomelanderAttack,
    SpecialEventSeq,
    ExplodedWait
};

enum class HomelanderStage : int {
    None = 0,
    Descending,
    Charging,
    FiringLaser,
    Ascending
};

struct PlowState {
    PlowPhase phase = PlowPhase::Idle;
    float x = 0.0f;
    float y = 0.0f;
    float vx = 0.0f;
    float wheelAngle = 0.0f;
    float beaconPhase = 0.0f;
    float phaseTimer = 0.0f;
    float exhaustTimer = 0.0f;
    float targetStopX = 0.0f;
    float carriedSnow = 0.0f;
    float carriedAngle = 0.0f;
    bool facingRight = true;
    bool isGiant = false;
    CleanerKind cleanerKind = CleanerKind::Truck;
    uint8_t cleanerModel = 0;
    ChibiType cleanerChibi = ChibiType::SpiderMan;
    float walkPhase = 0.0f;

    // Special events: Homelander / Scorpion Harpoon / Sub-Zero Frost / Omen Portal
    PlowSpecialEvent specialEvent = PlowSpecialEvent::None;
    bool willTriggerAttack = false;
    float attackTriggerX = 0.0f;
    HomelanderStage hlStage = HomelanderStage::None;
    float hlX = 0.0f;
    float hlY = 0.0f;
    float hlTimer = 0.0f;
    float blastX = 0.0f;
    float blastY = 0.0f;
    float blastTimer = 0.0f;
    bool truckDestroyed = false;

    float evtX = 0.0f;
    float evtY = 0.0f;
    float evtTimer = 0.0f;
    int evtStage = 0;
};

struct SnowmanState {
    bool present = false;
    float x = 0.0f;
    float y = 0.0f;
    float popScale = 1.0f;
    uint8_t scarfStyle = 0;
    uint8_t hatStyle = 0;
    uint8_t variant = 0; // 0..4 per season!
    float snowDust = 0.0f;
    HWND attachedHwnd = nullptr;
    float attachedRelX = 0.5f;
    bool dragging = false;
};

inline int ClampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline float ClampFloat(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline uint32_t PackPremulARGB(uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
    uint32_t pr = (static_cast<uint32_t>(r) * a + 127) / 255;
    uint32_t pg = (static_cast<uint32_t>(g) * a + 127) / 255;
    uint32_t pb = (static_cast<uint32_t>(b) * a + 127) / 255;
    return (static_cast<uint32_t>(a) << 24) | (pr << 16) | (pg << 8) | pb;
}

} // namespace ds
