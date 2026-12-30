#pragma once
#include "types.h"

namespace ds {

struct ThrowProjectile {
    bool active = false;
    float x = 0.0f;
    float y = 0.0f;
    float startX = 0.0f;
    float startY = 0.0f;
    float targetX = 0.0f;
    float targetY = 0.0f;
    float t = 0.0f;
    Season season = Season::Winter;
};

class SnowSim {
public:
    void Init(int screenW, int screenH, int groundY, float dpiScale);
    void Shutdown();
    void Resize(int screenW, int screenH, int groundY, float dpiScale);
    void ClearAll();
    void TriggerPlowNow(bool forceGiant = false, int forceSpecialEvent = -1, ChibiType activeChibi = ChibiType::SpiderMan);
    void SetActiveChibi(ChibiType chibi) { m_activeChibi = chibi; }
    void OnSeasonChanged(Season newSeason);
    void SetLiveWeather(bool syncEnabled, LiveWeatherKind kind, float windKmh);
    void TriggerHolidayBurst();
    void LaunchThrowAtChibi(float fromX, float fromY, float toX, float toY);
    void BrushWindowSpot(HWND targetHwnd, int clientX, float radiusPx);
    void OnWindowShaken(HWND targetHwnd, float intensity = 1.0f);

    bool ConsumePlowStarted(bool* outGiant);
    bool ConsumeExplosion();
    bool ConsumeFigurineSpawned();
    bool ConsumeProjectileHit();
    bool ConsumeIcicleBroken();
    bool ConsumeLightning();

    void SyncWindows(const TrackedWindow* windows, int count, float dpiScale, bool allowCascade);
    void Step(float dt, const AppSettings& settings, const POINT* cursorClient = nullptr,
              float targetChibiX = 0.0f, float targetChibiY = 0.0f, bool canThrowChibi = false);

    int PileCount() const { return m_pileCount; }
    const WindowSnowPile* Piles() const { return m_piles; }

    int GroundBins() const { return m_groundBins; }
    const uint16_t* GroundSnow() const { return m_groundSnow; }
    int GroundY() const { return m_groundY; }

    int SnowflakeCount() const { return m_activeMaxFlakes; }
    const Snowflake* Snowflakes() const { return m_flakes; }

    const Particle* Particles() const { return m_particles; }
    const PlowState& Plow() const { return m_plow; }
    const SnowmanState& Snowman() const { return m_snowman; }
    const ThrowProjectile& Projectile() const { return m_throw; }
    const AmbientSkyEvent& Ambient() const { return m_ambient; }
    float LightningFlash() const { return m_lightningFlash; }
    LiveWeatherKind EffectiveWeather() const { return m_liveWeatherKind; }
    bool LiveWeatherEnabled() const { return m_liveWeatherSync; }

    int ScreenW() const { return m_screenW; }
    int ScreenH() const { return m_screenH; }
    float DpiScale() const { return m_dpiScale; }
    Season CurrentSeason() const { return m_season; }
    void SetUseClassicFigurines(bool classic) { m_useClassicFigurines = classic; }
    bool UseClassicFigurines() const { return m_useClassicFigurines; }

    // Helper for renderer Z-order clipping above a window or behind foreground windows
    int GetCeilingYForPile(int pileIdx, int screenX) const;
    bool IsPixelBehindAnyWindow(int screenX, int screenY) const;

private:
    uint32_t NextRand();
    float Rand01();
    float RandRange(float lo, float hi);

    void AllocGroundBuffer(int width);
    void FreePileBuffers(WindowSnowPile& p);
    void EnsurePileCapacity(WindowSnowPile& p, int neededBins);
    void RecomputeOcclusions();

    void SpawnFlake(Snowflake& f, bool randomY);
    void SpawnParticle(float x, float y, float vx, float vy, float life, uint8_t size, uint8_t alpha, uint8_t kind, uint8_t variant = 0);
    void EmitCascadeFromRange(int screenLeft, int topY, const uint16_t* heights, int binStart, int binEnd);

    void AddWindowSnow(int pileIdx, int bin, int amountFixed);
    void AddGroundSnow(int bin, int amountFixed);
    void SmoothGroundPass();

    void UpdateSnowflakes(float dt, const AppSettings& settings);
    void UpdateParticles(float dt);
    void UpdateCursorAndProjectile(float dt, const POINT* cursorClient, float targetChibiX, float targetChibiY, bool canThrowChibi);
    void UpdateWeatherAndAmbient(float dt, const AppSettings& settings);
    void UpdatePlow(float dt, const AppSettings& settings);
    void StartPlow(bool forceGiant = false, int forceSpecialEvent = -1);
    void CollapseClearedGroundEdge(int stopBin);
    void SpawnCornerFigurine(float customX = -1.0f);

    int m_screenW = 1920;
    int m_screenH = 1080;
    int m_groundY = 1040;
    float m_dpiScale = 1.0f;

    WindowSnowPile m_piles[kMaxWindows] = {};
    WindowSnowPile m_scratchPiles[kMaxWindows] = {};
    int m_pileCount = 0;

    uint16_t* m_groundSnow = nullptr;
    int m_groundBins = 0;
    int m_groundCapBins = 0;

    Snowflake m_flakes[kMaxSnowflakes] = {};
    int m_activeMaxFlakes = 220;

    Particle m_particles[kMaxParticles] = {};
    PlowState m_plow = {};
    SnowmanState m_snowman = {};

    float m_simTime = 0.0f;
    float m_wind = 0.0f;
    Season m_season = Season::Winter;
    int m_lastClearedBin = 0;
    uint32_t m_rngState = 0x5EED1234u;
    int m_relaxCounter = 0;
    int m_snowCheckCounter = 0;
    bool m_evtPlowStarted = false;
    bool m_evtPlowGiant = false;
    bool m_evtExplosion = false;
    bool m_evtFigurineSpawned = false;
    bool m_evtProjectileHit = false;
    bool m_evtIcicleBroken = false;
    bool m_evtLightning = false;
    ChibiType m_activeChibi = ChibiType::SpiderMan;

    bool m_liveWeatherSync = false;
    bool m_useClassicFigurines = false;
    LiveWeatherKind m_liveWeatherKind = LiveWeatherKind::Clear;
    float m_weatherWindKmh = 8.0f;
    float m_lightningFlash = 0.0f;
    float m_lightningTimer = 14.0f;
    float m_rainSpawnAccum = 0.0f;
    int m_overhangCounter = 0;

    POINT m_prevCursor = {};
    bool m_hasPrevCursor = false;
    float m_cursorSprayCooldown = 0.0f;
    float m_throwCooldown = 0.0f;
    ThrowProjectile m_throw = {};

    AmbientSkyEvent m_ambient = {};
    float m_ambientCooldown = 14.0f;
};

} // namespace ds
