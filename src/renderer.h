#pragma once
#include "types.h"
#include "snow_sim.h"

namespace ds {

struct Sprite {
    int size = 0;
    uint32_t* pixels = nullptr; // Premultiplied ARGB
};

class Renderer {
public:
    bool Init(HWND hwnd, int width, int height, float dpiScale);
    void Shutdown();
    bool Resize(int width, int height, float dpiScale);

    void RenderAndPresent(HWND hwnd, const SnowSim& sim, POINT windowPos);
    void ClearAndPresentEmpty(HWND hwnd, POINT windowPos);
    void ForceCleanPresent() { m_forceFullPresent = true; }

private:
    void FreeSurface();
    void BakeSprites(float dpiScale, Season season);
    void FreeSprites();
    void ClearPrevTiles();
    void MarkDirty(int x0, int y0, int x1, int y1);

    inline void BlendPixel(int x, int y, uint32_t srcPremul);
    inline void BlendPixelClipped(int x, int y, uint32_t srcPremul, const SnowSim& sim, bool checkClip);

    void FillAACircle(float cx, float cy, float r, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC,
                      const SnowSim& sim, bool checkClip);
    void FillShadedSnowball(float cx, float cy, float r, const SnowSim& sim, bool checkClip);
    void FillAARoundRect(float x0, float y0, float x1, float y1, float rad,
                         uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC,
                         const SnowSim& sim, bool checkClip);
    void DrawAACapsule(float x0, float y0, float x1, float y1, float halfThick,
                       uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC,
                       const SnowSim& sim, bool checkClip);
    void FillTriangle(float x0, float y0, float x1, float y1, float x2, float y2,
                      uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC,
                      const SnowSim& sim, bool checkClip);

    void DrawSnowmanGeometry(float cx, float gy, float s, const SnowmanState& sm, const SnowSim& sim, bool checkClip);
    void DrawFigurineForSeason(Season season, float cx, float gy, float s, const SnowmanState& sm, const SnowSim& sim, bool checkClip);
    void DrawWindowOverhangs(const SnowSim& sim);
    void DrawHomelanderAttack(const SnowSim& sim);
    void DrawSpecialPlowEvents(const SnowSim& sim);
    void DrawAmbientSkyAndWeather(const SnowSim& sim);
    void DrawThrowProjectile(const SnowSim& sim);
    void DrawWindowSnow(const SnowSim& sim);
    void DrawGroundSnow(const SnowSim& sim);
    void DrawSnowman(const SnowSim& sim);
    void DrawPlow(const SnowSim& sim);
    void DrawSnowflakes(const SnowSim& sim);
    void DrawParticles(const SnowSim& sim);

    void BlitSprite(const Sprite& spr, int dstX, int dstY, uint8_t globalAlpha, const SnowSim& sim, bool checkClip);
    bool Present(HWND hwnd, POINT windowPos, const RECT* dirtyRect);

    HDC m_hdcMem = nullptr;
    HBITMAP m_hbmp = nullptr;
    HBITMAP m_hbmpOld = nullptr;
    uint32_t* m_pixels = nullptr;

    int m_width = 0;
    int m_height = 0;
    float m_dpiScale = 1.0f;

    int m_tileCols = 0;
    int m_tileRows = 0;
    int m_tileCount = 0;
    uint8_t* m_prevTiles = nullptr;
    uint8_t* m_currTiles = nullptr;
    int m_prevMinTx = 0, m_prevMaxTx = -1, m_prevMinTy = 0, m_prevMaxTy = -1;
    int m_currMinTx = 0, m_currMaxTx = -1, m_currMinTy = 0, m_currMaxTy = -1;

    RECT m_prevDirtyRect = {};
    RECT m_currDirtyRect = {};
    bool m_forceFullPresent = true;

    Sprite m_sprites[4] = {};
    Season m_bakedSeason = Season::Winter;
    Sprite m_snowmanCache = {};
    Season m_cachedSeason = Season::Winter;
    uint8_t m_cachedScarf = 255;
    uint8_t m_cachedHat = 255;
    uint8_t m_cachedVariant = 255;
    int m_cachedDustLevel = -1;
    float m_cachedDpi = 0.0f;
};

} // namespace ds
