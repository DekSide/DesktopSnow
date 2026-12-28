#include "settings_wnd.h"
#include "dynamic_island.h"
#include "chibi_engine.h"
#include <dwmapi.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#pragma comment(lib, "dwmapi.lib")

namespace ds {

namespace {
constexpr wchar_t kSettingsClass[] = L"DesktopSnowSettingsWnd";
bool g_clsRegistered = false;

inline uint32_t PackARGB(uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
    return (static_cast<uint32_t>(a) << 24) |
           (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8)  | b;
}

inline uint8_t ChA(uint32_t c) { return static_cast<uint8_t>((c >> 24) & 0xFFu); }
inline uint8_t ChR(uint32_t c) { return static_cast<uint8_t>((c >> 16) & 0xFFu); }
inline uint8_t ChG(uint32_t c) { return static_cast<uint8_t>((c >> 8)  & 0xFFu); }
inline uint8_t ChB(uint32_t c) { return static_cast<uint8_t>( c        & 0xFFu); }

inline uint32_t LerpColor(uint32_t c0, uint32_t c1, float t) {
    t = ClampFloat(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    uint8_t a = static_cast<uint8_t>(ChA(c0) * inv + ChA(c1) * t + 0.5f);
    uint8_t r = static_cast<uint8_t>(ChR(c0) * inv + ChR(c1) * t + 0.5f);
    uint8_t g = static_cast<uint8_t>(ChG(c0) * inv + ChG(c1) * t + 0.5f);
    uint8_t b = static_cast<uint8_t>(ChB(c0) * inv + ChB(c1) * t + 0.5f);
    return PackARGB(a, r, g, b);
}

inline uint32_t BlendStraight(uint32_t dst, uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa) {
    if (sa == 0) return dst;
    if (sa == 255) return PackARGB(255, sr, sg, sb);
    uint32_t ia = 255u - sa;
    uint32_t r = (static_cast<uint32_t>(sr) * sa + ChR(dst) * ia + 127u) / 255u;
    uint32_t g = (static_cast<uint32_t>(sg) * sa + ChG(dst) * ia + 127u) / 255u;
    uint32_t b = (static_cast<uint32_t>(sb) * sa + ChB(dst) * ia + 127u) / 255u;
    return PackARGB(255, static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
}

inline uint32_t BlendPremul(uint32_t dst, uint32_t srcP) {
    uint32_t sa = (srcP >> 24) & 0xFFu;
    if (sa == 0) return dst;
    if (sa == 255) return srcP | 0xFF000000u;
    uint32_t ia = 255u - sa;
    uint32_t r = ((srcP >> 16) & 0xFFu) + (ChR(dst) * ia + 127u) / 255u;
    uint32_t g = ((srcP >>  8) & 0xFFu) + (ChG(dst) * ia + 127u) / 255u;
    uint32_t b = ( srcP        & 0xFFu) + (ChB(dst) * ia + 127u) / 255u;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return PackARGB(255, static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
}

inline float BoxSdf(float px, float py, float hw, float hh, float r) {
    float qx = fabsf(px) - (hw - r);
    float qy = fabsf(py) - (hh - r);
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    float outside = sqrtf(ox * ox + oy * oy);
    float inside = (qx > qy ? qx : qy);
    if (inside > 0.0f) inside = 0.0f;
    return outside + inside - r;
}

inline float SegDist(float px, float py, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0;
    float l2 = dx * dx + dy * dy;
    float t = l2 > 1e-4f ? ClampFloat(((px - x0) * dx + (py - y0) * dy) / l2, 0.0f, 1.0f) : 0.0f;
    float bx = x0 + t * dx - px, by = y0 + t * dy - py;
    return sqrtf(bx * bx + by * by);
}

void GetSeasonAccent(Season s, uint8_t& r, uint8_t& g, uint8_t& b) {
    switch (s) {
    case Season::Spring: r = 255; g = 152; b = 202; break;
    case Season::Summer: r = 88;  g = 232; b = 160; break;
    case Season::Autumn: r = 255; g = 172; b = 82;  break;
    default:             r = 96;  g = 208; b = 255; break;
    }
}

void GetThemePalette(IslandTheme th, Season season,
                     uint32_t& fillT, uint32_t& fillB, uint32_t& rimC, uint8_t& acR, uint8_t& acG, uint8_t& acB,
                     bool& chamfer, bool& brackets) {
    chamfer = false; brackets = false;
    IslandTheme eff = th;
    if (eff == IslandTheme::AutoSeason) {
        eff = (season == Season::Spring) ? IslandTheme::SakuraGlow
            : (season == Season::Summer) ? IslandTheme::EmeraldSun
            : (season == Season::Autumn) ? IslandTheme::AutumnAmber
                                         : IslandTheme::FrostBreeze;
    }
    switch (eff) {
    case IslandTheme::FrostBreeze:
        fillT = PackARGB(255, 22, 42, 72); fillB = PackARGB(255, 11, 22, 40);
        rimC = PackARGB(255, 146, 232, 255); acR = 110; acG = 224; acB = 255; chamfer = true; break;
    case IslandTheme::SakuraGlow:
        fillT = PackARGB(255, 64, 28, 56); fillB = PackARGB(255, 32, 14, 30);
        rimC = PackARGB(255, 255, 168, 212); acR = 255; acG = 148; acB = 200; break;
    case IslandTheme::EmeraldSun:
        fillT = PackARGB(255, 20, 50, 42); fillB = PackARGB(255, 10, 28, 24);
        rimC = PackARGB(255, 104, 242, 174); acR = 88; acG = 234; acB = 160; break;
    case IslandTheme::AutumnAmber:
        fillT = PackARGB(255, 62, 34, 20); fillB = PackARGB(255, 32, 16, 11);
        rimC = PackARGB(255, 255, 178, 88); acR = 255; acG = 162; acB = 72; break;
    case IslandTheme::CyberNeon:
        fillT = PackARGB(255, 34, 16, 62); fillB = PackARGB(255, 15, 8, 30);
        rimC = PackARGB(255, 236, 98, 255); acR = 236; acG = 98; acB = 255; chamfer = true; brackets = true; break;
    case IslandTheme::Obsidian:
        fillT = PackARGB(255, 28, 32, 38); fillB = PackARGB(255, 14, 16, 20);
        rimC = PackARGB(255, 186, 198, 214); acR = 186; acG = 198; acB = 214; break;
    case IslandTheme::WinterSnowFrame:
        fillT = PackARGB(255, 24, 48, 82); fillB = PackARGB(255, 12, 26, 48);
        rimC = PackARGB(255, 238, 248, 255); acR = 172; acG = 238; acB = 255; break;
    case IslandTheme::SpringBonsai:
        fillT = PackARGB(255, 68, 32, 54); fillB = PackARGB(255, 34, 18, 28);
        rimC = PackARGB(255, 255, 184, 216); acR = 255; acG = 174; acB = 210; break;
    case IslandTheme::SummerSunflower:
        fillT = PackARGB(255, 30, 62, 32); fillB = PackARGB(255, 16, 36, 18);
        rimC = PackARGB(255, 255, 218, 72); acR = 255; acG = 214; acB = 62; break;
    case IslandTheme::AutumnPumpkin:
        fillT = PackARGB(255, 66, 30, 14); fillB = PackARGB(255, 34, 15, 8);
        rimC = PackARGB(255, 255, 154, 48); acR = 255; acG = 148; acB = 42; break;
    default: // LiquidGlass
        fillT = PackARGB(255, 24, 34, 54); fillB = PackARGB(255, 12, 18, 32);
        rimC = PackARGB(255, 214, 238, 255); acR = 98; acG = 216; acB = 255; break;
    }
}

void GetChibiCategoryColor(int idx, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (idx >= 19)      { r = 104; g = 238; b = 162; } // Dota 2
    else if (idx >= 16) { r = 255; g = 198; b = 96;  } // AI mascots
    else if (idx == 4 || idx == 5 || idx == 14) { r = 255; g = 176; b = 78; } // MK
    else if (idx == 6 || idx == 7 || idx == 13) { r = 255; g = 108; b = 138; } // Valorant
    else if (idx == 11 || idx == 12 || idx == 15) { r = 174; g = 146; b = 255; } // Anime/Game
    else { r = 98; g = 208; b = 255; } // Marvel / DC / Boys
}

HFONT MakeUiFont(int px, int weight, const wchar_t* face = L"Segoe UI") {
    return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
}
} // namespace

void SettingsWindow::EnsureCanvas(int w, int h) {
    if (m_cvHdc && m_cvW == w && m_cvH == h && m_cvPx) return;
    ReleaseCanvas();
    HDC sc = GetDC(nullptr);
    m_cvHdc = CreateCompatibleDC(sc);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    m_cvBmp = CreateDIBSection(sc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, sc);
    if (m_cvBmp && bits) {
        m_cvOldBmp = static_cast<HBITMAP>(SelectObject(m_cvHdc, m_cvBmp));
        m_cvPx = static_cast<uint32_t*>(bits);
        m_cvW = w; m_cvH = h;
    }
}

void SettingsWindow::ReleaseCanvas() {
    if (m_cvHdc) {
        if (m_cvOldBmp) { SelectObject(m_cvHdc, m_cvOldBmp); m_cvOldBmp = nullptr; }
        if (m_cvBmp) { DeleteObject(m_cvBmp); m_cvBmp = nullptr; }
        DeleteDC(m_cvHdc);
        m_cvHdc = nullptr;
    }
    m_cvPx = nullptr; m_cvW = 0; m_cvH = 0;
}

void SettingsWindow::FillRectGrad(int x0, int y0, int x1, int y1, uint32_t colTop, uint32_t colBot) {
    if (!m_cvPx) return;
    x0 = ClampInt(x0, 0, m_cvW); x1 = ClampInt(x1, 0, m_cvW);
    y0 = ClampInt(y0, 0, m_cvH); y1 = ClampInt(y1, 0, m_cvH);
    float invH = (y1 > y0 + 1) ? 1.0f / static_cast<float>(y1 - y0 - 1) : 0.0f;
    for (int y = y0; y < y1; ++y) {
        uint32_t c = LerpColor(colTop, colBot, static_cast<float>(y - y0) * invH);
        uint32_t* row = m_cvPx + static_cast<size_t>(y) * m_cvW;
        for (int x = x0; x < x1; ++x) row[x] = c;
    }
}

void SettingsWindow::DrawRadialGlow(float cx, float cy, float rx, float ry, uint8_t r, uint8_t g, uint8_t b, uint8_t maxA) {
    if (!m_cvPx || rx < 1.0f || ry < 1.0f || maxA == 0) return;
    int x0 = ClampInt(static_cast<int>(floorf(cx - rx)), 0, m_cvW - 1);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + rx)), 0, m_cvW - 1);
    int y0 = ClampInt(static_cast<int>(floorf(cy - ry)), 0, m_cvH - 1);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + ry)), 0, m_cvH - 1);
    float invRx = 1.0f / rx, invRy = 1.0f / ry;
    for (int y = y0; y <= y1; ++y) {
        float dy = (y + 0.5f - cy) * invRy;
        float dy2 = dy * dy;
        if (dy2 >= 1.0f) continue;
        uint32_t* row = m_cvPx + static_cast<size_t>(y) * m_cvW;
        for (int x = x0; x <= x1; ++x) {
            float dx = (x + 0.5f - cx) * invRx;
            float d2 = dx * dx + dy2;
            if (d2 >= 1.0f) continue;
            float f = 1.0f - d2;
            uint8_t a = static_cast<uint8_t>(maxA * f * f);
            if (a > 0) row[x] = BlendStraight(row[x], r, g, b, a);
        }
    }
}

void SettingsWindow::FillRRect(float x0, float y0, float x1, float y1, float rad,
                               uint32_t fillTop, uint32_t fillBot,
                               uint32_t borderTop, uint32_t borderBot, float borderW) {
    if (!m_cvPx || x1 <= x0 || y1 <= y0) return;
    int ix0 = ClampInt(static_cast<int>(floorf(x0 - 1.0f)), 0, m_cvW);
    int iy0 = ClampInt(static_cast<int>(floorf(y0 - 1.0f)), 0, m_cvH);
    int ix1 = ClampInt(static_cast<int>(ceilf(x1 + 1.0f)), 0, m_cvW);
    int iy1 = ClampInt(static_cast<int>(ceilf(y1 + 1.0f)), 0, m_cvH);
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    float hw = (x1 - x0) * 0.5f, hh = (y1 - y0) * 0.5f;
    if (rad > hw) rad = hw;
    if (rad > hh) rad = hh;
    float invH = (y1 > y0) ? 1.0f / (y1 - y0) : 0.0f;

    for (int y = iy0; y < iy1; ++y) {
        float py = (y + 0.5f) - cy;
        float t = ClampFloat((y + 0.5f - y0) * invH, 0.0f, 1.0f);
        uint32_t fc = LerpColor(fillTop, fillBot, t);
        uint32_t bc = LerpColor(borderTop, borderBot, t);
        uint32_t* row = m_cvPx + static_cast<size_t>(y) * m_cvW;
        for (int x = ix0; x < ix1; ++x) {
            float d = BoxSdf((x + 0.5f) - cx, py, hw, hh, rad);
            if (d > 0.6f) continue;
            float cov = ClampFloat(0.5f - d, 0.0f, 1.0f);
            if (borderW > 0.0f && d > -borderW - 0.5f) {
                float inner = ClampFloat(-d - borderW + 0.5f, 0.0f, 1.0f);
                uint32_t col = (inner > 0.0f) ? LerpColor(bc, fc, inner) : bc;
                uint8_t a = static_cast<uint8_t>(ChA(col) * cov);
                if (a > 0) row[x] = BlendStraight(row[x], ChR(col), ChG(col), ChB(col), a);
            } else {
                uint8_t a = static_cast<uint8_t>(ChA(fc) * cov);
                if (a > 0) row[x] = BlendStraight(row[x], ChR(fc), ChG(fc), ChB(fc), a);
            }
        }
    }
}

void SettingsWindow::DrawAAEl(float cx, float cy, float rx, float ry, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!m_cvPx || rx < 0.3f || ry < 0.3f || a == 0) return;
    int x0 = ClampInt(static_cast<int>(floorf(cx - rx - 1.0f)), 0, m_cvW - 1);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + rx + 1.0f)), 0, m_cvW - 1);
    int y0 = ClampInt(static_cast<int>(floorf(cy - ry - 1.0f)), 0, m_cvH - 1);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + ry + 1.0f)), 0, m_cvH - 1);
    float invRx = 1.0f / rx, invRy = 1.0f / ry;
    float sc = (rx < ry ? rx : ry);
    for (int y = y0; y <= y1; ++y) {
        float dy = (y + 0.5f - cy) * invRy;
        uint32_t* row = m_cvPx + static_cast<size_t>(y) * m_cvW;
        for (int x = x0; x <= x1; ++x) {
            float dx = (x + 0.5f - cx) * invRx;
            float d = (sqrtf(dx * dx + dy * dy) - 1.0f) * sc;
            if (d > 0.6f) continue;
            float cov = ClampFloat(0.5f - d, 0.0f, 1.0f);
            uint8_t pa = static_cast<uint8_t>(a * cov);
            if (pa > 0) row[x] = BlendStraight(row[x], r, g, b, pa);
        }
    }
}

void SettingsWindow::DrawAALine(float x0, float y0, float x1, float y1, float halfW, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!m_cvPx || a == 0) return;
    int ix0 = ClampInt(static_cast<int>(floorf((x0 < x1 ? x0 : x1) - halfW - 1.2f)), 0, m_cvW - 1);
    int ix1 = ClampInt(static_cast<int>(ceilf((x0 > x1 ? x0 : x1) + halfW + 1.2f)), 0, m_cvW - 1);
    int iy0 = ClampInt(static_cast<int>(floorf((y0 < y1 ? y0 : y1) - halfW - 1.2f)), 0, m_cvH - 1);
    int iy1 = ClampInt(static_cast<int>(ceilf((y0 > y1 ? y0 : y1) + halfW + 1.2f)), 0, m_cvH - 1);
    for (int y = iy0; y <= iy1; ++y) {
        uint32_t* row = m_cvPx + static_cast<size_t>(y) * m_cvW;
        for (int x = ix0; x <= ix1; ++x) {
            float d = SegDist(x + 0.5f, y + 0.5f, x0, y0, x1, y1) - halfW;
            if (d > 0.6f) continue;
            float cov = ClampFloat(0.5f - d, 0.0f, 1.0f);
            uint8_t pa = static_cast<uint8_t>(a * cov);
            if (pa > 0) row[x] = BlendStraight(row[x], r, g, b, pa);
        }
    }
}

void SettingsWindow::DrawChibiSprite(ChibiType type, float cx, float cy, float size, uint8_t alpha) {
    if (!m_cvPx || size < 4.0f || alpha < 8) return;
    int srcSz = 0;
    const uint32_t* src = ChibiEngine::GetSpritePixels(type, &srcSz);
    if (!src || srcSz <= 1) return;

    float half = size * 0.5f;
    int x0 = ClampInt(static_cast<int>(floorf(cx - half)), 0, m_cvW - 1);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + half)), 0, m_cvW - 1);
    int y0 = ClampInt(static_cast<int>(floorf(cy - half)), 0, m_cvH - 1);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + half)), 0, m_cvH - 1);
    float inv = static_cast<float>(srcSz - 1) / size;
    float scA = static_cast<float>(alpha) * (1.0f / 255.0f);

    for (int y = y0; y <= y1; ++y) {
        float v = ((y + 0.5f) - (cy - half)) * inv;
        int iy = ClampInt(static_cast<int>(v), 0, srcSz - 2);
        float fy = ClampFloat(v - iy, 0.0f, 1.0f);
        uint32_t* row = m_cvPx + static_cast<size_t>(y) * m_cvW;
        for (int x = x0; x <= x1; ++x) {
            float u = ((x + 0.5f) - (cx - half)) * inv;
            int ix = ClampInt(static_cast<int>(u), 0, srcSz - 2);
            float fx = ClampFloat(u - ix, 0.0f, 1.0f);
            const uint32_t* p = src + iy * srcSz + ix;
            uint32_t c00 = p[0], c10 = p[1], c01 = p[srcSz], c11 = p[srcSz + 1];
            if ((c00 | c10 | c01 | c11) == 0) continue;
            float w00 = (1.0f - fx) * (1.0f - fy), w10 = fx * (1.0f - fy), w01 = (1.0f - fx) * fy, w11 = fx * fy;
            auto sm = [&](int sh) -> float {
                return ChB(c00 >> sh) * w00 + ChB(c10 >> sh) * w10 + ChB(c01 >> sh) * w01 + ChB(c11 >> sh) * w11;
            };
            float sa = sm(24) * scA;
            if (sa < 1.5f) continue;
            uint32_t sr = static_cast<uint32_t>(sm(16) * scA + 0.5f);
            uint32_t sg = static_cast<uint32_t>(sm(8)  * scA + 0.5f);
            uint32_t sb = static_cast<uint32_t>(sm(0)  * scA + 0.5f);
            uint32_t ia = static_cast<uint32_t>(sa + 0.5f);
            if (ia > 255) ia = 255;
            if (sr > ia) sr = ia;
            if (sg > ia) sg = ia;
            if (sb > ia) sb = ia;
            row[x] = BlendPremul(row[x], PackARGB(static_cast<uint8_t>(ia), static_cast<uint8_t>(sr), static_cast<uint8_t>(sg), static_cast<uint8_t>(sb)));
        }
    }
}

void SettingsWindow::DrawNavIcon(int idx, float cx, float cy, float sz, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    float t = 0.85f * m_dpi;
    switch (idx) {
    case 0: // Snowflake
        DrawAALine(cx, cy - sz, cx, cy + sz, t, r, g, b, a);
        DrawAALine(cx - sz * 0.86f, cy - sz * 0.5f, cx + sz * 0.86f, cy + sz * 0.5f, t, r, g, b, a);
        DrawAALine(cx - sz * 0.86f, cy + sz * 0.5f, cx + sz * 0.86f, cy - sz * 0.5f, t, r, g, b, a);
        DrawAAEl(cx, cy, t * 1.4f, t * 1.4f, r, g, b, a);
        break;
    case 1: // Dynamic Island pill
        FillRRect(cx - sz * 1.15f, cy - sz * 0.58f, cx + sz * 1.15f, cy + sz * 0.58f, sz * 0.58f,
                  PackARGB(0, r, g, b), PackARGB(0, r, g, b), PackARGB(a, r, g, b), PackARGB(a, r, g, b), t * 1.5f);
        DrawAAEl(cx + sz * 0.45f, cy, sz * 0.22f, sz * 0.22f, r, g, b, a);
        break;
    case 2: // Sparkle / Heroes star
        DrawAALine(cx, cy - sz, cx, cy + sz, t * 1.1f, r, g, b, a);
        DrawAALine(cx - sz, cy, cx + sz, cy, t * 1.1f, r, g, b, a);
        DrawAAEl(cx, cy, sz * 0.38f, sz * 0.38f, r, g, b, a);
        DrawAAEl(cx + sz * 0.65f, cy - sz * 0.65f, sz * 0.18f, sz * 0.18f, r, g, b, a);
        break;
    case 3: // Keyboard / T9
        FillRRect(cx - sz * 1.1f, cy - sz * 0.72f, cx + sz * 1.1f, cy + sz * 0.72f, sz * 0.28f,
                  PackARGB(0, r, g, b), PackARGB(0, r, g, b), PackARGB(a, r, g, b), PackARGB(a, r, g, b), t * 1.4f);
        DrawAALine(cx - sz * 0.45f, cy + sz * 0.28f, cx + sz * 0.45f, cy + sz * 0.28f, t * 0.9f, r, g, b, a);
        DrawAAEl(cx - sz * 0.5f, cy - sz * 0.18f, t, t, r, g, b, a);
        DrawAAEl(cx, cy - sz * 0.18f, t, t, r, g, b, a);
        DrawAAEl(cx + sz * 0.5f, cy - sz * 0.18f, t, t, r, g, b, a);
        break;
    default: // Sliders / System
        DrawAALine(cx - sz, cy - sz * 0.52f, cx + sz, cy - sz * 0.52f, t * 0.95f, r, g, b, a);
        DrawAALine(cx - sz, cy + sz * 0.52f, cx + sz, cy + sz * 0.52f, t * 0.95f, r, g, b, a);
        DrawAAEl(cx - sz * 0.3f, cy - sz * 0.52f, sz * 0.32f, sz * 0.32f, r, g, b, a);
        DrawAAEl(cx + sz * 0.35f, cy + sz * 0.52f, sz * 0.32f, sz * 0.32f, r, g, b, a);
        break;
    }
}

void SettingsWindow::DrawSeasonEmblem(int seasonIdx, float cx, float cy, float sz, uint8_t a) {
    if (seasonIdx == 0) { // Winter crystal
        DrawNavIcon(0, cx, cy, sz, 152, 232, 255, a);
    } else if (seasonIdx == 1) { // Sakura blossom (5 petals)
        for (int k = 0; k < 5; ++k) {
            float ang = k * 1.2566f - 1.57f;
            DrawAAEl(cx + cosf(ang) * sz * 0.55f, cy + sinf(ang) * sz * 0.55f, sz * 0.40f, sz * 0.40f, 255, 168, 212, a);
        }
        DrawAAEl(cx, cy, sz * 0.28f, sz * 0.28f, 255, 224, 152, a);
    } else if (seasonIdx == 2) { // Summer leaf + sun dot
        DrawAAEl(cx, cy, sz * 0.62f, sz * 0.62f, 255, 218, 92, static_cast<uint8_t>(a * 0.85f));
        DrawAAEl(cx - sz * 0.1f, cy + sz * 0.15f, sz * 0.52f, sz * 0.34f, 88, 234, 148, a);
    } else { // Autumn maple spark
        DrawAALine(cx, cy + sz * 0.8f, cx, cy - sz * 0.85f, sz * 0.18f, 255, 148, 62, a);
        DrawAALine(cx, cy + sz * 0.1f, cx - sz * 0.78f, cy - sz * 0.25f, sz * 0.22f, 255, 128, 52, a);
        DrawAALine(cx, cy + sz * 0.1f, cx + sz * 0.78f, cy - sz * 0.25f, sz * 0.22f, 255, 178, 72, a);
        DrawAAEl(cx, cy - sz * 0.18f, sz * 0.48f, sz * 0.42f, 255, 118, 48, a);
    }
}

void SettingsWindow::DrawThemePillArt(float x0, float y0, float x1, float y1, IslandTheme th, uint8_t opacityPct, bool showPreviewClock) {
    uint32_t fillT, fillB, rimC;
    uint8_t acR, acG, acB;
    bool chamfer, brackets;
    GetThemePalette(th, m_state.season, fillT, fillB, rimC, acR, acG, acB, chamfer, brackets);
    float w = x1 - x0, h = y1 - y0;
    float rad = chamfer ? (h * 0.28f) : (h * 0.5f);

    // Subtle soft glow under the island pill
    DrawRadialGlow((x0 + x1) * 0.5f, (y0 + y1) * 0.5f + h * 0.12f, w * 0.52f, h * 0.78f, acR, acG, acB, showPreviewClock ? 58 : 34);

    // Opacity-modulated body for Liquid Glass realism
    uint8_t bodyA = (th >= IslandTheme::WinterSnowFrame)
        ? 240
        : static_cast<uint8_t>(ClampInt(110 + (opacityPct * 140) / 100, 100, 245));
    uint32_t fT = (fillT & 0x00FFFFFFu) | (static_cast<uint32_t>(bodyA) << 24);
    uint32_t fB = (fillB & 0x00FFFFFFu) | (static_cast<uint32_t>(ClampInt(bodyA + 14, 0, 255)) << 24);
    FillRRect(x0, y0, x1, y1, rad, fT, fB, rimC, PackARGB(190, ChR(rimC), ChG(rimC), ChB(rimC)), showPreviewClock ? 1.5f * m_dpi : 1.15f * m_dpi);

    // Top specular glass highlight
    FillRRect(x0 + rad * 0.65f, y0 + 2.0f * m_dpi, x1 - rad * 0.65f, y0 + h * 0.28f, h * 0.12f,
              PackARGB(46, 255, 255, 255), PackARGB(0, 255, 255, 255), 0, 0, 0.0f);

    if (brackets) {
        float bl = h * 0.34f;
        float lw = showPreviewClock ? 1.3f * m_dpi : 0.9f * m_dpi;
        DrawAALine(x0 - 2.0f, y0 - 2.0f, x0 + bl, y0 - 2.0f, lw, 68, 242, 255, 245);
        DrawAALine(x0 - 2.0f, y0 - 2.0f, x0 - 2.0f, y0 + bl, lw, 68, 242, 255, 245);
        DrawAALine(x1 + 2.0f, y1 + 2.0f, x1 - bl, y1 + 2.0f, lw, 68, 242, 255, 245);
        DrawAALine(x1 + 2.0f, y1 + 2.0f, x1 + 2.0f, y1 - bl, lw, 68, 242, 255, 245);
    }

    // Rich seasonal corner ornaments!
    if (th == IslandTheme::WinterSnowFrame) {
        int bumps = showPreviewClock ? 9 : 5;
        for (int k = 0; k < bumps; ++k) {
            float bx = x0 + rad * 0.7f + k * ((w - rad * 1.4f) / (bumps - 1));
            float br = (showPreviewClock ? 7.5f : 3.8f) * m_dpi;
            DrawAAEl(bx, y0 + 1.0f * m_dpi, br, br * 0.56f, 236, 247, 255, 240);
        }
        if (showPreviewClock) {
            DrawAALine(x0 + 26.0f * m_dpi, y1 - 1.0f, x0 + 26.0f * m_dpi, y1 + 10.0f * m_dpi, 1.8f * m_dpi, 188, 238, 255, 210);
            DrawAALine(x1 - 32.0f * m_dpi, y1 - 1.0f, x1 - 32.0f * m_dpi, y1 + 12.0f * m_dpi, 1.8f * m_dpi, 188, 238, 255, 210);
        }
    } else if (th == IslandTheme::SpringBonsai) {
        float sc = showPreviewClock ? 1.9f : 1.0f;
        DrawAALine(x0 - 2.0f, y0 + 6.0f * m_dpi, x0 + 22.0f * sc * m_dpi, y0 - 1.0f, 1.6f * m_dpi, 108, 66, 52, 240);
        DrawAAEl(x0 + 4.0f * sc * m_dpi, y0 + 1.5f * m_dpi, 4.2f * sc * m_dpi, 3.8f * sc * m_dpi, 255, 168, 208, 245);
        DrawAAEl(x1 - 5.0f * sc * m_dpi, y1 - 1.5f * m_dpi, 4.0f * sc * m_dpi, 3.6f * sc * m_dpi, 255, 192, 222, 235);
    } else if (th == IslandTheme::SummerSunflower) {
        float sc = showPreviewClock ? 1.9f : 1.0f;
        for (int sgn = 0; sgn < 2; ++sgn) {
            float sx = (sgn == 0) ? (x0 + 4.0f * sc * m_dpi) : (x1 - 4.0f * sc * m_dpi);
            float sy = y1 - 2.0f * m_dpi;
            DrawAAEl(sx, sy, 4.6f * sc * m_dpi, 4.6f * sc * m_dpi, 255, 214, 48, 245);
            DrawAAEl(sx, sy, 2.3f * sc * m_dpi, 2.3f * sc * m_dpi, 84, 52, 22, 255);
        }
    } else if (th == IslandTheme::AutumnPumpkin) {
        float sc = showPreviewClock ? 1.9f : 1.0f;
        for (int sgn = 0; sgn < 2; ++sgn) {
            float px = (sgn == 0) ? (x0 + 5.0f * sc * m_dpi) : (x1 - 5.0f * sc * m_dpi);
            float py = y1 - 2.0f * m_dpi;
            DrawAAEl(px, py, 4.8f * sc * m_dpi, 3.8f * sc * m_dpi, 248, 132, 32, 245);
            DrawAAEl(px, py + 0.5f * m_dpi, 1.3f * sc * m_dpi, 1.1f * sc * m_dpi, 255, 232, 118, 255);
        }
    }
}

void SettingsWindow::DrawTextFit(HDC hdc, HFONT f, const wchar_t* text, int x0, int y0, int x1, int y1, COLORREF col, UINT flags) {
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, col);
    SelectObject(hdc, f);
    RECT rc = { x0, y0, x1, y1 };
    DrawTextW(hdc, text, -1, &rc, flags);
}

void SettingsWindow::DrawControlPill(HDC hdc, int x0, int y0, int x1, int y1, const wchar_t* label,
                                     bool active, bool hovered, float rad, uint8_t acR, uint8_t acG, uint8_t acB, bool tintLabel) {
    uint32_t fT = active ? PackARGB(255, static_cast<uint8_t>(22 + acR / 6), static_cast<uint8_t>(28 + acG / 6), static_cast<uint8_t>(38 + acB / 6))
                : hovered ? PackARGB(255, 36, 46, 66)
                          : PackARGB(255, 25, 33, 49);
    uint32_t fB = active ? PackARGB(255, static_cast<uint8_t>(16 + acR / 9), static_cast<uint8_t>(20 + acG / 9), static_cast<uint8_t>(28 + acB / 9))
                : hovered ? PackARGB(255, 28, 37, 54)
                          : PackARGB(255, 20, 27, 40);
    uint32_t bT = active ? PackARGB(235, acR, acG, acB) : (hovered ? PackARGB(190, 96, 122, 162) : PackARGB(150, 56, 72, 98));
    uint32_t bB = active ? PackARGB(180, acR, acG, acB) : PackARGB(120, 34, 45, 64);
    FillRRect(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1), static_cast<float>(y1),
              rad, fT, fB, bT, bB, active ? 1.4f * m_dpi : 1.0f * m_dpi);
    COLORREF txtC = active ? (tintLabel ? RGB(acR, acG, acB) : RGB(248, 252, 255))
                  : hovered ? RGB(238, 244, 255)
                            : RGB(204, 216, 236);
    DrawTextFit(hdc, m_fBtn, label, x0 + 6, y0, x1 - 6, y1, txtC, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void SettingsWindow::DrawToggleCard(HDC hdc, int x, int y, int w, const wchar_t* title, const wchar_t* desc,
                                    bool on, SettingsAction act, int idx, uint8_t acR, uint8_t acG, uint8_t acB) {
    float s = m_dpi;
    int h = static_cast<int>(50.0f * s);
    bool hov = (m_hoverIdx == idx);
    uint32_t fT = hov ? PackARGB(255, 32, 42, 60) : PackARGB(255, 24, 32, 47);
    uint32_t fB = hov ? PackARGB(255, 25, 33, 49) : PackARGB(255, 19, 25, 38);
    uint32_t bT = on ? PackARGB(145, acR, acG, acB) : (hov ? PackARGB(170, 74, 96, 128) : PackARGB(135, 48, 62, 86));
    uint32_t bB = on ? PackARGB(60, acR, acG, acB) : PackARGB(100, 30, 40, 56);
    FillRRect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(x + w), static_cast<float>(y + h),
              11.0f * s, fT, fB, bT, bB, 1.0f * s);

    DrawTextFit(hdc, m_fBtn, title, x + static_cast<int>(13 * s), y + static_cast<int>(7 * s),
                x + w - static_cast<int>(58 * s), y + static_cast<int>(26 * s), RGB(240, 246, 255),
                DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    DrawTextFit(hdc, m_fSmall, desc, x + static_cast<int>(13 * s), y + static_cast<int>(25 * s),
                x + w - static_cast<int>(58 * s), y + h - static_cast<int>(6 * s), RGB(136, 154, 184),
                DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    float swW = 38.0f * s, swH = 20.0f * s;
    float swX = x + w - swW - 12.0f * s;
    float swY = y + (h - swH) * 0.5f;
    if (on) {
        DrawRadialGlow(swX + swW * 0.5f, swY + swH * 0.5f, swW * 0.72f, swH * 0.9f, acR, acG, acB, 52);
    }
    uint32_t tT = on ? PackARGB(255, acR, acG, acB) : PackARGB(255, 42, 52, 70);
    uint32_t tB = on ? PackARGB(255, static_cast<uint8_t>(acR * 0.78f), static_cast<uint8_t>(acG * 0.78f), static_cast<uint8_t>(acB * 0.85f)) : PackARGB(255, 30, 38, 52);
    FillRRect(swX, swY, swX + swW, swY + swH, swH * 0.5f, tT, tB,
              on ? PackARGB(180, 255, 255, 255) : PackARGB(140, 74, 88, 112), PackARGB(90, 20, 26, 38), 1.0f * s);
    float kr = (swH - 6.0f * s) * 0.5f;
    float kx = on ? (swX + swW - kr - 3.2f * s) : (swX + kr + 3.2f * s);
    DrawAAEl(kx, swY + swH * 0.5f, kr, kr, 250, 252, 255, 255);

    AddHit(x, y, x + w, y + h, act, on ? 0 : 1);
}

void SettingsWindow::DrawStyleSwatch(HDC hdc, int x0, int y0, int x1, int y1, IslandTheme th, bool active, bool hovered,
                                     uint8_t acR, uint8_t acG, uint8_t acB) {
    float s = m_dpi;
    uint32_t fT = active ? PackARGB(255, static_cast<uint8_t>(20 + acR / 7), static_cast<uint8_t>(28 + acG / 7), static_cast<uint8_t>(42 + acB / 7))
                : hovered ? PackARGB(255, 34, 44, 62)
                          : PackARGB(255, 23, 30, 44);
    uint32_t fB = active ? PackARGB(255, 16, 22, 34) : PackARGB(255, 18, 24, 36);
    uint32_t bT = active ? PackARGB(240, acR, acG, acB) : (hovered ? PackARGB(170, 92, 116, 154) : PackARGB(120, 48, 62, 86));
    uint32_t bB = active ? PackARGB(150, acR, acG, acB) : PackARGB(100, 30, 38, 54);
    FillRRect(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1), static_cast<float>(y1),
              10.0f * s, fT, fB, bT, bB, active ? 1.5f * s : 1.0f * s);

    float pw = (x1 - x0) - 24.0f * s;
    float ph = 15.0f * s;
    float px = x0 + ((x1 - x0) - pw) * 0.5f;
    float py = y0 + 8.0f * s;
    DrawThemePillArt(px, py, px + pw, py + ph, th, static_cast<uint8_t>(m_state.islandOpacity), false);

    DrawTextFit(hdc, m_fSmall, DynamicIsland::GetThemeDisplayName(th),
                x0 + 4, static_cast<int>(py + ph + 3.0f * s), x1 - 4, y1 - 3,
                active ? RGB(248, 252, 255) : RGB(192, 206, 228),
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void SettingsWindow::DrawLiveIslandStage(HDC hdc, int x0, int y0, int x1, int y1) {
    float s = m_dpi;
    uint32_t dT, dB, rimC; uint8_t ar, ag, ab; bool ch, br;
    GetThemePalette(m_state.theme, m_state.season, dT, dB, rimC, ar, ag, ab, ch, br);

    // Scenic mini desktop backdrop inside preview stage
    FillRRect(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1), static_cast<float>(y1),
              14.0f * s, PackARGB(255, 13, 18, 30), PackARGB(255, 9, 13, 22),
              PackARGB(160, 52, 68, 96), PackARGB(110, 32, 42, 60), 1.0f * s);
    DrawRadialGlow((x0 + x1) * 0.5f, y0 + 18.0f * s, (x1 - x0) * 0.44f, (y1 - y0) * 0.85f, ar, ag, ab, 44);
    DrawRadialGlow(x0 + 60.0f * s, y1 - 8.0f * s, 120.0f * s, 44.0f * s, 96, 136, 224, 24);

    // Actual scaled Dynamic Island pill preview with clock + active HD chibi!
    float pillW = 218.0f * s, pillH = 44.0f * s;
    float px0 = (x0 + x1 - pillW) * 0.5f;
    float py0 = (y0 + y1 - pillH) * 0.5f + 2.0f * s;
    DrawThemePillArt(px0, py0, px0 + pillW, py0 + pillH, m_state.theme,
                     static_cast<uint8_t>(m_state.islandOpacity), true);

    SYSTEMTIME st = {}; GetLocalTime(&st);
    wchar_t clk[16] = {};
    swprintf_s(clk, L"%02d:%02d", st.wHour, st.wMinute);
    DrawTextFit(hdc, m_fClock, clk, static_cast<int>(px0 + 20 * s), static_cast<int>(py0),
                static_cast<int>(px0 + 120 * s), static_cast<int>(py0 + pillH),
                RGB(248, 252, 255), DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    DrawChibiSprite(m_state.chibi, px0 + pillW - 30.0f * s, py0 + pillH * 0.5f, 31.0f * s, 255);

    wchar_t cap[96] = {};
    swprintf_s(cap, L"Живое превью  ·  %s  ·  %d%%", DynamicIsland::GetThemeDisplayName(m_state.theme), m_state.islandOpacity);
    DrawTextFit(hdc, m_fSmall, cap, x0 + static_cast<int>(14 * s), y0 + static_cast<int>(6 * s),
                x1 - static_cast<int>(14 * s), y0 + static_cast<int>(22 * s), RGB(148, 168, 198),
                DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

void SettingsWindow::OpenOrFocus(HINSTANCE hInst, HWND owner, AppSettings* settings,
                                 bool isPerched, bool isAutostart, float dpiScale,
                                 T9Engine* t9Ref, SettingsActionCb cb, void* cbCtx) {
    m_hInst = hInst;
    if (settings) m_state = *settings;
    m_isPerched = isPerched;
    m_isAutostart = isAutostart;
    m_dpi = dpiScale >= 0.75f ? dpiScale : 1.0f;
    m_t9 = t9Ref;
    m_cb = cb;
    m_cbCtx = cbCtx;

    if (m_hwnd && IsWindow(m_hwnd)) {
        if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
        ShowWindow(m_hwnd, SW_SHOW);
        SetForegroundWindow(m_hwnd);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (!g_clsRegistered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
        wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kSettingsClass;
        RegisterClassExW(&wc);
        g_clsRegistered = true;
    }

    RECT wr = { 0, 0, static_cast<LONG>(788.0f * m_dpi), static_cast<LONG>(588.0f * m_dpi) };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    int w = wr.right - wr.left, h = wr.bottom - wr.top;
    int sx = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    m_hwnd = CreateWindowExW(0, kSettingsClass, L"DesktopSnow — Настройки", style, sx, sy, w, h, owner, nullptr, hInst, this);
    if (!m_hwnd) return;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(m_hwnd, 20, &dark, sizeof(dark));
    DWORD corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));

    ShowWindow(m_hwnd, SW_SHOW);
    UpdateWindow(m_hwnd);
    SetForegroundWindow(m_hwnd);
}

void SettingsWindow::Sync(const AppSettings& settings, bool isPerched, bool isAutostart) {
    m_state = settings;
    m_isPerched = isPerched;
    m_isAutostart = isAutostart;
    if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void SettingsWindow::SetUpdateStatus(const wchar_t* status) {
    lstrcpynW(m_updateStatus, status ? status : L"", 96);
    if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void SettingsWindow::Close() {
    if (m_hwnd && IsWindow(m_hwnd)) DestroyWindow(m_hwnd);
    m_hwnd = nullptr;
}

void SettingsWindow::AddHit(int x0, int y0, int x1, int y1, SettingsAction act, int val, int tabSw) {
    if (m_hitCount >= 76) return;
    HitItem& hi = m_hits[m_hitCount++];
    hi.rc = { x0, y0, x1, y1 };
    hi.act = act;
    hi.val = val;
    hi.tabSwitch = tabSw;
}

void SettingsWindow::Paint(HDC hdc) {
    RECT cli = {};
    GetClientRect(m_hwnd, &cli);
    int W = cli.right, H = cli.bottom;
    if (W <= 0 || H <= 0) return;

    EnsureCanvas(W, H);
    if (!m_cvPx) return;

    m_hitCount = 0;
    float s = m_dpi;
    uint8_t acR = 96, acG = 208, acB = 255;
    GetSeasonAccent(m_state.season, acR, acG, acB);

    int sideW = static_cast<int>(194 * s);

    // 1) Base layered canvas: deep void rail + midnight slate workspace
    FillRectGrad(0, 0, sideW, H, PackARGB(255, 11, 15, 23), PackARGB(255, 9, 12, 19));
    FillRectGrad(sideW, 0, W, H, PackARGB(255, 16, 22, 34), PackARGB(255, 12, 17, 26));
    // Subtle ambient atmospheric glow at top-right tinted by active season
    DrawRadialGlow(static_cast<float>(sideW + (W - sideW) * 0.45f), 20.0f * s, 320.0f * s, 180.0f * s, acR, acG, acB, 22);
    // Crisp 1px vertical hairline dividing rail and content
    FillRectGrad(sideW, 0, sideW + 1, H, PackARGB(255, 36, 48, 68), PackARGB(255, 22, 30, 44));

    // === LEFT SIDEBAR RAIL ===
    int rPad = static_cast<int>(14 * s);
    HICON hIco = static_cast<HICON>(LoadImageW(m_hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                               static_cast<int>(28 * s), static_cast<int>(28 * s), LR_DEFAULTCOLOR));
    int brandX = rPad;
    if (hIco) {
        DrawIconEx(m_cvHdc, rPad, static_cast<int>(18 * s), hIco, static_cast<int>(28 * s), static_cast<int>(28 * s), 0, nullptr, DI_NORMAL);
        DestroyIcon(hIco);
        brandX += static_cast<int>(36 * s);
    }
    DrawTextFit(m_cvHdc, m_fTab, L"DesktopSnow", brandX, static_cast<int>(16 * s), sideW - rPad, static_cast<int>(34 * s), RGB(244, 248, 255), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    DrawTextFit(m_cvHdc, m_fSmall, L"Версия 2.4", brandX, static_cast<int>(33 * s), sideW - rPad, static_cast<int>(47 * s), RGB(126, 144, 174), DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // 5 Navigation Items with custom anti-aliased vector icons
    const wchar_t* navLabels[5] = { L"Осадки", L"Остров и стили", L"Персонажи", L"Т9 и словарь", L"Система" };
    int navY = static_cast<int>(68 * s), navH = static_cast<int>(38 * s), navGap = static_cast<int>(5 * s);
    for (int i = 0; i < 5; ++i) {
        int y0 = navY + i * (navH + navGap);
        bool act = (m_tab == i);
        bool hov = (m_hoverIdx == m_hitCount);
        if (act || hov) {
            uint32_t fT = act ? PackARGB(255, static_cast<uint8_t>(20 + acR / 8), static_cast<uint8_t>(28 + acG / 8), static_cast<uint8_t>(42 + acB / 8))
                              : PackARGB(255, 22, 30, 44);
            uint32_t fB = act ? PackARGB(255, 16, 22, 34) : PackARGB(255, 18, 24, 36);
            uint32_t bT = act ? PackARGB(130, acR, acG, acB) : PackARGB(90, 62, 78, 104);
            FillRRect(static_cast<float>(rPad), static_cast<float>(y0), static_cast<float>(sideW - rPad), static_cast<float>(y0 + navH),
                      10.0f * s, fT, fB, bT, PackARGB(60, 28, 36, 52), 1.0f * s);
            if (act) {
                FillRRect(static_cast<float>(rPad + 3.0f * s), static_cast<float>(y0 + 10.0f * s),
                          static_cast<float>(rPad + 6.0f * s), static_cast<float>(y0 + navH - 10.0f * s),
                          1.5f * s, PackARGB(255, acR, acG, acB), PackARGB(255, acR, acG, acB), 0, 0, 0.0f);
            }
        }
        uint8_t icR = act ? acR : (hov ? 214 : 138);
        uint8_t icG = act ? acG : (hov ? 226 : 156);
        uint8_t icB = act ? acB : (hov ? 245 : 186);
        DrawNavIcon(i, static_cast<float>(rPad + 20 * s), static_cast<float>(y0 + navH * 0.5f), 6.2f * s, icR, icG, icB, 255);
        DrawTextFit(m_cvHdc, m_fBtn, navLabels[i], rPad + static_cast<int>(35 * s), y0, sideW - rPad - 4, y0 + navH,
                    act ? RGB(246, 250, 255) : (hov ? RGB(224, 234, 250) : RGB(156, 174, 202)),
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        AddHit(rPad, y0, sideW - rPad, y0 + navH, SettingsAction::None, 0, i);
    }

    // Bottom Live Hero Card inside sidebar!
    int footExitH = static_cast<int>(34 * s);
    int footExitY = H - rPad - footExitH;
    int heroCardH = static_cast<int>(76 * s);
    int heroCardY = footExitY - static_cast<int>(10 * s) - heroCardH;
    FillRRect(static_cast<float>(rPad), static_cast<float>(heroCardY), static_cast<float>(sideW - rPad), static_cast<float>(heroCardY + heroCardH),
              12.0f * s, PackARGB(255, 21, 29, 43), PackARGB(255, 15, 21, 32),
              PackARGB(140, 52, 68, 96), PackARGB(100, 28, 38, 54), 1.0f * s);
    DrawRadialGlow(static_cast<float>(rPad + 30 * s), static_cast<float>(heroCardY + heroCardH * 0.5f), 28.0f * s, 28.0f * s, acR, acG, acB, 42);
    DrawChibiSprite(m_state.chibi, static_cast<float>(rPad + 30 * s), static_cast<float>(heroCardY + heroCardH * 0.5f), 46.0f * s, 255);
    DrawTextFit(m_cvHdc, m_fBtn, ChibiEngine::GetChibiDisplayName(m_state.chibi),
                rPad + static_cast<int>(58 * s), heroCardY + static_cast<int>(14 * s),
                sideW - rPad - 6, heroCardY + static_cast<int>(34 * s), RGB(244, 248, 255), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    int fLvl = ChibiEngine::FriendshipLevelFromXp(m_state.chibiFriendshipXp);
    int fPrev = ChibiEngine::FriendshipPrevThreshold(m_state.chibiFriendshipXp);
    int fNext = ChibiEngine::FriendshipNextThreshold(m_state.chibiFriendshipXp);
    wchar_t lvTxt[48] = {};
    swprintf_s(lvTxt, L"%s · Ур. %d", ChibiEngine::GetFriendshipTitle(fLvl), fLvl);
    DrawTextFit(m_cvHdc, m_fSmall, lvTxt, rPad + static_cast<int>(58 * s), heroCardY + static_cast<int>(33 * s),
                sideW - rPad - 6, heroCardY + static_cast<int>(50 * s), RGB(255, 218, 122), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    // Exact XP progress bar to next level!
    float xpBarX0 = static_cast<float>(rPad + 58 * s), xpBarX1 = static_cast<float>(sideW - rPad - 10 * s);
    float xpBarY = static_cast<float>(heroCardY + 55 * s);
    float xpFrac = (fLvl >= 5) ? 1.0f : ClampFloat(static_cast<float>(m_state.chibiFriendshipXp - fPrev) / static_cast<float>(fNext - fPrev > 0 ? fNext - fPrev : 1), 0.06f, 1.0f);
    FillRRect(xpBarX0, xpBarY, xpBarX1, xpBarY + 4.5f * s, 2.25f * s, PackARGB(255, 12, 16, 24), PackARGB(255, 12, 16, 24), 0, 0, 0);
    FillRRect(xpBarX0, xpBarY, xpBarX0 + (xpBarX1 - xpBarX0) * xpFrac, xpBarY + 4.5f * s, 2.25f * s,
              PackARGB(255, 255, 212, 92), PackARGB(255, 255, 168, 62), 0, 0, 0);

    // Refined subtle Exit button in sidebar footer
    bool exitHov = (m_hoverIdx == m_hitCount);
    FillRRect(static_cast<float>(rPad), static_cast<float>(footExitY), static_cast<float>(sideW - rPad), static_cast<float>(footExitY + footExitH),
              9.0f * s, exitHov ? PackARGB(255, 98, 36, 48) : PackARGB(255, 42, 22, 28),
              exitHov ? PackARGB(255, 72, 24, 34) : PackARGB(255, 32, 16, 22),
              exitHov ? PackARGB(230, 224, 92, 108) : PackARGB(130, 152, 62, 76), PackARGB(100, 96, 38, 48), 1.0f * s);
    DrawTextFit(m_cvHdc, m_fBtn, L"Выход", rPad, footExitY, sideW - rPad, footExitY + footExitH,
                exitHov ? RGB(255, 234, 238) : RGB(232, 178, 186), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    AddHit(rPad, footExitY, sideW - rPad, footExitY + footExitH, SettingsAction::ExitApp);

    // === RIGHT CONTENT WORKSPACE ===
    int px = sideW + static_cast<int>(22 * s);
    int cw = W - px - static_cast<int>(22 * s);
    int gap = static_cast<int>(8 * s);
    int halfW = (cw - gap) / 2;

    const wchar_t* pageTitles[5] = {
        L"Сезон и осадки",
        L"Dynamic Island и стили",
        L"Коллекция персонажей",
        L"Системный Т9 и словарь",
        L"Система и профили"
    };
    const wchar_t* pageDescs[5] = {
        L"Физика окон, уборщики, погода и плавность анимации",
        L"Внешний вид острова, сезонные рамки и аудиоэффекты",
        L"25 детализированных героев · перетащите с острова или ждите 6 с для обнимашек",
        L"Умное исправление, автопунктуация и личный словарь",
        L"Профили, уведомления, резервная копия .dsnow и обновления"
    };
    DrawTextFit(m_cvHdc, m_fTitle, pageTitles[m_tab], px, static_cast<int>(16 * s), px + cw, static_cast<int>(42 * s), RGB(246, 250, 255), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    DrawTextFit(m_cvHdc, m_fSmall, pageDescs[m_tab], px, static_cast<int>(40 * s), px + cw, static_cast<int>(56 * s), RGB(138, 156, 186), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    FillRectGrad(px, static_cast<int>(64 * s), px + cw, static_cast<int>(65 * s), PackARGB(255, 36, 48, 68), PackARGB(255, 36, 48, 68));

    int cy = static_cast<int>(78 * s);

    if (m_tab == 0) {
        // === ОСАДКИ ===
        const wchar_t* sLbl[4] = { L"Зима", L"Весна", L"Лето", L"Осень" };
        int sw = (cw - gap * 3) / 4, sh = static_cast<int>(62 * s);
        for (int i = 0; i < 4; ++i) {
            int x0 = px + i * (sw + gap);
            bool act = (static_cast<int>(m_state.season) == i);
            bool hov = (m_hoverIdx == m_hitCount);
            uint8_t sr, sg, sb; GetSeasonAccent(static_cast<Season>(i), sr, sg, sb);
            FillRRect(static_cast<float>(x0), static_cast<float>(cy), static_cast<float>(x0 + sw), static_cast<float>(cy + sh),
                      12.0f * s,
                      act ? PackARGB(255, static_cast<uint8_t>(22 + sr / 6), static_cast<uint8_t>(28 + sg / 6), static_cast<uint8_t>(42 + sb / 6)) : (hov ? PackARGB(255, 32, 42, 60) : PackARGB(255, 22, 29, 43)),
                      act ? PackARGB(255, 16, 22, 34) : PackARGB(255, 18, 24, 36),
                      act ? PackARGB(235, sr, sg, sb) : (hov ? PackARGB(170, 92, 114, 150) : PackARGB(130, 50, 64, 88)),
                      act ? PackARGB(130, sr, sg, sb) : PackARGB(100, 30, 40, 56), act ? 1.5f * s : 1.0f * s);
            if (act) DrawRadialGlow(static_cast<float>(x0 + sw * 0.5f), static_cast<float>(cy + 22 * s), 28.0f * s, 20.0f * s, sr, sg, sb, 48);
            DrawSeasonEmblem(i, static_cast<float>(x0 + sw * 0.5f), static_cast<float>(cy + 22 * s), 8.5f * s, act ? 255 : 190);
            DrawTextFit(m_cvHdc, m_fBtn, sLbl[i], x0 + 4, cy + static_cast<int>(36 * s), x0 + sw - 4, cy + sh - 4,
                        act ? RGB(248, 252, 255) : RGB(188, 204, 228), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            AddHit(x0, cy, x0 + sw, cy + sh, SettingsAction::SetSeason, i);
        }
        cy += sh + static_cast<int>(16 * s);

        auto drawSegRow = [&](const wchar_t* title, const wchar_t* const labels[3], int curVal, SettingsAction act, const int vals[3]) {
            DrawTextFit(m_cvHdc, m_fSmall, title, px, cy, px + static_cast<int>(136 * s), cy + static_cast<int>(32 * s), RGB(164, 182, 212), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            int bx0 = px + static_cast<int>(142 * s), bwAll = cw - static_cast<int>(142 * s), bh = static_cast<int>(32 * s);
            FillRRect(static_cast<float>(bx0), static_cast<float>(cy), static_cast<float>(bx0 + bwAll), static_cast<float>(cy + bh),
                      9.0f * s, PackARGB(255, 13, 18, 28), PackARGB(255, 11, 15, 24), PackARGB(130, 44, 58, 82), PackARGB(100, 28, 36, 52), 1.0f * s);
            int ip = 3, swSeg = (bwAll - ip * 2) / 3;
            for (int i = 0; i < 3; ++i) {
                int x = bx0 + ip + i * swSeg;
                bool active = (curVal == vals[i]);
                bool hov = (m_hoverIdx == m_hitCount);
                if (active || hov) {
                    FillRRect(static_cast<float>(x), static_cast<float>(cy + ip), static_cast<float>(x + swSeg), static_cast<float>(cy + bh - ip),
                              7.0f * s,
                              active ? PackARGB(255, static_cast<uint8_t>(26 + acR / 6), static_cast<uint8_t>(34 + acG / 6), static_cast<uint8_t>(48 + acB / 6)) : PackARGB(255, 26, 35, 50),
                              active ? PackARGB(255, 20, 26, 38) : PackARGB(255, 22, 29, 43),
                              active ? PackARGB(195, acR, acG, acB) : 0, active ? PackARGB(120, acR, acG, acB) : 0, active ? 1.1f * s : 0.0f);
                }
                DrawTextFit(m_cvHdc, m_fSmall, labels[i], x, cy + ip, x + swSeg, cy + bh - ip,
                            active ? RGB(248, 252, 255) : RGB(158, 176, 206), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                AddHit(x, cy + ip, x + swSeg, cy + bh - ip, act, vals[i]);
            }
            cy += bh + static_cast<int>(9 * s);
        };
        const wchar_t* dL[3] = { L"Лёгкий", L"Средний", L"Сильный" };
        const int dV[3] = { 0, 1, 2 };
        drawSegRow(L"Интенсивность", dL, static_cast<int>(m_state.density), SettingsAction::SetDensity, dV);
        const wchar_t* tL[3] = { L"Быстро", L"Средне", L"Много" };
        drawSegRow(L"Порог уборщика", tL, static_cast<int>(m_state.threshold), SettingsAction::SetThreshold, dV);
        const wchar_t* fL[3] = { L"24 FPS · Эко", L"30 FPS · Норма", L"60 FPS · Плавно" };
        const int fV[3] = { 24, 30, 60 };
        drawSegRow(L"Частота кадров", fL, m_state.targetFps, SettingsAction::SetFps, fV);

        cy += static_cast<int>(6 * s);
        DrawTextFit(m_cvHdc, m_fSmall, L"Атмосфера вручную (Alt + перетаскивание двигает фигурку на окно)", px, cy, px + cw, cy + static_cast<int>(18 * s), RGB(144, 162, 192), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        cy += static_cast<int>(22 * s);
        const wchar_t* wxL[6] = { L"Авто", L"Ясно", L"Дождь", L"Метель", L"Гроза", L"Звездопад" };
        int wxW = (cw - gap * 5) / 6;
        for (int i = 0; i < 6; ++i) {
            int x0 = px + i * (wxW + gap);
            DrawControlPill(m_cvHdc, x0, cy, x0 + wxW, cy + static_cast<int>(30 * s), wxL[i],
                            static_cast<int>(m_state.weatherOverride) == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
            AddHit(x0, cy, x0 + wxW, cy + static_cast<int>(30 * s), SettingsAction::SetWeatherOverride, i);
        }
        cy += static_cast<int>(42 * s);

        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Пауза осадков", L"Остановить снег и листья", m_state.paused, SettingsAction::TogglePause, m_hitCount, acR, acG, acB);
        DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Поверх развёрнутых", L"Падать на максимизированные окна", m_state.snowOverMaximized, SettingsAction::ToggleOverMax, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(58 * s);
        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Пауза в играх", L"Прятать в полноэкранном режиме", m_state.hideInFullscreen, SettingsAction::ToggleHideFullscreen, m_hitCount, acR, acG, acB);
        DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Живая погода", L"Дождь, ветер и гроза из сети", m_state.liveWeatherSync, SettingsAction::ToggleLiveWeather, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(64 * s);

        int bh = static_cast<int>(38 * s);
        DrawControlPill(m_cvHdc, px, cy, px + halfW, cy + bh, L"Вызвать уборщика сейчас", true, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px, cy, px + halfW, cy + bh, SettingsAction::PlowNow);
        DrawControlPill(m_cvHdc, px + halfW + gap, cy, px + cw, cy + bh, L"Убрать всё с экрана", false, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px + halfW + gap, cy, px + cw, cy + bh, SettingsAction::ClearScreen);
    } else if (m_tab == 1) {
        // === ОСТРОВ И СТИЛИ: LIVE PREVIEW + 12 SCULPTED SWATCHES ===
        int stageH = static_cast<int>(74 * s);
        DrawLiveIslandStage(m_cvHdc, px, cy, px + cw, cy + stageH);
        cy += stageH + static_cast<int>(10 * s);

        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Dynamic Island", L"Показывать остров сверху", m_state.islandEnabled, SettingsAction::ToggleIsland, m_hitCount, acR, acG, acB);
        DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Поверх всех окон", L"Удерживать даже над играми", m_state.islandPinnedTop, SettingsAction::ToggleIslandPin, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(56 * s);

        DrawTextFit(m_cvHdc, m_fSmall, L"Стиль оформления (12 тем: жидкое стекло и сезонные рамки)", px, cy, px + cw - static_cast<int>(116 * s), cy + static_cast<int>(22 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        DrawControlPill(m_cvHdc, px + cw - static_cast<int>(108 * s), cy - 1, px + cw, cy + static_cast<int>(21 * s), L"Случайный", false, m_hoverIdx == m_hitCount, 7.0f * s, acR, acG, acB);
        AddHit(px + cw - static_cast<int>(108 * s), cy - 1, px + cw, cy + static_cast<int>(21 * s), SettingsAction::RandomTheme);
        cy += static_cast<int>(25 * s);

        int gCol = 4, gGap = static_cast<int>(6 * s);
        int gW = (cw - gGap * (gCol - 1)) / gCol;
        int gH = static_cast<int>(46 * s);
        for (int ti = 0; ti < kThemeCount; ++ti) {
            int r = ti / 4, c = ti % 4;
            int x0 = px + c * (gW + gGap), y0 = cy + r * (gH + gGap);
            auto th = static_cast<IslandTheme>(ti);
            DrawStyleSwatch(m_cvHdc, x0, y0, x0 + gW, y0 + gH, th, m_state.theme == th, m_hoverIdx == m_hitCount, acR, acG, acB);
            AddHit(x0, y0, x0 + gW, y0 + gH, SettingsAction::SetTheme, ti);
        }
        cy += gH * 3 + gGap * 2 + static_cast<int>(10 * s);

        const int ops[4] = { 15, 28, 45, 78 };
        const wchar_t* opL[4] = { L"15% Хрусталь", L"28% Стекло", L"45% Матовый", L"78% Плотный" };
        int ow = (cw - gap * 3) / 4, oh = static_cast<int>(27 * s);
        for (int i = 0; i < 4; ++i) {
            int x = px + i * (ow + gap);
            bool act = (i == 0 && m_state.islandOpacity <= 18) ||
                       (i == 1 && m_state.islandOpacity > 18 && m_state.islandOpacity <= 35) ||
                       (i == 2 && m_state.islandOpacity > 35 && m_state.islandOpacity <= 60) ||
                       (i == 3 && m_state.islandOpacity > 60);
            DrawControlPill(m_cvHdc, x, cy, x + ow, cy + oh, opL[i], act, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
            AddHit(x, cy, x + ow, cy + oh, SettingsAction::SetOpacity, ops[i]);
        }
        cy += oh + static_cast<int>(9 * s);

        int th = static_cast<int>(28 * s);
        DrawControlPill(m_cvHdc, px, cy, px + ow, cy + th, m_state.showLyricsOnPill ? L"Караоке: вкл" : L"Караоке", m_state.showLyricsOnPill, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px, cy, px + ow, cy + th, SettingsAction::ToggleLyrics);
        DrawControlPill(m_cvHdc, px + (ow + gap), cy, px + ow * 2 + gap, cy + th, m_state.musicVisualizerEnabled ? L"Визуализатор: вкл" : L"Визуализатор", m_state.musicVisualizerEnabled, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + (ow + gap), cy, px + ow * 2 + gap, cy + th, SettingsAction::ToggleMusicViz);
        DrawControlPill(m_cvHdc, px + (ow + gap) * 2, cy, px + ow * 3 + gap * 2, cy + th, m_state.extendedEqEnabled ? L"16-EQ: вкл" : L"16-EQ", m_state.extendedEqEnabled, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + (ow + gap) * 2, cy, px + ow * 3 + gap * 2, cy + th, SettingsAction::ToggleExtendedEq);
        DrawControlPill(m_cvHdc, px + (ow + gap) * 3, cy, px + cw, cy + th, m_state.nightTintEnabled ? L"Ночь 22–07: вкл" : L"Ночь 22–07", m_state.nightTintEnabled, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + (ow + gap) * 3, cy, px + cw, cy + th, SettingsAction::ToggleNightTint);
        cy += th + static_cast<int>(7 * s);

        DrawControlPill(m_cvHdc, px, cy, px + ow, cy + th, m_state.showMiniEqEdge ? L"Мини-EQ: вкл" : L"Мини-EQ", m_state.showMiniEqEdge, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px, cy, px + ow, cy + th, SettingsAction::ToggleMiniEq);
        DrawControlPill(m_cvHdc, px + (ow + gap), cy, px + ow * 2 + gap, cy + th, m_state.showLayoutCapsInd ? L"RU/EN: вкл" : L"RU/EN/CAPS", m_state.showLayoutCapsInd, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + (ow + gap), cy, px + ow * 2 + gap, cy + th, SettingsAction::ToggleLayoutInd);
        DrawControlPill(m_cvHdc, px + (ow + gap) * 2, cy, px + ow * 3 + gap * 2, cy + th, m_state.chibiSpeechBubbles ? L"Реплики: вкл" : L"Реплики чиби", m_state.chibiSpeechBubbles, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + (ow + gap) * 2, cy, px + ow * 3 + gap * 2, cy + th, SettingsAction::ToggleSpeechBubbles);
        DrawControlPill(m_cvHdc, px + (ow + gap) * 3, cy, px + cw, cy + th, m_state.holidayEasterEggs ? L"Праздники: вкл" : L"Праздники", m_state.holidayEasterEggs, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + (ow + gap) * 3, cy, px + cw, cy + th, SettingsAction::ToggleHolidays);
        cy += th + static_cast<int>(6 * s);
        DrawControlPill(m_cvHdc, px, cy, px + cw, cy + static_cast<int>(26 * s),
                        m_state.cursorHugEnabled ? L"Прыжок на курсор (обнимашки при простое 6 с): вкл" : L"Прыжок на курсор (обнимашки при простое 6 с): выкл",
                        m_state.cursorHugEnabled, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px, cy, px + cw, cy + static_cast<int>(26 * s), SettingsAction::ToggleCursorHug);
    } else if (m_tab == 2) {
        // === ПЕРСОНАЖИ: SPOTLIGHT + 5x5 HD CHIBI AVATAR GALLERY ===
        int spotH = static_cast<int>(74 * s);
        uint8_t hR, hG, hB; GetChibiCategoryColor(static_cast<int>(m_state.chibi), hR, hG, hB);
        FillRRect(static_cast<float>(px), static_cast<float>(cy), static_cast<float>(px + cw), static_cast<float>(cy + spotH),
                  13.0f * s, PackARGB(255, 22, 30, 44), PackARGB(255, 16, 22, 34),
                  PackARGB(155, hR, hG, hB), PackARGB(75, hR, hG, hB), 1.2f * s);
        DrawRadialGlow(static_cast<float>(px + 42 * s), static_cast<float>(cy + spotH * 0.5f), 42.0f * s, 32.0f * s, hR, hG, hB, 56);
        DrawChibiSprite(m_state.chibi, static_cast<float>(px + 42 * s), static_cast<float>(cy + spotH * 0.5f), 58.0f * s, 255);
        DrawTextFit(m_cvHdc, m_fTitle, ChibiEngine::GetChibiDisplayName(m_state.chibi),
                    px + static_cast<int>(84 * s), cy + static_cast<int>(14 * s), px + cw - static_cast<int>(130 * s), cy + static_cast<int>(38 * s),
                    RGB(248, 252, 255), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        wchar_t fBuf[140] = {};
        int compH = m_state.chibiCompanionMinutes / 60;
        int compM = m_state.chibiCompanionMinutes % 60;
        if (fLvl >= 5) {
            swprintf_s(fBuf, L"%s · Ур. 5 (%d XP) · Вместе %dч %02dм", ChibiEngine::GetFriendshipTitle(fLvl), m_state.chibiFriendshipXp, compH, compM);
        } else {
            swprintf_s(fBuf, L"%s · Ур. %d (%d/%d XP) · Вместе %dч %02dм", ChibiEngine::GetFriendshipTitle(fLvl), fLvl, m_state.chibiFriendshipXp, fNext, compH, compM);
        }
        DrawTextFit(m_cvHdc, m_fSmall, fBuf, px + static_cast<int>(84 * s), cy + static_cast<int>(36 * s),
                    px + cw - static_cast<int>(130 * s), cy + static_cast<int>(52 * s), RGB(255, 222, 126), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawTextFit(m_cvHdc, m_fSmall, ChibiEngine::GetFriendshipPerk(fLvl), px + static_cast<int>(84 * s), cy + static_cast<int>(51 * s),
                    px + cw - static_cast<int>(130 * s), cy + static_cast<int>(66 * s), RGB(152, 224, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawControlPill(m_cvHdc, px + cw - static_cast<int>(120 * s), cy + static_cast<int>(21 * s),
                        px + cw - static_cast<int>(12 * s), cy + static_cast<int>(53 * s), L"Случайный", false, m_hoverIdx == m_hitCount, 9.0f * s, hR, hG, hB);
        AddHit(px + cw - static_cast<int>(120 * s), cy + static_cast<int>(21 * s),
               px + cw - static_cast<int>(12 * s), cy + static_cast<int>(53 * s), SettingsAction::RandomChibi);
        cy += spotH + static_cast<int>(12 * s);

        int cols = 5, cg = static_cast<int>(7 * s);
        int bW = (cw - cg * (cols - 1)) / cols;
        int bH = static_cast<int>(64 * s);
        for (int ci = 0; ci < kChibiCount; ++ci) {
            int r = ci / cols, c = ci % cols;
            int x0 = px + c * (bW + cg), y0 = cy + r * (bH + cg);
            auto ct = static_cast<ChibiType>(ci);
            bool act = (m_state.chibi == ct);
            bool hov = (m_hoverIdx == m_hitCount);
            uint8_t cr, cgC, cb; GetChibiCategoryColor(ci, cr, cgC, cb);
            FillRRect(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x0 + bW), static_cast<float>(y0 + bH),
                      10.0f * s,
                      act ? PackARGB(255, static_cast<uint8_t>(20 + cr / 7), static_cast<uint8_t>(28 + cgC / 7), static_cast<uint8_t>(40 + cb / 7))
                          : (hov ? PackARGB(255, 32, 42, 60) : PackARGB(255, 22, 29, 43)),
                      act ? PackARGB(255, 16, 22, 34) : PackARGB(255, 17, 23, 35),
                      act ? PackARGB(240, cr, cgC, cb) : (hov ? PackARGB(170, cr, cgC, cb) : PackARGB(110, 48, 62, 86)),
                      act ? PackARGB(130, cr, cgC, cb) : PackARGB(90, 28, 36, 52), act ? 1.5f * s : 1.0f * s);
            if (act) DrawRadialGlow(static_cast<float>(x0 + bW * 0.5f), static_cast<float>(y0 + 24 * s), 26.0f * s, 20.0f * s, cr, cgC, cb, 54);
            DrawChibiSprite(ct, static_cast<float>(x0 + bW * 0.5f), static_cast<float>(y0 + 24 * s), 40.0f * s, 255);
            DrawTextFit(m_cvHdc, m_fSmall, ChibiEngine::GetChibiDisplayName(ct),
                        x0 + 3, y0 + static_cast<int>(45 * s), x0 + bW - 3, y0 + bH - 2,
                        act ? RGB(252, 254, 255) : RGB(194, 208, 228), DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            AddHit(x0, y0, x0 + bW, y0 + bH, SettingsAction::SetChibi, ci);
        }
        cy += ((kChibiCount + cols - 1) / cols) * (bH + cg) + static_cast<int>(10 * s);

        int ah = static_cast<int>(36 * s);
        int t3W = (cw - gap * 2) / 3;
        DrawControlPill(m_cvHdc, px, cy, px + t3W, cy + ah, m_isPerched ? L"Вернуть на остров" : L"Посадить на окно", m_isPerched, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px, cy, px + t3W, cy + ah, SettingsAction::TogglePerch);
        DrawControlPill(m_cvHdc, px + t3W + gap, cy, px + t3W * 2 + gap, cy + ah, m_state.cursorHugEnabled ? L"Обнимашки: вкл" : L"Обнимашки: выкл", m_state.cursorHugEnabled, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px + t3W + gap, cy, px + t3W * 2 + gap, cy + ah, SettingsAction::ToggleCursorHug);
        DrawControlPill(m_cvHdc, px + (t3W + gap) * 2, cy, px + cw, cy + ah, L"Дуэт с напарником", false, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px + (t3W + gap) * 2, cy, px + cw, cy + ah, SettingsAction::TriggerGuest);
    } else if (m_tab == 3) {
        // === Т9 И СЛОВАРЬ ===
        DrawToggleCard(m_cvHdc, px, cy, cw,
                       L"Т9 везде (автоисправление + автопунктуация)",
                       L"Telegram, Discord, браузер, Блокнот · запятые, ?/., раскладка RU↔EN, « — », CapsLock",
                       m_state.t9Enabled, SettingsAction::ToggleT9, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(64 * s);

        int uwCount = m_t9 ? m_t9->UserWordCount() : 0;
        int scCount = m_t9 ? m_t9->ShortcutCount() : 0;
        wchar_t hd[96] = {};
        swprintf_s(hd, L"Выученные слова (%d) и свои сокращения (%d)", uwCount, scCount);
        DrawTextFit(m_cvHdc, m_fBtn, hd, px, cy, px + cw, cy + static_cast<int>(22 * s), RGB(224, 234, 250), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        cy += static_cast<int>(28 * s);

        int wCols = 4, wH = static_cast<int>(30 * s);
        int wW = (cw - gap * (wCols - 1)) / wCols;
        int showW = uwCount > 16 ? 16 : uwCount;
        if (showW == 0) {
            FillRRect(static_cast<float>(px), static_cast<float>(cy), static_cast<float>(px + cw), static_cast<float>(cy + 62 * s),
                      12.0f * s, PackARGB(255, 22, 29, 43), PackARGB(255, 18, 24, 36), PackARGB(120, 48, 62, 86), PackARGB(90, 28, 36, 52), 1.0f * s);
            DrawTextFit(m_cvHdc, m_fSmall, L"Словарь пока пуст — печатайте с включённым Т9, и программа запомнит ваши слова автоматически.",
                        px + 16, cy, px + cw - 16, cy + static_cast<int>(62 * s), RGB(144, 162, 192), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            cy += static_cast<int>(74 * s);
        } else {
            for (int i = 0; i < showW; ++i) {
                int r = i / wCols, c = i % wCols;
                int x0 = px + c * (wW + gap), y0 = cy + r * (wH + gap);
                wchar_t lbl[40] = {};
                swprintf_s(lbl, L"%s  ×", m_t9->UserWordAt(i));
                DrawControlPill(m_cvHdc, x0, y0, x0 + wW, y0 + wH, lbl, false, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x0, y0, x0 + wW, y0 + wH, SettingsAction::T9RemoveWord, i);
            }
            cy += ((showW + wCols - 1) / wCols) * (wH + gap) + static_cast<int>(14 * s);
        }

        int bh = static_cast<int>(36 * s);
        DrawControlPill(m_cvHdc, px, cy, px + halfW, cy + bh, L"Добавить пример: дп → добро пожаловать", true, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px, cy, px + halfW, cy + bh, SettingsAction::T9AddSampleShortcut);
        DrawControlPill(m_cvHdc, px + halfW + gap, cy, px + cw, cy + bh, L"Сбросить выученный словарь", false, m_hoverIdx == m_hitCount, 9.0f * s, 214, 88, 106, true);
        AddHit(px + halfW + gap, cy, px + cw, cy + bh, SettingsAction::T9ResetDict);
        cy += bh + static_cast<int>(18 * s);

        int ih = static_cast<int>(94 * s);
        FillRRect(static_cast<float>(px), static_cast<float>(cy), static_cast<float>(px + cw), static_cast<float>(cy + ih),
                  12.0f * s, PackARGB(255, 22, 29, 43), PackARGB(255, 17, 23, 35), PackARGB(130, 50, 64, 88), PackARGB(90, 28, 36, 52), 1.0f * s);
        DrawTextFit(m_cvHdc, m_fSmall,
                    L"• Клик по слову выше удаляет его из словаря. Файл: %LOCALAPPDATA%\\DesktopSnow\\t9_words.txt\n"
                    L"• Сокращения хранятся в формате: слово[TAB]замена (удобно править в Блокноте).\n"
                    L"• Пробел чинит опечатки, жи/ши, ча/ща, ghbdtn→привет, CapsLock, ставит запятые и « — ».",
                    px + 16, cy + 12, px + cw - 16, cy + ih - 8, RGB(154, 172, 202), DT_LEFT | DT_WORDBREAK);
    } else {
        // === СИСТЕМА, ПРОФИЛИ, БЭКАП, ОБНОВЛЕНИЯ ===
        DrawTextFit(m_cvHdc, m_fSmall, L"Профиль работы", px, cy, px + cw, cy + static_cast<int>(18 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        cy += static_cast<int>(22 * s);
        const wchar_t* pLbl[4] = { L"Свой", L"Работа", L"Игра", L"Отдых" };
        int pw = (cw - gap * 3) / 4;
        for (int i = 0; i < 4; ++i) {
            int x0 = px + i * (pw + gap);
            DrawControlPill(m_cvHdc, x0, cy, x0 + pw, cy + static_cast<int>(34 * s), pLbl[i],
                            static_cast<int>(m_state.profile) == i, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
            AddHit(x0, cy, x0 + pw, cy + static_cast<int>(34 * s), SettingsAction::SetProfile, i);
        }
        cy += static_cast<int>(48 * s);

        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Низкий заряд (<20%)", L"Сигнал для беспроводных устройств", m_state.lowBatteryAlert, SettingsAction::ToggleLowBatAlert, m_hitCount, acR, acG, acB);
        DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Напоминание о перерыве", L"Размяться и попить воды", m_state.breakReminderEnabled, SettingsAction::ToggleBreakReminder, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(58 * s);
        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Аптайм и курс USD/RUB", L"Автообновление ЦБ РФ раз в день", m_state.showUptimeCurrency, SettingsAction::ToggleUptimeCurrency, m_hitCount, acR, acG, acB);
        DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Горячие клавиши", L"Ctrl+Alt+S / W / D / P / C", m_state.hotkeysEnabled, SettingsAction::ToggleHotkeys, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(58 * s);
        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Автозапуск с Windows", L"Тихий запуск в трее при входе", m_isAutostart, SettingsAction::ToggleAutostart, m_hitCount, acR, acG, acB);
        wchar_t brLbl[40] = {};
        swprintf_s(brLbl, L"Интервал перерыва: %d мин", m_state.breakReminderMin);
        DrawControlPill(m_cvHdc, px + halfW + gap, cy + static_cast<int>(6 * s), px + cw, cy + static_cast<int>(44 * s), brLbl, false, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px + halfW + gap, cy + static_cast<int>(6 * s), px + cw, cy + static_cast<int>(44 * s), SettingsAction::CycleBreakMin);
        cy += static_cast<int>(66 * s);

        int bh = static_cast<int>(38 * s);
        int tW = (cw - gap * 2) / 3;
        DrawControlPill(m_cvHdc, px, cy, px + tW, cy + bh, L"Экспорт (.dsnow)", false, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px, cy, px + tW, cy + bh, SettingsAction::ExportData);
        DrawControlPill(m_cvHdc, px + tW + gap, cy, px + tW * 2 + gap, cy + bh, L"Импорт (.dsnow)", false, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px + tW + gap, cy, px + tW * 2 + gap, cy + bh, SettingsAction::ImportData);
        DrawControlPill(m_cvHdc, px + (tW + gap) * 2, cy, px + cw, cy + bh, L"Проверить обновление", true, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px + (tW + gap) * 2, cy, px + cw, cy + bh, SettingsAction::CheckUpdates);
        if (m_updateStatus[0]) {
            DrawTextFit(m_cvHdc, m_fSmall, m_updateStatus, px, cy + bh + static_cast<int>(10 * s), px + cw, cy + bh + static_cast<int>(30 * s), RGB(acR, acG, acB), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    }

    // Subtle bottom tip inside workspace
    DrawTextFit(m_cvHdc, m_fSmall, L"Издатель: DekSide  ·  Сворачивание скрывает окно в трей  ·  ПКМ — меню",
                px, H - static_cast<int>(30 * s), px + cw, H - static_cast<int>(10 * s), RGB(104, 124, 154),
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    BitBlt(hdc, 0, 0, W, H, m_cvHdc, 0, 0, SRCCOPY);
}

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMsg(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleMsg(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        m_fTitle = MakeUiFont(static_cast<int>(19 * m_dpi), FW_SEMIBOLD);
        m_fSub   = MakeUiFont(static_cast<int>(12 * m_dpi), FW_NORMAL);
        m_fTab   = MakeUiFont(static_cast<int>(13.5f * m_dpi), FW_SEMIBOLD);
        m_fSec   = MakeUiFont(static_cast<int>(10.5f * m_dpi), FW_SEMIBOLD);
        m_fBtn   = MakeUiFont(static_cast<int>(12 * m_dpi), FW_NORMAL);
        m_fSmall = MakeUiFont(static_cast<int>(10.8f * m_dpi), FW_NORMAL);
        m_fClock = MakeUiFont(static_cast<int>(21 * m_dpi), FW_LIGHT, L"Segoe UI Light");
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps = {};
        HDC hdc = BeginPaint(hwnd, &ps);
        Paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_MOUSEMOVE: {
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        int found = -1;
        for (int i = 0; i < m_hitCount; ++i) {
            if (PtInRect(&m_hits[i].rc, pt)) { found = i; break; }
        }
        if (found != m_hoverIdx) {
            m_hoverIdx = found;
            SetCursor(LoadCursorW(nullptr, found >= 0 ? IDC_HAND : IDC_ARROW));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        for (int i = 0; i < m_hitCount; ++i) {
            if (PtInRect(&m_hits[i].rc, pt)) {
                const HitItem hi = m_hits[i];
                if (hi.tabSwitch >= 0) {
                    m_tab = hi.tabSwitch;
                    m_hoverIdx = -1;
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (m_cb && hi.act != SettingsAction::None) {
                    m_cb(m_cbCtx, hi.act, hi.val);
                }
                return 0;
            }
        }
        return 0;
    }

    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_MINIMIZE) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        break;

    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        break;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        ReleaseCanvas();
        if (m_fTitle) { DeleteObject(m_fTitle); m_fTitle = nullptr; }
        if (m_fSub)   { DeleteObject(m_fSub);   m_fSub   = nullptr; }
        if (m_fTab)   { DeleteObject(m_fTab);   m_fTab   = nullptr; }
        if (m_fSec)   { DeleteObject(m_fSec);   m_fSec   = nullptr; }
        if (m_fBtn)   { DeleteObject(m_fBtn);   m_fBtn   = nullptr; }
        if (m_fSmall) { DeleteObject(m_fSmall); m_fSmall = nullptr; }
        if (m_fClock) { DeleteObject(m_fClock); m_fClock = nullptr; }
        m_hwnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace ds
