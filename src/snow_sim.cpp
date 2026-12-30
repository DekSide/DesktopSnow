#include "snow_sim.h"
#include <math.h>
#include <string.h>

namespace ds {

namespace {
constexpr float kPi = 3.14159265f;
}

uint32_t SnowSim::NextRand() {
    uint32_t x = m_rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rngState = x;
    return x;
}

float SnowSim::Rand01() {
    return static_cast<float>(NextRand() & 0xFFFFFFu) / static_cast<float>(0x1000000u);
}

float SnowSim::RandRange(float lo, float hi) {
    return lo + (hi - lo) * Rand01();
}

void SnowSim::Init(int screenW, int screenH, int groundY, float dpiScale) {
    m_rngState = static_cast<uint32_t>(GetTickCount64()) ^ 0x9E3779B9u;
    if (m_rngState == 0) m_rngState = 0x12345678u;
    Resize(screenW, screenH, groundY, dpiScale);
    for (int i = 0; i < kMaxSnowflakes; ++i) {
        SpawnFlake(m_flakes[i], true);
    }
}

void SnowSim::Shutdown() {
    if (m_groundSnow) {
        HeapFree(GetProcessHeap(), 0, m_groundSnow);
        m_groundSnow = nullptr;
    }
    m_groundBins = 0;
    m_groundCapBins = 0;
    for (int i = 0; i < kMaxWindows; ++i) {
        FreePileBuffers(m_piles[i]);
        FreePileBuffers(m_scratchPiles[i]);
    }
    m_pileCount = 0;
}

void SnowSim::AllocGroundBuffer(int width) {
    int needed = (width + kBinWidth - 1) / kBinWidth;
    if (needed < 1) needed = 1;
    if (needed > m_groundCapBins) {
        uint16_t* newBuf = static_cast<uint16_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(uint16_t) * needed));
        if (m_groundSnow) {
            int copyBins = m_groundBins < needed ? m_groundBins : needed;
            memcpy(newBuf, m_groundSnow, sizeof(uint16_t) * copyBins);
            HeapFree(GetProcessHeap(), 0, m_groundSnow);
        }
        m_groundSnow = newBuf;
        m_groundCapBins = needed;
    } else if (needed > m_groundBins && m_groundSnow) {
        memset(m_groundSnow + m_groundBins, 0, sizeof(uint16_t) * (needed - m_groundBins));
    }
    m_groundBins = needed;
}

void SnowSim::FreePileBuffers(WindowSnowPile& p) {
    HANDLE heap = GetProcessHeap();
    if (p.heights) { HeapFree(heap, 0, p.heights); p.heights = nullptr; }
    if (p.occluded) { HeapFree(heap, 0, p.occluded); p.occluded = nullptr; }
    p.capacityBins = 0;
    p.binCount = 0;
}

void SnowSim::EnsurePileCapacity(WindowSnowPile& p, int neededBins) {
    if (neededBins <= p.capacityBins && p.heights && p.occluded) return;
    HANDLE heap = GetProcessHeap();
    int newCap = neededBins + 64;
    uint16_t* newH = static_cast<uint16_t*>(HeapAlloc(heap, HEAP_ZERO_MEMORY, sizeof(uint16_t) * newCap));
    uint8_t*  newO = static_cast<uint8_t*>(HeapAlloc(heap, HEAP_ZERO_MEMORY, sizeof(uint8_t) * newCap));
    if (p.heights) {
        int copyBins = p.binCount < neededBins ? p.binCount : neededBins;
        if (copyBins > 0) memcpy(newH, p.heights, sizeof(uint16_t) * copyBins);
        HeapFree(heap, 0, p.heights);
    }
    if (p.occluded) {
        HeapFree(heap, 0, p.occluded);
    }
    p.heights = newH;
    p.occluded = newO;
    p.capacityBins = newCap;
}

void SnowSim::Resize(int screenW, int screenH, int groundY, float dpiScale) {
    m_screenW = screenW > 64 ? screenW : 64;
    m_screenH = screenH > 64 ? screenH : 64;
    m_groundY = ClampInt(groundY, 32, m_screenH);
    m_dpiScale = dpiScale >= 0.75f ? dpiScale : 1.0f;
    AllocGroundBuffer(m_screenW);
    if (m_snowman.present) {
        m_snowman.x = ClampFloat(m_screenW - 54.0f * m_dpiScale, 40.0f * m_dpiScale, m_screenW - 30.0f * m_dpiScale);
        m_snowman.y = static_cast<float>(m_groundY);
    }
    if (m_plow.phase != PlowPhase::Idle) {
        m_plow.y = static_cast<float>(m_groundY);
    }
}

void SnowSim::ClearAll() {
    if (m_groundSnow && m_groundBins > 0) {
        memset(m_groundSnow, 0, sizeof(uint16_t) * m_groundBins);
    }
    for (int i = 0; i < m_pileCount; ++i) {
        if (m_piles[i].heights && m_piles[i].binCount > 0) {
            memset(m_piles[i].heights, 0, sizeof(uint16_t) * m_piles[i].binCount);
        }
    }
    for (int i = 0; i < kMaxParticles; ++i) {
        m_particles[i].active = false;
    }
    m_plow.phase = PlowPhase::Idle;
    m_snowman.present = false;
}

void SnowSim::TriggerPlowNow(bool forceGiant, int forceSpecialEvent, ChibiType activeChibi) {
    m_activeChibi = activeChibi;
    if (m_plow.phase == PlowPhase::Idle) {
        StartPlow(forceGiant, forceSpecialEvent);
    }
}

void SnowSim::SetLiveWeather(bool syncEnabled, LiveWeatherKind kind, float windKmh) {
    m_liveWeatherSync = syncEnabled;
    m_liveWeatherKind = kind;
    m_weatherWindKmh = windKmh;
}

void SnowSim::TriggerHolidayBurst() {
    float cx = static_cast<float>(m_screenW) * (0.2f + 0.6f * Rand01());
    float cy = static_cast<float>(m_groundY) * (0.15f + 0.25f * Rand01());
    for (int k = 0; k < 28; ++k) {
        float ang = RandRange(0.0f, 2.0f * kPi);
        float spd = RandRange(65.0f, 210.0f) * m_dpiScale;
        uint8_t kind = (k % 3 == 0) ? 2 : ((k % 3 == 1) ? 6 : 0);
        SpawnParticle(cx, cy, cosf(ang) * spd, sinf(ang) * spd - 45.0f * m_dpiScale,
                      RandRange(0.8f, 1.8f), 3, 245, kind, static_cast<uint8_t>(k & 3));
    }
}

void SnowSim::LaunchThrowAtChibi(float fromX, float fromY, float toX, float toY) {
    m_throw.active = true;
    m_throw.startX = fromX;
    m_throw.startY = fromY;
    m_throw.x = fromX;
    m_throw.y = fromY;
    m_throw.targetX = toX;
    m_throw.targetY = toY;
    m_throw.t = 0.0f;
    m_throw.season = m_season;
    m_throwCooldown = 0.85f;
}

void SnowSim::BrushWindowSpot(HWND targetHwnd, int clientX, float radiusPx) {
    if (!targetHwnd) return;
    for (int i = 0; i < m_pileCount; ++i) {
        WindowSnowPile& p = m_piles[i];
        if (p.hwnd != targetHwnd || !p.heights || p.binCount <= 0) continue;
        int centerBin = (clientX - p.rect.left) / kBinWidth;
        int radBins = static_cast<int>(ceilf(radiusPx / kBinWidth));
        if (radBins < 1) radBins = 1;
        int b0 = ClampInt(centerBin - radBins, 0, p.binCount - 1);
        int b1 = ClampInt(centerBin + radBins, 0, p.binCount - 1);
        for (int b = b0; b <= b1; ++b) {
            uint16_t h = p.heights[b];
            if (h > 0) {
                uint16_t take = static_cast<uint16_t>(h > kHeightScale ? kHeightScale : h);
                p.heights[b] -= take;
                if ((NextRand() & 7u) == 0u && h >= kHeightScale) {
                    float px = static_cast<float>(p.rect.left + b * kBinWidth);
                    float py = static_cast<float>(p.rect.top) - static_cast<float>(h) / kHeightScale * 0.4f;
                    SpawnParticle(px, py, RandRange(-32.0f, 32.0f) * m_dpiScale, RandRange(-22.0f, 18.0f) * m_dpiScale,
                                  0.95f, 2, 220, 0, static_cast<uint8_t>(NextRand() & 3u));
                }
            }
        }
        break;
    }
}

void SnowSim::OnWindowShaken(HWND targetHwnd, float intensity) {
    if (m_pileCount <= 0) return;
    int idx = -1;
    for (int i = 0; i < m_pileCount; ++i) {
        if (m_piles[i].hwnd == targetHwnd) { idx = i; break; }
    }
    if (idx < 0) idx = 0;
    WindowSnowPile& p = m_piles[idx];
    if (!p.heights || p.binCount <= 0) return;

    float keepMul = ClampFloat(0.62f - intensity * 0.25f, 0.25f, 0.65f);
    int spawned = 0;
    int step = p.binCount > 64 ? (p.binCount / 36) : 2;
    if (step < 1) step = 1;
    for (int b = 0; b < p.binCount; ++b) {
        uint16_t h = p.heights[b];
        if (h < kHeightScale / 2) continue;
        uint16_t nh = static_cast<uint16_t>(static_cast<float>(h) * keepMul);
        p.heights[b] = nh;
        if ((b % step) == 0 && spawned < 30 && (!p.occluded || !p.occluded[b])) {
            float sx = static_cast<float>(p.rect.left + b * kBinWidth);
            float sy = static_cast<float>(p.rect.top) - static_cast<float>(h) / kHeightScale * 0.5f;
            SpawnParticle(sx, sy, RandRange(-58.0f, 58.0f) * m_dpiScale,
                          RandRange(-35.0f, 45.0f) * m_dpiScale,
                          RandRange(0.9f, 1.85f), 3, 235, 0, static_cast<uint8_t>(NextRand() & 3u));
            ++spawned;
        }
    }

    // Also snap a few bottom overhangs / icicles loose when shaken vigorously!
    if (p.overhangLevel >= 16) {
        int s = static_cast<int>(m_dpiScale * 38.0f);
        if (s < 22) s = 22;
        int xStart = p.rect.left + static_cast<int>(18.0f * m_dpiScale);
        int xEnd = p.rect.right - static_cast<int>(18.0f * m_dpiScale);
        uint32_t hSeed = p.visualSeed;
        int slotIdx = 0;
        for (int hx = xStart; hx < xEnd && slotIdx < 64; hx += s, ++slotIdx) {
            hSeed = hSeed * 1664525u + 1013904223u;
            if ((hSeed & 3u) == 0u) continue;
            if (((p.overhangMask >> slotIdx) & 1ULL) == 0ULL) continue;
            if ((NextRand() & 1u) == 0u) {
                p.overhangMask &= ~(1ULL << slotIdx);
                int px = hx + static_cast<int>((hSeed >> 8) % 14u) - 7;
                uint8_t kind = (m_season == Season::Winter) ? 3 : 0;
                SpawnParticle(static_cast<float>(px), static_cast<float>(p.rect.bottom) + 4.0f * m_dpiScale,
                              RandRange(-30.0f, 30.0f) * m_dpiScale, RandRange(30.0f, 80.0f) * m_dpiScale,
                              1.4f, 3, 235, kind, static_cast<uint8_t>(NextRand() & 3u));
                m_evtIcicleBroken = true;
            }
        }
    }
}

bool SnowSim::ConsumeIcicleBroken() {
    if (!m_evtIcicleBroken) return false;
    m_evtIcicleBroken = false;
    return true;
}

bool SnowSim::ConsumePlowStarted(bool* outGiant) {
    if (!m_evtPlowStarted) return false;
    m_evtPlowStarted = false;
    if (outGiant) *outGiant = m_evtPlowGiant;
    return true;
}

bool SnowSim::ConsumeExplosion() {
    if (!m_evtExplosion) return false;
    m_evtExplosion = false;
    return true;
}

bool SnowSim::ConsumeFigurineSpawned() {
    if (!m_evtFigurineSpawned) return false;
    m_evtFigurineSpawned = false;
    return true;
}

bool SnowSim::ConsumeProjectileHit() {
    if (!m_evtProjectileHit) return false;
    m_evtProjectileHit = false;
    return true;
}

bool SnowSim::ConsumeLightning() {
    if (!m_evtLightning) return false;
    m_evtLightning = false;
    return true;
}

void SnowSim::SpawnCornerFigurine(float customX) {
    float snowmanX = (customX > 0.0f)
        ? ClampFloat(customX, 46.0f * m_dpiScale, m_screenW - 36.0f * m_dpiScale)
        : ClampFloat(m_screenW - 54.0f * m_dpiScale, 60.0f * m_dpiScale, m_screenW - 32.0f * m_dpiScale);
    m_snowman.present = true;
    m_snowman.x = snowmanX;
    m_snowman.y = static_cast<float>(m_groundY);
    m_snowman.popScale = 0.15f;
    m_snowman.scarfStyle = (m_snowman.scarfStyle + 1) % 4;
    m_snowman.hatStyle = (m_snowman.hatStyle + 1) % 2;
    m_snowman.variant = (m_snowman.variant + 1) % 5;
    m_snowman.snowDust = 0.0f;
    m_snowman.attachedHwnd = nullptr;
    m_snowman.dragging = false;
    m_evtFigurineSpawned = true;
}

void SnowSim::CollapseClearedGroundEdge(int stopBin) {
    if (!m_groundSnow || m_groundBins <= 4) return;
    int sBin = ClampInt(stopBin, 0, m_groundBins);
    // Keep right side (b >= stopBin) intact, ensure cleared side (b < stopBin - 5) clean, and build crumbled natural slope!
    int clearEnd = ClampInt(sBin - 5, 0, m_groundBins);
    if (clearEnd > 0) memset(m_groundSnow, 0, sizeof(uint16_t) * clearEnd);

    if (sBin >= m_groundBins - 6) return;
    int slopeStart = ClampInt(sBin - 5, 0, m_groundBins - 1);
    int slopeEnd   = ClampInt(sBin + 16, 0, m_groundBins - 1);
    int span = slopeEnd - slopeStart;
    if (span < 2) return;

    uint16_t anchorH = m_groundSnow[slopeEnd];
    if (anchorH < kHeightScale * 2 && slopeEnd + 4 < m_groundBins) {
        anchorH = m_groundSnow[slopeEnd + 4];
    }
    for (int b = slopeStart; b < slopeEnd; ++b) {
        float t = static_cast<float>(b - slopeStart) / static_cast<float>(span);
        // Smooth S-curve angle of repose + light spilled crumbs toward the cleared road
        float curve = t * t * (3.0f - 2.0f * t);
        uint16_t orig = (b >= sBin) ? m_groundSnow[b] : static_cast<uint16_t>(anchorH * 0.45f);
        m_groundSnow[b] = static_cast<uint16_t>(static_cast<float>(orig) * curve);
    }

    float edgeX = static_cast<float>(sBin * kBinWidth);
    for (int p = 0; p < 14; ++p) {
        SpawnParticle(edgeX + RandRange(-8.0f, 18.0f) * m_dpiScale,
                      static_cast<float>(m_groundY) - RandRange(4.0f, 20.0f) * m_dpiScale,
                      RandRange(-75.0f, 18.0f) * m_dpiScale, RandRange(-65.0f, -15.0f) * m_dpiScale,
                      RandRange(0.45f, 0.95f), 3, 235, 0, static_cast<uint8_t>(p & 3));
    }
}

void SnowSim::OnSeasonChanged(Season newSeason) {
    if (m_season == newSeason) return;
    m_season = newSeason;
    // Update falling flakes' sway & fall speed gently for the new season
    for (int i = 0; i < kMaxSnowflakes; ++i) {
        if (m_flakes[i].active) {
            float mul = (m_season == Season::Spring) ? 0.82f : (m_season == Season::Autumn ? 1.05f : 1.0f);
            m_flakes[i].vy = RandRange(45.0f, 92.0f) * mul * m_dpiScale;
            m_flakes[i].swayAmp = RandRange(12.0f, (m_season == Season::Winter ? 25.0f : 38.0f)) * m_dpiScale;
        }
    }
    if (m_snowman.present) {
        m_snowman.popScale = 0.2f; // Playful pop bounce into the new seasonal figurine!
    }
}

void SnowSim::SpawnFlake(Snowflake& f, bool randomY) {
    int kindRoll = static_cast<int>(NextRand() % 100u);
    uint8_t spr = 0;
    float baseSpeed = 48.0f;
    uint8_t alpha = 180;

    if (kindRoll < 42) {
        spr = 0; // Distant tiny dot
        baseSpeed = RandRange(40.0f, 64.0f);
        alpha = static_cast<uint8_t>(RandRange(145.0f, 205.0f));
    } else if (kindRoll < 78) {
        spr = 1; // Medium soft flake
        baseSpeed = RandRange(60.0f, 88.0f);
        alpha = static_cast<uint8_t>(RandRange(185.0f, 235.0f));
    } else if (kindRoll < 93) {
        spr = 2; // Large flake
        baseSpeed = RandRange(78.0f, 110.0f);
        alpha = static_cast<uint8_t>(RandRange(210.0f, 250.0f));
    } else {
        spr = 3; // Hero crystal star
        baseSpeed = RandRange(55.0f, 82.0f);
        alpha = static_cast<uint8_t>(RandRange(215.0f, 255.0f));
    }

    float speedMul = 1.0f;
    float swayMul = 1.0f;
    if (m_season == Season::Spring) { speedMul = 0.80f; swayMul = 1.45f; }
    else if (m_season == Season::Summer) { speedMul = 0.90f; swayMul = 1.25f; }
    else if (m_season == Season::Autumn) { speedMul = 1.02f; swayMul = 1.50f; }

    f.spriteIdx = spr;
    f.alpha = alpha;
    f.vy = baseSpeed * speedMul * m_dpiScale;
    f.vx = 0.0f;
    f.swayPhase = RandRange(0.0f, 2.0f * kPi);
    f.swaySpeed = RandRange(1.4f, 3.2f);
    f.swayAmp = RandRange(10.0f, 26.0f) * swayMul * m_dpiScale;

    // Pick an X not covered by a window pinned at top=0 (if any)
    float sx = RandRange(0.0f, static_cast<float>(m_screenW));
    for (int attempt = 0; attempt < 4; ++attempt) {
        bool blockedAtTop = false;
        int ix = static_cast<int>(sx);
        for (int i = 0; i < m_pileCount; ++i) {
            const RECT& r = m_piles[i].rect;
            if (r.top <= 4 && ix >= r.left && ix < r.right) {
                blockedAtTop = true;
                break;
            }
        }
        if (!blockedAtTop) break;
        sx = RandRange(0.0f, static_cast<float>(m_screenW));
    }

    f.x = sx;
    f.y = randomY ? RandRange(0.0f, static_cast<float>(m_groundY)) : -RandRange(2.0f, 24.0f * m_dpiScale);
    if (randomY) {
        // Ensure randomY startup flakes don't start inside solid windows
        int ix = static_cast<int>(f.x);
        int iy = static_cast<int>(f.y);
        for (int i = 0; i < m_pileCount; ++i) {
            const RECT& r = m_piles[i].rect;
            if (ix >= r.left && ix < r.right && iy >= r.top && iy < r.bottom) {
                f.y = -RandRange(2.0f, 28.0f * m_dpiScale);
                break;
            }
        }
    }
    f.prevX = f.x;
    f.prevY = f.y;
    f.active = true;
}

void SnowSim::SpawnParticle(float x, float y, float vx, float vy, float life, uint8_t size, uint8_t alpha, uint8_t kind, uint8_t variant) {
    for (int i = 0; i < kMaxParticles; ++i) {
        if (!m_particles[i].active) {
            Particle& p = m_particles[i];
            p.x = x;
            p.y = y;
            p.vx = vx;
            p.vy = vy;
            p.life = life;
            p.maxLife = life;
            p.size = size;
            p.alpha = alpha;
            p.kind = kind;
            p.variant = variant;
            p.active = true;
            return;
        }
    }
}

void SnowSim::EmitCascadeFromRange(int screenLeft, int topY, const uint16_t* heights, int binStart, int binEnd) {
    if (!heights) return;
    int step = 3;
    for (int b = binStart; b < binEnd; b += step) {
        uint16_t h = heights[b];
        if (h < kHeightScale) continue;
        float px = static_cast<float>(screenLeft + b * kBinWidth);
        float py = static_cast<float>(topY) - static_cast<float>(h) / kHeightScale * 0.5f;
        float vx = RandRange(-22.0f, 22.0f) * m_dpiScale;
        float vy = RandRange(20.0f, 70.0f) * m_dpiScale;
        uint8_t sz = static_cast<uint8_t>(ClampInt(1 + (h / (4 * kHeightScale)), 2, 4));
        SpawnParticle(px, py, vx, vy, RandRange(1.2f, 2.5f), sz, 225, 0, static_cast<uint8_t>(NextRand() & 3u));
    }
}

void SnowSim::SyncWindows(const TrackedWindow* windows, int count, float dpiScale, bool allowCascade) {
    m_dpiScale = dpiScale >= 0.75f ? dpiScale : 1.0f;

    // Mark old piles unused first
    for (int i = 0; i < m_pileCount; ++i) {
        m_piles[i].aliveThisFrame = false;
    }

    int newCount = count < kMaxWindows ? count : kMaxWindows;
    for (int i = 0; i < newCount; ++i) {
        const TrackedWindow& tw = windows[i];
        int oldIdx = -1;
        for (int k = 0; k < m_pileCount; ++k) {
            if (!m_piles[k].aliveThisFrame && m_piles[k].hwnd == tw.hwnd) {
                oldIdx = k;
                break;
            }
        }

        WindowSnowPile& dst = m_scratchPiles[i];
        // Note: m_scratchPiles only holds shallow pointers temporarily before swapping buffers back
        dst.hwnd = tw.hwnd;
        dst.rect = tw.rect;
        dst.rawLeft = tw.rawLeft;
        dst.width = tw.rect.right - tw.rect.left;
        if (dst.width < 1) dst.width = 1;
        int neededBins = (dst.width + kBinWidth - 1) / kBinWidth;
        if (neededBins < 1) neededBins = 1;

        if (oldIdx >= 0) {
            WindowSnowPile& src = m_piles[oldIdx];
            src.aliveThisFrame = true;
            // Steal buffers from src cleanly
            dst.heights = src.heights;
            dst.occluded = src.occluded;
            dst.capacityBins = src.capacityBins;
            dst.binCount = src.binCount;
            dst.ageFrames = src.ageFrames + 1;
            dst.overhangLevel = src.overhangLevel;
            dst.overhangMask = src.overhangMask;
            dst.visualSeed = src.visualSeed ? src.visualSeed : static_cast<uint32_t>(reinterpret_cast<uintptr_t>(tw.hwnd) * 2654435761u);
            src.heights = nullptr;
            src.occluded = nullptr;
            src.capacityBins = 0;
            src.binCount = 0;

            int oldBins = dst.binCount;
            int oldTop = src.rect.top;
            int oldRawLeft = src.rawLeft;
            int oldLeft = src.rect.left;

            EnsurePileCapacity(dst, neededBins);

            // Handle horizontal clipping shift if rawLeft moved past left screen border
            int binShift = 0;
            if (oldLeft != tw.rect.left || oldRawLeft != tw.rawLeft) {
                int localOffsetOld = oldLeft - oldRawLeft;
                int localOffsetNew = tw.rect.left - tw.rawLeft;
                binShift = (localOffsetNew - localOffsetOld) / kBinWidth;
            }

            if (binShift != 0 && oldBins > 0) {
                if (binShift > 0) {
                    int keep = oldBins - binShift;
                    if (keep > 0) {
                        memmove(dst.heights, dst.heights + binShift, sizeof(uint16_t) * keep);
                        if (keep < neededBins) memset(dst.heights + keep, 0, sizeof(uint16_t) * (neededBins - keep));
                    } else {
                        memset(dst.heights, 0, sizeof(uint16_t) * neededBins);
                    }
                } else {
                    int shiftRight = -binShift;
                    if (shiftRight < neededBins) {
                        int moveCount = oldBins < (neededBins - shiftRight) ? oldBins : (neededBins - shiftRight);
                        memmove(dst.heights + shiftRight, dst.heights, sizeof(uint16_t) * moveCount);
                        memset(dst.heights, 0, sizeof(uint16_t) * shiftRight);
                        if (shiftRight + moveCount < neededBins) {
                            memset(dst.heights + shiftRight + moveCount, 0, sizeof(uint16_t) * (neededBins - shiftRight - moveCount));
                        }
                    } else {
                        memset(dst.heights, 0, sizeof(uint16_t) * neededBins);
                    }
                }
            } else if (neededBins > oldBins) {
                memset(dst.heights + oldBins, 0, sizeof(uint16_t) * (neededBins - oldBins));
            }

            // If window jumped sharply down or rapidly changed width (e.g. Dynamic Island expand), cascade snow!
            int dy = tw.rect.top - oldTop;
            int dw = abs(dst.width - src.width);
            if (allowCascade && (dy > static_cast<int>(26.0f * m_dpiScale) || dw > static_cast<int>(36.0f * m_dpiScale))) {
                EmitCascadeFromRange(oldLeft, oldTop, dst.heights, 0, neededBins < oldBins ? neededBins : oldBins);
                if (dw > static_cast<int>(36.0f * m_dpiScale)) {
                    memset(dst.heights, 0, sizeof(uint16_t) * neededBins);
                    dst.overhangLevel = 0;
                } else {
                    for (int b = 0; b < neededBins; ++b) dst.heights[b] /= 3;
                    dst.overhangLevel /= 2;
                }
            }
            dst.binCount = neededBins;
        } else {
            dst.heights = nullptr;
            dst.occluded = nullptr;
            dst.capacityBins = 0;
            dst.binCount = 0;
            EnsurePileCapacity(dst, neededBins);
            memset(dst.heights, 0, sizeof(uint16_t) * neededBins);
            dst.binCount = neededBins;
            dst.ageFrames = 0;
            dst.overhangLevel = 0;
            dst.overhangMask = ~0ULL;
            dst.visualSeed = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(tw.hwnd) * 2654435761u);
        }
        dst.aliveThisFrame = true;
    }

    // Any remaining un-matched old piles belonged to closed/minimized windows -> cascade snow!
    for (int k = 0; k < m_pileCount; ++k) {
        WindowSnowPile& old = m_piles[k];
        if (!old.aliveThisFrame && old.heights) {
            if (allowCascade) {
                EmitCascadeFromRange(old.rect.left, old.rect.top, old.heights, 0, old.binCount);
            }
        }
        FreePileBuffers(old);
    }

    // Move scratch back into m_piles
    for (int i = 0; i < newCount; ++i) {
        m_piles[i] = m_scratchPiles[i];
        m_scratchPiles[i] = WindowSnowPile{};
    }
    m_pileCount = newCount;

    RecomputeOcclusions();
}

void SnowSim::RecomputeOcclusions() {
    for (int i = 0; i < m_pileCount; ++i) {
        WindowSnowPile& p = m_piles[i];
        if (!p.occluded || p.binCount <= 0) continue;
        memset(p.occluded, 0, p.binCount);

        int topY = p.rect.top;
        for (int j = 0; j < i; ++j) {
            const RECT& upper = m_piles[j].rect;
            if (upper.top <= topY && topY < upper.bottom) {
                int ovL = upper.left > p.rect.left ? upper.left : p.rect.left;
                int ovR = upper.right < p.rect.right ? upper.right : p.rect.right;
                if (ovL < ovR) {
                    int b0 = (ovL - p.rect.left) / kBinWidth;
                    int b1 = (ovR - p.rect.left + kBinWidth - 1) / kBinWidth;
                    b0 = ClampInt(b0, 0, p.binCount);
                    b1 = ClampInt(b1, 0, p.binCount);
                    for (int b = b0; b < b1; ++b) {
                        p.occluded[b] = 1;
                    }
                }
            }
        }
    }
}

int SnowSim::GetCeilingYForPile(int pileIdx, int screenX) const {
    int topY = m_piles[pileIdx].rect.top;
    int ceilY = 0;
    for (int j = 0; j < pileIdx; ++j) {
        const RECT& upper = m_piles[j].rect;
        if (screenX >= upper.left && screenX < upper.right) {
            if (upper.top <= topY && topY < upper.bottom) {
                return topY + 1; // Fully occluded
            }
            if (upper.bottom <= topY && upper.bottom > ceilY) {
                ceilY = upper.bottom;
            }
        }
    }
    return ceilY;
}

bool SnowSim::IsPixelBehindAnyWindow(int screenX, int screenY) const {
    for (int i = 0; i < m_pileCount; ++i) {
        const RECT& r = m_piles[i].rect;
        if (screenX >= r.left && screenX < r.right && screenY >= r.top && screenY < r.bottom) {
            return true;
        }
    }
    return false;
}

void SnowSim::AddWindowSnow(int pileIdx, int bin, int amountFixed) {
    WindowSnowPile& p = m_piles[pileIdx];
    if (!p.heights || p.binCount <= 0) return;

    int maxH = static_cast<int>(kMaxWindowSnowPx * m_dpiScale * kHeightScale);
    int b0 = bin - 1;
    int b2 = bin + 1;
    int w0 = amountFixed / 4;
    int w1 = amountFixed / 2;
    int w2 = amountFixed - w0 - w1;

    auto deposit = [&](int idx, int amt) {
        if (idx < 0 || idx >= p.binCount) return;
        if (p.occluded && p.occluded[idx]) return;
        int v = static_cast<int>(p.heights[idx]) + amt;
        if (v > maxH) {
            int excess = v - maxH;
            v = maxH;
            // Overflow spills off left/right edges or cascades gently!
            if ((idx < 6 || idx >= p.binCount - 6) && (NextRand() % 3u) == 0u) {
                float sx = static_cast<float>(p.rect.left + idx * kBinWidth);
                float sy = static_cast<float>(p.rect.top) - static_cast<float>(maxH) / kHeightScale;
                float vx = (idx < p.binCount / 2 ? -18.0f : 18.0f) * m_dpiScale;
                SpawnParticle(sx, sy, vx, 35.0f * m_dpiScale, 2.0f, 3, 225, 0, static_cast<uint8_t>(NextRand() & 3u));
            } else if (excess > 8) {
                int dir = (NextRand() & 1u) ? 1 : -1;
                int nb = idx + dir;
                if (nb >= 0 && nb < p.binCount && (!p.occluded || !p.occluded[nb])) {
                    int nv = static_cast<int>(p.heights[nb]) + excess / 2;
                    p.heights[nb] = static_cast<uint16_t>(nv < maxH ? nv : maxH);
                }
            }
        }
        p.heights[idx] = static_cast<uint16_t>(v);
    };

    deposit(b0, w0);
    deposit(bin, w1);
    deposit(b2, w2);

    // Subtle post-landing micro-puff / frost glint on settled window snow!
    if ((NextRand() % 7u) == 0u && bin >= 0 && bin < p.binCount) {
        float lx = static_cast<float>(p.rect.left + bin * kBinWidth);
        float ly = static_cast<float>(p.rect.top) - static_cast<float>(p.heights[bin]) / kHeightScale - 1.0f;
        uint8_t kind = (m_season == Season::Winter) ? 3 : 0;
        SpawnParticle(lx, ly, RandRange(-18.0f, 18.0f) * m_dpiScale, RandRange(-24.0f, -8.0f) * m_dpiScale,
                      RandRange(0.28f, 0.52f), 2, 195, kind, static_cast<uint8_t>(NextRand() & 3u));
    }

    // Local smoothing for natural pillow curve
    int sL = ClampInt(bin - 3, 0, p.binCount - 2);
    int sR = ClampInt(bin + 3, 0, p.binCount - 2);
    for (int k = sL; k <= sR; ++k) {
        if (p.occluded && (p.occluded[k] || p.occluded[k + 1])) continue;
        int d = static_cast<int>(p.heights[k]) - static_cast<int>(p.heights[k + 1]);
        int maxDiff = static_cast<int>(1.6f * m_dpiScale * kHeightScale);
        if (d > maxDiff) {
            int transfer = (d - maxDiff) / 2;
            p.heights[k] = static_cast<uint16_t>(p.heights[k] - transfer);
            p.heights[k + 1] = static_cast<uint16_t>(p.heights[k + 1] + transfer);
        } else if (d < -maxDiff) {
            int transfer = (-d - maxDiff) / 2;
            p.heights[k] = static_cast<uint16_t>(p.heights[k] + transfer);
            p.heights[k + 1] = static_cast<uint16_t>(p.heights[k + 1] - transfer);
        }
    }
}

void SnowSim::AddGroundSnow(int bin, int amountFixed) {
    if (!m_groundSnow || m_groundBins <= 0) return;

    // Don't deposit right inside the clearing plow blade zone
    if (m_plow.phase == PlowPhase::EnteringAndClearing) {
        float scaleMul = m_plow.isGiant ? 2.15f : 1.0f;
        float bladeX = m_plow.x + (104.0f + 18.0f) * scaleMul * m_dpiScale;
        int bladeBin = static_cast<int>(bladeX / kBinWidth);
        if (bin >= bladeBin - static_cast<int>(20 * scaleMul) && bin <= bladeBin + 2) return;
    }

    int maxH = static_cast<int>(kMaxGroundSnowPx * m_dpiScale * kHeightScale);
    static const int kWeights[5] = { 1, 3, 6, 3, 1 }; // sum = 14
    for (int offset = -2; offset <= 2; ++offset) {
        int b = bin + offset;
        if (b < 0 || b >= m_groundBins) continue;
        int add = (amountFixed * kWeights[offset + 2]) / 14;
        int v = static_cast<int>(m_groundSnow[b]) + add;
        if (v > maxH) v = maxH;
        m_groundSnow[b] = static_cast<uint16_t>(v);
    }

    // Subtle post-landing micro-puff / leaf settle sparkle on ground!
    if ((NextRand() % 8u) == 0u && bin >= 0 && bin < m_groundBins) {
        float gx = static_cast<float>(bin * kBinWidth);
        float gy = static_cast<float>(m_groundY) - static_cast<float>(m_groundSnow[bin]) / kHeightScale - 1.0f;
        uint8_t kind = (m_season == Season::Winter) ? 3 : 0;
        SpawnParticle(gx, gy, RandRange(-22.0f, 22.0f) * m_dpiScale, RandRange(-26.0f, -8.0f) * m_dpiScale,
                      RandRange(0.30f, 0.56f), 2, 190, kind, static_cast<uint8_t>(NextRand() & 3u));
    }

    int sL = ClampInt(bin - 5, 0, m_groundBins - 2);
    int sR = ClampInt(bin + 5, 0, m_groundBins - 2);
    int maxDiff = static_cast<int>(1.8f * m_dpiScale * kHeightScale);
    for (int k = sL; k <= sR; ++k) {
        int d = static_cast<int>(m_groundSnow[k]) - static_cast<int>(m_groundSnow[k + 1]);
        if (d > maxDiff) {
            int t = (d - maxDiff) / 2;
            m_groundSnow[k] = static_cast<uint16_t>(m_groundSnow[k] - t);
            m_groundSnow[k + 1] = static_cast<uint16_t>(m_groundSnow[k + 1] + t);
        } else if (d < -maxDiff) {
            int t = (-d - maxDiff) / 2;
            m_groundSnow[k] = static_cast<uint16_t>(m_groundSnow[k] + t);
            m_groundSnow[k + 1] = static_cast<uint16_t>(m_groundSnow[k + 1] - t);
        }
    }
}

void SnowSim::SmoothGroundPass() {
    if (!m_groundSnow || m_groundBins < 3) return;
    int maxDiff = static_cast<int>(1.6f * m_dpiScale * kHeightScale);
    for (int b = 0; b < m_groundBins - 1; ++b) {
        int d = static_cast<int>(m_groundSnow[b]) - static_cast<int>(m_groundSnow[b + 1]);
        if (d > maxDiff) {
            int t = (d - maxDiff) >> 1;
            m_groundSnow[b] = static_cast<uint16_t>(m_groundSnow[b] - t);
            m_groundSnow[b + 1] = static_cast<uint16_t>(m_groundSnow[b + 1] + t);
        } else if (d < -maxDiff) {
            int t = (-d - maxDiff) >> 1;
            m_groundSnow[b] = static_cast<uint16_t>(m_groundSnow[b] + t);
            m_groundSnow[b + 1] = static_cast<uint16_t>(m_groundSnow[b + 1] - t);
        }
    }
}

void SnowSim::UpdateSnowflakes(float dt, const AppSettings& settings) {
    int targetCount = 210;
    if (settings.density == SnowDensity::Light) targetCount = 110;
    else if (settings.density == SnowDensity::Heavy) targetCount = 380;
    m_activeMaxFlakes = ClampInt(targetCount, 40, kMaxSnowflakes);

    float cornerInset = 4.0f * m_dpiScale;
    int amountBase = (settings.density == SnowDensity::Light) ? 14 :
                     (settings.density == SnowDensity::Heavy ? 22 : 18);

    for (int i = 0; i < m_activeMaxFlakes; ++i) {
        Snowflake& f = m_flakes[i];
        if (!f.active) {
            SpawnFlake(f, false);
            continue;
        }

        f.prevX = f.x;
        f.prevY = f.y;
        f.swayPhase += f.swaySpeed * dt;

        float depthMul = 0.65f + 0.16f * f.spriteIdx;
        f.vx = m_wind * depthMul + cosf(f.swayPhase) * f.swayAmp;
        f.x += f.vx * dt;
        f.y += f.vy * dt;

        if (f.x < -6.0f) {
            f.x += static_cast<float>(m_screenW + 12);
            f.prevX = f.x;
        } else if (f.x >= m_screenW + 6.0f) {
            f.x -= static_cast<float>(m_screenW + 12);
            f.prevX = f.x;
        }

        int ix = static_cast<int>(f.x);
        int iy = static_cast<int>(f.y);
        bool handled = false;

        // 1. Check window top collisions & solid interior blocking
        for (int w = 0; w < m_pileCount; ++w) {
            const WindowSnowPile& pile = m_piles[w];
            const RECT& r = pile.rect;
            if (ix < r.left || ix >= r.right) continue;

            // Only check top landing if within usable top bezel (away from rounded corners)
            if (f.x >= r.left + cornerInset && f.x < r.right - cornerInset) {
                int bin = ClampInt((ix - r.left) / kBinWidth, 0, pile.binCount - 1);
                if (!pile.occluded || !pile.occluded[bin]) {
                    float snowH = pile.heights ? (static_cast<float>(pile.heights[bin]) / kHeightScale) : 0.0f;
                    float surfY = static_cast<float>(r.top) - snowH;
                    if (f.prevY <= surfY + 3.5f * m_dpiScale && f.y >= surfY) {
                        int vol = static_cast<int>((amountBase + f.spriteIdx * 4) * m_dpiScale);
                        AddWindowSnow(w, bin, vol);
                        SpawnFlake(f, false);
                        handled = true;
                        break;
                    }
                }
            }

            // Side / interior blocking: snowflakes cannot pass inside an open window!
            if (iy >= r.top && iy < r.bottom) {
                if (f.prevX < r.left) {
                    f.x = static_cast<float>(r.left) - 1.5f * m_dpiScale;
                    f.swayPhase += kPi; // Bounce wind away from edge
                } else if (f.prevX >= r.right) {
                    f.x = static_cast<float>(r.right) + 1.5f * m_dpiScale;
                    f.swayPhase += kPi;
                } else {
                    // Window opened or moved right on top of flake
                    if (iy - r.top < static_cast<int>(12.0f * m_dpiScale) &&
                        (!pile.occluded || !pile.occluded[ClampInt((ix - r.left) / kBinWidth, 0, pile.binCount - 1)])) {
                        int bin = ClampInt((ix - r.left) / kBinWidth, 0, pile.binCount - 1);
                        AddWindowSnow(w, bin, static_cast<int>(amountBase * m_dpiScale));
                    }
                    SpawnFlake(f, false);
                    handled = true;
                }
                break;
            }
        }
        if (handled) continue;

        // 2. Lightly dust the corner snowman hat if hitting near its crown
        if (m_snowman.present) {
            float dx = f.x - m_snowman.x;
            float hatTopY = m_snowman.y - 46.0f * m_dpiScale * m_snowman.popScale;
            if (fabsf(dx) < 9.0f * m_dpiScale && f.y >= hatTopY && f.y <= hatTopY + 6.0f * m_dpiScale) {
                if (m_snowman.snowDust < 1.0f) m_snowman.snowDust += 0.08f;
                SpawnFlake(f, false);
                continue;
            }
        }

        // 3. Check ground / taskbar landing
        if (m_groundBins > 0) {
            int gbin = ClampInt(ix / kBinWidth, 0, m_groundBins - 1);
            float gSurfY = static_cast<float>(m_groundY) - static_cast<float>(m_groundSnow[gbin]) / kHeightScale;
            if (f.y >= gSurfY) {
                int vol = static_cast<int>((amountBase + 4 + f.spriteIdx * 5) * m_dpiScale);
                AddGroundSnow(gbin, vol);
                SpawnFlake(f, false);
            }
        } else if (f.y >= m_groundY) {
            SpawnFlake(f, false);
        }
    }
}

void SnowSim::UpdateParticles(float dt) {
    float cornerInset = 4.0f * m_dpiScale;
    for (int i = 0; i < kMaxParticles; ++i) {
        Particle& p = m_particles[i];
        if (!p.active) continue;

        p.life -= dt;
        if (p.life <= 0.0f) {
            p.active = false;
            continue;
        }

        if (p.kind == 0) {
            // Snow spray / cascade particle
            p.vy += 240.0f * m_dpiScale * dt;
            p.vx *= (1.0f - 0.8f * dt);
            p.x += p.vx * dt;
            p.y += p.vy * dt;

            int ix = static_cast<int>(p.x);
            int iy = static_cast<int>(p.y);
            if (ix < 0 || ix >= m_screenW) {
                p.active = false;
                continue;
            }

            // Cascade snow lands on lower windows too!
            bool landed = false;
            for (int w = 0; w < m_pileCount; ++w) {
                const WindowSnowPile& pile = m_piles[w];
                const RECT& r = pile.rect;
                if (p.x >= r.left + cornerInset && p.x < r.right - cornerInset &&
                    iy >= r.top - 4 && iy < r.bottom) {
                    int bin = ClampInt((ix - r.left) / kBinWidth, 0, pile.binCount - 1);
                    if (!pile.occluded || !pile.occluded[bin]) {
                        AddWindowSnow(w, bin, static_cast<int>(14.0f * m_dpiScale));
                    }
                    p.active = false;
                    landed = true;
                    break;
                }
            }
            if (landed) continue;

            if (m_groundBins > 0) {
                int gbin = ClampInt(ix / kBinWidth, 0, m_groundBins - 1);
                float gSurf = static_cast<float>(m_groundY) - static_cast<float>(m_groundSnow[gbin]) / kHeightScale;
                if (p.y >= gSurf) {
                    AddGroundSnow(gbin, static_cast<int>(12.0f * m_dpiScale));
                    p.active = false;
                }
            }
        } else if (p.kind == 2) {
            // Fire / explosion debris particle
            p.vy += 190.0f * m_dpiScale * dt;
            p.vx *= (1.0f - 1.4f * dt);
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            if (p.y > m_groundY) {
                p.y = static_cast<float>(m_groundY);
                p.vy = -fabsf(p.vy) * 0.35f;
                p.vx *= 0.65f;
            }
        } else if (p.kind == 3) {
            // Falling icicle/frost crystal or blossom/petal
            p.vy += 260.0f * m_dpiScale * dt;
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            if (p.y >= m_groundY) p.active = false;
        } else if (p.kind == 4) {
            // Raindrop or splash droplet
            if (p.variant == 0) {
                p.vx = m_wind * 1.4f;
                p.vy = 540.0f * m_dpiScale;
                p.x += p.vx * dt;
                p.y += p.vy * dt;
                int ix = static_cast<int>(p.x);
                bool hit = false;
                for (int w = 0; w < m_pileCount; ++w) {
                    const RECT& r = m_piles[w].rect;
                    if (ix >= r.left && ix < r.right && p.y >= r.top && p.y <= r.top + 14.0f * m_dpiScale) {
                        SpawnParticle(p.x, static_cast<float>(r.top) - 1.0f, RandRange(-38.0f, 38.0f) * m_dpiScale,
                                      RandRange(-70.0f, -25.0f) * m_dpiScale, 0.22f, 2, 190, 4, 1);
                        if (m_piles[w].heights && m_season == Season::Winter) {
                            int b = ClampInt((ix - r.left) / kBinWidth, 0, m_piles[w].binCount - 1);
                            if (m_piles[w].heights[b] > 4) m_piles[w].heights[b] -= 3;
                        }
                        p.active = false;
                        hit = true;
                        break;
                    }
                }
                if (!hit && p.y >= m_groundY) {
                    SpawnParticle(p.x, static_cast<float>(m_groundY) - 1.0f, RandRange(-45.0f, 45.0f) * m_dpiScale,
                                  RandRange(-75.0f, -28.0f) * m_dpiScale, 0.24f, 2, 200, 4, 1);
                    if (m_groundSnow && m_season == Season::Winter && ix >= 0 && ix < m_screenW) {
                        int gb = ClampInt(ix / kBinWidth, 0, m_groundBins - 1);
                        if (m_groundSnow[gb] > 6) m_groundSnow[gb] -= 4;
                    }
                    p.active = false;
                }
            } else {
                p.vy += 320.0f * m_dpiScale * dt;
                p.x += p.vx * dt;
                p.y += p.vy * dt;
            }
        } else if (p.kind == 5 || p.kind == 6) {
            // Violet shadow swirl (5) or firefly/petal shimmer (6)
            p.x += p.vx * dt + sinf(m_simTime * 5.0f + p.y * 0.05f) * 18.0f * m_dpiScale * dt;
            p.y += p.vy * dt;
        } else {
            // Exhaust / blast smoke puff
            p.vy -= 18.0f * m_dpiScale * dt;
            p.vx += (m_wind * 0.4f - p.vx) * dt * 1.5f;
            p.x += p.vx * dt;
            p.y += p.vy * dt;
        }
    }
}

void SnowSim::UpdateCursorAndProjectile(float dt, const POINT* cursorClient, float targetChibiX, float targetChibiY, bool canThrowChibi) {
    if (m_cursorSprayCooldown > 0.0f) m_cursorSprayCooldown -= dt;
    if (m_throwCooldown > 0.0f) m_throwCooldown -= dt;

    if (m_throw.active) {
        m_throw.t += dt / 0.36f;
        if (m_throw.t >= 1.0f) {
            m_throw.active = false;
            m_evtProjectileHit = true;
            uint8_t hitKind = (m_throw.season == Season::Winter) ? 3 : 0;
            for (int k = 0; k < 10; ++k) {
                float ang = RandRange(0.0f, 2.0f * kPi);
                float spd = RandRange(35.0f, 105.0f) * m_dpiScale;
                SpawnParticle(m_throw.targetX, m_throw.targetY, cosf(ang) * spd, sinf(ang) * spd,
                              RandRange(0.30f, 0.65f), 3, 240, hitKind, static_cast<uint8_t>(k & 3));
            }
        } else {
            float u = m_throw.t;
            float inv = 1.0f - u;
            m_throw.x = m_throw.startX + (m_throw.targetX - m_throw.startX) * u;
            m_throw.y = m_throw.startY + (m_throw.targetY - m_throw.startY) * u - sinf(u * kPi) * 44.0f * m_dpiScale;
            if ((NextRand() & 1u) == 0u && inv > 0.1f) {
                SpawnParticle(m_throw.x, m_throw.y, RandRange(-20.0f, 20.0f) * m_dpiScale, 25.0f * m_dpiScale,
                              0.22f, 2, 180, (m_throw.season == Season::Winter) ? 3 : 0, static_cast<uint8_t>(NextRand() & 3u));
            }
        }
    }

    if (!cursorClient) return;

    // Draggable seasonal figurines (drag snowman/pumpkin/bonsai/sunflower onto any window or along taskbar!)
    if (m_snowman.present) {
        bool lbtnDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        float mxC = static_cast<float>(cursorClient->x);
        float myC = static_cast<float>(cursorClient->y);
        if (!m_snowman.dragging) {
            if (lbtnDown) {
                float dxF = mxC - m_snowman.x;
                float dyF = myC - (m_snowman.y - 22.0f * m_dpiScale);
                float hitR = 24.0f * m_dpiScale;
                if (dxF * dxF + dyF * dyF <= hitR * hitR && (GetAsyncKeyState(VK_MENU) & 0x8000) != 0) {
                    m_snowman.dragging = true;
                    m_snowman.attachedHwnd = nullptr;
                }
            }
        } else {
            if (lbtnDown) {
                m_snowman.x = ClampFloat(mxC, 28.0f * m_dpiScale, static_cast<float>(m_screenW) - 28.0f * m_dpiScale);
                m_snowman.y = ClampFloat(myC + 20.0f * m_dpiScale, 40.0f * m_dpiScale, static_cast<float>(m_groundY));
                m_snowman.popScale = 1.08f;
            } else {
                m_snowman.dragging = false;
                m_snowman.popScale = 1.0f;
                // Snap to nearest window top edge if dropped right above it!
                HWND snapWin = nullptr;
                float bestDist = 48.0f * m_dpiScale;
                float snapY = static_cast<float>(m_groundY);
                float relX = 0.5f;
                for (int w = 0; w < m_pileCount; ++w) {
                    const WindowSnowPile& p = m_piles[w];
                    if (m_snowman.x >= p.rect.left + 14 && m_snowman.x <= p.rect.right - 14) {
                        float d = fabsf(m_snowman.y - static_cast<float>(p.rect.top));
                        if (d < bestDist) {
                            bestDist = d;
                            snapWin = p.hwnd;
                            snapY = static_cast<float>(p.rect.top);
                            relX = (p.width > 1) ? (m_snowman.x - p.rect.left) / static_cast<float>(p.width) : 0.5f;
                        }
                    }
                }
                m_snowman.attachedHwnd = snapWin;
                m_snowman.attachedRelX = ClampFloat(relX, 0.08f, 0.92f);
                m_snowman.y = snapY;
            }
        }
        if (!m_snowman.dragging && m_snowman.attachedHwnd) {
            bool foundWin = false;
            for (int w = 0; w < m_pileCount; ++w) {
                if (m_piles[w].hwnd == m_snowman.attachedHwnd) {
                    m_snowman.x = static_cast<float>(m_piles[w].rect.left) + m_snowman.attachedRelX * static_cast<float>(m_piles[w].width);
                    m_snowman.y = static_cast<float>(m_piles[w].rect.top);
                    foundWin = true;
                    break;
                }
            }
            if (!foundWin) {
                m_snowman.attachedHwnd = nullptr;
                m_snowman.y = static_cast<float>(m_groundY);
            }
        }
    }

    if (!m_hasPrevCursor) {
        m_prevCursor = *cursorClient;
        m_hasPrevCursor = true;
        return;
    }

    float dx = static_cast<float>(cursorClient->x - m_prevCursor.x);
    float dy = static_cast<float>(cursorClient->y - m_prevCursor.y);
    m_prevCursor = *cursorClient;
    float dtSafe = dt > 0.004f ? dt : 0.016f;
    float vx = dx / dtSafe;
    float vy = dy / dtSafe;
    float spd2 = vx * vx + vy * vy;

    if (spd2 < (85.0f * m_dpiScale) * (85.0f * m_dpiScale)) return;

    float mx = static_cast<float>(cursorClient->x);
    float my = static_cast<float>(cursorClient->y);
    float wakeR2 = (44.0f * m_dpiScale) * (44.0f * m_dpiScale);
    float pushX = ClampFloat(vx * 0.15f, -110.0f * m_dpiScale, 110.0f * m_dpiScale);
    float pushY = ClampFloat(vy * 0.06f, -35.0f * m_dpiScale, 35.0f * m_dpiScale);

    // Gentle cursor wind-wake scattering nearby flakes/leaves
    for (int i = 0; i < m_activeMaxFlakes; i += 2) {
        Snowflake& f = m_flakes[i];
        if (!f.active) continue;
        float fx = f.x - mx, fy = f.y - my;
        if (fx * fx + fy * fy < wakeR2) {
            f.x += pushX * dt;
            f.y += pushY * dt;
            f.swayPhase += 0.35f;
        }
    }

    // Brush snow off window tops & ground piles, AND knock off icicles / vines on bottom edges!
    float spdPx = sqrtf(spd2);
    if (spdPx > 140.0f * m_dpiScale) {
        for (int w = 0; w < m_pileCount; ++w) {
            WindowSnowPile& pile = m_piles[w];
            const RECT& r = pile.rect;
            if (mx < r.left - 8.0f || mx >= r.right + 8.0f) continue;

            // 1) Sweep snow off window top border directly!
            if (fabsf(my - r.top) < 16.0f * m_dpiScale && pile.heights && pile.binCount > 0 &&
                spdPx > 260.0f * m_dpiScale) {
                int cBin = ClampInt((static_cast<int>(mx) - r.left) / kBinWidth, 0, pile.binCount - 1);
                int radB = ClampInt(static_cast<int>(12.0f * m_dpiScale / kBinWidth), 2, 10);
                int swept = 0;
                for (int b = ClampInt(cBin - radB, 0, pile.binCount - 1);
                     b <= ClampInt(cBin + radB, 0, pile.binCount - 1); ++b) {
                    if (pile.occluded && pile.occluded[b]) continue;
                    if (pile.heights[b] > 4) {
                        uint16_t take = static_cast<uint16_t>(pile.heights[b] / 2);
                        if (take < 4) take = pile.heights[b];
                        pile.heights[b] -= take;
                        swept += take;
                    }
                }
                if (swept > 6 && m_cursorSprayCooldown <= 0.0f) {
                    m_cursorSprayCooldown = 0.045f;
                    for (int k = 0; k < 4; ++k) {
                        SpawnParticle(mx + RandRange(-8.0f, 8.0f) * m_dpiScale, static_cast<float>(r.top) - 2.0f * m_dpiScale,
                                      ClampFloat(vx * 0.25f, -170.0f, 170.0f) + RandRange(-32.0f, 32.0f) * m_dpiScale,
                                      RandRange(-85.0f, -20.0f) * m_dpiScale,
                                      RandRange(0.50f, 1.0f), 3, 235, 0, static_cast<uint8_t>(NextRand() & 3u));
                    }
                }
            }

            // 2) Snap off individual bottom-edge icicles / blossoms / leaves with mouse!
            if (pile.overhangLevel >= 16 && my >= r.bottom - 8.0f * m_dpiScale && my <= r.bottom + 24.0f * m_dpiScale) {
                int spacing = static_cast<int>(38.0f * m_dpiScale);
                if (spacing < 22) spacing = 22;
                int xStart = r.left + static_cast<int>(18.0f * m_dpiScale);
                int xEnd = r.right - static_cast<int>(18.0f * m_dpiScale);
                uint32_t hSeed = pile.visualSeed;
                int slotIdx = 0;
                for (int hx = xStart; hx < xEnd && slotIdx < 64; hx += spacing, ++slotIdx) {
                    hSeed = hSeed * 1664525u + 1013904223u;
                    if ((hSeed & 3u) == 0u) continue;
                    if (((pile.overhangMask >> slotIdx) & 1ULL) == 0ULL) continue;
                    int px = hx + static_cast<int>((hSeed >> 8) % 14u) - 7;
                    if (fabsf(mx - static_cast<float>(px)) <= 13.0f * m_dpiScale) {
                        pile.overhangMask &= ~(1ULL << slotIdx);
                        m_evtIcicleBroken = true;
                        uint8_t dropKind = (m_season == Season::Winter) ? 3 : 0;
                        for (int k = 0; k < 5; ++k) {
                            SpawnParticle(static_cast<float>(px) + RandRange(-3.0f, 3.0f) * m_dpiScale,
                                          static_cast<float>(r.bottom) + RandRange(2.0f, 12.0f) * m_dpiScale,
                                          ClampFloat(vx * 0.18f, -110.0f, 110.0f) + RandRange(-35.0f, 35.0f) * m_dpiScale,
                                          RandRange(15.0f, 95.0f) * m_dpiScale,
                                          RandRange(0.7f, 1.5f), 3, 240, dropKind, static_cast<uint8_t>(k & 3));
                        }
                    }
                }
            }
        }
    }

    if (m_cursorSprayCooldown <= 0.0f && spd2 > (430.0f * m_dpiScale) * (430.0f * m_dpiScale)) {
        if (my >= m_groundY - 28.0f * m_dpiScale && my <= m_groundY + 6.0f * m_dpiScale) {
            m_cursorSprayCooldown = 0.065f;
            for (int k = 0; k < 3; ++k) {
                SpawnParticle(mx + RandRange(-6.0f, 6.0f) * m_dpiScale, my,
                              ClampFloat(vx * 0.22f, -150.0f, 150.0f) + RandRange(-30.0f, 30.0f) * m_dpiScale,
                              RandRange(-95.0f, -30.0f) * m_dpiScale,
                              RandRange(0.45f, 0.90f), 3, 225, 0, static_cast<uint8_t>(NextRand() & 3u));
            }
        }
    }

    // Upward flick toward the Chibi launches a seasonal snowball/petal/leaf throw!
    if (canThrowChibi && m_throwCooldown <= 0.0f && !m_throw.active &&
        vy < -880.0f * m_dpiScale && my > targetChibiY + 34.0f * m_dpiScale &&
        fabsf(mx - targetChibiX) < 320.0f * m_dpiScale) {
        LaunchThrowAtChibi(mx, my, targetChibiX, targetChibiY);
    }
}

void SnowSim::UpdateWeatherAndAmbient(float dt, const AppSettings& settings) {
    // 1. Live weather particles (rain / storm lightning / sunny fireflies)
    if (m_lightningFlash > 0.0f) {
        m_lightningFlash -= dt * 3.8f;
        if (m_lightningFlash < 0.0f) m_lightningFlash = 0.0f;
    }

    bool effWxActive = m_liveWeatherSync || (settings.weatherOverride != WeatherOverride::Auto);
    LiveWeatherKind effWxKind = m_liveWeatherKind;
    switch (settings.weatherOverride) {
    case WeatherOverride::Clear:         effWxKind = LiveWeatherKind::Clear; break;
    case WeatherOverride::Rain:          effWxKind = LiveWeatherKind::Rain; break;
    case WeatherOverride::Blizzard:      effWxKind = LiveWeatherKind::Snow; break;
    case WeatherOverride::Storm:         effWxKind = LiveWeatherKind::Storm; break;
    case WeatherOverride::ShootingStars: effWxKind = LiveWeatherKind::Clear; break;
    default: break;
    }

    if (effWxActive) {
        float densMul = (settings.density == SnowDensity::Light) ? 0.55f : (settings.density == SnowDensity::Heavy ? 1.55f : 1.0f);
        if (effWxKind == LiveWeatherKind::Rain || effWxKind == LiveWeatherKind::Storm) {
            float rate = (effWxKind == LiveWeatherKind::Storm ? 46.0f : 26.0f) * densMul;
            m_rainSpawnAccum += rate * dt;
            while (m_rainSpawnAccum >= 1.0f) {
                m_rainSpawnAccum -= 1.0f;
                SpawnParticle(RandRange(0.0f, static_cast<float>(m_screenW)), -6.0f,
                              m_wind * 1.4f, 540.0f * m_dpiScale, 2.2f, 2, 165, 4, 0);
            }
        }
        if (effWxKind == LiveWeatherKind::Storm) {
            m_lightningTimer -= dt;
            if (m_lightningTimer <= 0.0f) {
                m_lightningTimer = RandRange(9.0f, 20.0f);
                m_lightningFlash = 1.0f;
                m_evtLightning = true;
            }
        } else if (effWxKind == LiveWeatherKind::Snow && settings.weatherOverride == WeatherOverride::Blizzard) {
            m_wind *= 1.85f;
        } else if (effWxKind == LiveWeatherKind::Clear &&
                   (m_season == Season::Summer || m_season == Season::Spring)) {
            if ((NextRand() % 45u) == 0u) {
                SpawnParticle(RandRange(20.0f, static_cast<float>(m_screenW - 20)),
                              RandRange(static_cast<float>(m_groundY - 260), static_cast<float>(m_groundY - 20)),
                              RandRange(-16.0f, 16.0f) * m_dpiScale, RandRange(-22.0f, -6.0f) * m_dpiScale,
                              RandRange(1.6f, 3.0f), 3, 210, 6, 0);
            }
        }
    }

    // Holiday Easter Eggs: Halloween flying dark bats (Oct 25 - Nov 2) & New Year / Mar 8 confetti bursts
    if (settings.holidayEasterEggs) {
        SYSTEMTIME stH = {};
        GetLocalTime(&stH);
        bool isHalloween = (stH.wMonth == 10 && stH.wDay >= 25) || (stH.wMonth == 11 && stH.wDay <= 2);
        bool isNewYear   = (stH.wMonth == 12 && stH.wDay == 31 && stH.wHour == 23 && stH.wMinute >= 58) ||
                           (stH.wMonth == 1 && stH.wDay == 1 && stH.wHour == 0);
        if (isHalloween && (NextRand() % 180u) == 0u) {
            SpawnParticle(-16.0f, RandRange(60.0f, static_cast<float>(m_groundY) * 0.45f),
                          RandRange(85.0f, 140.0f) * m_dpiScale, RandRange(-18.0f, 18.0f) * m_dpiScale,
                          8.0f, 4, 220, 5, 1);
        }
        if (isNewYear && (NextRand() % 160u) == 0u) {
            TriggerHolidayBurst();
        }
    }

    // 2. Grow seasonal window overhangs slowly (Winter icicles, Spring blossoms, Summer vines, Autumn leaves)
    if (++m_overhangCounter >= 12) {
        m_overhangCounter = 0;
        for (int w = 0; w < m_pileCount; ++w) {
            WindowSnowPile& p = m_piles[w];
            if (!p.heights || p.binCount < 8) continue;
            uint32_t sum = 0;
            int step = p.binCount > 24 ? (p.binCount / 24) : 1;
            int samples = 0;
            for (int b = 0; b < p.binCount; b += step) {
                if (!p.occluded || !p.occluded[b]) sum += p.heights[b];
                samples++;
            }
            if (samples > 0 && (sum / static_cast<uint32_t>(samples)) >= static_cast<uint32_t>(3.0f * kHeightScale * m_dpiScale)) {
                if (p.overhangLevel < 100) p.overhangLevel += 2;
                if (p.overhangLevel >= 85 && p.overhangMask != ~0ULL && (NextRand() % 38u) == 0u) {
                    uint32_t bit = NextRand() & 63u;
                    p.overhangMask |= (1ULL << bit);
                }
                // Rare gentle drop (icicle crystal or loose petal/leaf)
                if (p.overhangLevel >= 70 && (NextRand() % 40u) == 0u) {
                    float dx = static_cast<float>(p.rect.left) + RandRange(24.0f, static_cast<float>(p.width - 24));
                    uint8_t dropKind = (m_season == Season::Winter) ? 3 : 0;
                    SpawnParticle(dx, static_cast<float>(p.rect.bottom), RandRange(-8.0f, 8.0f) * m_dpiScale,
                                  30.0f * m_dpiScale, 1.8f, 3, 220, dropKind, static_cast<uint8_t>(NextRand() & 3u));
                }
            }
        }
    }

    // 3. Occasional gentle ambient sky event behind windows (shooting star / warm firefly drift)
    if (m_ambient.active) {
        m_ambient.timer += dt;
        m_ambient.x += m_ambient.vx * dt;
        m_ambient.y += m_ambient.vy * dt;
        if (m_ambient.timer >= m_ambient.duration) {
            m_ambient.active = false;
        }
    } else {
        m_ambientCooldown -= dt;
        if (m_ambientCooldown <= 0.0f) {
            m_ambientCooldown = (settings.weatherOverride == WeatherOverride::ShootingStars) ? RandRange(2.5f, 5.0f) : RandRange(22.0f, 38.0f);
            m_ambient.active = true;
            m_ambient.timer = 0.0f;
            if (settings.weatherOverride == WeatherOverride::ShootingStars || m_season == Season::Winter || m_season == Season::Autumn) {
                m_ambient.kind = 0; // Shooting star
                m_ambient.duration = 1.15f;
                bool fromLeft = (NextRand() & 1u) != 0u;
                m_ambient.x = fromLeft ? RandRange(m_screenW * 0.1f, m_screenW * 0.45f)
                                       : RandRange(m_screenW * 0.55f, m_screenW * 0.9f);
                m_ambient.y = RandRange(35.0f * m_dpiScale, m_groundY * 0.25f);
                m_ambient.vx = (fromLeft ? 340.0f : -340.0f) * m_dpiScale;
                m_ambient.vy = 135.0f * m_dpiScale;
            } else {
                m_ambient.kind = 1; // Drifting sakura shimmer / golden firefly orb
                m_ambient.duration = 4.5f;
                m_ambient.x = RandRange(m_screenW * 0.15f, m_screenW * 0.85f);
                m_ambient.y = RandRange(m_groundY * 0.35f, m_groundY * 0.82f);
                m_ambient.vx = RandRange(-38.0f, 38.0f) * m_dpiScale;
                m_ambient.vy = RandRange(-24.0f, -8.0f) * m_dpiScale;
            }
        }
    }
}

void SnowSim::StartPlow(bool forceGiant, int forceSpecialEvent) {
    CleanerKind kind = CleanerKind::Truck;
    bool isGiant = forceGiant;
    if (!forceGiant && forceSpecialEvent < 0) {
        uint32_t kindRoll = NextRand() % 100u;
        if (kindRoll < 33u) {
            kind = CleanerKind::Walker;
        } else {
            isGiant = ((NextRand() % 10u) == 0u);
        }
    }

    PlowSpecialEvent sp = PlowSpecialEvent::None;
    if (kind == CleanerKind::Truck) {
        if (forceSpecialEvent >= 0 && forceSpecialEvent <= 4) {
            sp = static_cast<PlowSpecialEvent>(forceSpecialEvent);
        } else {
            uint32_t roll = NextRand() % 100u;
            if (roll < 11u)      sp = PlowSpecialEvent::HomelanderLaser;
            else if (roll < 21u) sp = PlowSpecialEvent::ScorpionHarpoon;
            else if (roll < 31u) sp = PlowSpecialEvent::SubZeroFreeze;
            else if (roll < 40u) sp = PlowSpecialEvent::OmenPortal;
        }
    }

    float scaleMul = (kind == CleanerKind::Walker) ? 1.0f : (isGiant ? 2.15f : 1.0f);
    float truckW = (kind == CleanerKind::Walker ? 34.0f : 104.0f) * scaleMul * m_dpiScale;
    float bladeExt = (kind == CleanerKind::Walker ? 20.0f : 18.0f) * scaleMul * m_dpiScale;

    m_plow = PlowState{};
    m_plow.phase = PlowPhase::EnteringAndClearing;
    m_plow.isGiant = isGiant;
    m_plow.cleanerKind = kind;
    m_plow.cleanerModel = static_cast<uint8_t>(NextRand() % 3u);
    m_plow.cleanerChibi = ((NextRand() & 1u) == 0u) ? m_activeChibi : static_cast<ChibiType>(NextRand() % static_cast<uint32_t>(kChibiCount));
    m_plow.specialEvent = sp;
    m_plow.willTriggerAttack = (sp != PlowSpecialEvent::None);
    m_plow.attackTriggerX = RandRange(m_screenW * 0.28f, m_screenW * 0.56f);
    m_plow.x = -(truckW + bladeExt + 18.0f * m_dpiScale);
    m_plow.y = static_cast<float>(m_groundY);
    m_plow.vx = (kind == CleanerKind::Walker ? 148.0f : (isGiant ? 135.0f : 185.0f)) * m_dpiScale;
    m_plow.facingRight = true;
    m_lastClearedBin = 0;

    float snowmanX = ClampFloat(m_screenW - 54.0f * m_dpiScale, 60.0f * m_dpiScale, m_screenW - 32.0f * m_dpiScale);
    m_plow.targetStopX = snowmanX - truckW - bladeExt - 8.0f * m_dpiScale;

    m_evtPlowStarted = true;
    m_evtPlowGiant = isGiant;
}

void SnowSim::UpdatePlow(float dt, const AppSettings& settings) {
    if (m_snowman.present && m_snowman.popScale < 1.0f) {
        m_snowman.popScale += dt * 4.2f;
        if (m_snowman.popScale > 1.0f) m_snowman.popScale = 1.0f;
    }

    if (m_plow.phase == PlowPhase::Idle) {
        if (++m_snowCheckCounter >= 20 && m_groundSnow && m_groundBins > 0) {
            m_snowCheckCounter = 0;
            uint64_t sumFixed = 0;
            int peakFixed = 0;
            for (int b = 0; b < m_groundBins; ++b) {
                int h = m_groundSnow[b];
                sumFixed += h;
                if (h > peakFixed) peakFixed = h;
            }
            float avgPx = static_cast<float>(sumFixed) / (m_groundBins * kHeightScale * m_dpiScale);
            float peakPx = static_cast<float>(peakFixed) / (kHeightScale * m_dpiScale);

            float avgThresh = 16.5f;
            float peakThresh = 34.0f;
            if (settings.threshold == PlowThreshold::Low) {
                avgThresh = 8.5f;
                peakThresh = 20.0f;
            } else if (settings.threshold == PlowThreshold::High) {
                avgThresh = 26.0f;
                peakThresh = 46.0f;
            }
            if (avgPx >= avgThresh || peakPx >= peakThresh) {
                StartPlow();
            }
        }
        return;
    }

    float scaleMul = (m_plow.cleanerKind == CleanerKind::Walker) ? 1.0f : (m_plow.isGiant ? 2.15f : 1.0f);
    float truckW = (m_plow.cleanerKind == CleanerKind::Walker ? 34.0f : 104.0f) * scaleMul * m_dpiScale;
    float bladeExt = (m_plow.cleanerKind == CleanerKind::Walker ? 20.0f : 18.0f) * scaleMul * m_dpiScale;
    float snowmanX = ClampFloat(m_screenW - 54.0f * m_dpiScale, 60.0f * m_dpiScale, m_screenW - 32.0f * m_dpiScale);

    m_plow.beaconPhase += dt * 9.0f;
    m_plow.y = static_cast<float>(m_groundY);

    if (m_plow.cleanerKind == CleanerKind::Truck && !m_plow.truckDestroyed) {
        m_plow.exhaustTimer += dt;
        if (m_plow.exhaustTimer >= (m_plow.isGiant ? 0.10f : 0.14f)) {
            m_plow.exhaustTimer = 0.0f;
            float exX = m_plow.x + 36.0f * scaleMul * m_dpiScale;
            float exY = m_plow.y - 46.0f * scaleMul * m_dpiScale;
            if (exX > -10.0f && exX < m_screenW + 10.0f) {
                SpawnParticle(exX, exY, RandRange(-14.0f, -4.0f) * m_dpiScale,
                              RandRange(-32.0f, -18.0f) * m_dpiScale, 0.9f,
                              static_cast<uint8_t>(4.0f * scaleMul * m_dpiScale), 115, 1, 0);
            }
        }
    }

    if (m_plow.phase == PlowPhase::EnteringAndClearing) {
        float cruise = (m_plow.cleanerKind == CleanerKind::Walker ? 150.0f : (m_plow.isGiant ? 145.0f : 195.0f)) * m_dpiScale;
        float targetSpeed = cruise;
        float distLeft = m_plow.targetStopX - m_plow.x;
        if (distLeft < 80.0f * scaleMul * m_dpiScale) {
            targetSpeed = ClampFloat(distLeft * 2.2f, 45.0f * m_dpiScale, cruise);
        }
        m_plow.vx += (targetSpeed - m_plow.vx) * ClampFloat(dt * 6.0f, 0.0f, 1.0f);
        m_plow.x += m_plow.vx * dt;
        m_plow.wheelAngle += (m_plow.vx * dt) / (11.0f * scaleMul * m_dpiScale);
        m_plow.carriedAngle += (m_plow.vx * dt) / (7.5f * scaleMul * m_dpiScale);
        m_plow.walkPhase += dt * (m_plow.vx / (14.0f * m_dpiScale));

        float bladeTip = m_plow.x + truckW + bladeExt;

        // Check special character ambush / cameo!
        if (m_plow.willTriggerAttack && (m_plow.x + truckW * 0.5f) >= m_plow.attackTriggerX) {
            m_plow.willTriggerAttack = false;
            if (m_plow.specialEvent == PlowSpecialEvent::HomelanderLaser) {
                m_plow.phase = PlowPhase::HomelanderAttack;
                m_plow.hlStage = HomelanderStage::Descending;
                m_plow.hlX = m_plow.x + truckW * 0.55f;
                m_plow.hlY = -45.0f * m_dpiScale;
                m_plow.hlTimer = 0.0f;
                m_plow.vx *= 0.25f;
            } else {
                m_plow.phase = PlowPhase::SpecialEventSeq;
                m_plow.evtStage = 0;
                m_plow.evtTimer = 0.0f;
                if (m_plow.specialEvent == PlowSpecialEvent::ScorpionHarpoon) {
                    m_plow.evtX = snowmanX - 18.0f * m_dpiScale;
                    m_plow.evtY = static_cast<float>(m_groundY);
                    m_plow.vx *= 0.2f;
                } else if (m_plow.specialEvent == PlowSpecialEvent::SubZeroFreeze) {
                    m_plow.evtX = m_plow.x + truckW + bladeExt + 95.0f * m_dpiScale;
                    if (m_plow.evtX > m_screenW - 60.0f * m_dpiScale) m_plow.evtX = m_screenW - 60.0f * m_dpiScale;
                    m_plow.evtY = static_cast<float>(m_groundY);
                    m_plow.vx *= 0.2f;
                } else { // OmenPortal
                    m_plow.evtX = m_plow.x + truckW + bladeExt + 64.0f * m_dpiScale;
                    m_plow.evtY = static_cast<float>(m_groundY) - 24.0f * scaleMul * m_dpiScale;
                }
            }
            return;
        }

        if (m_snowman.present && bladeTip >= m_snowman.x - 18.0f * m_dpiScale) {
            m_snowman.present = false;
            for (int p = 0; p < 18; ++p) {
                SpawnParticle(m_snowman.x + RandRange(-10.0f, 10.0f) * m_dpiScale,
                              m_snowman.y - RandRange(4.0f, 38.0f) * m_dpiScale,
                              RandRange(20.0f, 105.0f) * m_dpiScale,
                              RandRange(-95.0f, -25.0f) * m_dpiScale,
                              RandRange(0.45f, 0.9f), 3, 240, 0, static_cast<uint8_t>(p & 3));
            }
        }

        int clearBin = ClampInt(static_cast<int>(bladeTip / kBinWidth), 0, m_groundBins);
        if (clearBin > m_lastClearedBin && m_groundSnow) {
            int scoopedSum = 0;
            for (int b = m_lastClearedBin; b < clearBin; ++b) {
                scoopedSum += m_groundSnow[b];
                m_groundSnow[b] = 0;
            }
            m_lastClearedBin = clearBin;
            if (scoopedSum > 0) {
                // Gradual accumulation across the whole sweep into a progressively growing rolling ball!
                float normScale = 640.0f / static_cast<float>(m_groundBins > 160 ? m_groundBins : 160);
                float addAmt = (static_cast<float>(scoopedSum) / (kHeightScale * m_dpiScale)) * (0.022f * normScale) +
                               dt * 1.4f;
                m_plow.carriedSnow = ClampFloat(m_plow.carriedSnow + addAmt, 0.0f, 100.0f);
                int sprayCount = ClampInt(scoopedSum / (9 * kHeightScale), 1, 6);
                for (int s = 0; s < sprayCount; ++s) {
                    SpawnParticle(bladeTip + RandRange(-3.0f, 4.0f) * m_dpiScale,
                                  m_plow.y - RandRange(2.0f, 10.0f * scaleMul) * m_dpiScale,
                                  RandRange(45.0f, 130.0f) * m_dpiScale,
                                  RandRange(-115.0f, -35.0f) * m_dpiScale,
                                  RandRange(0.35f, 0.75f), 3, 235, 0, static_cast<uint8_t>(NextRand() & 3u));
                }
            }
        }

        if (m_plow.x >= m_plow.targetStopX) {
            m_plow.x = m_plow.targetStopX;
            m_plow.vx = 0.0f;
            m_plow.phase = PlowPhase::BuildingSnowman;
            m_plow.phaseTimer = 0.0f;
            if (m_groundSnow) {
                int startB = ClampInt(m_lastClearedBin, 0, m_groundBins);
                for (int b = startB; b < m_groundBins; ++b) m_groundSnow[b] = 0;
            }
        }
    } else if (m_plow.phase == PlowPhase::HomelanderAttack) {
        m_plow.hlTimer += dt;
        float hoverY = m_groundY - (110.0f * scaleMul * m_dpiScale);
        if (hoverY < 60.0f * m_dpiScale) hoverY = 60.0f * m_dpiScale;

        if (m_plow.hlStage == HomelanderStage::Descending) {
            m_plow.x += m_plow.vx * dt;
            m_plow.vx *= (1.0f - dt * 5.0f);
            m_plow.hlX = m_plow.x + truckW * 0.55f;
            m_plow.hlY += (hoverY - m_plow.hlY) * ClampFloat(dt * 7.5f, 0.0f, 1.0f);
            if (fabsf(hoverY - m_plow.hlY) < 4.0f * m_dpiScale || m_plow.hlTimer > 0.7f) {
                m_plow.hlY = hoverY;
                m_plow.hlStage = HomelanderStage::Charging;
                m_plow.hlTimer = 0.0f;
            }
        } else if (m_plow.hlStage == HomelanderStage::Charging) {
            if (m_plow.hlTimer >= 0.42f) {
                m_plow.hlStage = HomelanderStage::FiringLaser;
                m_plow.hlTimer = 0.0f;
            }
        } else if (m_plow.hlStage == HomelanderStage::FiringLaser) {
            // Laser hits truck roof and sparks!
            if ((NextRand() & 1u) == 0u) {
                SpawnParticle(m_plow.x + truckW * RandRange(0.35f, 0.75f),
                              m_plow.y - RandRange(18.0f, 36.0f) * scaleMul * m_dpiScale,
                              RandRange(-90.0f, 90.0f) * m_dpiScale,
                              RandRange(-120.0f, -30.0f) * m_dpiScale,
                              RandRange(0.25f, 0.55f), 3, 250, 2, 0);
            }
            if (m_plow.hlTimer >= 0.36f) {
                // KABOOM! Truck explodes!
                m_plow.truckDestroyed = true;
                m_plow.blastX = m_plow.x + truckW * 0.5f;
                m_plow.blastY = m_plow.y - 22.0f * scaleMul * m_dpiScale;
                m_plow.blastTimer = 0.01f;
                m_evtExplosion = true;

                // Massive fireball & smoke & flying snow/leaves!
                for (int p = 0; p < 55; ++p) {
                    float ang = RandRange(-3.14f, 0.0f);
                    float spd = RandRange(70.0f, 290.0f) * m_dpiScale;
                    SpawnParticle(m_plow.blastX + RandRange(-18.0f, 18.0f) * m_dpiScale,
                                  m_plow.blastY + RandRange(-10.0f, 12.0f) * m_dpiScale,
                                  cosf(ang) * spd, sinf(ang) * spd - 40.0f * m_dpiScale,
                                  RandRange(0.45f, 1.15f), static_cast<uint8_t>(RandRange(3.0f, 7.0f) * m_dpiScale),
                                  255, (p < 36) ? 2 : 1, 0);
                }
                for (int p = 0; p < 28; ++p) {
                    float ang = RandRange(-3.0f, -0.14f);
                    float spd = RandRange(80.0f, 230.0f) * m_dpiScale;
                    SpawnParticle(m_plow.blastX, m_plow.blastY,
                                  cosf(ang) * spd, sinf(ang) * spd,
                                  RandRange(0.8f, 1.6f), 3, 240, 0, static_cast<uint8_t>(p & 3));
                }

                // Only keep cleared up to where the truck reached + natural crumbled snowdrift slope!
                CollapseClearedGroundEdge(m_lastClearedBin);
                float spotX = (m_lastClearedBin < m_groundBins - 35) ? (m_plow.blastX - 24.0f * m_dpiScale) : -1.0f;
                SpawnCornerFigurine(spotX);

                m_plow.hlStage = HomelanderStage::Ascending;
                m_plow.hlTimer = 0.0f;
            }
        } else if (m_plow.hlStage == HomelanderStage::Ascending) {
            if (m_plow.blastTimer > 0.0f) m_plow.blastTimer += dt;
            m_plow.hlY -= (380.0f + m_plow.hlTimer * 420.0f) * m_dpiScale * dt;
            if (m_plow.hlY < -60.0f * m_dpiScale && m_plow.blastTimer > 0.75f) {
                m_plow.phase = PlowPhase::Idle;
                m_plow.hlStage = HomelanderStage::None;
                m_plow.truckDestroyed = false;
                m_plow.blastTimer = 0.0f;
            }
        }
    } else if (m_plow.phase == PlowPhase::SpecialEventSeq) {
        m_plow.evtTimer += dt;
        if (m_plow.specialEvent == PlowSpecialEvent::ScorpionHarpoon) {
            // Stage 0: throws golden spear; Stage 1: turbo yanks truck across clearing all snow!
            if (m_plow.evtStage == 0) {
                if (m_plow.evtTimer >= 0.42f) {
                    m_plow.evtStage = 1;
                    m_plow.evtTimer = 0.0f;
                }
            } else if (m_plow.evtStage == 1) {
                float turboV = 740.0f * m_dpiScale;
                m_plow.x += turboV * dt;
                m_plow.wheelAngle += (turboV * dt) / (11.0f * scaleMul * m_dpiScale);
                m_plow.carriedAngle += (turboV * dt) / (7.5f * scaleMul * m_dpiScale);
                m_plow.carriedSnow = ClampFloat(m_plow.carriedSnow + dt * 65.0f, 0.0f, 100.0f);
                SpawnParticle(m_plow.x + truckW, m_plow.y - 16.0f * scaleMul * m_dpiScale,
                              RandRange(-95.0f, -15.0f) * m_dpiScale, RandRange(-110.0f, -35.0f) * m_dpiScale,
                              0.32f, 3, 250, 2, 0);
                if (m_plow.x >= m_plow.targetStopX) {
                    m_plow.x = m_plow.targetStopX;
                    CollapseClearedGroundEdge(m_lastClearedBin);
                    float spotX = (m_lastClearedBin < m_groundBins - 35) ? (m_plow.x + truckW * 0.5f) : -1.0f;
                    SpawnCornerFigurine(spotX);
                    m_plow.evtStage = 2;
                    m_plow.evtTimer = 0.0f;
                }
            } else {
                m_plow.carriedSnow = ClampFloat(m_plow.carriedSnow - dt * 180.0f, 0.0f, 100.0f);
                if (m_plow.evtTimer >= 0.45f) {
                    m_plow.phase = PlowPhase::ReversingOut;
                    m_plow.phaseTimer = 0.0f;
                }
            }
        } else if (m_plow.specialEvent == PlowSpecialEvent::SubZeroFreeze) {
            if (m_plow.evtStage == 0) {
                if (m_plow.evtTimer >= 0.42f) {
                    m_plow.evtStage = 1;
                    m_plow.evtTimer = 0.0f;
                }
            } else if (m_plow.evtStage == 1) {
                if ((NextRand() & 1u) == 0u) {
                    SpawnParticle(m_plow.evtX - RandRange(10.0f, 80.0f) * m_dpiScale,
                                  m_plow.y - RandRange(6.0f, 28.0f) * m_dpiScale,
                                  RandRange(-45.0f, 45.0f) * m_dpiScale, RandRange(-90.0f, -20.0f) * m_dpiScale,
                                  0.45f, 3, 235, 3, 0);
                }
                if (m_plow.evtTimer >= 0.50f) {
                    // Shatter frozen snow wave into sparkly crystals!
                    for (int k = 0; k < 30; ++k) {
                        float ang = RandRange(-3.0f, -0.1f);
                        float spd = RandRange(75.0f, 240.0f) * m_dpiScale;
                        SpawnParticle(m_plow.x + truckW + bladeExt, m_plow.y - 12.0f * m_dpiScale,
                                      cosf(ang) * spd, sinf(ang) * spd, 0.75f, 3, 250, 3, 0);
                    }
                    CollapseClearedGroundEdge(m_lastClearedBin);
                    m_plow.carriedSnow = 0.0f;
                    float spotX = (m_lastClearedBin < m_groundBins - 35) ? (m_plow.x + truckW * 0.5f) : -1.0f;
                    SpawnCornerFigurine(spotX);
                    m_plow.phase = PlowPhase::ReversingOut;
                    m_plow.phaseTimer = 0.0f;
                }
            }
        } else { // OmenPortal
            if (m_plow.evtStage == 0) {
                if (m_plow.evtTimer >= 0.40f) {
                    m_plow.evtStage = 1;
                    m_plow.evtTimer = 0.0f;
                }
            } else if (m_plow.evtStage == 1) {
                float vortexX = m_plow.evtX;
                SpawnParticle(vortexX + RandRange(-14.0f, 14.0f) * m_dpiScale,
                              m_plow.evtY + RandRange(-14.0f, 14.0f) * m_dpiScale,
                              RandRange(-35.0f, 35.0f) * m_dpiScale, RandRange(-55.0f, 15.0f) * m_dpiScale,
                              0.42f, 3, 230, 5, 0);
                m_plow.carriedSnow = ClampFloat(m_plow.carriedSnow - dt * 130.0f, 0.0f, 100.0f);
                if (m_plow.evtTimer >= 0.55f) {
                    CollapseClearedGroundEdge(m_lastClearedBin);
                    float spotX = (m_lastClearedBin < m_groundBins - 35) ? (m_plow.x + truckW * 0.5f) : -1.0f;
                    SpawnCornerFigurine(spotX);
                    for (int k = 0; k < 18; ++k) {
                        float ang = RandRange(0.0f, 2.0f * kPi);
                        float spd = RandRange(35.0f, 110.0f) * m_dpiScale;
                        SpawnParticle(snowmanX, m_snowman.y - 20.0f * m_dpiScale,
                                      cosf(ang) * spd, sinf(ang) * spd, 0.55f, 3, 235, 5, 0);
                    }
                    m_plow.phase = PlowPhase::ReversingOut;
                    m_plow.phaseTimer = 0.0f;
                }
            }
        }
    } else if (m_plow.phase == PlowPhase::BuildingSnowman) {
        m_plow.phaseTimer += dt;
        m_plow.carriedSnow = ClampFloat(m_plow.carriedSnow - dt * 110.0f, 0.0f, 100.0f);

        if (!m_snowman.present && m_plow.phaseTimer >= 0.28f) {
            SpawnCornerFigurine();

            for (int p = 0; p < 20; ++p) {
                float ang = RandRange(0.0f, 2.0f * kPi);
                float spd = RandRange(30.0f, 95.0f) * m_dpiScale;
                SpawnParticle(snowmanX + cosf(ang) * 6.0f * m_dpiScale,
                              m_snowman.y - 22.0f * m_dpiScale + sinf(ang) * 10.0f * m_dpiScale,
                              cosf(ang) * spd,
                              -fabsf(sinf(ang) * spd) - 18.0f * m_dpiScale,
                              RandRange(0.4f, 0.85f), 3, 245, 0, static_cast<uint8_t>(p & 3));
            }
        }

        if (m_plow.phaseTimer >= 0.90f) {
            m_plow.phase = PlowPhase::ReversingOut;
            m_plow.phaseTimer = 0.0f;
        }
    } else if (m_plow.phase == PlowPhase::ReversingOut) {
        float revTarget = (m_plow.cleanerKind == CleanerKind::Walker ? -255.0f : (m_plow.isGiant ? -185.0f : -230.0f)) * m_dpiScale;
        m_plow.vx += (revTarget - m_plow.vx) * ClampFloat(dt * 4.5f, 0.0f, 1.0f);
        m_plow.x += m_plow.vx * dt;
        m_plow.wheelAngle += (m_plow.vx * dt) / (11.0f * scaleMul * m_dpiScale);
        m_plow.walkPhase += dt * (fabsf(m_plow.vx) / (14.0f * m_dpiScale));

        if (m_plow.x + truckW + bladeExt < -24.0f * m_dpiScale) {
            m_plow.phase = PlowPhase::Idle;
            m_plow.vx = 0.0f;
        }
    }
}

void SnowSim::Step(float dt, const AppSettings& settings, const POINT* cursorClient,
                   float targetChibiX, float targetChibiY, bool canThrowChibi) {
    if (dt > 0.08f) dt = 0.08f;
    if (dt <= 0.0f) return;

    m_season = settings.season;
    m_activeChibi = settings.chibi;
    m_simTime += dt;
    float windBase = (m_season == Season::Autumn) ? 1.45f : (m_season == Season::Spring ? 1.25f : 1.0f);
    if (m_liveWeatherSync) {
        float wMul = ClampFloat(0.6f + m_weatherWindKmh / 16.0f, 0.6f, 3.2f);
        windBase *= wMul;
    }
    m_wind = (sinf(m_simTime * 0.31f) * 13.0f + sinf(m_simTime * 0.79f) * 6.5f) * windBase * m_dpiScale;

    UpdateSnowflakes(dt, settings);
    UpdateCursorAndProjectile(dt, cursorClient, targetChibiX, targetChibiY, canThrowChibi);
    UpdateWeatherAndAmbient(dt, settings);
    UpdateParticles(dt);
    UpdatePlow(dt, settings);

    if (++m_relaxCounter >= 5) {
        m_relaxCounter = 0;
        SmoothGroundPass();
    }
}

} // namespace ds
