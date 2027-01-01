#include "desktop_widgets.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace ds {

namespace {
constexpr wchar_t kWidgetClass[]   = L"DesktopSnowWidgetWnd";
constexpr wchar_t kLyricsClass[]   = L"DesktopSnowLyricsWnd";
constexpr wchar_t kRegWidgetsKey[] = L"Software\\DekSide\\DesktopSnow\\Widgets";
bool g_wClassesReg = false;

inline uint8_t U8(float v) { return static_cast<uint8_t>(ClampFloat(v, 0.0f, 255.0f)); }

inline uint32_t Premul(uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
    uint32_t pr = (static_cast<uint32_t>(r) * a + 127u) / 255u;
    uint32_t pg = (static_cast<uint32_t>(g) * a + 127u) / 255u;
    uint32_t pb = (static_cast<uint32_t>(b) * a + 127u) / 255u;
    return (static_cast<uint32_t>(a) << 24) | (pr << 16) | (pg << 8) | pb;
}

inline uint32_t BlendOver(uint32_t dst, uint32_t src) {
    uint32_t sa = (src >> 24) & 0xFFu;
    if (sa == 0) return dst;
    if (sa == 255) return src;
    uint32_t ia = 255u - sa;
    uint32_t oa = sa + (((dst >> 24) & 0xFFu) * ia + 127u) / 255u;
    uint32_t r  = ((src >> 16) & 0xFFu) + (((dst >> 16) & 0xFFu) * ia + 127u) / 255u;
    uint32_t g  = ((src >>  8) & 0xFFu) + (((dst >>  8) & 0xFFu) * ia + 127u) / 255u;
    uint32_t b  = ( src        & 0xFFu) + (( dst        & 0xFFu) * ia + 127u) / 255u;
    if (oa > 255) oa = 255;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (oa << 24) | (r << 16) | (g << 8) | b;
}

inline float BoxSdf(float px, float py, float hw, float hh, float r) {
    float qx = fabsf(px) - (hw - r);
    float qy = fabsf(py) - (hh - r);
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    float inside = qx > qy ? qx : qy;
    if (inside > 0.0f) inside = 0.0f;
    return sqrtf(ox * ox + oy * oy) + inside - r;
}

inline float SegDist(float px, float py, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0;
    float l2 = dx * dx + dy * dy;
    float t = l2 > 1e-4f ? ClampFloat(((px - x0) * dx + (py - y0) * dy) / l2, 0.0f, 1.0f) : 0.0f;
    float bx = x0 + t * dx - px, by = y0 + t * dy - py;
    return sqrtf(bx * bx + by * by);
}

void DrawAALinePx(uint32_t* dst, int w, int h, float x0, float y0, float x1, float y1, float halfW, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    int ix0 = ClampInt(static_cast<int>(floorf((x0 < x1 ? x0 : x1) - halfW - 1.5f)), 0, w - 1);
    int ix1 = ClampInt(static_cast<int>(ceilf ((x0 > x1 ? x0 : x1) + halfW + 1.5f)), 0, w - 1);
    int iy0 = ClampInt(static_cast<int>(floorf((y0 < y1 ? y0 : y1) - halfW - 1.5f)), 0, h - 1);
    int iy1 = ClampInt(static_cast<int>(ceilf ((y0 > y1 ? y0 : y1) + halfW + 1.5f)), 0, h - 1);
    for (int y = iy0; y <= iy1; ++y) {
        uint32_t* row = dst + static_cast<size_t>(y) * w;
        for (int x = ix0; x <= ix1; ++x) {
            float d = SegDist(x + 0.5f, y + 0.5f, x0, y0, x1, y1) - halfW;
            if (d > 0.6f) continue;
            uint8_t pa = U8(a * ClampFloat(0.5f - d, 0.0f, 1.0f));
            if (pa > 0) row[x] = BlendOver(row[x], Premul(pa, r, g, b));
        }
    }
}

void DrawAACirclePx(uint32_t* dst, int w, int h, float cx, float cy, float rad, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    int ix0 = ClampInt(static_cast<int>(floorf(cx - rad - 1.5f)), 0, w - 1);
    int ix1 = ClampInt(static_cast<int>(ceilf (cx + rad + 1.5f)), 0, w - 1);
    int iy0 = ClampInt(static_cast<int>(floorf(cy - rad - 1.5f)), 0, h - 1);
    int iy1 = ClampInt(static_cast<int>(ceilf (cy + rad + 1.5f)), 0, h - 1);
    for (int y = iy0; y <= iy1; ++y) {
        float dy = y + 0.5f - cy;
        uint32_t* row = dst + static_cast<size_t>(y) * w;
        for (int x = ix0; x <= ix1; ++x) {
            float dx = x + 0.5f - cx;
            float d = sqrtf(dx * dx + dy * dy) - rad;
            if (d > 0.6f) continue;
            uint8_t pa = U8(a * ClampFloat(0.5f - d, 0.0f, 1.0f));
            if (pa > 0) row[x] = BlendOver(row[x], Premul(pa, r, g, b));
        }
    }
}

void DrawSoftGlowPx(uint32_t* dst, int w, int h, float cx, float cy, float rad, uint8_t r, uint8_t g, uint8_t b, uint8_t maxA) {
    int ix0 = ClampInt(static_cast<int>(floorf(cx - rad)), 0, w - 1);
    int ix1 = ClampInt(static_cast<int>(ceilf (cx + rad)), 0, w - 1);
    int iy0 = ClampInt(static_cast<int>(floorf(cy - rad)), 0, h - 1);
    int iy1 = ClampInt(static_cast<int>(ceilf (cy + rad)), 0, h - 1);
    float invR2 = 1.0f / (rad * rad > 1.0f ? rad * rad : 1.0f);
    for (int y = iy0; y <= iy1; ++y) {
        float dy = y + 0.5f - cy;
        uint32_t* row = dst + static_cast<size_t>(y) * w;
        for (int x = ix0; x <= ix1; ++x) {
            float dx = x + 0.5f - cx;
            float k = 1.0f - (dx * dx + dy * dy) * invR2;
            if (k <= 0.0f) continue;
            uint8_t pa = U8(maxA * k * k);
            if (pa > 0) row[x] = BlendOver(row[x], Premul(pa, r, g, b));
        }
    }
}

void FillRRectPx(uint32_t* dst, int w, int h, float x0, float y0, float x1, float y1, float rad, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    int ix0 = ClampInt(static_cast<int>(floorf(x0 - 1.0f)), 0, w - 1);
    int ix1 = ClampInt(static_cast<int>(ceilf (x1 + 1.0f)), 0, w - 1);
    int iy0 = ClampInt(static_cast<int>(floorf(y0 - 1.0f)), 0, h - 1);
    int iy1 = ClampInt(static_cast<int>(ceilf (y1 + 1.0f)), 0, h - 1);
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    float hw = (x1 - x0) * 0.5f, hh = (y1 - y0) * 0.5f;
    if (rad > hw) rad = hw;
    if (rad > hh) rad = hh;
    for (int y = iy0; y <= iy1; ++y) {
        float py = y + 0.5f - cy;
        uint32_t* row = dst + static_cast<size_t>(y) * w;
        for (int x = ix0; x <= ix1; ++x) {
            float d = BoxSdf(x + 0.5f - cx, py, hw, hh, rad);
            if (d > 0.6f) continue;
            uint8_t pa = U8(a * ClampFloat(0.5f - d, 0.0f, 1.0f));
            if (pa > 0) row[x] = BlendOver(row[x], Premul(pa, r, g, b));
        }
    }
}

void FillTriPx(uint32_t* dst, int w, int h, float ax, float ay, float bx, float by, float cx, float cy, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    float minX = fminf(ax, fminf(bx, cx)), maxX = fmaxf(ax, fmaxf(bx, cx));
    float minY = fminf(ay, fminf(by, cy)), maxY = fmaxf(ay, fmaxf(by, cy));
    int ix0 = ClampInt(static_cast<int>(floorf(minX - 1.0f)), 0, w - 1);
    int ix1 = ClampInt(static_cast<int>(ceilf (maxX + 1.0f)), 0, w - 1);
    int iy0 = ClampInt(static_cast<int>(floorf(minY - 1.0f)), 0, h - 1);
    int iy1 = ClampInt(static_cast<int>(ceilf (maxY + 1.0f)), 0, h - 1);
    float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (fabsf(area) < 1e-4f) return;
    float sgn = area > 0.0f ? 1.0f : -1.0f;
    for (int y = iy0; y <= iy1; ++y) {
        float py = y + 0.5f;
        uint32_t* row = dst + static_cast<size_t>(y) * w;
        for (int x = ix0; x <= ix1; ++x) {
            float px = x + 0.5f;
            float e0 = ((bx - ax) * (py - ay) - (by - ay) * (px - ax)) * sgn;
            float e1 = ((cx - bx) * (py - by) - (cy - by) * (px - bx)) * sgn;
            float e2 = ((ax - cx) * (py - cy) - (ay - cy) * (px - cx)) * sgn;
            if (e0 >= -0.6f && e1 >= -0.6f && e2 >= -0.6f) {
                float d0 = SegDist(px, py, ax, ay, bx, by);
                float d1 = SegDist(px, py, bx, by, cx, cy);
                float d2 = SegDist(px, py, cx, cy, ax, ay);
                bool inside = (e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f);
                float dEdge = fminf(d0, fminf(d1, d2));
                float cov = inside ? ClampFloat(0.5f + dEdge, 0.0f, 1.0f) : ClampFloat(0.5f - dEdge, 0.0f, 1.0f);
                uint8_t pa = U8(a * cov);
                if (pa > 0) row[x] = BlendOver(row[x], Premul(pa, r, g, b));
            }
        }
    }
}

void DrawRingArcPx(uint32_t* dst, int w, int h, float cx, float cy, float rad, float halfW, float frac, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    int ix0 = ClampInt(static_cast<int>(floorf(cx - rad - halfW - 1.5f)), 0, w - 1);
    int ix1 = ClampInt(static_cast<int>(ceilf (cx + rad + halfW + 1.5f)), 0, w - 1);
    int iy0 = ClampInt(static_cast<int>(floorf(cy - rad - halfW - 1.5f)), 0, h - 1);
    int iy1 = ClampInt(static_cast<int>(ceilf (cy + rad + halfW + 1.5f)), 0, h - 1);
    const float kTwoPi = 6.2831853f;
    for (int y = iy0; y <= iy1; ++y) {
        float dy = y + 0.5f - cy;
        uint32_t* row = dst + static_cast<size_t>(y) * w;
        for (int x = ix0; x <= ix1; ++x) {
            float dx = x + 0.5f - cx;
            float dist = sqrtf(dx * dx + dy * dy);
            float d = fabsf(dist - rad) - halfW;
            if (d > 0.6f) continue;
            if (frac < 0.999f) {
                float ang = atan2f(dx, -dy);
                if (ang < 0.0f) ang += kTwoPi;
                if (ang > frac * kTwoPi) continue;
            }
            uint8_t pa = U8(a * ClampFloat(0.5f - d, 0.0f, 1.0f));
            if (pa > 0) row[x] = BlendOver(row[x], Premul(pa, r, g, b));
        }
    }
    // Rounded arc start/end caps for sleek Apple Watch ring aesthetic!
    if (frac > 0.01f && frac < 0.995f) {
        float endA = frac * kTwoPi;
        DrawAACirclePx(dst, w, h, cx, cy - rad, halfW, r, g, b, a);
        DrawAACirclePx(dst, w, h, cx + sinf(endA) * rad, cy - cosf(endA) * rad, halfW, r, g, b, a);
    }
}

void DrawCoverRounded(uint32_t* dst, int w, int h, const uint32_t* src56, float x0, float y0, float sz, float rad) {
    if (!src56 || sz < 4.0f) return;
    float cx = x0 + sz * 0.5f, cy = y0 + sz * 0.5f, hw = sz * 0.5f;
    if (rad > hw) rad = hw;
    int ix0 = ClampInt(static_cast<int>(floorf(x0)), 0, w - 1);
    int ix1 = ClampInt(static_cast<int>(ceilf (x0 + sz)), 0, w - 1);
    int iy0 = ClampInt(static_cast<int>(floorf(y0)), 0, h - 1);
    int iy1 = ClampInt(static_cast<int>(ceilf (y0 + sz)), 0, h - 1);
    float inv = 55.0f / (sz > 1.0f ? sz : 1.0f);
    for (int y = iy0; y <= iy1; ++y) {
        float py = y + 0.5f - cy;
        float v = (y + 0.5f - y0) * inv;
        int sy = ClampInt(static_cast<int>(v), 0, 54);
        float fy = v - sy;
        uint32_t* row = dst + static_cast<size_t>(y) * w;
        for (int x = ix0; x <= ix1; ++x) {
            float d = BoxSdf(x + 0.5f - cx, py, hw, hw, rad);
            if (d > 0.6f) continue;
            float u = (x + 0.5f - x0) * inv;
            int sx = ClampInt(static_cast<int>(u), 0, 54);
            float fx = u - sx;
            const uint32_t* p = src56 + sy * 56 + sx;
            uint32_t c00 = p[0], c10 = p[1], c01 = p[56], c11 = p[57];
            float w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
            auto ch = [&](int sh) -> uint8_t {
                return U8(((c00 >> sh) & 255) * w00 + ((c10 >> sh) & 255) * w10 +
                          ((c01 >> sh) & 255) * w01 + ((c11 >> sh) & 255) * w11);
            };
            uint8_t a = U8(255.0f * ClampFloat(0.5f - d, 0.0f, 1.0f));
            row[x] = BlendOver(row[x], Premul(a, ch(16), ch(8), ch(0)));
        }
    }
}

void DrawBatteryIcon(uint32_t* dst, int w, int h, float x0, float cy, float bw, float bh, int pct, bool charging,
                     uint8_t fr, uint8_t fg, uint8_t fb, uint8_t inkR, uint8_t inkG, uint8_t inkB) {
    float y0 = cy - bh * 0.5f;
    // Outer shell
    FillRRectPx(dst, w, h, x0, y0, x0 + bw, y0 + bh, bh * 0.28f, inkR, inkG, inkB, 70);
    FillRRectPx(dst, w, h, x0 + 1.3f, y0 + 1.3f, x0 + bw - 1.3f, y0 + bh - 1.3f, bh * 0.22f, 12, 14, 18, 130);
    // Terminal nub
    FillRRectPx(dst, w, h, x0 + bw + 1.2f, cy - bh * 0.22f, x0 + bw + 3.4f, cy + bh * 0.22f, 1.2f, inkR, inkG, inkB, 110);
    // Charge fill
    float frac = ClampFloat(static_cast<float>(pct) / 100.0f, 0.06f, 1.0f);
    float pad = 2.6f;
    float fw = (bw - pad * 2.0f) * frac;
    FillRRectPx(dst, w, h, x0 + pad, y0 + pad, x0 + pad + fw, y0 + bh - pad, bh * 0.14f, fr, fg, fb, 240);
    if (charging) {
        float lx = x0 + bw * 0.5f, ly = cy;
        FillTriPx(dst, w, h, lx + 1.2f, ly - bh * 0.34f, lx - 3.6f, ly + 0.6f, lx + 0.8f, ly + 0.6f, 255, 255, 255, 245);
        FillTriPx(dst, w, h, lx - 1.2f, ly + bh * 0.34f, lx + 3.6f, ly - 0.6f, lx - 0.8f, ly - 0.6f, 255, 255, 255, 245);
    }
}

int DaysInMonth(int y, int m) {
    static const int kD[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return kD[ClampInt(m - 1, 0, 11)];
}

int DayOfWeekMon0(int y, int m, int d) {
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    int sun0 = (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
    return (sun0 + 6) % 7;
}

const wchar_t* ResolveWidgetFontFace(int style) {
    switch (style) {
    case 1: return L"Segoe UI";
    case 2: return L"Bahnschrift";
    case 3: return L"Consolas";
    default: return L"Segoe UI Variable Display"; // Gracefully substituted to Segoe UI on older Win10
    }
}

} // namespace

const wchar_t* DesktopWidgets::GetWidgetName(int idx) {
    switch (ClampInt(idx, 0, kWidgetCount - 1)) {
    case W_DOT_EYE:    return L"Глаз LED";
    case W_DOT_HEART:  return L"Сердце LED";
    case W_DOT_SMILE:  return L"Смайл LED";
    case W_DOT_SATURN: return L"Сатурн LED";
    case W_ANALOG_CLK: return L"Аналог. часы";
    case W_FLIP_CLK:   return L"Флип-часы";
    case W_TELEMETRY:  return L"Система CPU/GPU";
    case W_POMODORO:   return L"Таймер 25:00";
    case W_WEATHER:    return L"Погода";
    case W_PLAYER:     return L"Мини-плеер";
    case W_CALENDAR:   return L"Календарь";
    case W_CURRENCY:   return L"Курс USD/RUB";
    case W_EQUALIZER:  return L"Эквалайзер 16";
    default:           return L"Батарея / DND";
    }
}

const wchar_t* DesktopWidgets::GetMaterialName(int idx) {
    switch (ClampInt(idx, 0, 7)) {
    case 0: return L"macOS Liquid";
    case 1: return L"Graphite";
    case 2: return L"OLED";
    case 3: return L"Porcelain";
    case 4: return L"Frost Light";
    case 5: return L"Floating";
    case 6: return L"Glass";
    default: return L"Tint";
    }
}

const wchar_t* DesktopWidgets::GetAccentName(int idx) {
    switch (ClampInt(idx, 0, 5)) {
    case 0: return L"Белый";
    case 1: return L"Циан";
    case 2: return L"Сакура";
    case 3: return L"Изумруд";
    case 4: return L"Янтарь";
    default: return L"Индиго";
    }
}

const wchar_t* DesktopWidgets::GetFontStyleName(int idx) {
    switch (ClampInt(idx, 0, 3)) {
    case 1: return L"Segoe UI";
    case 2: return L"Bahnschrift";
    case 3: return L"Consolas";
    default: return L"SF / Variable";
    }
}

const wchar_t* DesktopWidgets::GetEqStyleName(int idx) {
    switch (ClampInt(idx, 0, 2)) {
    case 1: return L"Точки LED";
    case 2: return L"Волна";
    default: return L"Столбцы";
    }
}

const wchar_t* DesktopWidgets::GetDotStyleName(int idx) {
    switch (ClampInt(idx, 0, 2)) {
    case 1: return L"Пиксель";
    case 2: return L"Свечение";
    default: return L"Точки LED";
    }
}

void DesktopWidgets::GetAccentColor(bool light, uint8_t& r, uint8_t& g, uint8_t& b) const {
    switch (m_opts.accentPreset) {
    case 1: r = 92;  g = 216; b = 255; break;
    case 2: r = 255; g = 132; b = 192; break;
    case 3: r = 72;  g = 228; b = 148; break;
    case 4: r = 255; g = 178; b = 68;  break;
    case 5: r = 138; g = 128; b = 255; break;
    default: r = light ? 28 : 244; g = light ? 30 : 246; b = light ? 38 : 254; break;
    }
}

bool DesktopWidgets::Init(HINSTANCE hInst, int monLeft, int monTop, int monW, int monH, float dpiScale,
                          WidgetMediaCb mediaCb, void* cbCtx) {
    m_hInst = hInst; m_mediaCb = mediaCb; m_cbCtx = cbCtx;
    m_monLeft = monLeft; m_monTop = monTop; m_monW = monW; m_monH = monH;
    m_dpi = dpiScale >= 0.75f ? dpiScale : 1.0f;

    if (!g_wClassesReg) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = WidgetWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kWidgetClass;
        RegisterClassExW(&wc);

        WNDCLASSEXW ly = { sizeof(ly) };
        ly.lpfnWndProc = LyricsWndProc;
        ly.hInstance = hInst;
        ly.lpszClassName = kLyricsClass;
        RegisterClassExW(&ly);
        g_wClassesReg = true;
    }

    RecreateFonts();
    RecreateLyricsFonts();
    ResetPositions();
    LoadWidgetPositions();
    return true;
}

void DesktopWidgets::RecreateFonts() {
    auto kill = [](HFONT& f) { if (f) { DeleteObject(f); f = nullptr; } };
    kill(m_fClockBig); kill(m_fClockMid); kill(m_fTitle); kill(m_fSmall); kill(m_fTiny);

    float s = m_dpi * (static_cast<float>(m_opts.sizePct) / 100.0f);
    const wchar_t* face = ResolveWidgetFontFace(m_opts.fontStyle);
    m_fClockBig = CreateFontW(-static_cast<int>(33 * s), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    m_fClockMid = CreateFontW(-static_cast<int>(23 * s), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    m_fTitle    = CreateFontW(-static_cast<int>(13.5f * s), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    m_fSmall    = CreateFontW(-static_cast<int>(10.8f * s), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    m_fTiny     = CreateFontW(-static_cast<int>(9.4f * s), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
}

void DesktopWidgets::RecreateLyricsFonts() {
    auto kill = [](HFONT& f) { if (f) { DeleteObject(f); f = nullptr; } };
    kill(m_fLyrBig); kill(m_fLyrSub); kill(m_fLyrDim);
    float k = (m_opts.desktopLyricsSize == 0) ? 0.78f : (m_opts.desktopLyricsSize == 2 ? 1.24f : 1.0f);
    const wchar_t* face = ResolveWidgetFontFace(m_opts.fontStyle);
    m_fLyrBig = CreateFontW(-static_cast<int>(42 * k * m_dpi), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    m_fLyrSub = CreateFontW(-static_cast<int>(22 * k * m_dpi), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    m_fLyrDim = CreateFontW(-static_cast<int>(16 * k * m_dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
}

void DesktopWidgets::EnsureScratch(int w, int h) {
    if (m_scratchHdc && m_scratchW >= w && m_scratchH >= h) return;
    int nw = w > m_scratchW ? w : m_scratchW;
    int nh = h > m_scratchH ? h : m_scratchH;
    if (nw < 256) nw = 256;
    if (nh < 128) nh = 128;
    FreeScratch();
    HDC sc = GetDC(nullptr);
    m_scratchHdc = CreateCompatibleDC(sc);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = nw;
    bmi.bmiHeader.biHeight = -nh;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    m_scratchBmp = CreateDIBSection(sc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, sc);
    if (m_scratchBmp && bits) {
        m_scratchOld = static_cast<HBITMAP>(SelectObject(m_scratchHdc, m_scratchBmp));
        m_scratchPx = static_cast<uint32_t*>(bits);
        m_scratchW = nw; m_scratchH = nh;
    }
}

void DesktopWidgets::FreeScratch() {
    if (m_scratchHdc) {
        if (m_scratchOld) { SelectObject(m_scratchHdc, m_scratchOld); m_scratchOld = nullptr; }
        if (m_scratchBmp) { DeleteObject(m_scratchBmp); m_scratchBmp = nullptr; }
        DeleteDC(m_scratchHdc);
        m_scratchHdc = nullptr;
    }
    m_scratchPx = nullptr;
    m_scratchW = m_scratchH = 0;
}

void DesktopWidgets::DrawTextARGB(uint32_t* px, int w, int h, HFONT f, const wchar_t* text, RECT rc,
                                  uint8_t tr, uint8_t tg, uint8_t tb, UINT flags, uint8_t alphaMul) {
    int tw = rc.right - rc.left, th = rc.bottom - rc.top;
    if (tw <= 1 || th <= 1 || !text || !text[0] || !f) return;
    EnsureScratch(tw, th);
    if (!m_scratchHdc || !m_scratchPx) return;
    for (int y = 0; y < th; ++y) {
        memset(m_scratchPx + static_cast<size_t>(y) * m_scratchW, 0, static_cast<size_t>(tw) * 4);
    }
    HFONT of = static_cast<HFONT>(SelectObject(m_scratchHdc, f));
    SetBkMode(m_scratchHdc, TRANSPARENT);
    SetTextColor(m_scratchHdc, RGB(255, 255, 255));
    RECT localRc = { 0, 0, tw, th };
    DrawTextW(m_scratchHdc, text, -1, &localRc, flags);
    GdiFlush();
    SelectObject(m_scratchHdc, of);

    for (int y = 0; y < th; ++y) {
        int dy = rc.top + y;
        if (dy < 0 || dy >= h) continue;
        uint32_t* drow = px + static_cast<size_t>(dy) * w;
        const uint32_t* srow = m_scratchPx + static_cast<size_t>(y) * m_scratchW;
        for (int x = 0; x < tw; ++x) {
            int dx = rc.left + x;
            if (dx < 0 || dx >= w) continue;
            uint32_t sc = srow[x];
            uint32_t lum = (((sc >> 16) & 255u) + ((sc >> 8) & 255u) + (sc & 255u)) / 3u;
            if (lum > 4u) {
                uint8_t a = static_cast<uint8_t>((lum * alphaMul) / 255u);
                if (a > 2) drow[dx] = BlendOver(drow[dx], Premul(a, tr, tg, tb));
            }
        }
    }
}

void DesktopWidgets::Shutdown() {
    SaveWidgetPositions();
    for (int i = 0; i < kWidgetCount; ++i) DestroyWidget(i);
    DestroyLyricsWnd();
    FreeScratch();
    auto kill = [](HFONT& f) { if (f) { DeleteObject(f); f = nullptr; } };
    kill(m_fLyrBig); kill(m_fLyrSub); kill(m_fLyrDim);
    kill(m_fClockBig); kill(m_fClockMid); kill(m_fTitle); kill(m_fSmall); kill(m_fTiny);
}

void DesktopWidgets::OnDisplayMetrics(int monLeft, int monTop, int monW, int monH, float dpiScale) {
    m_monLeft = monLeft; m_monTop = monTop; m_monW = monW; m_monH = monH;
    m_dpi = dpiScale >= 0.75f ? dpiScale : 1.0f;
    RecreateFonts();
    RecreateLyricsFonts();
    m_forceRedraw = true;
}

void DesktopWidgets::ResetPositions() {
    float s = m_dpi;
    int lx = m_monLeft + static_cast<int>(28 * s);
    int rx = m_monLeft + m_monW - static_cast<int>(262 * s);
    int cx = m_monLeft + (m_monW - static_cast<int>(200 * s)) / 2;

    m_items[W_ANALOG_CLK].x = lx;  m_items[W_ANALOG_CLK].y = m_monTop + static_cast<int>(64 * s);
    m_items[W_CALENDAR].x   = lx + static_cast<int>(160 * s); m_items[W_CALENDAR].y = m_monTop + static_cast<int>(64 * s);
    m_items[W_DOT_HEART].x  = lx;  m_items[W_DOT_HEART].y  = m_monTop + static_cast<int>(236 * s);
    m_items[W_DOT_SMILE].x  = lx + static_cast<int>(148 * s); m_items[W_DOT_SMILE].y = m_monTop + static_cast<int>(236 * s);
    m_items[W_WEATHER].x    = lx;  m_items[W_WEATHER].y    = m_monTop + static_cast<int>(382 * s);
    m_items[W_CURRENCY].x   = lx;  m_items[W_CURRENCY].y   = m_monTop + static_cast<int>(502 * s);
    m_items[W_PLAYER].x     = lx;  m_items[W_PLAYER].y     = m_monTop + static_cast<int>(608 * s);

    m_items[W_FLIP_CLK].x   = cx;  m_items[W_FLIP_CLK].y   = m_monTop + static_cast<int>(82 * s);
    m_items[W_EQUALIZER].x  = cx - static_cast<int>(40 * s); m_items[W_EQUALIZER].y = m_monTop + m_monH - static_cast<int>(192 * s);

    m_items[W_DOT_EYE].x    = rx + static_cast<int>(92 * s); m_items[W_DOT_EYE].y = m_monTop + static_cast<int>(64 * s);
    m_items[W_DOT_SATURN].x = rx + static_cast<int>(92 * s); m_items[W_DOT_SATURN].y = m_monTop + static_cast<int>(214 * s);
    m_items[W_TELEMETRY].x  = rx;  m_items[W_TELEMETRY].y  = m_monTop + static_cast<int>(366 * s);
    m_items[W_POMODORO].x   = rx;  m_items[W_POMODORO].y   = m_monTop + static_cast<int>(494 * s);
    m_items[W_BATTERY].x    = rx;  m_items[W_BATTERY].y    = m_monTop + static_cast<int>(608 * s);

    for (int i = 0; i < kWidgetCount; ++i) {
        if (m_items[i].hwnd) SetWindowPos(m_items[i].hwnd, HWND_BOTTOM, m_items[i].x, m_items[i].y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    }
    SaveWidgetPositions();
}

void DesktopWidgets::LoadWidgetPositions() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegWidgetsKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return;
    for (int i = 0; i < kWidgetCount; ++i) {
        wchar_t kx[20] = {}, ky[20] = {};
        swprintf_s(kx, L"X_%d", i);
        swprintf_s(ky, L"Y_%d", i);
        DWORD vx = 0, vy = 0, sx = 4, sy = 4;
        if (RegQueryValueExW(hKey, kx, nullptr, nullptr, reinterpret_cast<BYTE*>(&vx), &sx) == ERROR_SUCCESS &&
            RegQueryValueExW(hKey, ky, nullptr, nullptr, reinterpret_cast<BYTE*>(&vy), &sy) == ERROR_SUCCESS) {
            m_items[i].x = ClampInt(static_cast<int>(vx), m_monLeft, m_monLeft + m_monW - 60);
            m_items[i].y = ClampInt(static_cast<int>(vy), m_monTop, m_monTop + m_monH - 60);
        }
    }
    RegCloseKey(hKey);
}

void DesktopWidgets::SaveWidgetPositions() const {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegWidgetsKey, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) return;
    for (int i = 0; i < kWidgetCount; ++i) {
        wchar_t kx[20] = {}, ky[20] = {};
        swprintf_s(kx, L"X_%d", i);
        swprintf_s(ky, L"Y_%d", i);
        DWORD vx = static_cast<DWORD>(m_items[i].x);
        DWORD vy = static_cast<DWORD>(m_items[i].y);
        RegSetValueExW(hKey, kx, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&vx), 4);
        RegSetValueExW(hKey, ky, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&vy), 4);
    }
    RegCloseKey(hKey);
}

void DesktopWidgets::Configure(const WidgetStyleOptions& opts) {
    bool szChanged = (m_opts.sizePct != opts.sizePct);
    bool fontChanged = (m_opts.fontStyle != opts.fontStyle) || szChanged;
    bool lyrChanged = (m_opts.desktopLyricsSize != opts.desktopLyricsSize) || (m_opts.fontStyle != opts.fontStyle);

    m_opts = opts;
    m_opts.material = ClampInt(m_opts.material, 0, 7);
    m_opts.shadow = ClampInt(m_opts.shadow, 0, 2);
    m_opts.border = ClampInt(m_opts.border, 0, 2);
    m_opts.sizePct = ClampInt(m_opts.sizePct, 75, 135);
    m_opts.opacityPct = ClampInt(m_opts.opacityPct, 30, 100);
    m_opts.cornerStyle = ClampInt(m_opts.cornerStyle, 0, 2);
    m_opts.accentPreset = ClampInt(m_opts.accentPreset, 0, 5);
    m_opts.fontStyle = ClampInt(m_opts.fontStyle, 0, 3);
    m_opts.eqStyle = ClampInt(m_opts.eqStyle, 0, 2);
    m_opts.dotStyle = ClampInt(m_opts.dotStyle, 0, 2);
    m_opts.paddingMode = ClampInt(m_opts.paddingMode, 0, 2);
    m_opts.desktopLyricsSize = ClampInt(m_opts.desktopLyricsSize, 0, 2);

    if (fontChanged) RecreateFonts();
    if (lyrChanged) { RecreateLyricsFonts(); m_lastLyrSig[0] = 0; }
    m_forceRedraw = true;

    for (int i = 0; i < kWidgetCount; ++i) {
        bool want = m_opts.widgetsOn && ((m_opts.mask & (1u << i)) != 0);
        if (szChanged && want) DestroyWidget(i);
        if (want) EnsureWidget(i);
        else DestroyWidget(i);
    }
    if (m_opts.desktopLyricsOn) EnsureLyricsWnd();
    else DestroyLyricsWnd();
}

void DesktopWidgets::EnsureWidget(int idx) {
    WidgetItem& it = m_items[idx];
    if (it.hwnd && it.px) return;
    int bw = 138, bh = 138;
    switch (idx) {
    case W_ANALOG_CLK: bw = 152; bh = 152; break;
    case W_FLIP_CLK:   bw = 204; bh = 104; break;
    case W_TELEMETRY:  bw = 240; bh = 122; break;
    case W_POMODORO:   bw = 236; bh = 102; break;
    case W_WEATHER:    bw = 236; bh = 110; break;
    case W_PLAYER:     bw = 264; bh = 112; break;
    case W_CALENDAR:   bw = 190; bh = 166; break;
    case W_CURRENCY:   bw = 198; bh = 96;  break;
    case W_EQUALIZER:  bw = 276; bh = 102; break;
    case W_BATTERY:    bw = 232; bh = 96;  break;
    default: break;
    }
    float sc = m_dpi * (static_cast<float>(m_opts.sizePct) / 100.0f);
    it.w = static_cast<int>(bw * sc);
    it.h = static_cast<int>(bh * sc);

    HDC scDc = GetDC(nullptr);
    it.hdc = CreateCompatibleDC(scDc);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = it.w;
    bmi.bmiHeader.biHeight = -it.h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    it.bmp = CreateDIBSection(scDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, scDc);
    if (!it.bmp || !bits) return;
    it.oldBmp = static_cast<HBITMAP>(SelectObject(it.hdc, it.bmp));
    it.px = static_cast<uint32_t*>(bits);

    it.hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kWidgetClass, L"", WS_POPUP,
        it.x, it.y, it.w, it.h, nullptr, nullptr, m_hInst, this);
    if (it.hwnd) {
        SetWindowLongPtrW(it.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        SetPropW(it.hwnd, L"WIdx", reinterpret_cast<HANDLE>(static_cast<intptr_t>(idx + 1)));
        SetWindowPos(it.hwnd, HWND_BOTTOM, it.x, it.y, it.w, it.h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

void DesktopWidgets::DestroyWidget(int idx) {
    WidgetItem& it = m_items[idx];
    if (it.hwnd) { DestroyWindow(it.hwnd); it.hwnd = nullptr; }
    if (it.hdc) {
        if (it.oldBmp) { SelectObject(it.hdc, it.oldBmp); it.oldBmp = nullptr; }
        if (it.bmp) { DeleteObject(it.bmp); it.bmp = nullptr; }
        DeleteDC(it.hdc);
        it.hdc = nullptr;
    }
    it.px = nullptr;
}

// Responsive CardRect: guarantees ZERO clipping or overlap for ANY corner radius, shadow depth, padding density, or widget size!
DesktopWidgets::CardRect DesktopWidgets::ComputeCardRect(int w, int h, float s) const {
    CardRect cr = {};
    cr.pad = ((m_opts.shadow == 0) ? 1.5f : (m_opts.shadow == 1 ? 6.0f : 10.0f)) * m_dpi;
    cr.x0 = cr.pad;
    cr.y0 = cr.pad;
    cr.x1 = static_cast<float>(w) - cr.pad;
    cr.y1 = static_cast<float>(h) - cr.pad;
    float cardW = cr.x1 - cr.x0;
    float cardH = cr.y1 - cr.y0;
    float maxR = (cardW < cardH ? cardW : cardH) * 0.44f;
    float rawR = ((m_opts.cornerStyle == 0) ? 8.0f : (m_opts.cornerStyle == 2 ? 28.0f : 18.0f)) * s;
    cr.rad = rawR < maxR ? rawR : maxR;

    float padBase = (m_opts.paddingMode == 0) ? 8.0f : (m_opts.paddingMode == 2 ? 15.0f : 11.5f);
    // Corner safety inset pushes content gracefully inward when Soft(28px) corners are selected!
    float cornerInsetX = cr.rad * 0.28f;
    float cornerInsetY = cr.rad * 0.20f;
    float inX = padBase * s + (cornerInsetX > 2.0f * s ? cornerInsetX : 2.0f * s);
    float inY = (padBase * 0.85f) * s + (cornerInsetY > 1.5f * s ? cornerInsetY : 1.5f * s);

    cr.ix0 = cr.x0 + inX;
    cr.iy0 = cr.y0 + inY;
    cr.ix1 = cr.x1 - inX;
    cr.iy1 = cr.y1 - inY;
    cr.iw = cr.ix1 - cr.ix0;
    cr.ih = cr.iy1 - cr.iy0;
    return cr;
}

void DesktopWidgets::DrawMaterialCard(uint32_t* dst, int w, int h, const CardRect& cr) {
    memset(dst, 0, static_cast<size_t>(w) * h * 4);
    float hw = (cr.x1 - cr.x0) * 0.5f;
    float hh = (cr.y1 - cr.y0) * 0.5f;
    float cx = (cr.x0 + cr.x1) * 0.5f;
    float cy = (cr.y0 + cr.y1) * 0.5f;

    uint8_t br = 24, bg = 28, bb = 38;
    float baseA = 200.0f;
    uint8_t rimR = 220, rimG = 232, rimB = 255, rimA = 140;
    switch (m_opts.material) {
    case 0: br = 24; bg = 28; bb = 40; baseA = 186.0f; rimR = 234; rimG = 242; rimB = 255; rimA = 172; break; // macOS Liquid
    case 1: br = 20; bg = 22; bb = 28; baseA = 234.0f; rimR = 92;  rimG = 98;  rimB = 116; rimA = 152; break; // Graphite
    case 2: br = 0;  bg = 0;  bb = 0;  baseA = 252.0f; rimR = 56;  rimG = 58;  rimB = 68;  rimA = 148; break; // OLED
    case 3: br = 244; bg = 245; bb = 249; baseA = 246.0f; rimR = 255; rimG = 255; rimB = 255; rimA = 228; break; // Porcelain
    case 4: br = 228; bg = 236; bb = 248; baseA = 194.0f; rimR = 255; rimG = 255; rimB = 255; rimA = 216; break; // Frost Light
    case 5: br = 18; bg = 20; bb = 28; baseA = 54.0f;  rimR = 214; rimG = 226; rimB = 245; rimA = 96;  break; // Floating
    case 6: br = 18; bg = 24; bb = 36; baseA = 142.0f; rimR = 200; rimG = 228; rimB = 255; rimA = 162; break; // Glass
    default: br = 20; bg = 38; bb = 62; baseA = 202.0f; rimR = 104; rimG = 208; rimB = 255; rimA = 182; break; // Tint
    }
    float ba = baseA * (static_cast<float>(m_opts.opacityPct) / 100.0f);
    if (m_opts.border == 2) rimA = 236;
    float rimW = (m_opts.border == 0) ? 0.0f : (m_opts.border == 1 ? 1.1f * m_dpi : 1.95f * m_dpi);
    bool isLight = (m_opts.material == 3 || m_opts.material == 4);

    for (int y = 0; y < h; ++y) {
        float py = y + 0.5f - cy;
        float v = py / (hh + 1.0f);
        uint32_t* row = dst + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            float d = BoxSdf(x + 0.5f - cx, py, hw, hh, cr.rad);
            if (d > cr.pad) continue;
            if (d >= 0.5f) {
                if (m_opts.shadow > 0) {
                    float sa = expf(-d * (0.42f / m_dpi)) * (m_opts.shadow == 1 ? 0.25f : 0.42f);
                    if (sa > 0.01f) row[x] = Premul(U8(sa * 255.0f), 0, 0, 0);
                }
                continue;
            }
            float cov = ClampFloat(0.5f - d, 0.0f, 1.0f);
            float r = br, g = bg, b = bb;
            if (m_opts.showBorderShine && (m_opts.material == 0 || m_opts.material == 4 || m_opts.material == 6 || m_opts.material == 7)) {
                float sh = ClampFloat(0.52f - v * 0.62f, 0.0f, 0.72f);
                float k = isLight ? 20.0f : 34.0f;
                r += k * sh; g += k * sh; b += k * sh * 1.18f;
            }
            float outA = ba * cov;
            if (rimW > 0.0f) {
                float rt = ClampFloat((rimW - (-d)) + 0.5f, 0.0f, 1.0f);
                if (rt > 0.01f) {
                    // Brighter top specular rim like real macOS Liquid Glass!
                    float rimBoost = m_opts.showBorderShine ? ClampFloat(1.08f - v * 0.42f, 0.55f, 1.25f) : 1.0f;
                    float effRimA = ClampFloat(rimA * rimBoost, 0.0f, 255.0f);
                    r += (rimR - r) * rt;
                    g += (rimG - g) * rt;
                    b += (rimB - b) * rt;
                    outA = (ba + (effRimA - ba) * rt) * cov;
                }
            }
            row[x] = Premul(U8(outA), U8(r), U8(g), U8(b));
        }
    }
}

void DesktopWidgets::DrawDotCell(uint32_t* dst, int w, int h, float cx, float cy, float cellR,
                                 uint8_t r, uint8_t g, uint8_t b, uint8_t a, bool on) const {
    if (m_opts.dotStyle == 1) {
        FillRRectPx(dst, w, h, cx - cellR, cy - cellR, cx + cellR, cy + cellR, cellR * 0.25f, r, g, b, a);
    } else if (m_opts.dotStyle == 2) {
        if (on) DrawSoftGlowPx(dst, w, h, cx, cy, cellR * 2.1f, r, g, b, static_cast<uint8_t>(a * 0.45f));
        DrawAACirclePx(dst, w, h, cx, cy, cellR * (on ? 0.96f : 0.72f), r, g, b, a);
    } else {
        DrawAACirclePx(dst, w, h, cx, cy, cellR, r, g, b, a);
    }
}

void DesktopWidgets::DrawDotMatrixEye(uint32_t* dst, int w, int h, const CardRect& cr, bool light, float blink, float lookX, float lookY, uint8_t ar, uint8_t ag, uint8_t ab) {
    const int n = 15;
    float side = (cr.iw < cr.ih ? cr.iw : cr.ih);
    float sx0 = (cr.ix0 + cr.ix1 - side) * 0.5f;
    float sy0 = (cr.iy0 + cr.iy1 - side) * 0.5f;
    float step = side / (n - 1);
    float dotR = step * 0.34f;
    float openH = 1.0f - blink * 0.88f;
    for (int gy = 0; gy < n; ++gy) {
        for (int gx = 0; gx < n; ++gx) {
            float nx = (gx - 7.0f) / 6.5f, ny = (gy - 7.0f) / 4.2f;
            float curve = 1.0f - nx * nx;
            bool on = false;
            if (curve > 0.0f) {
                float distE = fminf(fabsf(ny + curve * openH), fabsf(ny - curve * openH));
                if (fabsf(ny) <= curve * openH + 0.25f && distE < 0.30f) on = true;
                float pdx = nx - lookX * 0.35f, pdy = ny - lookY * 0.35f;
                if (openH > 0.35f && (pdx * pdx + pdy * pdy * 0.6f) < 0.14f) on = true;
                if (openH > 0.35f && (pdx * pdx + pdy * pdy * 0.6f) < 0.03f) on = false;
            }
            DrawDotCell(dst, w, h, sx0 + gx * step, sy0 + gy * step, dotR, ar, ag, ab, on ? 245 : (light ? 24 : 20), on);
        }
    }
}

void DesktopWidgets::DrawDotMatrixHeart(uint32_t* dst, int w, int h, const CardRect& cr, bool light, float beat, uint8_t ar, uint8_t ag, uint8_t ab) {
    const int n = 15;
    float side = (cr.iw < cr.ih ? cr.iw : cr.ih);
    float sx0 = (cr.ix0 + cr.ix1 - side) * 0.5f;
    float sy0 = (cr.iy0 + cr.iy1 - side) * 0.5f;
    float step = side / (n - 1);
    float sc = 1.0f + beat * 0.12f;
    float dotR = step * (0.34f + beat * 0.05f);
    for (int gy = 0; gy < n; ++gy) {
        for (int gx = 0; gx < n; ++gx) {
            float x = ((gx - 7.0f) / 5.4f) / sc, y = -((gy - 7.0f) / 5.4f) / sc;
            float t = x * x + y * y - 1.0f;
            bool on = (t * t * t - x * x * y * y * y <= 0.02f);
            DrawDotCell(dst, w, h, sx0 + gx * step, sy0 + gy * step, dotR, ar, ag, ab, on ? 245 : (light ? 22 : 18), on);
        }
    }
}

void DesktopWidgets::DrawDotMatrixSmile(uint32_t* dst, int w, int h, const CardRect& cr, bool light, float bounce, uint8_t ar, uint8_t ag, uint8_t ab) {
    const int n = 15;
    float side = (cr.iw < cr.ih ? cr.iw : cr.ih);
    float sx0 = (cr.ix0 + cr.ix1 - side) * 0.5f;
    float sy0 = (cr.iy0 + cr.iy1 - side) * 0.5f;
    float step = side / (n - 1);
    float dotR = step * 0.34f;
    int offY = (bounce > 0.5f) ? -1 : 0;
    for (int gy = 0; gy < n; ++gy) {
        for (int gx = 0; gx < n; ++gx) {
            int y = gy - offY;
            bool on = (y == 4 && (gx == 3 || gx == 4 || gx == 10 || gx == 11)) ||
                      (y == 5 && (gx == 2 || gx == 5 || gx == 9 || gx == 12)) ||
                      (y == 7 && (gx == 2 || gx == 3 || gx == 11 || gx == 12)) ||
                      (y == 10 && gx >= 5 && gx <= 9) || (y == 9 && (gx == 4 || gx == 10));
            DrawDotCell(dst, w, h, sx0 + gx * step, sy0 + gy * step, dotR, ar, ag, ab, on ? 245 : (light ? 22 : 18), on);
        }
    }
}

void DesktopWidgets::DrawDotMatrixSaturn(uint32_t* dst, int w, int h, const CardRect& cr, bool light, float phase, uint8_t ar, uint8_t ag, uint8_t ab) {
    const int n = 15;
    float side = (cr.iw < cr.ih ? cr.iw : cr.ih);
    float sx0 = (cr.ix0 + cr.ix1 - side) * 0.5f;
    float sy0 = (cr.iy0 + cr.iy1 - side) * 0.5f;
    float step = side / (n - 1);
    float dotR = step * 0.33f;
    float ang = -0.35f + sinf(phase * 0.6f) * 0.14f, ca = cosf(ang), sa = sinf(ang);
    float mx = cosf(phase * 1.4f) * 5.8f, my = sinf(phase * 1.4f) * 1.7f;
    for (int gy = 0; gy < n; ++gy) {
        for (int gx = 0; gx < n; ++gx) {
            float dx = gx - 7.0f, dy = gy - 7.0f, dist = sqrtf(dx * dx + dy * dy);
            float rx = dx * ca - dy * sa, ry = dx * sa + dy * ca;
            float ring = (rx * rx) / 36.0f + (ry * ry) / 4.2f;
            bool on = (dist <= 3.1f) || (ring >= 0.72f && ring <= 1.24f && (dy >= -0.4f || dist > 3.1f));
            float mrx = mx * ca - my * sa, mry = mx * sa + my * ca;
            if ((dx - mrx) * (dx - mrx) + (dy - mry) * (dy - mry) < 1.2f) on = true;
            DrawDotCell(dst, w, h, sx0 + gx * step, sy0 + gy * step, dotR, ar, ag, ab, on ? 245 : (light ? 22 : 18), on);
        }
    }
}

void DesktopWidgets::DrawWeatherGlyph(uint32_t* dst, int w, int h, float cx, float cy, float sz, int wmoCode, bool light) {
    uint8_t cr = light ? 98 : 230, cg = light ? 110 : 238, cb = light ? 132 : 252;
    auto drawSun = [&](float sx, float sy, float r) {
        DrawSoftGlowPx(dst, w, h, sx, sy, r * 2.0f, 255, 198, 62, 68);
        DrawAACirclePx(dst, w, h, sx, sy, r, 255, 212, 82, 245);
        for (int k = 0; k < 8; ++k) {
            float a = k * 0.785398f + m_time * 0.2f;
            DrawAALinePx(dst, w, h, sx + cosf(a) * (r * 1.32f), sy + sinf(a) * (r * 1.32f),
                         sx + cosf(a) * (r * 1.68f), sy + sinf(a) * (r * 1.68f), 1.0f, 255, 218, 102, 225);
        }
    };
    auto drawCloud = [&](float bx, float by, float sc) {
        FillRRectPx(dst, w, h, bx - sc * 0.95f, by - sc * 0.1f, bx + sc * 0.95f, by + sc * 0.56f, sc * 0.32f, cr, cg, cb, 238);
        DrawAACirclePx(dst, w, h, bx - sc * 0.35f, by - sc * 0.18f, sc * 0.44f, cr, cg, cb, 242);
        DrawAACirclePx(dst, w, h, bx + sc * 0.22f, by - sc * 0.26f, sc * 0.52f, cr, cg, cb, 245);
    };

    if (wmoCode == 0 || wmoCode == 1) {
        drawSun(cx, cy, sz * 0.46f);
    } else if (wmoCode == 2) {
        drawSun(cx + sz * 0.26f, cy - sz * 0.26f, sz * 0.32f);
        drawCloud(cx - sz * 0.08f, cy + sz * 0.18f, sz * 0.62f);
    } else if (wmoCode >= 71 && wmoCode <= 86) {
        drawCloud(cx, cy - sz * 0.10f, sz * 0.68f);
        for (int i = -1; i <= 1; ++i) {
            float fx = cx + i * sz * 0.34f, fy = cy + sz * 0.58f + sinf(m_time * 3.0f + i) * 2.0f;
            DrawAACirclePx(dst, w, h, fx, fy, 2.1f, 198, 232, 255, 235);
        }
    } else if (wmoCode >= 51 && wmoCode <= 67) {
        drawCloud(cx, cy - sz * 0.12f, sz * 0.68f);
        for (int i = -1; i <= 1; ++i) {
            float fx = cx + i * sz * 0.34f;
            DrawAALinePx(dst, w, h, fx, cy + sz * 0.38f, fx - 2.0f, cy + sz * 0.72f, 1.15f, 110, 198, 255, 235);
        }
    } else if (wmoCode >= 95) {
        drawCloud(cx, cy - sz * 0.14f, sz * 0.70f);
        FillTriPx(dst, w, h, cx + 2.0f, cy + sz * 0.22f, cx - 5.0f, cy + sz * 0.56f, cx + 1.5f, cy + sz * 0.56f, 255, 224, 92, 245);
        FillTriPx(dst, w, h, cx - 1.5f, cy + sz * 0.90f, cx + 5.0f, cy + sz * 0.52f, cx - 1.5f, cy + sz * 0.52f, 255, 224, 92, 245);
    } else {
        drawCloud(cx, cy + sz * 0.08f, sz * 0.72f);
    }
}

void DesktopWidgets::DrawEqChart(uint32_t* dst, int w, int h, float x0, float y0, float x1, float y1, float s,
                                 uint8_t ar, uint8_t ag, uint8_t ab, uint8_t subR, uint8_t subG, uint8_t subB) {
    float spanW = x1 - x0;
    float spanH = y1 - y0;
    if (spanW < 10.0f || spanH < 6.0f) return;
    float step = spanW / 16.0f;
    if (m_opts.eqStyle == 1) {
        // LED dot matrix columns
        int maxRows = spanH > 36 * s ? 6 : 3;
        float dotR = fminf(step * 0.26f, spanH / (maxRows * 2.8f));
        for (int b = 0; b < 16; ++b) {
            float x = x0 + (b + 0.5f) * step;
            int lit = ClampInt(static_cast<int>(ceilf(m_eqBars[b] * maxRows)), 1, maxRows);
            for (int r = 0; r < maxRows; ++r) {
                float y = y1 - (r + 0.5f) * (spanH / maxRows);
                DrawAACirclePx(dst, w, h, x, y, dotR, r < lit ? ar : subR, r < lit ? ag : subG, r < lit ? ab : subB, r < lit ? 235 : 42);
            }
        }
    } else if (m_opts.eqStyle == 2) {
        // Smooth mirrored waveform
        float midY = (y0 + y1) * 0.5f;
        for (int b = 0; b < 15; ++b) {
            float xa = x0 + (b + 0.5f) * step;
            float xb = x0 + (b + 1.5f) * step;
            float ha = (0.14f + m_eqBars[b] * 0.86f) * spanH * 0.48f;
            float hb = (0.14f + m_eqBars[b + 1] * 0.86f) * spanH * 0.48f;
            DrawAALinePx(dst, w, h, xa, midY - ha, xb, midY - hb, 1.3f * s, ar, ag, ab, 230);
            DrawAALinePx(dst, w, h, xa, midY + ha, xb, midY + hb, 1.1f * s, ar, ag, ab, 145);
        }
    } else {
        // Crisp rounded vertical bars
        float halfW = fminf(step * 0.28f, 3.6f * s);
        for (int b = 0; b < 16; ++b) {
            float x = x0 + (b + 0.5f) * step;
            float bh = (0.14f + m_eqBars[b] * 0.86f) * spanH;
            FillRRectPx(dst, w, h, x - halfW, y1 - bh, x + halfW, y1, halfW, ar, ag, ab, 230);
        }
    }
}

void DesktopWidgets::RenderWidget(int idx, const AudioTelemetry& audio, const HardwareTelemetry& hw, const DesktopWidgetFeed& feed) {
    WidgetItem& it = m_items[idx];
    if (!it.hwnd || !it.px) return;
    bool light = (m_opts.material == 3 || m_opts.material == 4);
    float s = m_dpi * (static_cast<float>(m_opts.sizePct) / 100.0f);
    CardRect cr = ComputeCardRect(it.w, it.h, s);
    DrawMaterialCard(it.px, it.w, it.h, cr);

    uint8_t inkR = light ? 22 : 244, inkG = light ? 24 : 246, inkB = light ? 32 : 254;
    uint8_t subR = light ? 96 : 154, subG = light ? 102 : 160, subB = light ? 116 : 176;
    uint8_t acR, acG, acB; GetAccentColor(light, acR, acG, acB);
    float beat = audio.active ? ClampFloat(audio.bass, 0.0f, 1.0f) : 0.0f;
    SYSTEMTIME st = {}; GetLocalTime(&st);

    if (idx == W_DOT_EYE) {
        POINT cur = {}; GetCursorPos(&cur);
        DrawDotMatrixEye(it.px, it.w, it.h, cr, light, m_blinkVal,
                         ClampFloat((cur.x - (it.x + it.w * 0.5f)) / 420.0f, -1.0f, 1.0f),
                         ClampFloat((cur.y - (it.y + it.h * 0.5f)) / 420.0f, -1.0f, 1.0f), acR, acG, acB);
    } else if (idx == W_DOT_HEART) {
        bool defPink = (m_opts.accentPreset == 0);
        DrawDotMatrixHeart(it.px, it.w, it.h, cr, light, beat, defPink ? 255 : acR, defPink ? 104 : acG, defPink ? 142 : acB);
    } else if (idx == W_DOT_SMILE) {
        DrawDotMatrixSmile(it.px, it.w, it.h, cr, light, beat, acR, acG, acB);
    } else if (idx == W_DOT_SATURN) {
        DrawDotMatrixSaturn(it.px, it.w, it.h, cr, light, m_time, acR, acG, acB);
    } else if (idx == W_ANALOG_CLK) {
        float cx = (cr.ix0 + cr.ix1) * 0.5f;
        float cy = (cr.iy0 + cr.iy1) * 0.5f;
        float r = (cr.iw < cr.ih ? cr.iw : cr.ih) * 0.49f;
        DrawRingArcPx(it.px, it.w, it.h, cx, cy, r, 0.9f * s, 1.0f, subR, subG, subB, 42);
        for (int k = 0; k < 12; ++k) {
            float a = k * 0.5235988f;
            bool major = (k % 3 == 0);
            float r0 = r - (major ? 8.5f : 5.0f) * s;
            DrawAALinePx(it.px, it.w, it.h, cx + sinf(a) * r0, cy - cosf(a) * r0,
                         cx + sinf(a) * (r - 1.5f * s), cy - cosf(a) * (r - 1.5f * s),
                         (major ? 1.5f : 0.9f) * s, inkR, inkG, inkB, major ? 225 : 140);
        }
        if (m_opts.showDate) {
            wchar_t db[8] = {}; swprintf_s(db, L"%d", st.wDay);
            RECT rD = { static_cast<LONG>(cx + r * 0.16f), static_cast<LONG>(cy - 8 * s),
                        static_cast<LONG>(cx + r * 0.72f), static_cast<LONG>(cy + 8 * s) };
            FillRRectPx(it.px, it.w, it.h, static_cast<float>(rD.left + 2 * s), static_cast<float>(rD.top + 1 * s),
                        static_cast<float>(rD.right - 2 * s), static_cast<float>(rD.bottom - 1 * s), 4.0f * s, subR, subG, subB, 42);
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, db, rD, acR, acG, acB, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        float hAng = ((st.wHour % 12) + st.wMinute / 60.0f) * 0.5235988f;
        float mAng = (st.wMinute + st.wSecond / 60.0f) * 0.1047198f;
        DrawAALinePx(it.px, it.w, it.h, cx, cy, cx + sinf(hAng) * r * 0.52f, cy - cosf(hAng) * r * 0.52f, 2.3f * s, inkR, inkG, inkB, 250);
        DrawAALinePx(it.px, it.w, it.h, cx, cy, cx + sinf(mAng) * r * 0.76f, cy - cosf(mAng) * r * 0.76f, 1.7f * s, inkR, inkG, inkB, 240);
        if (m_opts.showSeconds) {
            float sAng = st.wSecond * 0.1047198f;
            DrawAALinePx(it.px, it.w, it.h, cx - sinf(sAng) * r * 0.14f, cy + cosf(sAng) * r * 0.14f,
                         cx + sinf(sAng) * r * 0.84f, cy - cosf(sAng) * r * 0.84f, 0.9f * s, 255, 112, 92, 240);
        }
        DrawAACirclePx(it.px, it.w, it.h, cx, cy, 3.0f * s, acR, acG, acB, 255);
    } else if (idx == W_FLIP_CLK) {
        int dispH = m_opts.clock24h ? st.wHour : ((st.wHour % 12) == 0 ? 12 : (st.wHour % 12));
        float tileGap = 6.0f * s;
        float botH = m_opts.showDate ? 18.0f * s : 0.0f;
        float ty0 = cr.iy0;
        float ty1 = cr.iy1 - botH;
        float tw = (cr.iw - tileGap) * 0.5f;
        float tileR = fminf(10.0f * s, cr.rad * 0.65f);
        uint8_t tileC = light ? 226 : 16;
        FillRRectPx(it.px, it.w, it.h, cr.ix0, ty0, cr.ix0 + tw, ty1, tileR, tileC, tileC, light ? 236 : 22, light ? 130 : 120);
        FillRRectPx(it.px, it.w, it.h, cr.ix0 + tw + tileGap, ty0, cr.ix1, ty1, tileR, tileC, tileC, light ? 236 : 22, light ? 130 : 120);
        float splitY = (ty0 + ty1) * 0.5f;
        DrawAALinePx(it.px, it.w, it.h, cr.ix0 + 3 * s, splitY, cr.ix0 + tw - 3 * s, splitY, 0.6f * s, subR, subG, subB, 85);
        DrawAALinePx(it.px, it.w, it.h, cr.ix0 + tw + tileGap + 3 * s, splitY, cr.ix1 - 3 * s, splitY, 0.6f * s, subR, subG, subB, 85);
        wchar_t hb[8] = {}, mb[8] = {};
        swprintf_s(hb, L"%02d", dispH);
        swprintf_s(mb, L"%02d", st.wMinute);
        RECT rH = { static_cast<LONG>(cr.ix0), static_cast<LONG>(ty0), static_cast<LONG>(cr.ix0 + tw), static_cast<LONG>(ty1) };
        RECT rM = { static_cast<LONG>(cr.ix0 + tw + tileGap), static_cast<LONG>(ty0), static_cast<LONG>(cr.ix1), static_cast<LONG>(ty1) };
        DrawTextARGB(it.px, it.w, it.h, m_fClockBig, hb, rH, inkR, inkG, inkB, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        DrawTextARGB(it.px, it.w, it.h, m_fClockBig, mb, rM, inkR, inkG, inkB, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (m_opts.showSeconds) {
            wchar_t sb[8] = {}; swprintf_s(sb, L"%02d", st.wSecond);
            RECT rS = { static_cast<LONG>(cr.ix1 - 22 * s), static_cast<LONG>(ty1 - 15 * s), static_cast<LONG>(cr.ix1 - 3 * s), static_cast<LONG>(ty1 - 2 * s) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, sb, rS, acR, acG, acB, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }
        if (m_opts.showDate) {
            static const wchar_t* kMon[12] = { L"янв", L"фев", L"мар", L"апр", L"май", L"июн", L"июл", L"авг", L"сен", L"окт", L"ноя", L"дек" };
            wchar_t dBuf[32] = {};
            if (m_opts.clock24h) swprintf_s(dBuf, L"%d %s", st.wDay, kMon[ClampInt(st.wMonth - 1, 0, 11)]);
            else swprintf_s(dBuf, L"%d %s · %s", st.wDay, kMon[ClampInt(st.wMonth - 1, 0, 11)], st.wHour >= 12 ? L"PM" : L"AM");
            RECT rD = { static_cast<LONG>(cr.ix0), static_cast<LONG>(ty1 + 2 * s), static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy1 + 1 * s) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, dBuf, rD, subR, subG, subB, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    } else if (idx == W_TELEMETRY) {
        const float vals[3] = { hw.cpuLoadPct, hw.gpuLoadPct >= 0.0f ? hw.gpuLoadPct : 0.0f, hw.ramLoadPct };
        const wchar_t* lbls[3] = { L"CPU", L"GPU", L"RAM" };
        float topAreaH = cr.ih * 0.72f;
        float gaugeR = fminf(cr.iw / 7.8f, topAreaH * 0.36f);
        float gy = cr.iy0 + gaugeR + 3.0f * s;
        float colW = cr.iw / 3.0f;
        for (int g = 0; g < 3; ++g) {
            float gx = cr.ix0 + (g + 0.5f) * colW;
            DrawRingArcPx(it.px, it.w, it.h, gx, gy, gaugeR, 2.0f * s, 1.0f, subR, subG, subB, 58);
            uint8_t crC = vals[g] >= 80 ? 255 : (vals[g] >= 55 ? 255 : acR);
            uint8_t cgC = vals[g] >= 80 ? 105 : (vals[g] >= 55 ? 202 : acG);
            uint8_t cbC = vals[g] >= 80 ? 97  : (vals[g] >= 55 ? 84  : acB);
            DrawRingArcPx(it.px, it.w, it.h, gx, gy, gaugeR, 2.2f * s, ClampFloat(vals[g] / 100.0f, 0.04f, 1.0f), crC, cgC, cbC, 240);
            wchar_t pct[12] = {}; swprintf_s(pct, L"%.0f%%", vals[g]);
            RECT rcV = { static_cast<LONG>(gx - gaugeR), static_cast<LONG>(gy - 8 * s), static_cast<LONG>(gx + gaugeR), static_cast<LONG>(gy + 8 * s) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, pct, rcV, inkR, inkG, inkB, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            RECT rcL = { static_cast<LONG>(gx - 22 * s), static_cast<LONG>(gy + gaugeR + 2 * s), static_cast<LONG>(gx + 22 * s), static_cast<LONG>(gy + gaugeR + 15 * s) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, lbls[g], rcL, subR, subG, subB, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        DrawEqChart(it.px, it.w, it.h, cr.ix0 + 4 * s, cr.iy1 - 15 * s, cr.ix1 - 4 * s, cr.iy1, s, acR, acG, acB, subR, subG, subB);
    } else if (idx == W_POMODORO) {
        float r = fminf(cr.ih * 0.42f, 24.0f * s);
        float cx = cr.ix0 + r + 3.0f * s;
        float cy = (cr.iy0 + cr.iy1) * 0.5f;
        DrawRingArcPx(it.px, it.w, it.h, cx, cy, r, 2.4f * s, 1.0f, subR, subG, subB, 62);
        DrawRingArcPx(it.px, it.w, it.h, cx, cy, r, 2.6f * s, ClampFloat(m_pomoSec / (25.0f * 60.0f), 0.0f, 1.0f),
                      m_pomoRunning ? 92 : acR, m_pomoRunning ? 228 : acG, m_pomoRunning ? 168 : acB, 245);
        // Tiny play/pause vector icon inside ring
        if (m_pomoRunning) {
            FillRRectPx(it.px, it.w, it.h, cx - 5.5f * s, cy - 6 * s, cx - 1.5f * s, cy + 6 * s, 1.0f * s, inkR, inkG, inkB, 235);
            FillRRectPx(it.px, it.w, it.h, cx + 1.5f * s, cy - 6 * s, cx + 5.5f * s, cy + 6 * s, 1.0f * s, inkR, inkG, inkB, 235);
        } else {
            FillTriPx(it.px, it.w, it.h, cx - 4 * s, cy - 6.5f * s, cx - 4 * s, cy + 6.5f * s, cx + 6.5f * s, cy, inkR, inkG, inkB, 235);
        }
        float tx0 = cx + r + 12.0f * s;
        int secs = static_cast<int>(m_pomoSec + 0.5f);
        wchar_t tBuf[16] = {}; swprintf_s(tBuf, L"%02d:%02d", secs / 60, secs % 60);
        if (m_opts.showHeader) {
            RECT rH = { static_cast<LONG>(tx0), static_cast<LONG>(cr.iy0), static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy0 + 14 * s) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, m_pomoRunning ? L"ФОКУС АКТИВЕН" : L"ТАЙМЕР ФОКУСА", rH, acR, acG, acB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        RECT rcT = { static_cast<LONG>(tx0), static_cast<LONG>(cr.iy0 + (m_opts.showHeader ? 12 * s : 2 * s)),
                     static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy1 - 14 * s) };
        DrawTextARGB(it.px, it.w, it.h, m_fClockMid, tBuf, rcT, inkR, inkG, inkB, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT rcS = { static_cast<LONG>(tx0), static_cast<LONG>(cr.iy1 - 16 * s), static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy1) };
        DrawTextARGB(it.px, it.w, it.h, m_fTiny, m_pomoRunning ? L"ЛКМ пауза · ПКМ сброс" : L"ЛКМ старт · ПКМ сброс", rcS, subR, subG, subB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    } else if (idx == W_WEATHER) {
        float iconSz = fminf(cr.ih * 0.48f, 28.0f * s);
        float iconCx = cr.ix1 - iconSz * 0.65f;
        float iconCy = (cr.iy0 + cr.iy1) * 0.5f - (m_opts.showWeatherExtra ? 4 * s : 0);
        DrawWeatherGlyph(it.px, it.w, it.h, iconCx, iconCy, iconSz, feed.weather.hasData ? feed.weather.weatherCode : 0, light);

        float textR = iconCx - iconSz * 0.68f;
        if (m_opts.showCity || m_opts.showHeader) {
            RECT rCity = { static_cast<LONG>(cr.ix0), static_cast<LONG>(cr.iy0), static_cast<LONG>(textR), static_cast<LONG>(cr.iy0 + 16 * s) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, feed.weather.hasData ? feed.weather.cityName : L"ПОГОДА", rCity, subR, subG, subB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        wchar_t tmp[16] = L"—°";
        if (feed.weather.hasData) swprintf_s(tmp, L"%.0f°", feed.weather.tempC);
        RECT rT = { static_cast<LONG>(cr.ix0), static_cast<LONG>(cr.iy0 + 12 * s), static_cast<LONG>(textR), static_cast<LONG>(cr.iy1 - (m_opts.showWeatherExtra ? 16 * s : 0)) };
        DrawTextARGB(it.px, it.w, it.h, m_fClockBig, tmp, rT, inkR, inkG, inkB, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (m_opts.showWeatherExtra && feed.weather.hasData) {
            wchar_t dtStr[64] = {}; swprintf_s(dtStr, L"%.1f м/с · влажн. %d%%", feed.weather.windKmh / 3.6f, feed.weather.humidityPct);
            RECT rD = { static_cast<LONG>(cr.ix0), static_cast<LONG>(cr.iy1 - 16 * s), static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy1) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, dtStr, rD, subR, subG, subB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    } else if (idx == W_PLAYER) {
        float cSz = fminf(cr.ih * 0.84f, 56.0f * s);
        float cY = (cr.iy0 + cr.iy1 - cSz) * 0.5f;
        if (feed.cover56) {
            DrawCoverRounded(it.px, it.w, it.h, feed.cover56, cr.ix0, cY, cSz, fminf(10.0f * s, cr.rad * 0.55f));
        } else {
            FillRRectPx(it.px, it.w, it.h, cr.ix0, cY, cr.ix0 + cSz, cY + cSz, 10.0f * s, acR, acG, acB, 52);
            // Clean music note vector inside placeholder cover
            DrawAACirclePx(it.px, it.w, it.h, cr.ix0 + cSz * 0.42f, cY + cSz * 0.64f, 4.5f * s, acR, acG, acB, 220);
            DrawAALinePx(it.px, it.w, it.h, cr.ix0 + cSz * 0.50f, cY + cSz * 0.62f, cr.ix0 + cSz * 0.50f, cY + cSz * 0.28f, 1.5f * s, acR, acG, acB, 220);
            DrawAALinePx(it.px, it.w, it.h, cr.ix0 + cSz * 0.50f, cY + cSz * 0.28f, cr.ix0 + cSz * 0.68f, cY + cSz * 0.36f, 1.5f * s, acR, acG, acB, 220);
        }
        float tx0 = cr.ix0 + cSz + 10.0f * s;
        RECT rTi = { static_cast<LONG>(tx0), static_cast<LONG>(cr.iy0), static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy0 + 18 * s) };
        DrawTextARGB(it.px, it.w, it.h, m_fTitle, feed.title[0] ? feed.title : L"Нет музыки", rTi, inkR, inkG, inkB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT rAr = { static_cast<LONG>(tx0), static_cast<LONG>(cr.iy0 + 17 * s), static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy0 + 32 * s) };
        DrawTextARGB(it.px, it.w, it.h, m_fTiny, feed.artist[0] ? feed.artist : L"Включите трек", rAr, subR, subG, subB, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        float pY = cr.iy0 + 39 * s;
        FillRRectPx(it.px, it.w, it.h, tx0, pY, cr.ix1, pY + 3.0f * s, 1.5f * s, subR, subG, subB, 68);
        if (feed.durMs > 0) {
            float fr = ClampFloat(static_cast<float>(feed.posMs) / static_cast<float>(feed.durMs), 0.0f, 1.0f);
            FillRRectPx(it.px, it.w, it.h, tx0, pY, tx0 + (cr.ix1 - tx0) * fr, pY + 3.0f * s, 1.5f * s, acR, acG, acB, 245);
        }
        // 3 crisp adaptive vector transport buttons
        float btnSpan = cr.ix1 - tx0;
        float btnW = fminf(34.0f * s, (btnSpan - 12.0f * s) / 3.0f);
        float btnH = fminf(24.0f * s, cr.iy1 - (pY + 6 * s));
        float by = cr.iy1 - btnH * 0.5f;
        for (int b = 0; b < 3; ++b) {
            float bx = tx0 + btnW * 0.5f + b * (btnSpan - btnW) * 0.5f;
            it.mediaBtn[b] = { static_cast<LONG>(bx - btnW * 0.5f), static_cast<LONG>(by - btnH * 0.5f),
                               static_cast<LONG>(bx + btnW * 0.5f), static_cast<LONG>(by + btnH * 0.5f) };
            FillRRectPx(it.px, it.w, it.h, bx - btnW * 0.5f, by - btnH * 0.5f, bx + btnW * 0.5f, by + btnH * 0.5f,
                        fminf(8 * s, btnH * 0.42f), inkR, inkG, inkB, b == 1 ? 40 : 18);
            if (b == 0) {
                FillTriPx(it.px, it.w, it.h, bx + 4.5f * s, by - 4.5f * s, bx + 4.5f * s, by + 4.5f * s, bx - 2.0f * s, by, inkR, inkG, inkB, 235);
                FillRRectPx(it.px, it.w, it.h, bx - 4.5f * s, by - 4.5f * s, bx - 2.7f * s, by + 4.5f * s, 0.8f * s, inkR, inkG, inkB, 235);
            } else if (b == 1) {
                if (feed.playing) {
                    FillRRectPx(it.px, it.w, it.h, bx - 4.2f * s, by - 5 * s, bx - 1.2f * s, by + 5 * s, 0.8f * s, inkR, inkG, inkB, 245);
                    FillRRectPx(it.px, it.w, it.h, bx + 1.2f * s, by - 5 * s, bx + 4.2f * s, by + 5 * s, 0.8f * s, inkR, inkG, inkB, 245);
                } else {
                    FillTriPx(it.px, it.w, it.h, bx - 3.5f * s, by - 5.5f * s, bx - 3.5f * s, by + 5.5f * s, bx + 5.2f * s, by, inkR, inkG, inkB, 245);
                }
            } else {
                FillTriPx(it.px, it.w, it.h, bx - 4.5f * s, by - 4.5f * s, bx - 4.5f * s, by + 4.5f * s, bx + 2.0f * s, by, inkR, inkG, inkB, 235);
                FillRRectPx(it.px, it.w, it.h, bx + 2.7f * s, by - 4.5f * s, bx + 4.5f * s, by + 4.5f * s, 0.8f * s, inkR, inkG, inkB, 235);
            }
        }
    } else if (idx == W_CALENDAR) {
        static const wchar_t* kMon[12] = { L"ЯНВАРЬ", L"ФЕВРАЛЬ", L"МАРТ", L"АПРЕЛЬ", L"МАЙ", L"ИЮНЬ", L"ИЮЛЬ", L"АВГУСТ", L"СЕНТЯБРЬ", L"ОКТЯБРЬ", L"НОЯБРЬ", L"ДЕКАБРЬ" };
        static const wchar_t* kWd[7]   = { L"Пн", L"Вт", L"Ср", L"Чт", L"Пт", L"Сб", L"Вс" };
        float topY = cr.iy0;
        RECT rH = { static_cast<LONG>(cr.ix0), static_cast<LONG>(topY), static_cast<LONG>(cr.ix1), static_cast<LONG>(topY + 16 * s) };
        DrawTextARGB(it.px, it.w, it.h, m_fSmall, kMon[ClampInt(st.wMonth - 1, 0, 11)], rH, acR, acG, acB, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        topY += 18 * s;
        float cellW = cr.iw / 7.0f;
        for (int wd = 0; wd < 7; ++wd) {
            RECT rW = { static_cast<LONG>(cr.ix0 + wd * cellW), static_cast<LONG>(topY),
                        static_cast<LONG>(cr.ix0 + (wd + 1) * cellW), static_cast<LONG>(topY + 12 * s) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, kWd[wd], rW, wd >= 5 ? 255 : subR, wd >= 5 ? 120 : subG, wd >= 5 ? 116 : subB, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        topY += 13 * s;
        int dim = DaysInMonth(st.wYear, st.wMonth);
        int off = DayOfWeekMon0(st.wYear, st.wMonth, 1);
        int rows = (off + dim + 6) / 7;
        float cellH = (cr.iy1 - topY) / static_cast<float>(rows);
        float pillR = fminf(cellW, cellH) * 0.44f;
        for (int d = 1; d <= dim; ++d) {
            int slot = off + d - 1, r = slot / 7, c = slot % 7;
            float cx = cr.ix0 + (c + 0.5f) * cellW;
            float cy = topY + (r + 0.5f) * cellH;
            bool today = (d == st.wDay);
            if (today) DrawAACirclePx(it.px, it.w, it.h, cx, cy, pillR, 255, 84, 84, 242);
            wchar_t db[8] = {}; swprintf_s(db, L"%d", d);
            RECT rC = { static_cast<LONG>(cx - cellW * 0.5f), static_cast<LONG>(cy - cellH * 0.5f),
                        static_cast<LONG>(cx + cellW * 0.5f), static_cast<LONG>(cy + cellH * 0.5f) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, db, rC, today ? 255 : inkR, today ? 255 : inkG, today ? 255 : inkB, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    } else if (idx == W_CURRENCY) {
        if (m_opts.showHeader) {
            RECT rL = { static_cast<LONG>(cr.ix0), static_cast<LONG>(cr.iy0), static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy0 + 15 * s) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, L"USD / RUB · ЦБ РФ", rL, subR, subG, subB, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        wchar_t valStr[24] = L"—";
        if (feed.usdRub > 1.0f) swprintf_s(valStr, L"%.2f ₽", feed.usdRub);
        RECT rV = { static_cast<LONG>(cr.ix0), static_cast<LONG>(cr.iy0 + (m_opts.showHeader ? 13 * s : 0)),
                    static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy1 - 15 * s) };
        DrawTextARGB(it.px, it.w, it.h, m_fClockMid, valStr, rV, inkR, inkG, inkB, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (feed.usdRub > 1.0f && feed.usdRubPrev > 1.0f) {
            float diff = feed.usdRub - feed.usdRubPrev;
            wchar_t dS[32] = {}; swprintf_s(dS, L"%s%.2f ₽ за день", diff >= 0 ? L"+" : L"", diff);
            RECT rD = { static_cast<LONG>(cr.ix0), static_cast<LONG>(cr.iy1 - 16 * s), static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy1) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, dS, rD, diff >= 0 ? 78 : 255, diff >= 0 ? 222 : 108, diff >= 0 ? 132 : 102, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    } else if (idx == W_EQUALIZER) {
        if (m_opts.showHeader) {
            RECT rL = { static_cast<LONG>(cr.ix0), static_cast<LONG>(cr.iy0), static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy0 + 13 * s) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, audio.active ? L"АУДИО СПЕКТР · 16 ПОЛОС" : L"ТИШИНА", rL, subR, subG, subB, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        DrawEqChart(it.px, it.w, it.h, cr.ix0, cr.iy0 + (m_opts.showHeader ? 16 * s : 2 * s), cr.ix1, cr.iy1, s, acR, acG, acB, subR, subG, subB);
    } else if (idx == W_BATTERY) {
        if (m_opts.showHeader) {
            RECT rL = { static_cast<LONG>(cr.ix0), static_cast<LONG>(cr.iy0), static_cast<LONG>(cr.ix1), static_cast<LONG>(cr.iy0 + 15 * s) };
            DrawTextARGB(it.px, it.w, it.h, m_fTiny, feed.dndActive ? L"ПИТАНИЕ · DND ВКЛЮЧЁН" : L"ПИТАНИЕ И СТАТУС", rL, subR, subG, subB, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        int pct = hw.hasBattery ? hw.batteryPct : 100;
        bool low = (hw.hasBattery && hw.batteryPct < 20);
        uint8_t br = low ? 255 : (hw.acOnline ? 78 : acR);
        uint8_t bg = low ? 105 : (hw.acOnline ? 228 : acG);
        uint8_t bb = low ? 96  : (hw.acOnline ? 148 : acB);
        wchar_t bStr[48] = L"От сети";
        if (hw.hasBattery) swprintf_s(bStr, L"%d%%", hw.batteryPct);
        RECT rV = { static_cast<LONG>(cr.ix0), static_cast<LONG>(cr.iy0 + (m_opts.showHeader ? 15 * s : 0)),
                    static_cast<LONG>(cr.ix1 - 54 * s), static_cast<LONG>(cr.iy1) };
        DrawTextARGB(it.px, it.w, it.h, m_fClockMid, bStr, rV, br, bg, bb, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        DrawBatteryIcon(it.px, it.w, it.h, cr.ix1 - 46 * s, (cr.iy0 + (m_opts.showHeader ? 15 * s : 0) + cr.iy1) * 0.5f,
                        42 * s, 21 * s, pct, hw.acOnline, br, bg, bb, inkR, inkG, inkB);
    }

    POINT ptDst = { it.x, it.y };
    SIZE sz = { it.w, it.h };
    POINT ptSrc = { 0, 0 };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(it.hwnd, nullptr, &ptDst, &sz, it.hdc, &ptSrc, 0, &bf, ULW_ALPHA);
}

void DesktopWidgets::EnsureLyricsWnd() {
    if (m_lyrHwnd && m_lyrPx) return;
    m_lyrW = ClampInt(m_monW - 280, 560, 1020);
    m_lyrH = static_cast<int>(290 * m_dpi);
    HDC sc = GetDC(nullptr);
    m_lyrHdc = CreateCompatibleDC(sc);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = m_lyrW;
    bmi.bmiHeader.biHeight = -m_lyrH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    m_lyrBmp = CreateDIBSection(sc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, sc);
    if (!m_lyrBmp || !bits) return;
    m_lyrOldBmp = static_cast<HBITMAP>(SelectObject(m_lyrHdc, m_lyrBmp));
    m_lyrPx = static_cast<uint32_t*>(bits);

    int x = m_monLeft + (m_monW - m_lyrW) / 2;
    int y = m_monTop + (m_monH - m_lyrH) / 2 - static_cast<int>(16 * m_dpi);
    m_lyrHwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
        kLyricsClass, L"", WS_POPUP, x, y, m_lyrW, m_lyrH, nullptr, nullptr, m_hInst, this);
    if (m_lyrHwnd) SetWindowPos(m_lyrHwnd, HWND_BOTTOM, x, y, m_lyrW, m_lyrH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void DesktopWidgets::DestroyLyricsWnd() {
    if (m_lyrHwnd) { DestroyWindow(m_lyrHwnd); m_lyrHwnd = nullptr; }
    if (m_lyrHdc) {
        if (m_lyrOldBmp) { SelectObject(m_lyrHdc, m_lyrOldBmp); m_lyrOldBmp = nullptr; }
        if (m_lyrBmp) { DeleteObject(m_lyrBmp); m_lyrBmp = nullptr; }
        DeleteDC(m_lyrHdc);
        m_lyrHdc = nullptr;
    }
    m_lyrPx = nullptr;
    m_lastLyrSig[0] = 0;
}

void DesktopWidgets::RenderLyrics(const DesktopWidgetFeed& feed, float bass) {
    if (!m_lyrHwnd || !m_lyrPx) return;
    memset(m_lyrPx, 0, static_cast<size_t>(m_lyrW) * m_lyrH * 4);
    float s = m_dpi;
    uint8_t acR, acG, acB; GetAccentColor(false, acR, acG, acB);

    if (feed.hasLrc && feed.cur[0]) {
        if (feed.prev2[0]) {
            RECT r = { 16, static_cast<LONG>(8 * s), m_lyrW - 16, static_cast<LONG>(40 * s) };
            DrawTextARGB(m_lyrPx, m_lyrW, m_lyrH, m_fLyrDim, feed.prev2, r, 210, 216, 230, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, 95);
        }
        if (feed.prev1[0]) {
            RECT r = { 16, static_cast<LONG>(42 * s), m_lyrW - 16, static_cast<LONG>(86 * s) };
            DrawTextARGB(m_lyrPx, m_lyrW, m_lyrH, m_fLyrSub, feed.prev1, r, 220, 224, 238, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, 155);
        }
        RECT rCur = { 12, static_cast<LONG>(90 * s), m_lyrW - 12, static_cast<LONG>(176 * s) };
        uint8_t br = U8(244 + bass * 11);
        DrawTextARGB(m_lyrPx, m_lyrW, m_lyrH, m_fLyrBig, feed.cur, rCur, br, br, 255, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, 255);
        if (feed.next1[0]) {
            RECT r = { 16, static_cast<LONG>(180 * s), m_lyrW - 16, static_cast<LONG>(224 * s) };
            DrawTextARGB(m_lyrPx, m_lyrW, m_lyrH, m_fLyrSub, feed.next1, r, 200, 206, 220, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, 130);
        }
        if (feed.next2[0]) {
            RECT r = { 16, static_cast<LONG>(228 * s), m_lyrW - 16, static_cast<LONG>(260 * s) };
            DrawTextARGB(m_lyrPx, m_lyrW, m_lyrH, m_fLyrDim, feed.next2, r, 180, 186, 200, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, 80);
        }
    } else if (feed.title[0]) {
        RECT r1 = { 12, static_cast<LONG>(88 * s), m_lyrW - 12, static_cast<LONG>(168 * s) };
        DrawTextARGB(m_lyrPx, m_lyrW, m_lyrH, m_fLyrBig, feed.title, r1, 244, 246, 255, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, 230);
        RECT r2 = { 16, static_cast<LONG>(168 * s), m_lyrW - 16, static_cast<LONG>(210 * s) };
        wchar_t sub[128] = {};
        if (feed.artist[0]) swprintf_s(sub, L"%s · текст пока не найден", feed.artist);
        else wcscpy_s(sub, L"Текст песни загружается...");
        DrawTextARGB(m_lyrPx, m_lyrW, m_lyrH, m_fLyrSub, sub, r2, acR, acG, acB, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, 175);
    }

    int x = m_monLeft + (m_monW - m_lyrW) / 2;
    int y = m_monTop + (m_monH - m_lyrH) / 2 - static_cast<int>(16 * s);
    POINT ptDst = { x, y };
    SIZE sz = { m_lyrW, m_lyrH };
    POINT ptSrc = { 0, 0 };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(m_lyrHwnd, nullptr, &ptDst, &sz, m_lyrHdc, &ptSrc, 0, &bf, ULW_ALPHA);
}

void DesktopWidgets::Update(float dt, const AudioTelemetry& audio, const HardwareTelemetry& hw,
                            const DesktopWidgetFeed& feed, bool hiddenByFullscreen) {
    if (dt > 0.1f) dt = 0.1f;
    m_time += dt;
    m_hiddenFs = hiddenByFullscreen;
    if (m_pomoRunning) {
        m_pomoSec -= dt;
        if (m_pomoSec <= 0.0f) { m_pomoSec = 25.0f * 60.0f; m_pomoRunning = false; }
    }
    m_blinkTimer -= dt;
    if (m_blinkTimer <= 0.0f) m_blinkTimer = 2.8f + static_cast<float>(GetTickCount64() % 2500ULL) * 0.001f;
    m_blinkVal = (m_blinkTimer < 0.18f) ? sinf((m_blinkTimer / 0.18f) * 3.14159f) : 0.0f;

    for (int b = 0; b < 16; ++b) {
        float tgt = audio.active ? ClampFloat(audio.bands16[b], 0.0f, 1.0f) : (0.08f + 0.06f * sinf(m_time * 1.4f + b * 0.6f));
        m_eqBars[b] += (tgt - m_eqBars[b]) * ClampFloat(dt * 12.0f, 0.0f, 1.0f);
    }

    if (hiddenByFullscreen) {
        for (int i = 0; i < kWidgetCount; ++i) if (m_items[i].hwnd) ShowWindow(m_items[i].hwnd, SW_HIDE);
        if (m_lyrHwnd) ShowWindow(m_lyrHwnd, SW_HIDE);
        return;
    }

    m_widgetAccum += dt;
    if (m_opts.widgetsOn && (m_forceRedraw || m_widgetAccum >= (audio.active ? 0.05f : 0.14f))) {
        m_widgetAccum = 0.0f;
        m_forceRedraw = false;
        for (int i = 0; i < kWidgetCount; ++i) {
            if ((m_opts.mask & (1u << i)) != 0 && m_items[i].hwnd) {
                if (!IsWindowVisible(m_items[i].hwnd)) ShowWindow(m_items[i].hwnd, SW_SHOWNA);
                RenderWidget(i, audio, hw, feed);
            }
        }
    }

    if (m_opts.desktopLyricsOn && m_lyrHwnd) {
        if (!IsWindowVisible(m_lyrHwnd)) ShowWindow(m_lyrHwnd, SW_SHOWNA);
        wchar_t sig[384] = {};
        swprintf_s(sig, L"%d|%d|%s|%s|%s|%s", feed.hasLrc ? 1 : 0, feed.playing ? 1 : 0, feed.prev1, feed.cur, feed.next1, feed.title);
        if (lstrcmpW(sig, m_lastLyrSig) != 0) {
            lstrcpynW(m_lastLyrSig, sig, 384);
            RenderLyrics(feed, audio.active ? audio.bass : 0.0f);
        }
    }
}

bool DesktopWidgets::SelfTestRender() {
    int sz = 148;
    uint32_t* tmp = new uint32_t[sz * sz];
    CardRect cr = ComputeCardRect(sz, sz, 1.0f);
    DrawMaterialCard(tmp, sz, sz, cr);
    DrawDotMatrixEye(tmp, sz, sz, cr, false, 0.0f, 0.2f, 0.0f, 240, 244, 255);
    DrawWeatherGlyph(tmp, sz, sz, sz * 0.5f, sz * 0.5f, 22.0f, 61, false);
    bool ok = (tmp[(sz / 2) * sz + (sz / 2)] != 0);
    delete[] tmp;
    return ok;
}

LRESULT CALLBACK DesktopWidgets::WidgetWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<DesktopWidgets*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    int idx = static_cast<int>(reinterpret_cast<intptr_t>(GetPropW(hwnd, L"WIdx"))) - 1;
    if (self && idx >= 0 && idx < kWidgetCount) return self->HandleWidgetMsg(idx, hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK DesktopWidgets::LyricsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT DesktopWidgets::HandleWidgetMsg(int idx, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    WidgetItem& it = m_items[idx];
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, m_opts.locked ? IDC_ARROW : IDC_SIZEALL));
        return TRUE;
    case WM_LBUTTONDOWN: {
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        if (idx == W_PLAYER && m_mediaCb) {
            for (int b = 0; b < 3; ++b) {
                if (PtInRect(&it.mediaBtn[b], pt)) { m_mediaCb(m_cbCtx, b); return 0; }
            }
        }
        if (m_opts.locked) {
            if (idx == W_POMODORO) m_pomoRunning = !m_pomoRunning;
            return 0;
        }
        it.dragging = true;
        SetCapture(hwnd);
        POINT cur = {}; GetCursorPos(&cur);
        it.dragOff.x = it.x - cur.x;
        it.dragOff.y = it.y - cur.y;
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!m_opts.locked && it.dragging && (wParam & MK_LBUTTON)) {
            POINT cur = {}; GetCursorPos(&cur);
            it.x = cur.x + it.dragOff.x;
            it.y = cur.y + it.dragOff.y;
            SetWindowPos(hwnd, HWND_BOTTOM, it.x, it.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (it.dragging) {
            it.dragging = false;
            ReleaseCapture();
            if (idx == W_POMODORO) m_pomoRunning = !m_pomoRunning;
            SaveWidgetPositions();
        }
        return 0;
    case WM_RBUTTONUP:
        if (idx == W_POMODORO) { m_pomoRunning = false; m_pomoSec = 25.0f * 60.0f; }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace ds
