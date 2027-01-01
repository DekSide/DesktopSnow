#include "settings_wnd.h"
#include "version.h"
#include "dynamic_island.h"
#include "chibi_engine.h"
#include "win_theme.h"
#include "desktop_widgets.h"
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
        fillT = PackARGB(255, 8, 9, 12); fillB = PackARGB(255, 3, 4, 6);
        rimC = PackARGB(255, 72, 78, 94); acR = 216; acG = 224; acB = 238; break;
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
    case IslandTheme::MatteCharcoal:
        fillT = PackARGB(255, 22, 23, 27); fillB = PackARGB(255, 22, 23, 27);
        rimC = PackARGB(255, 62, 64, 74); acR = 220; acG = 224; acB = 234; break;
    case IslandTheme::MatteSlate:
        fillT = PackARGB(255, 34, 37, 44); fillB = PackARGB(255, 34, 37, 44);
        rimC = PackARGB(255, 78, 84, 98); acR = 192; acG = 204; acB = 224; break;
    case IslandTheme::MatteNavy:
        fillT = PackARGB(255, 16, 24, 42); fillB = PackARGB(255, 16, 24, 42);
        rimC = PackARGB(255, 56, 78, 120); acR = 112; acG = 172; acB = 255; break;
    case IslandTheme::MatteForest:
        fillT = PackARGB(255, 17, 32, 26); fillB = PackARGB(255, 17, 32, 26);
        rimC = PackARGB(255, 54, 96, 76); acR = 96; acG = 214; acB = 152; break;
    case IslandTheme::MatteBurgundy:
        fillT = PackARGB(255, 38, 18, 24); fillB = PackARGB(255, 38, 18, 24);
        rimC = PackARGB(255, 98, 52, 64); acR = 242; acG = 112; acB = 138; break;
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

void SettingsWindow::DrawWallpaperThumb(int idx, bool dark, int x0, int y0, int x1, int y1, bool active, bool hovered,
                                        uint8_t acR, uint8_t acG, uint8_t acB) {
    (void)active; (void)hovered; (void)acR; (void)acG; (void)acB;
    if (!m_cvPx || x1 <= x0 + 4 || y1 <= y0 + 4) return;
    int tw = x1 - x0, th = y1 - y0;
    const uint32_t* src = WinTheme::GetWallpaperThumb(idx, dark, tw, th);
    if (!src) return;
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    float hw = tw * 0.5f, hh = th * 0.5f;
    float rad = 8.0f * m_dpi;
    for (int y = 0; y < th; ++y) {
        int dy = y0 + y;
        if (dy < 0 || dy >= m_cvH) continue;
        uint32_t* dstRow = m_cvPx + static_cast<size_t>(dy) * m_cvW;
        const uint32_t* srcRow = src + static_cast<size_t>(y) * tw;
        float py = (dy + 0.5f) - cy;
        for (int x = 0; x < tw; ++x) {
            int dx = x0 + x;
            if (dx < 0 || dx >= m_cvW) continue;
            float d = BoxSdf((dx + 0.5f) - cx, py, hw, hh, rad);
            if (d > 0.6f) continue;
            uint32_t sc = srcRow[x];
            if (d <= -0.6f) {
                dstRow[dx] = sc;
            } else {
                uint8_t a = static_cast<uint8_t>(ClampFloat((0.5f - d) * 255.0f, 0.0f, 255.0f));
                dstRow[dx] = BlendStraight(dstRow[dx], ChR(sc), ChG(sc), ChB(sc), a);
            }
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
    case 2: // Notch silhouette (DekStyle)
        DrawAALine(cx - sz * 1.15f, cy - sz * 0.58f, cx + sz * 1.15f, cy - sz * 0.58f, t * 1.1f, r, g, b, a);
        FillRRect(cx - sz * 0.82f, cy - sz * 0.58f, cx + sz * 0.82f, cy + sz * 0.55f, sz * 0.42f,
                  PackARGB(a, r, g, b), PackARGB(a, r, g, b), 0, 0, 0.0f);
        break;
    case 3: // Sparkle / Heroes star
        DrawAALine(cx, cy - sz, cx, cy + sz, t * 1.1f, r, g, b, a);
        DrawAALine(cx - sz, cy, cx + sz, cy, t * 1.1f, r, g, b, a);
        DrawAAEl(cx, cy, sz * 0.38f, sz * 0.38f, r, g, b, a);
        DrawAAEl(cx + sz * 0.65f, cy - sz * 0.65f, sz * 0.18f, sz * 0.18f, r, g, b, a);
        break;
    case 4: // Keyboard / T9
        FillRRect(cx - sz * 1.1f, cy - sz * 0.72f, cx + sz * 1.1f, cy + sz * 0.72f, sz * 0.28f,
                  PackARGB(0, r, g, b), PackARGB(0, r, g, b), PackARGB(a, r, g, b), PackARGB(a, r, g, b), t * 1.4f);
        DrawAALine(cx - sz * 0.45f, cy + sz * 0.28f, cx + sz * 0.45f, cy + sz * 0.28f, t * 0.9f, r, g, b, a);
        DrawAAEl(cx - sz * 0.5f, cy - sz * 0.18f, t, t, r, g, b, a);
        DrawAAEl(cx, cy - sz * 0.18f, t, t, r, g, b, a);
        DrawAAEl(cx + sz * 0.5f, cy - sz * 0.18f, t, t, r, g, b, a);
        break;
    case 5: // Sliders / System
        DrawAALine(cx - sz, cy - sz * 0.52f, cx + sz, cy - sz * 0.52f, t * 0.95f, r, g, b, a);
        DrawAALine(cx - sz, cy + sz * 0.52f, cx + sz, cy + sz * 0.52f, t * 0.95f, r, g, b, a);
        DrawAAEl(cx - sz * 0.3f, cy - sz * 0.52f, sz * 0.32f, sz * 0.32f, r, g, b, a);
        DrawAAEl(cx + sz * 0.35f, cy + sz * 0.52f, sz * 0.32f, sz * 0.32f, r, g, b, a);
        break;
    case 6: // Liquid Glass layered rounded squares
        FillRRect(cx - sz * 0.85f, cy - sz * 0.85f, cx + sz * 0.35f, cy + sz * 0.35f, sz * 0.32f,
                  PackARGB(static_cast<uint8_t>(a * 0.45f), r, g, b), PackARGB(static_cast<uint8_t>(a * 0.45f), r, g, b),
                  PackARGB(a, r, g, b), PackARGB(a, r, g, b), t * 1.1f);
        FillRRect(cx - sz * 0.30f, cy - sz * 0.30f, cx + sz * 0.90f, cy + sz * 0.90f, sz * 0.32f,
                  PackARGB(static_cast<uint8_t>(a * 0.82f), r, g, b), PackARGB(static_cast<uint8_t>(a * 0.82f), r, g, b), 0, 0, 0.0f);
        break;
    case 7: // macOS Wallpaper mountain + sun
        FillRRect(cx - sz * 1.05f, cy - sz * 0.78f, cx + sz * 1.05f, cy + sz * 0.78f, sz * 0.28f,
                  PackARGB(0, r, g, b), PackARGB(0, r, g, b), PackARGB(a, r, g, b), PackARGB(a, r, g, b), t * 1.3f);
        DrawAAEl(cx - sz * 0.42f, cy - sz * 0.26f, sz * 0.24f, sz * 0.24f, r, g, b, a);
        DrawAALine(cx - sz * 0.78f, cy + sz * 0.52f, cx - sz * 0.05f, cy - sz * 0.05f, t * 1.0f, r, g, b, a);
        DrawAALine(cx - sz * 0.05f, cy - sz * 0.05f, cx + sz * 0.78f, cy + sz * 0.52f, t * 1.0f, r, g, b, a);
        break;
    default: // Dot-matrix 2x2 Widgets grid
        DrawAAEl(cx - sz * 0.48f, cy - sz * 0.48f, sz * 0.34f, sz * 0.34f, r, g, b, a);
        DrawAAEl(cx + sz * 0.48f, cy - sz * 0.48f, sz * 0.34f, sz * 0.34f, r, g, b, a);
        DrawAAEl(cx - sz * 0.48f, cy + sz * 0.48f, sz * 0.34f, sz * 0.34f, r, g, b, a);
        DrawAAEl(cx + sz * 0.48f, cy + sz * 0.48f, sz * 0.34f, sz * 0.34f, r, g, b, a);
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

    // Opacity-modulated body (DekStyle Black is always deep pitch-black opaque!)
    uint8_t bodyA = (th == IslandTheme::Obsidian || th >= IslandTheme::WinterSnowFrame)
        ? 255
        : static_cast<uint8_t>(ClampInt(110 + (opacityPct * 142) / 100, 100, 252));
    uint32_t fT = (fillT & 0x00FFFFFFu) | (static_cast<uint32_t>(bodyA) << 24);
    uint32_t fB = (fillB & 0x00FFFFFFu) | (static_cast<uint32_t>(ClampInt(bodyA + 14, 0, 255)) << 24);
    FillRRect(x0, y0, x1, y1, rad, fT, fB, rimC, PackARGB(190, ChR(rimC), ChG(rimC), ChB(rimC)), showPreviewClock ? 1.5f * m_dpi : 1.15f * m_dpi);

    // Top specular glass highlight (skipped for solid Matte & DekStyle Black non-glass styles!)
    if (th < IslandTheme::MatteCharcoal && th != IslandTheme::Obsidian) {
        FillRRect(x0 + rad * 0.65f, y0 + 2.0f * m_dpi, x1 - rad * 0.65f, y0 + h * 0.28f, h * 0.12f,
                  PackARGB(46, 255, 255, 255), PackARGB(0, 255, 255, 255), 0, 0, 0.0f);
    }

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
    (void)acR; (void)acG; (void)acB;
    uint32_t fT = active ? (tintLabel ? PackARGB(255, 42, 20, 22) : PackARGB(255, 44, 44, 50))
                : hovered ? PackARGB(255, 30, 30, 35)
                          : PackARGB(255, 20, 20, 24);
    uint32_t fB = active ? (tintLabel ? PackARGB(255, 34, 16, 18) : PackARGB(255, 36, 36, 42))
                : hovered ? PackARGB(255, 26, 26, 31)
                          : PackARGB(255, 17, 17, 20);
    uint32_t bT = active ? (tintLabel ? PackARGB(190, 255, 105, 97) : PackARGB(210, 96, 96, 106))
                : hovered ? PackARGB(180, 68, 68, 76)
                          : PackARGB(160, 42, 42, 48);
    uint32_t bB = active ? (tintLabel ? PackARGB(140, 255, 105, 97) : PackARGB(160, 74, 74, 84))
                          : PackARGB(130, 34, 34, 39);
    FillRRect(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1), static_cast<float>(y1),
              rad, fT, fB, bT, bB, active ? 1.25f * m_dpi : 1.0f * m_dpi);
    COLORREF txtC = active ? (tintLabel ? RGB(255, 105, 97) : RGB(245, 245, 247))
                  : hovered ? RGB(235, 235, 240)
                            : RGB(180, 180, 188);
    DrawTextFit(hdc, m_fBtn, label, x0 + 6, y0, x1 - 6, y1, txtC, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void SettingsWindow::DrawToggleCard(HDC hdc, int x, int y, int w, const wchar_t* title, const wchar_t* desc,
                                    bool on, SettingsAction act, int idx, uint8_t acR, uint8_t acG, uint8_t acB) {
    (void)acR; (void)acG; (void)acB;
    float s = m_dpi;
    int h = static_cast<int>(50.0f * s);
    bool hov = (m_hoverIdx == idx);
    // DekStyle Total Black grouped card surface + crisp hairline
    uint32_t fT = hov ? PackARGB(255, 24, 24, 28) : PackARGB(255, 17, 17, 20);
    uint32_t fB = hov ? PackARGB(255, 22, 22, 26) : PackARGB(255, 15, 15, 18);
    uint32_t bC = hov ? PackARGB(255, 58, 58, 66) : PackARGB(255, 38, 38, 43);
    FillRRect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(x + w), static_cast<float>(y + h),
              12.0f * s, fT, fB, bC, bC, 1.0f * s);

    DrawTextFit(hdc, m_fBtn, title, x + static_cast<int>(14 * s), y + static_cast<int>(7 * s),
                x + w - static_cast<int>(60 * s), y + static_cast<int>(26 * s), RGB(245, 245, 247),
                DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    DrawTextFit(hdc, m_fSmall, desc, x + static_cast<int>(14 * s), y + static_cast<int>(25 * s),
                x + w - static_cast<int>(60 * s), y + h - static_cast<int>(6 * s), RGB(132, 132, 140),
                DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    // Clean DekStyle toggle pill (#30D158 green ON, #323237 neutral OFF)
    float swW = 38.0f * s, swH = 22.0f * s;
    float swX = x + w - swW - 13.0f * s;
    float swY = y + (h - swH) * 0.5f;
    uint32_t tCol = on ? PackARGB(255, 48, 209, 88) : PackARGB(255, 50, 50, 56);
    FillRRect(swX, swY, swX + swW, swY + swH, swH * 0.5f, tCol, tCol, 0, 0, 0.0f);
    float kr = (swH - 4.5f * s) * 0.5f;
    float kx = on ? (swX + swW - kr - 2.4f * s) : (swX + kr + 2.4f * s);
    DrawAAEl(kx, swY + swH * 0.5f, kr, kr, 255, 255, 255, 255);

    AddHit(x, y, x + w, y + h, act, on ? 0 : 1);
}

void SettingsWindow::DrawStyleSwatch(HDC hdc, int x0, int y0, int x1, int y1, IslandTheme th, bool active, bool hovered,
                                     uint8_t acR, uint8_t acG, uint8_t acB) {
    (void)acR; (void)acG; (void)acB;
    float s = m_dpi;
    uint32_t fT = active ? PackARGB(255, 26, 26, 30)
                : hovered ? PackARGB(255, 22, 22, 26)
                          : PackARGB(255, 16, 16, 19);
    uint32_t fB = active ? PackARGB(255, 20, 20, 24) : PackARGB(255, 14, 14, 17);
    // Crisp high-contrast DekStyle selection border (pure monochrome white when selected!)
    uint32_t bC = active ? PackARGB(255, 232, 234, 240)
                : hovered ? PackARGB(255, 72, 72, 82)
                          : PackARGB(255, 38, 38, 43);
    FillRRect(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1), static_cast<float>(y1),
              11.0f * s, fT, fB, bC, bC, active ? 1.5f * s : 1.0f * s);

    float pw = (x1 - x0) - 24.0f * s;
    float ph = 15.0f * s;
    float px = x0 + ((x1 - x0) - pw) * 0.5f;
    float py = y0 + 8.0f * s;
    DrawThemePillArt(px, py, px + pw, py + ph, th, static_cast<uint8_t>(m_state.islandOpacity), false);

    DrawTextFit(hdc, m_fSmall, DynamicIsland::GetThemeDisplayName(th),
                x0 + 4, static_cast<int>(py + ph + 3.0f * s), x1 - 4, y1 - 3,
                active ? RGB(245, 245, 247) : RGB(154, 154, 162),
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void SettingsWindow::DrawLiveIslandStage(HDC hdc, int x0, int y0, int x1, int y1) {
    float s = m_dpi;
    // Sleek pitch-dark preview stage for DekStyle cards
    FillRRect(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1), static_cast<float>(y1),
              14.0f * s, PackARGB(255, 16, 16, 19), PackARGB(255, 12, 12, 15),
              PackARGB(255, 38, 38, 44), PackARGB(255, 30, 30, 35), 1.0f * s);

    // Subtle matte backdrop band inside preview so even pitch-black DekStyle Black pill stands out sharply
    FillRRect(static_cast<float>(x0 + 12 * s), static_cast<float>(y0 + 10 * s),
              static_cast<float>(x1 - 12 * s), static_cast<float>(y1 - 10 * s),
              9.0f * s, PackARGB(255, 30, 32, 42), PackARGB(255, 20, 22, 30),
              PackARGB(255, 48, 50, 62), PackARGB(255, 34, 36, 46), 1.0f * s);

    float pillW = 218.0f * s, pillH = 42.0f * s;
    float px0 = (x0 + x1 - pillW) * 0.5f;
    float py0 = (y0 + y1 - pillH) * 0.5f;
    DrawThemePillArt(px0, py0, px0 + pillW, py0 + pillH, m_state.theme,
                     static_cast<uint8_t>(m_state.islandOpacity), true);

    SYSTEMTIME st = {}; GetLocalTime(&st);
    wchar_t clk[16] = {};
    swprintf_s(clk, L"%02d:%02d", st.wHour, st.wMinute);
    DrawTextFit(hdc, m_fClock, clk, static_cast<int>(px0 + 20 * s), static_cast<int>(py0),
                static_cast<int>(px0 + 120 * s), static_cast<int>(py0 + pillH),
                RGB(248, 248, 250), DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    DrawChibiSprite(m_state.chibi, px0 + pillW - 30.0f * s, py0 + pillH * 0.5f, 30.0f * s, 255);

    wchar_t cap[96] = {};
    swprintf_s(cap, L"%s · %d%%", DynamicIsland::GetThemeDisplayName(m_state.theme), m_state.islandOpacity);
    DrawTextFit(hdc, m_fSmall, cap, x0 + static_cast<int>(22 * s), y0 + static_cast<int>(13 * s),
                x1 - static_cast<int>(22 * s), y0 + static_cast<int>(29 * s), RGB(170, 172, 182),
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
    if (m_hitCount >= 112) return;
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

    // 1) Pure DekStyle Total Black canvas (#000000) with ultra-subtle hairline divider (#1F1F23)
    FillRectGrad(0, 0, W, H, PackARGB(255, 0, 0, 0), PackARGB(255, 0, 0, 0));
    FillRectGrad(sideW, 0, sideW + 1, H, PackARGB(255, 28, 28, 32), PackARGB(255, 22, 22, 26));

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
    DrawTextFit(m_cvHdc, m_fTab, L"DesktopSnow", brandX, static_cast<int>(16 * s), sideW - rPad, static_cast<int>(34 * s), RGB(245, 245, 247), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    DrawTextFit(m_cvHdc, m_fSmall, L"Версия " DS_VERSION_SHORT_W, brandX, static_cast<int>(33 * s), sideW - rPad, static_cast<int>(47 * s), RGB(118, 118, 126), DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // 9 Navigation Items — macOS Total Black style with rounded colorful square badges + section labels!
    struct NavSpec { const wchar_t* label; const wchar_t* section; uint8_t br, bg, bb; };
    static const NavSpec kNav[9] = {
        { L"Осадки",         nullptr,            110, 114, 124 },
        { L"Остров и стили", nullptr,            191,  90, 242 },
        { L"Чёлка",          nullptr,             52, 168, 255 },
        { L"Персонажи",      L"МЕДИА И ВИД",     255,  69,  98 },
        { L"Т9 и словарь",   L"СИСТЕМА",          94,  92, 230 },
        { L"Система",        nullptr,             48, 209,  88 },
        { L"Жидкое стекло",  L"ОФОРМЛЕНИЕ ОС",    56, 202, 255 },
        { L"Обои macOS",     nullptr,            255, 148,  68 },
        { L"Виджеты",        nullptr,            168, 132, 255 }
    };
    // Working Live Search bar at top of sidebar (click & type to jump to any tab!)
    FillRRect(static_cast<float>(rPad), static_cast<float>(58 * s),
              static_cast<float>(sideW - rPad), static_cast<float>(84 * s),
              8.0f * s, PackARGB(255, 22, 22, 26), PackARGB(255, 18, 18, 22),
              m_searchFocused ? PackARGB(255, 118, 168, 255) : PackARGB(255, 42, 42, 48),
              m_searchFocused ? PackARGB(255, 86, 132, 220) : PackARGB(255, 36, 36, 42), 1.0f * s);
    {
        wchar_t sDisp[48] = {};
        if (m_search[0]) swprintf_s(sDisp, L"%s%s", m_search, m_searchFocused ? L"|" : L"");
        else lstrcpynW(sDisp, m_searchFocused ? L"|" : L"Поиск настроек", 48);
        DrawTextFit(m_cvHdc, m_fSmall, sDisp, rPad + static_cast<int>(10 * s), static_cast<int>(58 * s),
                    sideW - rPad - 6, static_cast<int>(84 * s),
                    m_search[0] ? RGB(240, 242, 248) : RGB(114, 114, 124), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        AddHit(rPad, static_cast<int>(58 * s), sideW - rPad, static_cast<int>(84 * s), SettingsAction::None, 999);
    }

    int navY = static_cast<int>(92 * s), navH = static_cast<int>(26 * s);
    for (int i = 0; i < 9; ++i) {
        if (kNav[i].section) {
            navY += static_cast<int>(6 * s);
            DrawTextFit(m_cvHdc, m_fSmall, kNav[i].section, rPad + static_cast<int>(8 * s), navY,
                        sideW - rPad, navY + static_cast<int>(15 * s), RGB(104, 104, 114), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            navY += static_cast<int>(16 * s);
        }
        int y0 = navY;
        bool act = (m_tab == i);
        bool hov = (m_hoverIdx == m_hitCount);
        if (act || hov) {
            uint32_t fC = act ? PackARGB(255, 38, 38, 44) : PackARGB(255, 20, 20, 24);
            FillRRect(static_cast<float>(rPad), static_cast<float>(y0), static_cast<float>(sideW - rPad), static_cast<float>(y0 + navH),
                      8.0f * s, fC, fC, 0, 0, 0.0f);
        }
        // Colorful macOS-style rounded square icon badge
        float bx0 = static_cast<float>(rPad + 8 * s), by0 = static_cast<float>(y0 + 5.0f * s), bsz = 19.0f * s;
        FillRRect(bx0, by0, bx0 + bsz, by0 + bsz, 5.2f * s,
                  PackARGB(255, kNav[i].br, kNav[i].bg, kNav[i].bb),
                  PackARGB(255, static_cast<uint8_t>(kNav[i].br * 0.82f), static_cast<uint8_t>(kNav[i].bg * 0.82f), static_cast<uint8_t>(kNav[i].bb * 0.82f)),
                  0, 0, 0.0f);
        DrawNavIcon(i, bx0 + bsz * 0.5f, by0 + bsz * 0.5f, 4.4f * s, 255, 255, 255, 255);
        DrawTextFit(m_cvHdc, m_fBtn, kNav[i].label, rPad + static_cast<int>(35 * s), y0, sideW - rPad - 4, y0 + navH,
                    act ? RGB(248, 248, 250) : (hov ? RGB(222, 222, 228) : RGB(168, 168, 176)),
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        AddHit(rPad, y0, sideW - rPad, y0 + navH, SettingsAction::None, 0, i);
        navY += navH + static_cast<int>(2 * s);
    }

    // Bottom Live Hero Card inside sidebar (minimal dark surface; Exit pill is in top-right header like Screenshot 2!)
    int heroCardH = static_cast<int>(74 * s);
    int heroCardY = H - rPad - heroCardH;
    FillRRect(static_cast<float>(rPad), static_cast<float>(heroCardY), static_cast<float>(sideW - rPad), static_cast<float>(heroCardY + heroCardH),
              12.0f * s, PackARGB(255, 16, 16, 19), PackARGB(255, 14, 14, 17),
              PackARGB(255, 36, 36, 41), PackARGB(255, 30, 30, 34), 1.0f * s);
    DrawChibiSprite(m_state.chibi, static_cast<float>(rPad + 29 * s), static_cast<float>(heroCardY + heroCardH * 0.5f), 44.0f * s, 255);
    DrawTextFit(m_cvHdc, m_fBtn, ChibiEngine::GetChibiDisplayName(m_state.chibi),
                rPad + static_cast<int>(56 * s), heroCardY + static_cast<int>(14 * s),
                sideW - rPad - 6, heroCardY + static_cast<int>(33 * s), RGB(245, 245, 247), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    int fLvl = ChibiEngine::FriendshipLevelFromXp(m_state.chibiFriendshipXp);
    int fPrev = ChibiEngine::FriendshipPrevThreshold(m_state.chibiFriendshipXp);
    int fNext = ChibiEngine::FriendshipNextThreshold(m_state.chibiFriendshipXp);
    wchar_t lvTxt[48] = {};
    swprintf_s(lvTxt, L"%s · Ур. %d", ChibiEngine::GetFriendshipTitle(fLvl), fLvl);
    DrawTextFit(m_cvHdc, m_fSmall, lvTxt, rPad + static_cast<int>(56 * s), heroCardY + static_cast<int>(32 * s),
                sideW - rPad - 6, heroCardY + static_cast<int>(48 * s), RGB(148, 148, 156), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    float xpBarX0 = static_cast<float>(rPad + 56 * s), xpBarX1 = static_cast<float>(sideW - rPad - 12 * s);
    float xpBarY = static_cast<float>(heroCardY + 54 * s);
    float xpFrac = (fLvl >= 5) ? 1.0f : ClampFloat(static_cast<float>(m_state.chibiFriendshipXp - fPrev) / static_cast<float>(fNext - fPrev > 0 ? fNext - fPrev : 1), 0.05f, 1.0f);
    FillRRect(xpBarX0, xpBarY, xpBarX1, xpBarY + 3.5f * s, 1.75f * s, PackARGB(255, 36, 36, 42), PackARGB(255, 36, 36, 42), 0, 0, 0);
    FillRRect(xpBarX0, xpBarY, xpBarX0 + (xpBarX1 - xpBarX0) * xpFrac, xpBarY + 3.5f * s, 1.75f * s,
              PackARGB(255, 240, 240, 245), PackARGB(255, 210, 210, 218), 0, 0, 0);

    // === RIGHT CONTENT WORKSPACE ===
    int px = sideW + static_cast<int>(22 * s);
    int cw = W - px - static_cast<int>(22 * s);
    int gap = static_cast<int>(8 * s);
    int halfW = (cw - gap) / 2;

    const wchar_t* pageTitles[9] = {
        L"Сезон и осадки",
        L"Dynamic Island и стили",
        L"Студия «Чёлка» (DekStyle)",
        L"Герои (25) и питомцы (16)",
        L"Системный Т9 и словарь",
        L"Система и профили",
        L"Windows: Жидкое стекло",
        L"Обои в стиле macOS",
        L"Виджеты (14) и караоке"
    };
    const wchar_t* pageDescs[9] = {
        L"Физика окон, уборщики, классические фигурки, погода и плавность",
        L"12 тем стекла/сезонов + 5 чистых матовых стилей без бликов",
        L"10 стилей корпуса × 10 плавных SDF-обводок, форма, опции бара и виджеты",
        L"Переключайтесь между 25 героями и 16 анимированными питомцами",
        L"Умное исправление, автопунктуация и личный словарь",
        L"Профили, уведомления, быстрые действия, бэкап .dsnow и обновления",
        L"Нативные настройки Windows 11 24H2 + живой статус модов Windhawk (без лишнего бара)",
        L"16 оригинальных HD-обоев (тёмные и светлые) с генерацией под ваш экран",
        L"14 адаптивных виджетов, блокировка позиций, шрифты, стили и караоке"
    };
    DrawTextFit(m_cvHdc, m_fTitle, pageTitles[m_tab], px, static_cast<int>(16 * s), px + cw - static_cast<int>(92 * s), static_cast<int>(42 * s), RGB(245, 245, 247), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    // Screenshot 2 top-right rounded "Выход" pill button
    {
        int qx0 = px + cw - static_cast<int>(82 * s), qx1 = px + cw;
        int qy0 = static_cast<int>(16 * s), qy1 = static_cast<int>(44 * s);
        bool qh = (m_hoverIdx == m_hitCount);
        FillRRect(static_cast<float>(qx0), static_cast<float>(qy0), static_cast<float>(qx1), static_cast<float>(qy1),
                  14.0f * s, qh ? PackARGB(255, 62, 26, 28) : PackARGB(255, 28, 28, 33),
                  qh ? PackARGB(255, 50, 20, 22) : PackARGB(255, 22, 22, 26),
                  qh ? PackARGB(255, 255, 105, 97) : PackARGB(255, 54, 54, 62),
                  qh ? PackARGB(255, 220, 82, 74) : PackARGB(255, 42, 42, 48), 1.0f * s);
        DrawTextFit(m_cvHdc, m_fBtn, L"Выход", qx0, qy0, qx1, qy1,
                    qh ? RGB(255, 214, 210) : RGB(224, 224, 232), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        AddHit(qx0, qy0, qx1, qy1, SettingsAction::ExitApp);
    }
    DrawTextFit(m_cvHdc, m_fSmall, pageDescs[m_tab], px, static_cast<int>(40 * s), px + cw, static_cast<int>(56 * s), RGB(132, 132, 140), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    FillRectGrad(px, static_cast<int>(64 * s), px + cw, static_cast<int>(65 * s), PackARGB(255, 30, 30, 35), PackARGB(255, 30, 30, 35));

    int cy = static_cast<int>(78 * s);

    if (m_tab == 0) {
        // === ОСАДКИ ===
        const wchar_t* sLbl[4] = { L"Зима", L"Весна", L"Лето", L"Осень" };
        int sw = (cw - gap * 3) / 4, sh = static_cast<int>(56 * s);
        for (int i = 0; i < 4; ++i) {
            int x0 = px + i * (sw + gap);
            bool act = (static_cast<int>(m_state.season) == i);
            bool hov = (m_hoverIdx == m_hitCount);
            uint8_t sr, sg, sb; GetSeasonAccent(static_cast<Season>(i), sr, sg, sb);
            FillRRect(static_cast<float>(x0), static_cast<float>(cy), static_cast<float>(x0 + sw), static_cast<float>(cy + sh),
                      12.0f * s,
                      act ? PackARGB(255, 28, 28, 33) : (hov ? PackARGB(255, 22, 22, 26) : PackARGB(255, 16, 16, 19)),
                      act ? PackARGB(255, 22, 22, 26) : PackARGB(255, 14, 14, 17),
                      act ? PackARGB(255, 232, 234, 240) : (hov ? PackARGB(255, 68, 68, 76) : PackARGB(255, 38, 38, 43)),
                      act ? PackARGB(255, 200, 202, 210) : PackARGB(255, 32, 32, 36), act ? 1.4f * s : 1.0f * s);
            DrawSeasonEmblem(i, static_cast<float>(x0 + sw * 0.5f), static_cast<float>(cy + 20 * s), 8.0f * s, act ? 255 : 175);
            DrawTextFit(m_cvHdc, m_fBtn, sLbl[i], x0 + 4, cy + static_cast<int>(33 * s), x0 + sw - 4, cy + sh - 3,
                        act ? RGB(245, 245, 247) : RGB(154, 154, 162), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            AddHit(x0, cy, x0 + sw, cy + sh, SettingsAction::SetSeason, i);
        }
        cy += sh + static_cast<int>(12 * s);

        auto drawSegRow = [&](const wchar_t* title, const wchar_t* const labels[3], int curVal, SettingsAction act, const int vals[3]) {
            DrawTextFit(m_cvHdc, m_fSmall, title, px, cy, px + static_cast<int>(136 * s), cy + static_cast<int>(30 * s), RGB(142, 142, 150), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            int bx0 = px + static_cast<int>(142 * s), bwAll = cw - static_cast<int>(142 * s), bh = static_cast<int>(30 * s);
            FillRRect(static_cast<float>(bx0), static_cast<float>(cy), static_cast<float>(bx0 + bwAll), static_cast<float>(cy + bh),
                      9.0f * s, PackARGB(255, 16, 16, 19), PackARGB(255, 14, 14, 17), PackARGB(255, 36, 36, 41), PackARGB(255, 32, 32, 36), 1.0f * s);
            int ip = 3, swSeg = (bwAll - ip * 2) / 3;
            for (int i = 0; i < 3; ++i) {
                int x = bx0 + ip + i * swSeg;
                bool active = (curVal == vals[i]);
                bool hov = (m_hoverIdx == m_hitCount);
                if (active || hov) {
                    FillRRect(static_cast<float>(x), static_cast<float>(cy + ip), static_cast<float>(x + swSeg), static_cast<float>(cy + bh - ip),
                              7.0f * s,
                              active ? PackARGB(255, 44, 44, 50) : PackARGB(255, 26, 26, 30),
                              active ? PackARGB(255, 38, 38, 44) : PackARGB(255, 22, 22, 26),
                              0, 0, 0.0f);
                }
                DrawTextFit(m_cvHdc, m_fSmall, labels[i], x, cy + ip, x + swSeg, cy + bh - ip,
                            active ? RGB(245, 245, 247) : RGB(142, 142, 150), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                AddHit(x, cy + ip, x + swSeg, cy + bh - ip, act, vals[i]);
            }
            cy += bh + static_cast<int>(7 * s);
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
        cy += static_cast<int>(56 * s);
        DrawToggleCard(m_cvHdc, px, cy, cw, L"Классические фигурки после уборки", L"Старые процедурные снеговики, бонсай, подсолнухи, тыквы вместо HD-спрайтов", m_state.useClassicFigurines, SettingsAction::ToggleClassicFigurines, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(58 * s);

        int bh = static_cast<int>(38 * s);
        int t3W = (cw - gap * 2) / 3;
        DrawControlPill(m_cvHdc, px, cy, px + t3W, cy + bh, L"Вызвать уборщика", true, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px, cy, px + t3W, cy + bh, SettingsAction::PlowNow);
        DrawControlPill(m_cvHdc, px + t3W + gap, cy, px + t3W * 2 + gap, cy + bh, L"Очистить экран", false, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px + t3W + gap, cy, px + t3W * 2 + gap, cy + bh, SettingsAction::ClearScreen);
        DrawControlPill(m_cvHdc, px + (t3W + gap) * 2, cy, px + cw, cy + bh,
                        m_state.paused ? L"Включить осадки" : L"Убрать осадки",
                        m_state.paused, m_hoverIdx == m_hitCount, 10.0f * s,
                        m_state.paused ? acR : 224, m_state.paused ? acG : 108, m_state.paused ? acB : 120, !m_state.paused);
        AddHit(px + (t3W + gap) * 2, cy, px + cw, cy + bh, SettingsAction::DisablePrecip);
    } else if (m_tab == 1) {
        // === ОСТРОВ И СТИЛИ: LIVE PREVIEW + 12 SCULPTED SWATCHES ===
        int stageH = static_cast<int>(74 * s);
        DrawLiveIslandStage(m_cvHdc, px, cy, px + cw, cy + stageH);
        cy += stageH + static_cast<int>(10 * s);

        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Dynamic Island", L"Показывать остров сверху", m_state.islandEnabled, SettingsAction::ToggleIsland, m_hitCount, acR, acG, acB);
        DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Поверх всех окон", L"Удерживать даже над играми", m_state.islandPinnedTop, SettingsAction::ToggleIslandPin, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(56 * s);

        DrawTextFit(m_cvHdc, m_fSmall, L"Стиль оформления (12 стекло/сезон + 5 чистых матовых без бликов)", px, cy, px + cw - static_cast<int>(108 * s), cy + static_cast<int>(20 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        DrawControlPill(m_cvHdc, px + cw - static_cast<int>(102 * s), cy - 1, px + cw, cy + static_cast<int>(19 * s), L"Случайный", false, m_hoverIdx == m_hitCount, 7.0f * s, acR, acG, acB);
        AddHit(px + cw - static_cast<int>(102 * s), cy - 1, px + cw, cy + static_cast<int>(19 * s), SettingsAction::RandomTheme);
        cy += static_cast<int>(23 * s);

        int gCol = 5, gGap = static_cast<int>(5 * s);
        int gW = (cw - gGap * (gCol - 1)) / gCol;
        int gH = static_cast<int>(39 * s);
        for (int ti = 0; ti < kThemeCount; ++ti) {
            int r = ti / gCol, c = ti % gCol;
            int x0 = px + c * (gW + gGap), y0 = cy + r * (gH + gGap);
            auto th = static_cast<IslandTheme>(ti);
            DrawStyleSwatch(m_cvHdc, x0, y0, x0 + gW, y0 + gH, th, m_state.theme == th, m_hoverIdx == m_hitCount, acR, acG, acB);
            AddHit(x0, y0, x0 + gW, y0 + gH, SettingsAction::SetTheme, ti);
        }
        cy += ((kThemeCount + gCol - 1) / gCol) * (gH + gGap) + static_cast<int>(6 * s);

        const int ops[4] = { 15, 40, 75, 100 };
        const wchar_t* opL[4] = { L"15% Хрусталь", L"40% Стекло", L"75% Матовый", L"100% Плотный" };
        int ow = (cw - gap * 3) / 4, oh = static_cast<int>(27 * s);
        for (int i = 0; i < 4; ++i) {
            int x = px + i * (ow + gap);
            bool act = (i == 0 && m_state.islandOpacity <= 24) ||
                       (i == 1 && m_state.islandOpacity > 24 && m_state.islandOpacity <= 58) ||
                       (i == 2 && m_state.islandOpacity > 58 && m_state.islandOpacity <= 88) ||
                       (i == 3 && m_state.islandOpacity > 88);
            DrawControlPill(m_cvHdc, x, cy, x + ow, cy + oh, opL[i], act, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
            AddHit(x, cy, x + ow, cy + oh, SettingsAction::SetOpacity, ops[i]);
        }
        cy += oh + static_cast<int>(9 * s);

        int th = static_cast<int>(29 * s);
        DrawControlPill(m_cvHdc, px, cy, px + ow, cy + th, m_state.showLyricsOnPill ? L"Караоке: вкл" : L"Караоке", m_state.showLyricsOnPill, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px, cy, px + ow, cy + th, SettingsAction::ToggleLyrics);
        DrawControlPill(m_cvHdc, px + (ow + gap), cy, px + ow * 2 + gap, cy + th, m_state.musicVisualizerEnabled ? L"Визуализатор: вкл" : L"Визуализатор", m_state.musicVisualizerEnabled, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + (ow + gap), cy, px + ow * 2 + gap, cy + th, SettingsAction::ToggleMusicViz);
        DrawControlPill(m_cvHdc, px + (ow + gap) * 2, cy, px + ow * 3 + gap * 2, cy + th, m_state.extendedEqEnabled ? L"16-EQ: вкл" : L"16-EQ", m_state.extendedEqEnabled, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + (ow + gap) * 2, cy, px + ow * 3 + gap * 2, cy + th, SettingsAction::ToggleExtendedEq);
        DrawControlPill(m_cvHdc, px + (ow + gap) * 3, cy, px + cw, cy + th, m_state.nightTintEnabled ? L"Ночь 22–07: вкл" : L"Ночь 22–07", m_state.nightTintEnabled, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + (ow + gap) * 3, cy, px + cw, cy + th, SettingsAction::ToggleNightTint);
        cy += th + static_cast<int>(8 * s);

        int t3 = (cw - gap * 2) / 3;
        DrawControlPill(m_cvHdc, px, cy, px + t3, cy + th, m_state.showLayoutCapsInd ? L"RU/EN/CAPS: вкл" : L"RU/EN/CAPS", m_state.showLayoutCapsInd, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px, cy, px + t3, cy + th, SettingsAction::ToggleLayoutInd);
        DrawControlPill(m_cvHdc, px + t3 + gap, cy, px + t3 * 2 + gap, cy + th, m_state.chibiSpeechBubbles ? L"Реплики чиби: вкл" : L"Реплики чиби", m_state.chibiSpeechBubbles, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + t3 + gap, cy, px + t3 * 2 + gap, cy + th, SettingsAction::ToggleSpeechBubbles);
        DrawControlPill(m_cvHdc, px + (t3 + gap) * 2, cy, px + cw, cy + th, m_state.holidayEasterEggs ? L"Праздники: вкл" : L"Праздники", m_state.holidayEasterEggs, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + (t3 + gap) * 2, cy, px + cw, cy + th, SettingsAction::ToggleHolidays);
    } else if (m_tab == 2) {
        // === СТУДИЯ «ЧЁЛКА» (DEKSTYLE) — LIVE PREVIEW + 3 CLEAN SUB-TABS ===
        static const uint8_t kPrevBody[10][3] = {
            {0,0,0}, {16,17,22}, {22,23,29}, {12,24,42}, {36,14,30},
            {12,32,24}, {38,18,12}, {24,10,44}, {10,18,36}, {24,12,14}
        };
        static const uint8_t kPrevRim[10][3] = {
            {0,0,0}, {78,82,96}, {210,216,228}, {96,228,220}, {188,118,255},
            {84,218,255}, {acR,acG,acB}, {255,204,96}, {255,68,96}, {72,248,148}
        };
        int prevH = static_cast<int>(64 * s);
        FillRRect(static_cast<float>(px), static_cast<float>(cy), static_cast<float>(px + cw), static_cast<float>(cy + prevH),
                  13.0f * s, PackARGB(255, 22, 24, 30), PackARGB(255, 14, 16, 22),
                  PackARGB(255, 42, 44, 52), PackARGB(255, 34, 36, 44), 1.0f * s);
        float nw = (m_state.notchWidthPreset == 0 ? 186.0f : (m_state.notchWidthPreset == 2 ? 276.0f : 228.0f)) * s;
        float nh = (m_state.notchSize == 0 ? 26.0f : (m_state.notchSize == 2 ? 36.0f : 30.0f)) * s;
        float nr = (m_state.notchCornerStyle == 0 ? nh * 0.5f : (m_state.notchCornerStyle == 2 ? 6.0f * s : 12.0f * s));
        float ncx = px + cw * 0.5f;
        int bs = ClampInt(m_state.notchStyle, 0, 9), rs = ClampInt(m_state.notchRimStyle, 0, 9);
        uint32_t nbC = PackARGB(255, kPrevBody[bs][0], kPrevBody[bs][1], kPrevBody[bs][2]);
        uint32_t nrC = (rs == 0) ? nbC : PackARGB(255, kPrevRim[rs][0], kPrevRim[rs][1], kPrevRim[rs][2]);
        if (rs == 3 || rs == 4 || rs == 5 || rs == 7 || rs == 8 || rs == 9) {
            DrawRadialGlow(ncx, static_cast<float>(cy) + nh * 0.5f, nw * 0.56f, nh * 0.9f, kPrevRim[rs][0], kPrevRim[rs][1], kPrevRim[rs][2], 52);
        }
        FillRRect(ncx - nw * 0.5f, static_cast<float>(cy), ncx + nw * 0.5f, static_cast<float>(cy) + nh,
                  nr, nbC, nbC, nrC, nrC, (rs == 0) ? 0.0f : 1.5f * s);
        SYSTEMTIME stN = {}; GetLocalTime(&stN);
        wchar_t nClk[24] = {};
        if (m_state.notchShowSeconds) swprintf_s(nClk, L"%02d:%02d:%02d", stN.wHour, stN.wMinute, stN.wSecond);
        else swprintf_s(nClk, L"%02d:%02d", stN.wHour, stN.wMinute);
        DrawTextFit(m_cvHdc, m_fBtn, nClk, static_cast<int>(ncx - nw * 0.5f + 14 * s), cy,
                    static_cast<int>(ncx + 20 * s), static_cast<int>(cy + nh), RGB(245, 245, 247), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (m_state.notchShowBattery) {
            FillRRect(ncx + nw * 0.5f - 44 * s, static_cast<float>(cy) + (nh - 15 * s) * 0.5f,
                      ncx + nw * 0.5f - 10 * s, static_cast<float>(cy) + (nh + 15 * s) * 0.5f,
                      4.2f * s, PackARGB(255, 48, 198, 86), PackARGB(255, 48, 198, 86), 0, 0, 0.0f);
            DrawTextFit(m_cvHdc, m_fSmall, L"85%", static_cast<int>(ncx + nw * 0.5f - 44 * s), cy,
                        static_cast<int>(ncx + nw * 0.5f - 10 * s), static_cast<int>(cy + nh), RGB(10, 20, 12), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        wchar_t prInfo[128] = {};
        swprintf_s(prInfo, L"%s  ·  Обводка: %s", DynamicIsland::GetNotchStyleName(bs), DynamicIsland::GetNotchRimStyleName(rs));
        DrawTextFit(m_cvHdc, m_fSmall, prInfo, px, static_cast<int>(cy + nh + 4 * s), px + cw, cy + prevH - 4, RGB(144, 146, 156), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        cy += prevH + static_cast<int>(8 * s);

        // Sub-tab segmented switcher: [Стиль и обводка] [Форма и колёсико] [Виджеты и бар]
        const wchar_t* nSub[3] = { L"Стиль и обводка", L"Форма и поведение", L"Виджеты и бар" };
        int sbW = (cw - gap * 2) / 3;
        for (int i = 0; i < 3; ++i) {
            int x0 = px + i * (sbW + gap);
            DrawControlPill(m_cvHdc, x0, cy, x0 + sbW, cy + static_cast<int>(28 * s), nSub[i],
                            m_notchSubTab == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
            AddHit(x0, cy, x0 + sbW, cy + static_cast<int>(28 * s), SettingsAction::SetNotchSubTab, i);
        }
        cy += static_cast<int>(38 * s);

        if (m_notchSubTab == 0) {
            DrawToggleCard(m_cvHdc, px, cy, halfW, L"Режим «Чёлка» (DekStyle)", L"Плотная панель у верхнего края", m_state.notchMode, SettingsAction::ToggleNotchMode, m_hitCount, acR, acG, acB);
            DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Аудио-свечение обводки", L"Пульсация в такт басам", m_state.notchAudioGlow, SettingsAction::ToggleNotchAudioGlow, m_hitCount, acR, acG, acB);
            cy += static_cast<int>(60 * s);

            DrawTextFit(m_cvHdc, m_fSmall, L"Стиль корпуса чёлки (10 вариантов: OLED, сезонные, атмосфера)", px, cy, px + cw, cy + static_cast<int>(18 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            cy += static_cast<int>(22 * s);
            int c5 = (cw - gap * 4) / 5;
            for (int i = 0; i < 10; ++i) {
                int r = i / 5, c = i % 5;
                int x0 = px + c * (c5 + gap), y0 = cy + r * static_cast<int>(38 * s);
                DrawControlPill(m_cvHdc, x0, y0, x0 + c5, y0 + static_cast<int>(32 * s),
                                DynamicIsland::GetNotchStyleName(i), m_state.notchStyle == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x0, y0, x0 + c5, y0 + static_cast<int>(32 * s), SettingsAction::SetNotchStyle, i);
            }
            cy += static_cast<int>(88 * s);

            DrawTextFit(m_cvHdc, m_fSmall, L"Стиль чистой SDF-обводки (отдельно от корпуса, без пикселей!)", px, cy, px + cw, cy + static_cast<int>(18 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            cy += static_cast<int>(22 * s);
            for (int i = 0; i < 10; ++i) {
                int r = i / 5, c = i % 5;
                int x0 = px + c * (c5 + gap), y0 = cy + r * static_cast<int>(38 * s);
                DrawControlPill(m_cvHdc, x0, y0, x0 + c5, y0 + static_cast<int>(32 * s),
                                DynamicIsland::GetNotchRimStyleName(i), m_state.notchRimStyle == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x0, y0, x0 + c5, y0 + static_cast<int>(32 * s), SettingsAction::SetNotchRimStyle, i);
            }
        } else if (m_notchSubTab == 1) {
            auto segRowN = [&](const wchar_t* lbl, const wchar_t* const* opts, int n, int cur, SettingsAction act) {
                DrawTextFit(m_cvHdc, m_fSmall, lbl, px, cy, px + cw, cy + static_cast<int>(16 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                cy += static_cast<int>(20 * s);
                int bw = (cw - gap * (n - 1)) / n;
                for (int i = 0; i < n; ++i) {
                    int x0 = px + i * (bw + gap);
                    DrawControlPill(m_cvHdc, x0, cy, x0 + bw, cy + static_cast<int>(30 * s), opts[i], cur == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                    AddHit(x0, cy, x0 + bw, cy + static_cast<int>(30 * s), act, i);
                }
                cy += static_cast<int>(39 * s);
            };
            const wchar_t* hOpts[3] = { L"Тонкая (26)", L"Стандарт (30)", L"Высокая (36)" };
            segRowN(L"Высота свёрнутой чёлки", hOpts, 3, m_state.notchSize, SettingsAction::SetNotchSize);
            const wchar_t* wOpts[3] = { L"Компактная", L"Стандартная", L"Широкая" };
            segRowN(L"Ширина свёрнутой чёлки / острова", wOpts, 3, m_state.notchWidthPreset, SettingsAction::SetNotchWidth);
            const wchar_t* eOpts[4] = { L"Мягкие", L"Классика", L"Острые", L"Без ушек" };
            segRowN(L"Изгиб верхних «ушек»", eOpts, 4, m_state.notchEarStyle, SettingsAction::SetNotchEar);
            const wchar_t* cOpts[3] = { L"Капля (скругл.)", L"Классика", L"Чёткий угол" };
            segRowN(L"Нижние углы чёлки", cOpts, 3, m_state.notchCornerStyle, SettingsAction::SetNotchCorner);
            const wchar_t* aOpts[4] = { L"Выкл", L"10 сек", L"20 сек", L"30 сек" };
            const int aVals[4] = { 0, 10, 20, 30 };
            DrawTextFit(m_cvHdc, m_fSmall, L"Автосворачивание (если курсор ушёл)", px, cy, px + halfW, cy + static_cast<int>(16 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            DrawTextFit(m_cvHdc, m_fSmall, L"Колёсико на свёрнутом острове", px + halfW + gap, cy, px + cw, cy + static_cast<int>(16 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            cy += static_cast<int>(20 * s);
            int aw = (halfW - gap * 3) / 4;
            for (int i = 0; i < 4; ++i) {
                int x0 = px + i * (aw + gap);
                DrawControlPill(m_cvHdc, x0, cy, x0 + aw, cy + static_cast<int>(30 * s), aOpts[i], m_state.autoCollapseSec == aVals[i], m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x0, cy, x0 + aw, cy + static_cast<int>(30 * s), SettingsAction::SetAutoCollapse, aVals[i]);
            }
            const wchar_t* scOpts[3] = { L"Ничего", L"Звук", L"Герои" };
            int sw3 = (halfW - gap * 2) / 3;
            for (int i = 0; i < 3; ++i) {
                int x0 = px + halfW + gap + i * (sw3 + gap);
                DrawControlPill(m_cvHdc, x0, cy, x0 + sw3, cy + static_cast<int>(30 * s), scOpts[i], m_state.scrollAction == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x0, cy, x0 + sw3, cy + static_cast<int>(30 * s), SettingsAction::SetScrollAction, i);
            }
        } else {
            DrawToggleCard(m_cvHdc, px, cy, halfW, L"Секунды в часах", L"Формат ЧЧ:ММ:СС", m_state.notchShowSeconds, SettingsAction::ToggleNotchSeconds, m_hitCount, acR, acG, acB);
            DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Дата рядом с часами", L"Компактно «30 дек»", m_state.notchShowDate, SettingsAction::ToggleNotchDate, m_hitCount, acR, acG, acB);
            cy += static_cast<int>(51 * s);
            DrawToggleCard(m_cvHdc, px, cy, halfW, L"Мини-индикатор CPU%", L"Нагрузка процессора в баре", m_state.notchShowSysMini, SettingsAction::ToggleNotchSysMini, m_hitCount, acR, acG, acB);
            DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Погода ° на чёлке", L"Температура рядом с часами", m_state.notchShowWeatherMini, SettingsAction::ToggleNotchWeatherMini, m_hitCount, acR, acG, acB);
            cy += static_cast<int>(51 * s);
            DrawToggleCard(m_cvHdc, px, cy, halfW, L"Прогресс трека снизу", L"Тонкая полоска под песней", m_state.notchShowMusicBar, SettingsAction::ToggleNotchMusicBar, m_hitCount, acR, acG, acB);
            DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Точка CapsLock", L"Янтарный индикатор при CAPS", m_state.notchShowCapsDot, SettingsAction::ToggleNotchCapsDot, m_hitCount, acR, acG, acB);
            cy += static_cast<int>(51 * s);
            DrawToggleCard(m_cvHdc, px, cy, halfW, L"Индикатор зарядки", L"Зелёный пульс при питании", m_state.notchChargeGlow, SettingsAction::ToggleNotchChargeGlow, m_hitCount, acR, acG, acB);
            DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Раскрывать наведением", L"Открывать через 0.26 с", m_state.hoverExpandEnabled, SettingsAction::ToggleHoverExpand, m_hitCount, acR, acG, acB);
            cy += static_cast<int>(51 * s);
            DrawToggleCard(m_cvHdc, px, cy, halfW, L"Батарея в баре", L"Зелёный значок справа", m_state.notchShowBattery, SettingsAction::ToggleNotchBattery, m_hitCount, acR, acG, acB);
            DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Пипетка в баре", L"Быстрый захват цвета", m_state.notchShowColorBtn, SettingsAction::ToggleNotchColor, m_hitCount, acR, acG, acB);
            cy += static_cast<int>(51 * s);
            DrawToggleCard(m_cvHdc, px, cy, halfW, L"Булавка «Поверх окон»", L"Кнопка закрепления справа", m_state.notchShowPinBtn, SettingsAction::ToggleNotchPin, m_hitCount, acR, acG, acB);
            DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Шестерёнка настроек", L"Кнопка настроек в баре", m_state.notchShowGearBtn, SettingsAction::ToggleNotchGear, m_hitCount, acR, acG, acB);
            cy += static_cast<int>(51 * s);
            DrawToggleCard(m_cvHdc, px, cy, cw, L"Значок «Не беспокоить»", L"Иконка луны рядом с часами при активном DND", m_state.notchShowDndBadge, SettingsAction::ToggleNotchDndBadge, m_hitCount, acR, acG, acB);
        }
    } else if (m_tab == 3) {
        // === ПЕРСОНАЖИ: SPOTLIGHT + 5x5 HD CHIBI AVATAR GALLERY (Total Black) ===
        int spotH = static_cast<int>(74 * s);
        uint8_t hR, hG, hB; GetChibiCategoryColor(static_cast<int>(m_state.chibi), hR, hG, hB);
        FillRRect(static_cast<float>(px), static_cast<float>(cy), static_cast<float>(px + cw), static_cast<float>(cy + spotH),
                  13.0f * s, PackARGB(255, 17, 17, 20), PackARGB(255, 14, 14, 17),
                  PackARGB(255, 42, 42, 48), PackARGB(255, 34, 34, 39), 1.0f * s);
        DrawChibiSprite(m_state.chibi, static_cast<float>(px + 42 * s), static_cast<float>(cy + spotH * 0.5f), 58.0f * s, 255);
        DrawTextFit(m_cvHdc, m_fTitle, ChibiEngine::GetChibiDisplayName(m_state.chibi),
                    px + static_cast<int>(84 * s), cy + static_cast<int>(14 * s), px + cw - static_cast<int>(130 * s), cy + static_cast<int>(38 * s),
                    RGB(245, 245, 247), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        wchar_t fBuf[140] = {};
        int compH = m_state.chibiCompanionMinutes / 60;
        int compM = m_state.chibiCompanionMinutes % 60;
        if (fLvl >= 5) {
            swprintf_s(fBuf, L"%s · Ур. 5 (%d XP) · Вместе %dч %02dм", ChibiEngine::GetFriendshipTitle(fLvl), m_state.chibiFriendshipXp, compH, compM);
        } else {
            swprintf_s(fBuf, L"%s · Ур. %d (%d/%d XP) · Вместе %dч %02dм", ChibiEngine::GetFriendshipTitle(fLvl), fLvl, m_state.chibiFriendshipXp, fNext, compH, compM);
        }
        DrawTextFit(m_cvHdc, m_fSmall, fBuf, px + static_cast<int>(84 * s), cy + static_cast<int>(36 * s),
                    px + cw - static_cast<int>(130 * s), cy + static_cast<int>(52 * s), RGB(205, 205, 212), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawTextFit(m_cvHdc, m_fSmall, ChibiEngine::GetFriendshipPerk(fLvl), px + static_cast<int>(84 * s), cy + static_cast<int>(51 * s),
                    px + cw - static_cast<int>(130 * s), cy + static_cast<int>(66 * s), RGB(132, 132, 140), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawControlPill(m_cvHdc, px + cw - static_cast<int>(120 * s), cy + static_cast<int>(21 * s),
                        px + cw - static_cast<int>(12 * s), cy + static_cast<int>(53 * s), L"Случайный", false, m_hoverIdx == m_hitCount, 9.0f * s, hR, hG, hB);
        AddHit(px + cw - static_cast<int>(120 * s), cy + static_cast<int>(21 * s),
               px + cw - static_cast<int>(12 * s), cy + static_cast<int>(53 * s), SettingsAction::RandomChibi);
        cy += spotH + static_cast<int>(8 * s);

        // Segmented toggle: [Герои (25)] | [Питомцы (16)]
        DrawControlPill(m_cvHdc, px, cy, px + halfW, cy + static_cast<int>(26 * s), L"Герои (25)",
                        m_state.companionTabMode == 0, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px, cy, px + halfW, cy + static_cast<int>(26 * s), SettingsAction::SetCompanionTab, 0);
        DrawControlPill(m_cvHdc, px + halfW + gap, cy, px + cw, cy + static_cast<int>(26 * s), L"Питомцы (16)",
                        m_state.companionTabMode == 1, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
        AddHit(px + halfW + gap, cy, px + cw, cy + static_cast<int>(26 * s), SettingsAction::SetCompanionTab, 1);
        cy += static_cast<int>(34 * s);

        bool showPets = (m_state.companionTabMode == 1);
        int startIdx = showPets ? kHeroCount : 0;
        int totalCnt = showPets ? kPetCount : kHeroCount;
        int cols = showPets ? 4 : 5, cg = static_cast<int>(6 * s);
        int bW = (cw - cg * (cols - 1)) / cols;
        int bH = showPets ? static_cast<int>(68 * s) : static_cast<int>(56 * s);
        for (int li = 0; li < totalCnt; ++li) {
            int ci = startIdx + li;
            int r = li / cols, c = li % cols;
            int x0 = px + c * (bW + cg), y0 = cy + r * (bH + cg);
            auto ct = static_cast<ChibiType>(ci);
            bool act = (m_state.chibi == ct);
            bool hov = (m_hoverIdx == m_hitCount);
            FillRRect(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x0 + bW), static_cast<float>(y0 + bH),
                      11.0f * s,
                      act ? PackARGB(255, 28, 28, 33) : (hov ? PackARGB(255, 22, 22, 26) : PackARGB(255, 16, 16, 19)),
                      act ? PackARGB(255, 22, 22, 26) : PackARGB(255, 14, 14, 17),
                      act ? PackARGB(255, 232, 234, 240) : (hov ? PackARGB(255, 72, 72, 82) : PackARGB(255, 36, 36, 41)),
                      act ? PackARGB(255, 200, 202, 210) : PackARGB(255, 30, 30, 34), act ? 1.4f * s : 1.0f * s);
            DrawChibiSprite(ct, static_cast<float>(x0 + bW * 0.5f), static_cast<float>(y0 + (showPets ? 26 : 21) * s), (showPets ? 44.0f : 36.0f) * s, 255);
            DrawTextFit(m_cvHdc, m_fSmall, ChibiEngine::GetChibiDisplayName(ct),
                        x0 + 3, y0 + static_cast<int>((showPets ? 48 : 39) * s), x0 + bW - 3, y0 + bH - 2,
                        act ? RGB(245, 245, 247) : RGB(154, 154, 162), DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            AddHit(x0, y0, x0 + bW, y0 + bH, SettingsAction::SetChibi, ci);
        }
        cy += ((totalCnt + cols - 1) / cols) * (bH + cg) + static_cast<int>(8 * s);

        int ah = static_cast<int>(36 * s);
        int t3W = (cw - gap * 2) / 3;
        DrawControlPill(m_cvHdc, px, cy, px + t3W, cy + ah, m_isPerched ? L"Вернуть на остров" : L"Посадить на окно", m_isPerched, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px, cy, px + t3W, cy + ah, SettingsAction::TogglePerch);
        DrawControlPill(m_cvHdc, px + t3W + gap, cy, px + t3W * 2 + gap, cy + ah, m_state.cursorHugEnabled ? L"Обнимашки: вкл" : L"Обнимашки: выкл", m_state.cursorHugEnabled, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px + t3W + gap, cy, px + t3W * 2 + gap, cy + ah, SettingsAction::ToggleCursorHug);
        DrawControlPill(m_cvHdc, px + (t3W + gap) * 2, cy, px + cw, cy + ah, L"Дуэт с напарником", false, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px + (t3W + gap) * 2, cy, px + cw, cy + ah, SettingsAction::TriggerGuest);
    } else if (m_tab == 4) {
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
                      12.0f * s, PackARGB(255, 17, 17, 20), PackARGB(255, 14, 14, 17), PackARGB(255, 38, 38, 43), PackARGB(255, 32, 32, 36), 1.0f * s);
            DrawTextFit(m_cvHdc, m_fSmall, L"Словарь пока пуст — печатайте с включённым Т9, и программа запомнит ваши слова автоматически.",
                        px + 16, cy, px + cw - 16, cy + static_cast<int>(62 * s), RGB(132, 132, 140), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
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
                  12.0f * s, PackARGB(255, 17, 17, 20), PackARGB(255, 14, 14, 17), PackARGB(255, 38, 38, 43), PackARGB(255, 32, 32, 36), 1.0f * s);
        DrawTextFit(m_cvHdc, m_fSmall,
                    L"• Клик по слову выше удаляет его из словаря. Файл: %LOCALAPPDATA%\\DesktopSnow\\t9_words.txt\n"
                    L"• Сокращения хранятся в формате: слово[TAB]замена (удобно править в Блокноте).\n"
                    L"• Пробел чинит опечатки, жи/ши, ча/ща, ghbdtn→привет, CapsLock, ставит запятые и « — ».",
                    px + 16, cy + 12, px + cw - 16, cy + ih - 8, RGB(148, 148, 156), DT_LEFT | DT_WORDBREAK);
    } else if (m_tab == 5) {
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
        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Курс USD/RUB", L"Автообновление ЦБ РФ раз в день", m_state.showUptimeCurrency, SettingsAction::ToggleUptimeCurrency, m_hitCount, acR, acG, acB);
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
        cy += bh + static_cast<int>(12 * s);
        int qh2 = static_cast<int>(34 * s);
        DrawControlPill(m_cvHdc, px, cy, px + tW, cy + qh2, L"Очистить корзину", false, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px, cy, px + tW, cy + qh2, SettingsAction::EmptyTrash);
        DrawControlPill(m_cvHdc, px + tW + gap, cy, px + tW * 2 + gap, cy + qh2, L"Иконки стола", false, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px + tW + gap, cy, px + tW * 2 + gap, cy + qh2, SettingsAction::ToggleDesktopIcons);
        DrawControlPill(m_cvHdc, px + (tW + gap) * 2, cy, px + cw, cy + qh2, L"Заблокировать ПК", false, m_hoverIdx == m_hitCount, 9.0f * s, 214, 88, 106, true);
        AddHit(px + (tW + gap) * 2, cy, px + cw, cy + qh2, SettingsAction::LockPc);
        if (m_updateStatus[0]) {
            DrawTextFit(m_cvHdc, m_fSmall, m_updateStatus, px, cy + qh2 + static_cast<int>(10 * s), px + cw, cy + qh2 + static_cast<int>(30 * s), RGB(acR, acG, acB), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    } else if (m_tab == 6) {
        // === WINDOWS 11 24H2: НАТИВНОЕ ЖИДКОЕ СТЕКЛО + ЖИВОЙ СТАТУС WINDHAWK (БЕЗ ДОП. БАРА!) ===
        WinThemeState ws = WinTheme::ReadState();
        ws.accentPreset = m_state.winAccentPreset;
        WindhawkStatus wh = WinTheme::ReadWindhawkStatus();

        // Top: Native Win11 Liquid Glass preset & reset
        int topBh = static_cast<int>(34 * s);
        DrawControlPill(m_cvHdc, px, cy, px + halfW, cy + topBh, L"Применить нативный пресет стекла", true, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px, cy, px + halfW, cy + topBh, SettingsAction::WinApplyIosPreset);
        DrawControlPill(m_cvHdc, px + halfW + gap, cy, px + cw, cy + topBh, L"Вернуть стандарт Windows", false, m_hoverIdx == m_hitCount, 10.0f * s, acR, acG, acB);
        AddHit(px + halfW + gap, cy, px + cw, cy + topBh, SettingsAction::WinResetDefaults);
        cy += topBh + static_cast<int>(10 * s);

        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Прозрачность Windows", L"Акрил и Mica в Пуск и Настройках", ws.transparencyOn, SettingsAction::WinToggleTransparency, m_hitCount, acR, acG, acB);
        DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Тёмные приложения", L"Проводник, Настройки и софт", ws.appsDark, SettingsAction::WinToggleAppsDark, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(51 * s);
        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Тёмная система и Пуск", L"Тёмный хром, трей и панели", ws.systemDark, SettingsAction::WinToggleSystemDark, m_hitCount, acR, acG, acB);
        DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Акцент на заголовках", L"Окрашивать рамки и верх окон", ws.titlebarAccent, SettingsAction::WinToggleTitlebarAccent, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(51 * s);
        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Иконки панели по центру", L"Симметрия как в macOS", ws.taskbarCenter, SettingsAction::WinToggleTaskbarCenter, m_hitCount, acR, acG, acB);
        DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Чистая панель задач", L"Скрыть поиск, виджеты и Task View", ws.taskbarMinimal, SettingsAction::WinToggleTaskbarMinimal, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(51 * s);
        DrawToggleCard(m_cvHdc, px, cy, halfW, L"Автоскрытие панели задач", L"Прятать родную панель у края", ws.taskbarAutoHide, SettingsAction::WinToggleTaskbarAutoHide, m_hitCount, acR, acG, acB);
        DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Плавные анимации окон", L"Сворачивание и раскрытие", ws.winAnimations, SettingsAction::WinToggleAnimations, m_hitCount, acR, acG, acB);
        cy += static_cast<int>(52 * s);

        // Compact 4x2 Accent Colors
        int acW = (cw - gap * 3) / 4, acH = static_cast<int>(26 * s);
        for (int i = 0; i < kWinAccentCount; ++i) {
            int r = i / 4, c = i % 4;
            int x0 = px + c * (acW + gap), y0 = cy + r * (acH + static_cast<int>(5 * s));
            bool active = (ws.accentPreset == i);
            bool hov = (m_hoverIdx == m_hitCount);
            uint8_t ar, ag, ab; WinTheme::GetAccentRgb(i, ar, ag, ab);
            FillRRect(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x0 + acW), static_cast<float>(y0 + acH),
                      8.0f * s, active ? PackARGB(255, 36, 36, 44) : (hov ? PackARGB(255, 24, 24, 30) : PackARGB(255, 16, 16, 20)),
                      active ? PackARGB(255, 28, 28, 36) : PackARGB(255, 14, 14, 18),
                      active ? PackARGB(255, ar, ag, ab) : PackARGB(255, 42, 42, 48),
                      active ? PackARGB(255, ar, ag, ab) : PackARGB(255, 36, 36, 42), active ? 1.4f * s : 1.0f * s);
            DrawAAEl(static_cast<float>(x0 + 14 * s), static_cast<float>(y0 + acH * 0.5f), 4.6f * s, 4.6f * s, ar, ag, ab, 255);
            DrawTextFit(m_cvHdc, m_fSmall, WinTheme::GetAccentName(i), x0 + static_cast<int>(24 * s), y0, x0 + acW - 6, y0 + acH,
                        active ? RGB(248, 248, 252) : RGB(178, 180, 190), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            AddHit(x0, y0, x0 + acW, y0 + acH, SettingsAction::WinSetAccentPreset, i);
        }
        cy += acH * 2 + static_cast<int>(14 * s);

        // Live Windhawk XAML Liquid Glass panel (honest Win11 24H2 Build 26100 integration!)
        int boxH = static_cast<int>(94 * s);
        FillRRect(static_cast<float>(px), static_cast<float>(cy), static_cast<float>(px + cw), static_cast<float>(cy + boxH),
                  12.0f * s, PackARGB(255, 16, 18, 24), PackARGB(255, 13, 15, 20),
                  wh.appInstalled ? PackARGB(255, 58, 128, 96) : PackARGB(255, 52, 54, 64),
                  wh.appInstalled ? PackARGB(255, 44, 96, 72) : PackARGB(255, 40, 42, 50), 1.0f * s);
        wchar_t whHdr[112] = {};
        swprintf_s(whHdr, L"Глубокий XAML-тюнинг Windows 11 24H2 (Windhawk: %s)",
                   wh.appInstalled ? L"обнаружен" : L"не найден");
        DrawTextFit(m_cvHdc, m_fBtn, whHdr, px + 14, cy + 8, px + cw - 14, cy + static_cast<int>(26 * s),
                    wh.appInstalled ? RGB(132, 232, 178) : RGB(222, 186, 128), DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        struct WhRow { const wchar_t* name; const WindhawkModStatus* st; };
        const WhRow rows[6] = {
            { L"Панель задач", &wh.taskbar },
            { L"Меню «Пуск»",  &wh.startMenu },
            { L"Проводник",    &wh.explorer },
            { L"Уведомления",  &wh.notifCenter },
            { L"Док-анимация", &wh.dockAnim },
            { L"Анимации окон",&wh.winAnim }
        };
        int rw = (cw - 28 - gap * 2) / 3;
        for (int i = 0; i < 6; ++i) {
            int r = i / 3, c = i % 3;
            int rx0 = px + 14 + c * (rw + gap), ry0 = cy + static_cast<int>((30 + r * 22) * s);
            bool ok = rows[i].st->installed;
            DrawAAEl(static_cast<float>(rx0 + 5 * s), static_cast<float>(ry0 + 9 * s), 3.6f * s, 3.6f * s,
                     ok ? 78 : 112, ok ? 226 : 116, ok ? 148 : 132, 255);
            wchar_t txt[80] = {};
            swprintf_s(txt, L"%s: %s", rows[i].name, ok ? rows[i].st->theme : L"нет");
            DrawTextFit(m_cvHdc, m_fSmall, txt, rx0 + static_cast<int>(14 * s), ry0, rx0 + rw, ry0 + static_cast<int>(18 * s),
                        ok ? RGB(228, 232, 240) : RGB(122, 126, 138), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        DrawTextFit(m_cvHdc, m_fSmall,
                    L"В Win11 24H2 панель задач и Пуск — это XAML: прозрачность безопасно включается через Windhawk без патча системных файлов.",
                    px + 14, cy + boxH - static_cast<int>(20 * s), px + cw - 14, cy + boxH - 4,
                    RGB(132, 136, 148), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        cy += boxH + static_cast<int>(10 * s);

        int bh = static_cast<int>(33 * s), t3 = (cw - gap * 2) / 3;
        DrawControlPill(m_cvHdc, px, cy, px + t3, cy + bh, wh.appInstalled ? L"Открыть Windhawk" : L"Скачать Windhawk", true, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px, cy, px + t3, cy + bh, SettingsAction::WinOpenWindhawk);
        DrawControlPill(m_cvHdc, px + t3 + gap, cy, px + t3 * 2 + gap, cy + bh, L"Скопировать пресет", false, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px + t3 + gap, cy, px + t3 * 2 + gap, cy + bh, SettingsAction::WinCopyWindhawkGuide);
        DrawControlPill(m_cvHdc, px + (t3 + gap) * 2, cy, px + cw, cy + bh, L"Перезапустить Explorer", false, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px + (t3 + gap) * 2, cy, px + cw, cy + bh, SettingsAction::WinRestartExplorer);
        cy += bh + static_cast<int>(8 * s);
        DrawControlPill(m_cvHdc, px, cy, px + halfW, cy + static_cast<int>(30 * s), L"Быстрые меню: 60 мс", ws.fastMenus, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px, cy, px + halfW, cy + static_cast<int>(30 * s), SettingsAction::WinToggleFastMenus);
        DrawControlPill(m_cvHdc, px + halfW + gap, cy, px + cw, cy + static_cast<int>(30 * s), L"Цвета Windows (Параметры)", false, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px + halfW + gap, cy, px + cw, cy + static_cast<int>(30 * s), SettingsAction::WinOpenColorsSettings);
        if (m_updateStatus[0]) {
            DrawTextFit(m_cvHdc, m_fSmall, m_updateStatus, px, cy + static_cast<int>(34 * s), px + cw, cy + static_cast<int>(52 * s), RGB(acR, acG, acB), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    } else if (m_tab == 7) {
        // === ОБОИ MAC OS (16 PROCEDURAL LAYERED LIQUID-GLASS WALLPAPERS) ===
        int barH = static_cast<int>(34 * s);
        DrawControlPill(m_cvHdc, px, cy, px + static_cast<int>(108 * s), cy + barH, L"Тёмные (8)",
                        m_state.wallDarkMode, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px, cy, px + static_cast<int>(108 * s), cy + barH, SettingsAction::WallToggleDarkMode, 1);
        DrawControlPill(m_cvHdc, px + static_cast<int>(116 * s), cy, px + static_cast<int>(224 * s), cy + barH, L"Светлые (8)",
                        !m_state.wallDarkMode, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px + static_cast<int>(116 * s), cy, px + static_cast<int>(224 * s), cy + barH, SettingsAction::WallToggleDarkMode, 0);
        DrawControlPill(m_cvHdc, px + static_cast<int>(240 * s), cy, px + cw, cy + barH,
                        m_state.wallAutoSeason ? L"Автосмена по сезону: вкл" : L"Автосмена по сезону: выкл",
                        m_state.wallAutoSeason, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px + static_cast<int>(240 * s), cy, px + cw, cy + barH, SettingsAction::WallToggleAutoSeason);
        cy += barH + static_cast<int>(12 * s);

        // 4x2 live rendered macOS wallpaper gallery!
        int wCols = 4, wg = static_cast<int>(9 * s);
        int cardW = (cw - wg * (wCols - 1)) / wCols;
        int cardH = static_cast<int>(156 * s);
        int thumbH = static_cast<int>(102 * s);
        for (int i = 0; i < kMacWallpaperCount; ++i) {
            int r = i / wCols, c = i % wCols;
            int x0 = px + c * (cardW + wg), y0 = cy + r * (cardH + wg);
            bool act = (m_state.wallCurrentIdx == i);
            bool hov = (m_hoverIdx == m_hitCount);
            FillRRect(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x0 + cardW), static_cast<float>(y0 + cardH),
                      12.0f * s,
                      act ? PackARGB(255, 28, 28, 36) : (hov ? PackARGB(255, 24, 24, 30) : PackARGB(255, 16, 16, 20)),
                      act ? PackARGB(255, 20, 20, 26) : PackARGB(255, 13, 13, 17),
                      act ? PackARGB(255, 232, 238, 248) : (hov ? PackARGB(255, 86, 88, 102) : PackARGB(255, 38, 38, 44)),
                      act ? PackARGB(255, 198, 206, 224) : PackARGB(255, 32, 32, 38), act ? 1.5f * s : 1.0f * s);
            DrawWallpaperThumb(i, m_state.wallDarkMode, x0 + 6, y0 + 6, x0 + cardW - 6, y0 + 6 + thumbH, act, hov, acR, acG, acB);
            DrawTextFit(m_cvHdc, m_fBtn, WinTheme::GetWallpaperName(i), x0 + 8, y0 + thumbH + 9, x0 + cardW - 8, y0 + thumbH + 27,
                        act ? RGB(248, 248, 252) : RGB(218, 220, 228), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            DrawTextFit(m_cvHdc, m_fSmall, WinTheme::GetWallpaperDesc(i), x0 + 8, y0 + thumbH + 26, x0 + cardW - 8, y0 + cardH - 6,
                        RGB(132, 134, 144), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            AddHit(x0, y0, x0 + cardW, y0 + cardH, SettingsAction::WallApply, i);
        }
        cy += 2 * cardH + wg + static_cast<int>(16 * s);

        int bh = static_cast<int>(36 * s);
        DrawControlPill(m_cvHdc, px, cy, px + halfW, cy + bh, L"Вернуть мои прежние обои", false, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px, cy, px + halfW, cy + bh, SettingsAction::WallRestoreOriginal);
        DrawControlPill(m_cvHdc, px + halfW + gap, cy, px + cw, cy + bh, L"Открыть папку сохранённых обоев", true, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
        AddHit(px + halfW + gap, cy, px + cw, cy + bh, SettingsAction::WallOpenFolder);
        if (m_updateStatus[0]) {
            DrawTextFit(m_cvHdc, m_fSmall, m_updateStatus, px, cy + bh + static_cast<int>(8 * s), px + cw, cy + bh + static_cast<int>(26 * s), RGB(acR, acG, acB), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    } else if (m_tab == 8) {
        // === ВИДЖЕТЫ (14) + БЛОКИРОВКА + ВНЕШНЯЯ И ВНУТРЕННЯЯ КАСТОМИЗАЦИЯ + 5-СТРОЧНОЕ КАРАОКЕ ===
        const wchar_t* wSub[4] = { L"Набор (14)", L"Внешний вид", L"Внутри виджетов", L"Караоке" };
        int sbW = (cw - gap * 3) / 4;
        for (int i = 0; i < 4; ++i) {
            int x0 = px + i * (sbW + gap);
            DrawControlPill(m_cvHdc, x0, cy, x0 + sbW, cy + static_cast<int>(29 * s), wSub[i],
                            m_widgetSubTab == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
            AddHit(x0, cy, x0 + sbW, cy + static_cast<int>(29 * s), SettingsAction::SetWidgetSubTab, i);
        }
        cy += static_cast<int>(39 * s);

        if (m_widgetSubTab == 0) {
            DrawToggleCard(m_cvHdc, px, cy, halfW, L"Показывать виджеты", L"За окнами · позиции сохраняются", m_state.widgetsEnabled, SettingsAction::ToggleWidgets, m_hitCount, acR, acG, acB);
            DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Заблокировать позиции", L"Нельзя случайно сдвинуть мышкой", m_state.widgetsLocked, SettingsAction::ToggleWidgetsLock, m_hitCount, acR, acG, acB);
            cy += static_cast<int>(60 * s);

            DrawTextFit(m_cvHdc, m_fSmall, L"Выберите нужные виджеты (клик включает/выключает любой по отдельности)", px, cy, px + cw, cy + static_cast<int>(18 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            cy += static_cast<int>(23 * s);
            int w4 = (cw - gap * 3) / 4;
            for (int i = 0; i < kWidgetCount; ++i) {
                int r = i / 4, c = i % 4;
                int x0 = px + c * (w4 + gap), y0 = cy + r * static_cast<int>(40 * s);
                bool on = (m_state.widgetMask & (1u << i)) != 0;
                DrawControlPill(m_cvHdc, x0, y0, x0 + w4, y0 + static_cast<int>(33 * s),
                                DesktopWidgets::GetWidgetName(i), on, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
                AddHit(x0, y0, x0 + w4, y0 + static_cast<int>(33 * s), SettingsAction::ToggleWidgetItem, i);
            }
            cy += 4 * static_cast<int>(40 * s) + static_cast<int>(18 * s);
            int t3 = (cw - gap * 2) / 3, bh = static_cast<int>(36 * s);
            DrawControlPill(m_cvHdc, px, cy, px + t3, cy + bh, L"Включить все (14)", false, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
            AddHit(px, cy, px + t3, cy + bh, SettingsAction::WidgetsEnableAll, 1);
            DrawControlPill(m_cvHdc, px + t3 + gap, cy, px + t3 * 2 + gap, cy + bh, L"Выключить все", false, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
            AddHit(px + t3 + gap, cy, px + t3 * 2 + gap, cy + bh, SettingsAction::WidgetsEnableAll, 0);
            DrawControlPill(m_cvHdc, px + (t3 + gap) * 2, cy, px + cw, cy + bh, L"Сбросить позиции", true, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
            AddHit(px + (t3 + gap) * 2, cy, px + cw, cy + bh, SettingsAction::WidgetsResetPos);
        } else if (m_widgetSubTab == 1) {
            DrawTextFit(m_cvHdc, m_fSmall, L"Материал карточек (8 стилей: Liquid Glass, Porcelain, OLED)", px, cy, px + cw, cy + static_cast<int>(16 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            cy += static_cast<int>(20 * s);
            int m4 = (cw - gap * 3) / 4;
            for (int i = 0; i < 8; ++i) {
                int r = i / 4, c = i % 4;
                int x0 = px + c * (m4 + gap), y0 = cy + r * static_cast<int>(34 * s);
                DrawControlPill(m_cvHdc, x0, y0, x0 + m4, y0 + static_cast<int>(28 * s),
                                DesktopWidgets::GetMaterialName(i), m_state.widgetMaterial == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x0, y0, x0 + m4, y0 + static_cast<int>(28 * s), SettingsAction::SetWidgetMaterial, i);
            }
            cy += static_cast<int>(76 * s);

            DrawTextFit(m_cvHdc, m_fSmall, L"Акцент LED-матрицы, колец и индикаторов", px, cy, px + cw, cy + static_cast<int>(16 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            cy += static_cast<int>(20 * s);
            int a6 = (cw - gap * 5) / 6;
            for (int i = 0; i < 6; ++i) {
                int x0 = px + i * (a6 + gap);
                DrawControlPill(m_cvHdc, x0, cy, x0 + a6, cy + static_cast<int>(28 * s),
                                DesktopWidgets::GetAccentName(i), m_state.widgetAccentPreset == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x0, cy, x0 + a6, cy + static_cast<int>(28 * s), SettingsAction::SetWidgetAccent, i);
            }
            cy += static_cast<int>(38 * s);

            auto segW = [&](const wchar_t* lbl, const wchar_t* const* opts, const int* vals, int n, int cur, SettingsAction act) {
                DrawTextFit(m_cvHdc, m_fSmall, lbl, px, cy, px + cw, cy + static_cast<int>(15 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                cy += static_cast<int>(18 * s);
                int bw = (cw - gap * (n - 1)) / n;
                for (int i = 0; i < n; ++i) {
                    int x0 = px + i * (bw + gap);
                    DrawControlPill(m_cvHdc, x0, cy, x0 + bw, cy + static_cast<int>(28 * s), opts[i], cur == vals[i], m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                    AddHit(x0, cy, x0 + bw, cy + static_cast<int>(28 * s), act, vals[i]);
                }
                cy += static_cast<int>(36 * s);
            };
            const wchar_t* szL[3] = { L"Компакт (85%)", L"Стандарт (100%)", L"Крупный (120%)" };
            const int szV[3] = { 85, 100, 120 };
            segW(L"Размер карточек", szL, szV, 3, m_state.widgetSizePct, SettingsAction::SetWidgetSize);
            const wchar_t* opL[4] = { L"40% Лёгкий", L"65% Стекло", L"85% Насыщ.", L"100% Плотный" };
            const int opV[4] = { 40, 65, 85, 100 };
            segW(L"Непрозрачность фона", opL, opV, 4, m_state.widgetOpacityPct, SettingsAction::SetWidgetOpacity);
            const wchar_t* crL[3] = { L"Чёткие (8 px)", L"Скругл. (18 px)", L"Мягкие (28 px)" };
            const int crV[3] = { 0, 1, 2 };
            segW(L"Скругление углов (адаптивные отступы!)", crL, crV, 3, m_state.widgetCornerStyle, SettingsAction::SetWidgetCorner);
            const wchar_t* pdL[3] = { L"Плотнее", L"Баланс", L"Просторно" };
            segW(L"Внутренние отступы", pdL, crV, 3, m_state.widgetPaddingMode, SettingsAction::SetWidgetPaddingMode);

            const wchar_t* shL[3] = { L"Без тени", L"Мягкая", L"Глубокая" };
            const wchar_t* brL[3] = { L"Без конт.", L"Тонкий", L"Яркий" };
            int b3 = (halfW - gap * 2) / 3;
            for (int i = 0; i < 3; ++i) {
                int x0 = px + i * (b3 + gap);
                DrawControlPill(m_cvHdc, x0, cy, x0 + b3, cy + static_cast<int>(28 * s), shL[i], m_state.widgetShadow == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x0, cy, x0 + b3, cy + static_cast<int>(28 * s), SettingsAction::SetWidgetShadow, i);
                int x1 = px + halfW + gap + i * (b3 + gap);
                DrawControlPill(m_cvHdc, x1, cy, x1 + b3, cy + static_cast<int>(28 * s), brL[i], m_state.widgetBorder == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x1, cy, x1 + b3, cy + static_cast<int>(28 * s), SettingsAction::SetWidgetBorder, i);
            }
            cy += static_cast<int>(36 * s);
            DrawToggleCard(m_cvHdc, px, cy, cw, L"Световой блик Liquid Glass", L"Верхний зеркальный градиент на стекле и рамке", m_state.widgetShowBorderShine, SettingsAction::ToggleWidgetBorderShine, m_hitCount, acR, acG, acB);
        } else if (m_widgetSubTab == 2) {
            DrawTextFit(m_cvHdc, m_fSmall, L"Шрифт всех виджетов и караоке (чистый рендер)", px, cy, px + cw, cy + static_cast<int>(16 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            cy += static_cast<int>(20 * s);
            int f4 = (cw - gap * 3) / 4;
            for (int i = 0; i < 4; ++i) {
                int x0 = px + i * (f4 + gap);
                DrawControlPill(m_cvHdc, x0, cy, x0 + f4, cy + static_cast<int>(30 * s),
                                DesktopWidgets::GetFontStyleName(i), m_state.widgetFontStyle == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x0, cy, x0 + f4, cy + static_cast<int>(30 * s), SettingsAction::SetWidgetFontStyle, i);
            }
            cy += static_cast<int>(40 * s);

            DrawTextFit(m_cvHdc, m_fSmall, L"Стиль эквалайзера (виджет 16 и панель CPU/GPU)", px, cy, px + halfW, cy + static_cast<int>(16 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            DrawTextFit(m_cvHdc, m_fSmall, L"Стиль пикселей LED-виджетов", px + halfW + gap, cy, px + cw, cy + static_cast<int>(16 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            cy += static_cast<int>(20 * s);
            int e3 = (halfW - gap * 2) / 3;
            for (int i = 0; i < 3; ++i) {
                int x0 = px + i * (e3 + gap);
                DrawControlPill(m_cvHdc, x0, cy, x0 + e3, cy + static_cast<int>(30 * s),
                                DesktopWidgets::GetEqStyleName(i), m_state.widgetEqStyle == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x0, cy, x0 + e3, cy + static_cast<int>(30 * s), SettingsAction::SetWidgetEqStyle, i);
                int x1 = px + halfW + gap + i * (e3 + gap);
                DrawControlPill(m_cvHdc, x1, cy, x1 + e3, cy + static_cast<int>(30 * s),
                                DesktopWidgets::GetDotStyleName(i), m_state.widgetDotStyle == i, m_hoverIdx == m_hitCount, 8.0f * s, acR, acG, acB);
                AddHit(x1, cy, x1 + e3, cy + static_cast<int>(30 * s), SettingsAction::SetWidgetDotStyle, i);
            }
            cy += static_cast<int>(42 * s);

            DrawToggleCard(m_cvHdc, px, cy, halfW, L"Формат часов 24 часа", L"Выкл: 12 ч с AM / PM", m_state.widgetClock24h, SettingsAction::ToggleWidgetClock24h, m_hitCount, acR, acG, acB);
            DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Показывать секунды", L"Секундная стрелка и бейдж на флип-часах", m_state.widgetShowSeconds, SettingsAction::ToggleWidgetSeconds, m_hitCount, acR, acG, acB);
            cy += static_cast<int>(56 * s);
            DrawToggleCard(m_cvHdc, px, cy, halfW, L"Показывать дату", L"В аналоговых и флип-часах", m_state.widgetShowDate, SettingsAction::ToggleWidgetDate, m_hitCount, acR, acG, acB);
            DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Заголовки секций", L"Мелкие подписи сверху карточек", m_state.widgetShowHeader, SettingsAction::ToggleWidgetHeader, m_hitCount, acR, acG, acB);
            cy += static_cast<int>(56 * s);
            DrawToggleCard(m_cvHdc, px, cy, halfW, L"Название города в погоде", L"Сверху карточки погоды", m_state.widgetShowCity, SettingsAction::ToggleWidgetCity, m_hitCount, acR, acG, acB);
            DrawToggleCard(m_cvHdc, px + halfW + gap, cy, halfW, L"Ветер и влажность", L"Нижняя строка в погоде", m_state.widgetShowWeatherExtra, SettingsAction::ToggleWidgetWeatherExtra, m_hitCount, acR, acG, acB);
        } else {
            DrawToggleCard(m_cvHdc, px, cy, cw, L"5-строчное караоке на рабочем столе", L"Показывает 2 прошлые, текущую (крупно) и 2 следующие строки за окнами", m_state.desktopLyricsEnabled, SettingsAction::ToggleDesktopLyrics, m_hitCount, acR, acG, acB);
            cy += static_cast<int>(64 * s);
            DrawTextFit(m_cvHdc, m_fSmall, L"Размер шрифта текста песни", px, cy, px + cw, cy + static_cast<int>(18 * s), RGB(148, 168, 198), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            cy += static_cast<int>(22 * s);
            const wchar_t* lsL[3] = { L"Компактный", L"Стандартный", L"Кинотеатр" };
            int s3 = (cw - gap * 2) / 3;
            for (int i = 0; i < 3; ++i) {
                int x0 = px + i * (s3 + gap);
                DrawControlPill(m_cvHdc, x0, cy, x0 + s3, cy + static_cast<int>(34 * s), lsL[i], m_state.desktopLyricsSize == i, m_hoverIdx == m_hitCount, 9.0f * s, acR, acG, acB);
                AddHit(x0, cy, x0 + s3, cy + static_cast<int>(34 * s), SettingsAction::SetDesktopLyricsSize, i);
            }
            cy += static_cast<int>(54 * s);
            FillRRect(static_cast<float>(px), static_cast<float>(cy), static_cast<float>(px + cw), static_cast<float>(cy + 92 * s),
                      12.0f * s, PackARGB(255, 17, 17, 20), PackARGB(255, 14, 14, 17), PackARGB(255, 38, 38, 43), PackARGB(255, 32, 32, 36), 1.0f * s);
            DrawTextFit(m_cvHdc, m_fSmall,
                        L"• Текст берётся автоматически из SMTC (Spotify / Яндекс Музыка / браузер) и lrclib.net.\n"
                        L"• Если у трека есть синхронный LRC-текст, на столе плавно идут все 5 строк в такт песни.\n"
                        L"• Шрифт караоке синхронизирован с выбором шрифта во вкладке «Внутри виджетов».",
                        px + 16, cy + 12, px + cw - 16, cy + static_cast<int>(84 * s), RGB(154, 156, 166), DT_LEFT | DT_WORDBREAK);
        }
    }

    // Subtle bottom tip inside workspace
    DrawTextFit(m_cvHdc, m_fSmall, L"Издатель: DekSide  ·  Сворачивание скрывает окно в трей  ·  ПКМ — меню",
                px, H - static_cast<int>(30 * s), px + cw, H - static_cast<int>(10 * s), RGB(96, 96, 104),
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
        bool hitSearch = false;
        for (int i = 0; i < m_hitCount; ++i) {
            if (PtInRect(&m_hits[i].rc, pt)) {
                const HitItem hi = m_hits[i];
                if (hi.act == SettingsAction::None && hi.val == 999) {
                    m_searchFocused = true;
                    hitSearch = true;
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (hi.tabSwitch >= 0) {
                    m_searchFocused = false;
                    m_tab = hi.tabSwitch;
                    m_hoverIdx = -1;
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (hi.act == SettingsAction::SetNotchSubTab) {
                    m_searchFocused = false;
                    m_notchSubTab = ClampInt(hi.val, 0, 2);
                    m_hoverIdx = -1;
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (hi.act == SettingsAction::SetWidgetSubTab) {
                    m_searchFocused = false;
                    m_widgetSubTab = ClampInt(hi.val, 0, 3);
                    m_hoverIdx = -1;
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (m_cb && hi.act != SettingsAction::None) {
                    m_searchFocused = false;
                    m_cb(m_cbCtx, hi.act, hi.val);
                }
                return 0;
            }
        }
        if (m_searchFocused && !hitSearch) {
            m_searchFocused = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_CHAR:
        if (m_searchFocused) {
            wchar_t ch = static_cast<wchar_t>(wParam);
            int len = lstrlenW(m_search);
            if (ch == L'\b') {
                if (len > 0) m_search[len - 1] = 0;
            } else if (ch >= 32 && len < 34) {
                m_search[len] = ch;
                m_search[len + 1] = 0;
            }
            // Instant smart jump to matching tab!
            wchar_t low[40] = {};
            lstrcpynW(low, m_search, 40);
            CharLowerBuffW(low, lstrlenW(low));
            auto has = [&](const wchar_t* kw) { return wcsstr(low, kw) != nullptr; };
            if (low[0]) {
                if (has(L"чёлк") || has(L"челк") || has(L"обвод") || has(L"notch") || has(L"рамк") || has(L"ушк") || has(L"секунд") || has(L"дат")) {
                    m_tab = 2;
                    if (has(L"форм") || has(L"выс") || has(L"шир") || has(L"ушк") || has(L"колес")) m_notchSubTab = 1;
                    else if (has(L"секунд") || has(L"дат") || has(L"cpu") || has(L"погод") || has(L"капс") || has(L"батар")) m_notchSubTab = 2;
                    else m_notchSubTab = 0;
                } else if (has(L"питом") || has(L"кот") || has(L"сиб") || has(L"геро") || has(L"панд") || has(L"перс") || has(L"обним")) {
                    m_tab = 3;
                    if (has(L"питом") || has(L"кот") || has(L"сиб") || has(L"панд")) {
                        if (m_cb) m_cb(m_cbCtx, SettingsAction::SetCompanionTab, 1);
                    }
                } else if (has(L"т9") || has(L"t9") || has(L"слов")) {
                    m_tab = 4;
                } else if (has(L"снег") || has(L"сезон") || has(L"зим") || has(L"фигур") || has(L"убор") || has(L"fps")) {
                    m_tab = 0;
                } else if (has(L"остров") || has(L"мат") || has(L"стил") || has(L"эквал") || has(L"тема")) {
                    m_tab = 1;
                } else if (has(L"корзин") || has(L"бэкап") || has(L"обнов") || has(L"проф") || has(L"блок")) {
                    m_tab = 5;
                } else if (has(L"стекл") || has(L"акрил") || has(L"панел") || has(L"задач") || has(L"акцент") || has(L"dock") || has(L"док") || has(L"провод")) {
                    m_tab = 6;
                } else if (has(L"обои") || has(L"macos") || has(L"tahoe") || has(L"аврор") || has(L"фон") || has(L"wall")) {
                    m_tab = 7;
                } else if (has(L"видж") || has(L"жив") || has(L"led") || has(L"глаз") || has(L"серд") || has(L"флип") || has(L"караок") || has(L"текст")) {
                    m_tab = 8;
                }
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;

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
        if (wParam == VK_ESCAPE) {
            if (m_searchFocused && m_search[0]) {
                m_search[0] = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (m_searchFocused) {
                m_searchFocused = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else {
                DestroyWindow(hwnd);
            }
        }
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
