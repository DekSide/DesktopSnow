#include "renderer.h"
#include "chibi_engine.h"
#include <math.h>
#include <string.h>
#include <wincodec.h>
#include <objbase.h>

namespace ds {

namespace {
constexpr int kPropSpriteSize = 128;

struct PropSpriteSlot {
    bool tried = false;
    bool ok = false;
    uint32_t* premul = nullptr;
};

PropSpriteSlot g_propSprites[12] = {}; // 0..3 = trucks (230..233), 4..11 = figurines (240..247)

bool DecodePropPng(int resId, uint32_t* dst, int dstW, int dstH) {
    HMODULE hMod = GetModuleHandleW(nullptr);
    HRSRC hRes = FindResourceW(hMod, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!hRes) return false;
    DWORD sz = SizeofResource(hMod, hRes);
    HGLOBAL hMem = LoadResource(hMod, hRes);
    if (!hMem || sz < 16) return false;
    const void* pBytes = LockResource(hMem);
    if (!pBytes) return false;

    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool didCo = SUCCEEDED(hrCo);
    bool ok = false;
    IWICImagingFactory* pFac = nullptr;
    IWICStream* pStream = nullptr;
    IWICBitmapDecoder* pDec = nullptr;
    IWICBitmapFrameDecode* pFrame = nullptr;
    IWICFormatConverter* pConv = nullptr;
    IWICBitmapScaler* pScaler = nullptr;
    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pFac))) || !pFac) break;
        if (FAILED(pFac->CreateStream(&pStream)) || !pStream) break;
        if (FAILED(pStream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<void*>(pBytes)), sz))) break;
        if (FAILED(pFac->CreateDecoderFromStream(pStream, nullptr, WICDecodeMetadataCacheOnLoad, &pDec)) || !pDec) break;
        if (FAILED(pDec->GetFrame(0, &pFrame)) || !pFrame) break;
        if (FAILED(pFac->CreateFormatConverter(&pConv)) || !pConv) break;
        if (FAILED(pConv->Initialize(pFrame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0f, WICBitmapPaletteTypeCustom))) break;
        UINT sw = 0, sh = 0;
        pConv->GetSize(&sw, &sh);
        if (sw == static_cast<UINT>(dstW) && sh == static_cast<UINT>(dstH)) {
            ok = SUCCEEDED(pConv->CopyPixels(nullptr, dstW * 4, dstW * dstH * 4, reinterpret_cast<BYTE*>(dst)));
        } else {
            if (FAILED(pFac->CreateBitmapScaler(&pScaler)) || !pScaler) break;
            if (FAILED(pScaler->Initialize(pConv, dstW, dstH, WICBitmapInterpolationModeFant))) break;
            ok = SUCCEEDED(pScaler->CopyPixels(nullptr, dstW * 4, dstW * dstH * 4, reinterpret_cast<BYTE*>(dst)));
        }
    } while (false);
    if (pScaler) pScaler->Release();
    if (pConv) pConv->Release();
    if (pFrame) pFrame->Release();
    if (pDec) pDec->Release();
    if (pStream) pStream->Release();
    if (pFac) pFac->Release();
    if (didCo) CoUninitialize();
    return ok;
}

const uint32_t* EnsurePropSprite(int slotIdx, int resId) {
    if (slotIdx < 0 || slotIdx >= 12) return nullptr;
    PropSpriteSlot& s = g_propSprites[slotIdx];
    if (s.tried) return s.ok ? s.premul : nullptr;
    s.tried = true;
    uint32_t* buf = new uint32_t[kPropSpriteSize * kPropSpriteSize];
    if (DecodePropPng(resId, buf, kPropSpriteSize, kPropSpriteSize)) {
        s.premul = buf; s.ok = true; return buf;
    }
    delete[] buf; s.ok = false; return nullptr;
}

void FreePropSprites() {
    for (int i = 0; i < 12; ++i) {
        if (g_propSprites[i].premul) {
            delete[] g_propSprites[i].premul;
            g_propSprites[i].premul = nullptr;
        }
        g_propSprites[i].tried = false;
        g_propSprites[i].ok = false;
    }
}

void BlitChibiEventSprite(uint32_t* dstPixels, int dstW, int dstH, ChibiType type,
                          float cx, float cy, float drawSz, float rotRad, bool flipX,
                          uint8_t globalAlpha, const SnowSim& sim, bool checkClip,
                          int* outX0, int* outY0, int* outX1, int* outY1, bool* outAny) {
    if (!dstPixels || drawSz <= 1.0f || globalAlpha == 0) return;
    int srcSz = 0;
    const uint32_t* src = ChibiEngine::GetSpritePixels(type, &srcSz);
    if (!src || srcSz < 2) return;

    float half = drawSz * 0.5f;
    float boundR = half * (fabsf(rotRad) > 0.01f ? 1.42f : 1.02f);
    if (cx + boundR <= 0.0f || cx - boundR >= static_cast<float>(dstW) ||
        cy + boundR <= 0.0f || cy - boundR >= static_cast<float>(dstH)) return;

    int ix0 = ClampInt(static_cast<int>(floorf(cx - boundR)), 0, dstW - 1);
    int ix1 = ClampInt(static_cast<int>(ceilf(cx + boundR)), 0, dstW - 1);
    int iy0 = ClampInt(static_cast<int>(floorf(cy - boundR)), 0, dstH - 1);
    int iy1 = ClampInt(static_cast<int>(ceilf(cy + boundR)), 0, dstH - 1);

    float cosA = cosf(-rotRad);
    float sinA = sinf(-rotRad);
    float invScale = static_cast<float>(srcSz - 1) / drawSz;
    float srcMid = static_cast<float>(srcSz - 1) * 0.5f;
    bool any = false;

    for (int y = iy0; y <= iy1; ++y) {
        float dy = (y + 0.5f) - cy;
        uint32_t* row = dstPixels + static_cast<size_t>(y) * dstW;
        for (int x = ix0; x <= ix1; ++x) {
            if (checkClip && sim.IsPixelBehindAnyWindow(x, y)) continue;
            float dx = (x + 0.5f) - cx;
            float lx = dx * cosA - dy * sinA;
            float ly = dx * sinA + dy * cosA;
            if (flipX) lx = -lx;
            float u = lx * invScale + srcMid;
            float v = ly * invScale + srcMid;
            if (u < 0.0f || u >= static_cast<float>(srcSz - 1) ||
                v < 0.0f || v >= static_cast<float>(srcSz - 1)) continue;
            int sx = ClampInt(static_cast<int>(u), 0, srcSz - 2);
            int sy = ClampInt(static_cast<int>(v), 0, srcSz - 2);
            float fx = u - static_cast<float>(sx);
            float fy = v - static_cast<float>(sy);
            const uint32_t* p = src + sy * srcSz + sx;
            uint32_t c00 = p[0], c10 = p[1], c01 = p[srcSz], c11 = p[srcSz + 1];
            if ((c00 | c10 | c01 | c11) == 0) continue;
            float w00 = (1.0f - fx) * (1.0f - fy);
            float w10 = fx * (1.0f - fy);
            float w01 = (1.0f - fx) * fy;
            float w11 = fx * fy;
            auto ch = [&](int sh) -> uint32_t {
                float val = ((c00 >> sh) & 0xFFu) * w00 + ((c10 >> sh) & 0xFFu) * w10 +
                            ((c01 >> sh) & 0xFFu) * w01 + ((c11 >> sh) & 0xFFu) * w11;
                return val > 255.0f ? 255u : static_cast<uint32_t>(val + 0.5f);
            };
            uint32_t sa = ch(24);
            if (sa < 2) continue;
            uint32_t sr = ch(16), sg = ch(8), sb = ch(0);
            if (globalAlpha != 255) {
                sa = (sa * globalAlpha + 127u) / 255u;
                sr = (sr * globalAlpha + 127u) / 255u;
                sg = (sg * globalAlpha + 127u) / 255u;
                sb = (sb * globalAlpha + 127u) / 255u;
            }
            if (sa < 2) continue;
            any = true;
            uint32_t d = row[x];
            if (d == 0 || sa == 255) {
                row[x] = (sa << 24) | (sr << 16) | (sg << 8) | sb;
            } else {
                uint32_t invA = 255u - sa;
                uint32_t da = (d >> 24) & 0xFFu, dr = (d >> 16) & 0xFFu, dg = (d >> 8) & 0xFFu, db = d & 0xFFu;
                uint32_t oa  = sa + (((da * invA) + 128u + (((da * invA) + 128u) >> 8)) >> 8);
                uint32_t orr = sr + (((dr * invA) + 128u + (((dr * invA) + 128u) >> 8)) >> 8);
                uint32_t og  = sg + (((dg * invA) + 128u + (((dg * invA) + 128u) >> 8)) >> 8);
                uint32_t ob  = sb + (((db * invA) + 128u + (((db * invA) + 128u) >> 8)) >> 8);
                if (oa > 255u) oa = 255u; if (orr > 255u) orr = 255u; if (og > 255u) og = 255u; if (ob > 255u) ob = 255u;
                row[x] = (oa << 24) | (orr << 16) | (og << 8) | ob;
            }
        }
    }
    if (outX0) *outX0 = ix0;
    if (outY0) *outY0 = iy0;
    if (outX1) *outX1 = ix1;
    if (outY1) *outY1 = iy1;
    if (outAny) *outAny = any;
}

void BlitPropPremul(uint32_t* dstPixels, int dstW, int dstH, const uint32_t* src,
                    float x0f, float y0f, float drawSz, const SnowSim& sim, bool checkClip,
                    int* outX0, int* outY0, int* outX1, int* outY1, bool* outAny) {
    if (!dstPixels || !src || drawSz <= 1.0f) return;
    if (x0f + drawSz <= 0.0f || x0f >= static_cast<float>(dstW) ||
        y0f + drawSz <= 0.0f || y0f >= static_cast<float>(dstH)) return;
    int ix0 = ClampInt(static_cast<int>(floorf(x0f)), 0, dstW - 1);
    int ix1 = ClampInt(static_cast<int>(ceilf(x0f + drawSz)), 0, dstW - 1);
    int iy0 = ClampInt(static_cast<int>(floorf(y0f)), 0, dstH - 1);
    int iy1 = ClampInt(static_cast<int>(ceilf(y0f + drawSz)), 0, dstH - 1);
    float inv = static_cast<float>(kPropSpriteSize - 1) / drawSz;
    for (int y = iy0; y <= iy1; ++y) {
        float vU = (y + 0.5f - y0f) * inv;
        if (vU < 0.0f || vU >= static_cast<float>(kPropSpriteSize - 1)) continue;
        int iy = ClampInt(static_cast<int>(vU), 0, kPropSpriteSize - 2);
        float fy = vU - static_cast<float>(iy);
        uint32_t* row = dstPixels + static_cast<size_t>(y) * dstW;
        for (int x = ix0; x <= ix1; ++x) {
            if (checkClip && sim.IsPixelBehindAnyWindow(x, y)) continue;
            float uU = (x + 0.5f - x0f) * inv;
            if (uU < 0.0f || uU >= static_cast<float>(kPropSpriteSize - 1)) continue;
            int ix = ClampInt(static_cast<int>(uU), 0, kPropSpriteSize - 2);
            float fx = uU - static_cast<float>(ix);
            const uint32_t* p = src + iy * kPropSpriteSize + ix;
            uint32_t c00 = p[0], c10 = p[1], c01 = p[kPropSpriteSize], c11 = p[kPropSpriteSize + 1];
            if ((c00 | c10 | c01 | c11) == 0) continue;
            float w00 = (1.0f - fx) * (1.0f - fy);
            float w10 = fx * (1.0f - fy);
            float w01 = (1.0f - fx) * fy;
            float w11 = fx * fy;
            auto ch = [&](int sh) -> uint32_t {
                float f = ((c00 >> sh) & 0xFFu) * w00 + ((c10 >> sh) & 0xFFu) * w10 +
                          ((c01 >> sh) & 0xFFu) * w01 + ((c11 >> sh) & 0xFFu) * w11;
                return f > 255.0f ? 255u : static_cast<uint32_t>(f + 0.5f);
            };
            uint32_t sa = ch(24);
            if (sa < 2) continue;
            uint32_t sr = ch(16), sg = ch(8), sb = ch(0);
            uint32_t d = row[x];
            if (d == 0 || sa == 255) {
                row[x] = (sa << 24) | (sr << 16) | (sg << 8) | sb;
            } else {
                uint32_t invA = 255u - sa;
                uint32_t da = (d >> 24) & 0xFFu, dr = (d >> 16) & 0xFFu, dg = (d >> 8) & 0xFFu, db = d & 0xFFu;
                uint32_t oa = sa + (((da * invA) + 128u + (((da * invA) + 128u) >> 8)) >> 8);
                uint32_t orr = sr + (((dr * invA) + 128u + (((dr * invA) + 128u) >> 8)) >> 8);
                uint32_t og = sg + (((dg * invA) + 128u + (((dg * invA) + 128u) >> 8)) >> 8);
                uint32_t ob = sb + (((db * invA) + 128u + (((db * invA) + 128u) >> 8)) >> 8);
                if (oa > 255u) oa = 255u; if (orr > 255u) orr = 255u; if (og > 255u) og = 255u; if (ob > 255u) ob = 255u;
                row[x] = (oa << 24) | (orr << 16) | (og << 8) | ob;
            }
        }
    }
    if (outX0) *outX0 = ix0;
    if (outY0) *outY0 = iy0;
    if (outX1) *outX1 = ix1;
    if (outY1) *outY1 = iy1;
    if (outAny) *outAny = true;
}

inline uint32_t Div255(uint32_t x) {
    uint32_t t = x + 128u;
    return (t + (t >> 8)) >> 8;
}

inline uint8_t Mul255(uint8_t a, uint8_t b) {
    return static_cast<uint8_t>(Div255(static_cast<uint32_t>(a) * b));
}

inline uint32_t ScalePremul(uint32_t p, uint8_t alpha) {
    if (alpha == 255) return p;
    if (alpha == 0) return 0;
    uint32_t a = Div255(((p >> 24) & 0xFFu) * alpha);
    uint32_t r = Div255(((p >> 16) & 0xFFu) * alpha);
    uint32_t g = Div255(((p >>  8) & 0xFFu) * alpha);
    uint32_t b = Div255(( p        & 0xFFu) * alpha);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

inline uint32_t BlendSrcOver(uint32_t dst, uint32_t src) {
    if (dst == 0) return src;
    uint32_t sa = (src >> 24) & 0xFFu;
    if (sa == 255) return src;
    if (sa == 0) return dst;
    uint32_t invA = 255u - sa;
    uint32_t da = (dst >> 24) & 0xFFu;
    uint32_t dr = (dst >> 16) & 0xFFu;
    uint32_t dg = (dst >>  8) & 0xFFu;
    uint32_t db =  dst        & 0xFFu;

    uint32_t oa  = sa + Div255(da * invA);
    uint32_t orr = ((src >> 16) & 0xFFu) + Div255(dr * invA);
    uint32_t og  = ((src >>  8) & 0xFFu) + Div255(dg * invA);
    uint32_t ob  = ( src        & 0xFFu) + Div255(db * invA);
    if (oa  > 255) oa  = 255;
    if (orr > 255) orr = 255;
    if (og  > 255) og  = 255;
    if (ob  > 255) ob  = 255;
    return (oa << 24) | (orr << 16) | (og << 8) | ob;
}

float DistPointToSegment(float px, float py, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    if (len2 <= 1e-5f) {
        float ex = px - x0, ey = py - y0;
        return sqrtf(ex * ex + ey * ey);
    }
    float t = ((px - x0) * dx + (py - y0) * dy) / len2;
    if (t < 0.0f) t = 0.0f;
    else if (t > 1.0f) t = 1.0f;
    float cx = x0 + dx * t;
    float cy = y0 + dy * t;
    float ex = px - cx;
    float ey = py - cy;
    float d2 = ex * ex + ey * ey;
    return sqrtf(d2);
}

uint32_t GetPileColor(Season season, int colIdx, int distTop, int spanH, int yFromBottom, uint8_t alpha) {
    uint32_t hash = static_cast<uint32_t>(colIdx * 73 + distTop * 37) & 7u;
    if (season == Season::Winter) {
        if (distTop <= 2) return PackPremulARGB(alpha, 255, 255, 255);
        if (yFromBottom <= 2 && spanH > 4) return PackPremulARGB(alpha, 208, 227, 248);
        float t = spanH > 1 ? static_cast<float>(distTop) / spanH : 0.0f;
        return PackPremulARGB(alpha, static_cast<uint8_t>(250 - 28 * t), static_cast<uint8_t>(253 - 16 * t), 255);
    }
    if (season == Season::Spring) {
        // Layered sakura petal carpet
        static const uint8_t kPal[4][3] = {
            { 255, 218, 234 }, { 255, 192, 220 }, { 250, 168, 205 }, { 255, 232, 242 }
        };
        const uint8_t* c = kPal[(distTop <= 1) ? (hash & 1) * 3 : (hash & 3)];
        if (yFromBottom <= 2 && spanH > 4) {
            return PackPremulARGB(alpha, static_cast<uint8_t>(c[0] * 4 / 5), static_cast<uint8_t>(c[1] * 4 / 5), static_cast<uint8_t>(c[2] * 4 / 5));
        }
        return PackPremulARGB(alpha, c[0], c[1], c[2]);
    }
    if (season == Season::Summer) {
        // Lush fresh green leaves
        static const uint8_t kPal[4][3] = {
            { 124, 228, 96 }, { 82, 204, 86 }, { 64, 178, 72 }, { 148, 236, 108 }
        };
        const uint8_t* c = kPal[(distTop <= 1) ? ((hash & 1) ? 3 : 0) : (hash & 3)];
        if (yFromBottom <= 2 && spanH > 4) {
            return PackPremulARGB(alpha, static_cast<uint8_t>(c[0] * 3 / 4), static_cast<uint8_t>(c[1] * 3 / 4), static_cast<uint8_t>(c[2] * 3 / 4));
        }
        return PackPremulARGB(alpha, c[0], c[1], c[2]);
    }
    // Autumn: warm gold / orange / crimson foliage carpet
    static const uint8_t kPal[4][3] = {
        { 255, 188, 52 }, { 255, 122, 34 }, { 226, 62, 38 }, { 242, 152, 42 }
    };
    const uint8_t* c = kPal[hash & 3];
    if (yFromBottom <= 2 && spanH > 4) {
        return PackPremulARGB(alpha, static_cast<uint8_t>(c[0] * 3 / 4), static_cast<uint8_t>(c[1] * 3 / 4), static_cast<uint8_t>(c[2] * 3 / 4));
    }
    return PackPremulARGB(alpha, c[0], c[1], c[2]);
}

void GetPileRimRGB(Season season, uint8_t& r, uint8_t& g, uint8_t& b) {
    switch (season) {
    case Season::Spring: r = 255; g = 216; b = 234; break;
    case Season::Summer: r = 136; g = 232; b = 104; break;
    case Season::Autumn: r = 255; g = 166; b = 52;  break;
    default:             r = 255; g = 255; b = 255; break;
    }
}
} // namespace

bool Renderer::Init(HWND hwnd, int width, int height, float dpiScale) {
    return Resize(width, height, dpiScale) && hwnd != nullptr;
}

void Renderer::Shutdown() {
    FreeSurface();
    FreeSprites();
    FreePropSprites();
}

void Renderer::FreeSurface() {
    if (m_hdcMem) {
        if (m_hbmpOld) {
            SelectObject(m_hdcMem, m_hbmpOld);
            m_hbmpOld = nullptr;
        }
        if (m_hbmp) {
            DeleteObject(m_hbmp);
            m_hbmp = nullptr;
        }
        DeleteDC(m_hdcMem);
        m_hdcMem = nullptr;
    }
    m_pixels = nullptr;
    HANDLE heap = GetProcessHeap();
    if (m_prevTiles) { HeapFree(heap, 0, m_prevTiles); m_prevTiles = nullptr; }
    if (m_currTiles) { HeapFree(heap, 0, m_currTiles); m_currTiles = nullptr; }
    m_tileCols = m_tileRows = m_tileCount = 0;
}

void Renderer::FreeSprites() {
    HANDLE heap = GetProcessHeap();
    for (int i = 0; i < 4; ++i) {
        if (m_sprites[i].pixels) {
            HeapFree(heap, 0, m_sprites[i].pixels);
            m_sprites[i].pixels = nullptr;
        }
        m_sprites[i].size = 0;
    }
    if (m_snowmanCache.pixels) {
        HeapFree(heap, 0, m_snowmanCache.pixels);
        m_snowmanCache.pixels = nullptr;
    }
    m_snowmanCache.size = 0;
    m_cachedScarf = 255;
    m_cachedHat = 255;
    m_cachedDustLevel = -1;
}

void Renderer::BakeSprites(float dpiScale, Season season) {
    HANDLE heap = GetProcessHeap();
    for (int i = 0; i < 4; ++i) {
        if (m_sprites[i].pixels) {
            HeapFree(heap, 0, m_sprites[i].pixels);
            m_sprites[i].pixels = nullptr;
        }
        m_sprites[i].size = 0;
    }
    m_bakedSeason = season;

    if (season == Season::Winter) {
        const float baseRadii[4] = { 1.35f, 2.0f, 2.8f, 4.4f };
        for (int s = 0; s < 4; ++s) {
            float r = baseRadii[s] * dpiScale;
            int sz = static_cast<int>(ceilf(r * 2.0f)) + 3;
            if ((sz & 1) == 0) sz += 1;
            if (sz < 3) sz = 3;

            m_sprites[s].size = sz;
            m_sprites[s].pixels = static_cast<uint32_t*>(HeapAlloc(heap, HEAP_ZERO_MEMORY, sizeof(uint32_t) * sz * sz));
            float center = (sz - 1) * 0.5f;

            for (int y = 0; y < sz; ++y) {
                for (int x = 0; x < sz; ++x) {
                    float dx = x - center;
                    float dy = y - center;
                    float d = sqrtf(dx * dx + dy * dy);
                    float a = 0.0f;

                    if (s < 3) {
                        if (d < r + 0.6f) {
                            a = ClampFloat((r + 0.6f - d) / 1.15f, 0.0f, 1.0f);
                            a = a * a * (3.0f - 2.0f * a);
                        }
                    } else {
                        float angle = atan2f(dy, dx);
                        float star6 = fabsf(cosf(angle * 3.0f));
                        float armR = r * (0.38f + 0.62f * powf(star6, 3.5f));
                        if (d < armR + 0.6f) a = ClampFloat((armR + 0.6f - d) / 0.95f, 0.0f, 1.0f);
                        if (d < r * 0.35f) {
                            float core = ClampFloat(1.0f - d / (r * 0.35f), 0.0f, 1.0f);
                            if (core > a) a = core;
                        }
                    }

                    if (a > 0.005f) {
                        uint8_t ia = static_cast<uint8_t>(a * 255.0f);
                        uint8_t b = 255;
                        uint8_t g = static_cast<uint8_t>(246 + 9 * a);
                        uint8_t red = static_cast<uint8_t>(238 + 17 * a);
                        m_sprites[s].pixels[y * sz + x] = PackPremulARGB(ia, red, g, b);
                    }
                }
            }
        }
        return;
    }

    // Spring / Summer / Autumn foliage & petal sprites
    const float leafAngles[4] = { -0.55f, 0.35f, 0.95f, 0.0f };
    const float leafRadii[4]  = { 3.4f, 4.2f, 4.8f, 6.0f };
    for (int s = 0; s < 4; ++s) {
        float r = leafRadii[s] * dpiScale;
        int sz = static_cast<int>(ceilf(r * 2.2f)) + 4;
        if ((sz & 1) == 0) sz += 1;
        if (sz < 5) sz = 5;

        m_sprites[s].size = sz;
        m_sprites[s].pixels = static_cast<uint32_t*>(HeapAlloc(heap, HEAP_ZERO_MEMORY, sizeof(uint32_t) * sz * sz));
        float center = (sz - 1) * 0.5f;
        float ca = cosf(leafAngles[s]);
        float sa = sinf(leafAngles[s]);

        for (int y = 0; y < sz; ++y) {
            for (int x = 0; x < sz; ++x) {
                float dx = x - center;
                float dy = y - center;
                float u = (dx * ca + dy * sa) / r;  // [-1..1] length axis
                float v = (-dx * sa + dy * ca) / r; // [-1..1] width axis
                float cov = 0.0f;
                uint8_t rr = 255, gg = 255, bb = 255;

                if (season == Season::Spring) {
                    if (s < 3) {
                        // Curved sakura petal with gentle tip notch
                        float notch = u > 0.35f ? fabsf(v) * 0.35f : 0.0f;
                        float halfW = (1.0f - u * u) * 0.62f;
                        float d = (u >= -1.0f && u <= 1.0f) ? (fabsf(v) - halfW + (u > 0.65f && fabsf(v) < 0.22f ? 0.22f : 0.0f) - notch * 0.1f) : 1.0f;
                        if (fabsf(u) > 0.98f) d = fabsf(u) - 0.98f;
                        cov = ClampFloat(0.18f - d * 2.6f, 0.0f, 1.0f);
                        float tint = ClampFloat(0.5f + 0.5f * u, 0.0f, 1.0f);
                        rr = 255;
                        gg = static_cast<uint8_t>((s == 0 ? 202 : 165) + 46 * tint);
                        bb = static_cast<uint8_t>((s == 0 ? 225 : 202) + 40 * tint);
                    } else {
                        // 5-petal sakura blossom
                        float ang = atan2f(v, u);
                        float dist = sqrtf(u * u + v * v);
                        float petal5 = 0.52f + 0.42f * cosf(ang * 5.0f);
                        cov = ClampFloat((petal5 - dist) * 4.2f, 0.0f, 1.0f);
                        float centerGlow = ClampFloat(1.0f - dist * 2.8f, 0.0f, 1.0f);
                        rr = 255;
                        gg = static_cast<uint8_t>(185 + 50 * dist - 65 * centerGlow);
                        bb = static_cast<uint8_t>(216 + 32 * dist - 80 * centerGlow);
                    }
                } else if (season == Season::Summer) {
                    // Fresh pointed green summer leaf with central vein highlight
                    float halfW = (u >= -1.0f && u <= 1.0f) ? (1.0f - u * u) * 0.54f : -0.5f;
                    float edge = fabsf(v) - halfW;
                    cov = ClampFloat(0.14f - edge * 3.0f, 0.0f, 1.0f);
                    float vein = expf(-fabsf(v) * 14.0f) * 0.25f;
                    static const uint8_t kGreens[4][3] = {
                        { 122, 232, 92 }, { 74, 210, 96 }, { 56, 186, 82 }, { 142, 238, 104 }
                    };
                    const uint8_t* gCol = kGreens[s];
                    rr = static_cast<uint8_t>(ClampFloat(gCol[0] + 45.0f * vein, 0.0f, 255.0f));
                    gg = static_cast<uint8_t>(ClampFloat(gCol[1] + 20.0f * vein, 0.0f, 255.0f));
                    bb = static_cast<uint8_t>(ClampFloat(gCol[2] + 25.0f * vein, 0.0f, 255.0f));
                } else {
                    // Autumn leaves: gold, orange, crimson, and 5-lobed maple leaf
                    static const uint8_t kAut[4][3] = {
                        { 255, 198, 46 }, { 255, 120, 26 }, { 228, 56, 38 }, { 246, 108, 28 }
                    };
                    const uint8_t* aCol = kAut[s];
                    if (s < 3) {
                        float halfW = (u >= -1.0f && u <= 1.0f) ? (1.0f - u * u) * 0.58f : -0.5f;
                        cov = ClampFloat(0.14f - (fabsf(v) - halfW) * 3.0f, 0.0f, 1.0f);
                    } else {
                        float ang = atan2f(v, u);
                        float dist = sqrtf(u * u + v * v);
                        float lobe = 0.44f + 0.48f * powf(0.5f + 0.5f * cosf(ang * 5.0f), 1.6f);
                        if (ang < -2.3f || ang > 2.3f) lobe *= 0.65f; // Stem side indentation
                        cov = ClampFloat((lobe - dist) * 3.8f, 0.0f, 1.0f);
                    }
                    float tipGrad = ClampFloat(0.5f + 0.5f * u, 0.0f, 1.0f);
                    rr = aCol[0];
                    gg = static_cast<uint8_t>(ClampFloat(aCol[1] + 35.0f * tipGrad, 0.0f, 255.0f));
                    bb = aCol[2];
                }

                if (cov > 0.01f) {
                    uint8_t ia = static_cast<uint8_t>(cov * 255.0f);
                    m_sprites[s].pixels[y * sz + x] = PackPremulARGB(ia, rr, gg, bb);
                }
            }
        }
    }
}

bool Renderer::Resize(int width, int height, float dpiScale) {
    if (width < 64) width = 64;
    if (height < 64) height = 64;
    if (width == m_width && height == m_height && fabsf(dpiScale - m_dpiScale) < 0.01f && m_pixels != nullptr) {
        return true;
    }

    FreeSurface();

    HDC hdcScreen = GetDC(nullptr);
    m_hdcMem = CreateCompatibleDC(hdcScreen);

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height; // Top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    m_hbmp = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdcScreen);

    if (!m_hbmp || !bits) {
        FreeSurface();
        return false;
    }

    m_hbmpOld = static_cast<HBITMAP>(SelectObject(m_hdcMem, m_hbmp));
    m_pixels = static_cast<uint32_t*>(bits);
    m_width = width;
    m_height = height;
    m_dpiScale = dpiScale;
    memset(m_pixels, 0, static_cast<size_t>(width) * height * 4);

    m_tileCols = (width + kTileSize - 1) / kTileSize;
    m_tileRows = (height + kTileSize - 1) / kTileSize;
    m_tileCount = m_tileCols * m_tileRows;

    HANDLE heap = GetProcessHeap();
    m_prevTiles = static_cast<uint8_t*>(HeapAlloc(heap, HEAP_ZERO_MEMORY, m_tileCount));
    m_currTiles = static_cast<uint8_t*>(HeapAlloc(heap, HEAP_ZERO_MEMORY, m_tileCount));

    m_prevDirtyRect = { 0, 0, width, height };
    m_currDirtyRect = { width, height, 0, 0 };
    m_prevMinTx = 0; m_prevMaxTx = m_tileCols - 1;
    m_prevMinTy = 0; m_prevMaxTy = m_tileRows - 1;
    m_currMinTx = m_tileCols; m_currMaxTx = -1;
    m_currMinTy = m_tileRows; m_currMaxTy = -1;
    m_forceFullPresent = true;

    BakeSprites(dpiScale, m_bakedSeason);
    return true;
}

void Renderer::ClearPrevTiles() {
    if (!m_pixels || !m_prevTiles) return;
    if (m_prevMaxTx >= m_prevMinTx && m_prevMaxTy >= m_prevMinTy) {
        int ty0 = m_prevMinTy < 0 ? 0 : m_prevMinTy;
        int ty1 = m_prevMaxTy >= m_tileRows ? (m_tileRows - 1) : m_prevMaxTy;
        int tx0 = m_prevMinTx < 0 ? 0 : m_prevMinTx;
        int tx1 = m_prevMaxTx >= m_tileCols ? (m_tileCols - 1) : m_prevMaxTx;
        for (int ty = ty0; ty <= ty1; ++ty) {
            int y0 = ty * kTileSize;
            int y1 = y0 + kTileSize;
            if (y1 > m_height) y1 = m_height;
            int rowOffset = ty * m_tileCols;

            for (int tx = tx0; tx <= tx1; ++tx) {
                if (!m_prevTiles[rowOffset + tx]) continue;
                int x0 = tx * kTileSize;
                int x1 = x0 + kTileSize;
                if (x1 > m_width) x1 = m_width;
                size_t spanBytes = static_cast<size_t>(x1 - x0) * 4;
                for (int y = y0; y < y1; ++y) {
                    memset(m_pixels + static_cast<size_t>(y) * m_width + x0, 0, spanBytes);
                }
            }
        }
    }
    memset(m_currTiles, 0, m_tileCount);
    m_currDirtyRect = { m_width, m_height, 0, 0 };
    m_currMinTx = m_tileCols; m_currMaxTx = -1;
    m_currMinTy = m_tileRows; m_currMaxTy = -1;
}

void Renderer::MarkDirty(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > m_width) x1 = m_width;
    if (y1 > m_height) y1 = m_height;
    if (x0 >= x1 || y0 >= y1) return;

    if (x0 < m_currDirtyRect.left) m_currDirtyRect.left = x0;
    if (y0 < m_currDirtyRect.top) m_currDirtyRect.top = y0;
    if (x1 > m_currDirtyRect.right) m_currDirtyRect.right = x1;
    if (y1 > m_currDirtyRect.bottom) m_currDirtyRect.bottom = y1;

    int tx0 = x0 / kTileSize;
    int ty0 = y0 / kTileSize;
    int tx1 = (x1 - 1) / kTileSize;
    int ty1 = (y1 - 1) / kTileSize;
    if (tx0 < m_currMinTx) m_currMinTx = tx0;
    if (tx1 > m_currMaxTx) m_currMaxTx = tx1;
    if (ty0 < m_currMinTy) m_currMinTy = ty0;
    if (ty1 > m_currMaxTy) m_currMaxTy = ty1;
    if (m_currTiles) {
        for (int ty = ty0; ty <= ty1; ++ty) {
            memset(m_currTiles + ty * m_tileCols + tx0, 1, tx1 - tx0 + 1);
        }
    }
}

inline void Renderer::BlendPixel(int x, int y, uint32_t srcPremul) {
    if (x < 0 || x >= m_width || y < 0 || y >= m_height) return;
    uint32_t& dst = m_pixels[static_cast<size_t>(y) * m_width + x];
    dst = BlendSrcOver(dst, srcPremul);
}

inline void Renderer::BlendPixelClipped(int x, int y, uint32_t srcPremul, const SnowSim& sim, bool checkClip) {
    if (x < 0 || x >= m_width || y < 0 || y >= m_height) return;
    if (checkClip && sim.IsPixelBehindAnyWindow(x, y)) return;
    uint32_t& dst = m_pixels[static_cast<size_t>(y) * m_width + x];
    dst = BlendSrcOver(dst, srcPremul);
}

void Renderer::FillAACircle(float cx, float cy, float r, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC,
                            const SnowSim& sim, bool checkClip) {
    int x0 = ClampInt(static_cast<int>(floorf(cx - r - 1.0f)), 0, m_width);
    int y0 = ClampInt(static_cast<int>(floorf(cy - r - 1.0f)), 0, m_height);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + r + 1.0f)), 0, m_width);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + r + 1.0f)), 0, m_height);
    if (x0 >= x1 || y0 >= y1) return;
    MarkDirty(x0, y0, x1, y1);

    float rOuter2 = (r + 0.5f) * (r + 0.5f);
    float rInner = r - 0.5f;
    float rInner2 = rInner > 0.0f ? (rInner * rInner) : -1.0f;
    uint32_t solidCol = PackPremulARGB(a, rC, gC, bC);

    for (int y = y0; y < y1; ++y) {
        float dy = (y + 0.5f) - cy;
        float dy2 = dy * dy;
        for (int x = x0; x < x1; ++x) {
            float dx = (x + 0.5f) - cx;
            float d2 = dx * dx + dy2;
            if (d2 >= rOuter2) continue;
            if (d2 <= rInner2) {
                BlendPixelClipped(x, y, solidCol, sim, checkClip);
            } else {
                float d = sqrtf(d2);
                float cov = ClampFloat(r + 0.5f - d, 0.0f, 1.0f);
                if (cov > 0.01f) {
                    uint8_t pa = Mul255(a, static_cast<uint8_t>(cov * 255.0f));
                    BlendPixelClipped(x, y, PackPremulARGB(pa, rC, gC, bC), sim, checkClip);
                }
            }
        }
    }
}

void Renderer::FillShadedSnowball(float cx, float cy, float r, const SnowSim& sim, bool checkClip) {
    int x0 = ClampInt(static_cast<int>(floorf(cx - r - 1.0f)), 0, m_width);
    int y0 = ClampInt(static_cast<int>(floorf(cy - r - 1.0f)), 0, m_height);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + r + 1.0f)), 0, m_width);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + r + 1.0f)), 0, m_height);
    if (x0 >= x1 || y0 >= y1) return;
    MarkDirty(x0, y0, x1, y1);

    float rOuter2 = (r + 0.5f) * (r + 0.5f);
    float rInner = r - 0.5f;
    float rInner2 = rInner > 0.0f ? (rInner * rInner) : -1.0f;
    float invR = 1.0f / (r + 1.0f);

    for (int y = y0; y < y1; ++y) {
        float dy = (y + 0.5f) - cy;
        float dy2 = dy * dy;
        for (int x = x0; x < x1; ++x) {
            float dx = (x + 0.5f) - cx;
            float d2 = dx * dx + dy2;
            if (d2 >= rOuter2) continue;
            float cov = 1.0f;
            if (d2 > rInner2) {
                cov = ClampFloat(r + 0.5f - sqrtf(d2), 0.0f, 1.0f);
                if (cov <= 0.01f) continue;
            }
            float light = ClampFloat(0.68f - (dx * 0.45f + dy * 0.55f) * invR * 0.45f, 0.0f, 1.0f);
            uint8_t rr = static_cast<uint8_t>(212 + 43 * light);
            uint8_t gg = static_cast<uint8_t>(228 + 27 * light);
            uint8_t bb = static_cast<uint8_t>(246 + 9 * light);
            uint8_t pa = static_cast<uint8_t>(cov * 250.0f);
            BlendPixelClipped(x, y, PackPremulARGB(pa, rr, gg, bb), sim, checkClip);
        }
    }
}

void Renderer::FillAARoundRect(float x0, float y0, float x1, float y1, float rad,
                               uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC,
                               const SnowSim& sim, bool checkClip) {
    int ix0 = ClampInt(static_cast<int>(floorf(x0 - 1.0f)), 0, m_width);
    int iy0 = ClampInt(static_cast<int>(floorf(y0 - 1.0f)), 0, m_height);
    int ix1 = ClampInt(static_cast<int>(ceilf(x1 + 1.0f)), 0, m_width);
    int iy1 = ClampInt(static_cast<int>(ceilf(y1 + 1.0f)), 0, m_height);
    if (ix0 >= ix1 || iy0 >= iy1) return;
    MarkDirty(ix0, iy0, ix1, iy1);

    float hw = (x1 - x0) * 0.5f;
    float hh = (y1 - y0) * 0.5f;
    float cx = (x0 + x1) * 0.5f;
    float cy = (y0 + y1) * 0.5f;
    float r = rad;
    if (r > hw) r = hw;
    if (r > hh) r = hh;
    float bhx = hw - r;
    float bhy = hh - r;

    for (int y = iy0; y < iy1; ++y) {
        float py = fabsf((y + 0.5f) - cy) - bhy;
        for (int x = ix0; x < ix1; ++x) {
            float px = fabsf((x + 0.5f) - cx) - bhx;
            float qx = px > 0.0f ? px : 0.0f;
            float qy = py > 0.0f ? py : 0.0f;
            float inner = px > py ? px : py;
            if (inner > 0.0f) inner = 0.0f;
            float sdf = sqrtf(qx * qx + qy * qy) + inner - r;
            float cov = ClampFloat(0.5f - sdf, 0.0f, 1.0f);
            if (cov > 0.01f) {
                uint8_t pa = Mul255(a, static_cast<uint8_t>(cov * 255.0f));
                BlendPixelClipped(x, y, PackPremulARGB(pa, rC, gC, bC), sim, checkClip);
            }
        }
    }
}

void Renderer::DrawAACapsule(float x0, float y0, float x1, float y1, float halfThick,
                             uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC,
                             const SnowSim& sim, bool checkClip) {
    float minX = (x0 < x1 ? x0 : x1) - halfThick - 1.5f;
    float maxX = (x0 > x1 ? x0 : x1) + halfThick + 1.5f;
    float minY = (y0 < y1 ? y0 : y1) - halfThick - 1.5f;
    float maxY = (y0 > y1 ? y0 : y1) + halfThick + 1.5f;

    int ix0 = ClampInt(static_cast<int>(floorf(minX)), 0, m_width);
    int iy0 = ClampInt(static_cast<int>(floorf(minY)), 0, m_height);
    int ix1 = ClampInt(static_cast<int>(ceilf(maxX)), 0, m_width);
    int iy1 = ClampInt(static_cast<int>(ceilf(maxY)), 0, m_height);
    if (ix0 >= ix1 || iy0 >= iy1) return;
    MarkDirty(ix0, iy0, ix1, iy1);

    for (int y = iy0; y < iy1; ++y) {
        for (int x = ix0; x < ix1; ++x) {
            float d = DistPointToSegment(x + 0.5f, y + 0.5f, x0, y0, x1, y1);
            float cov = ClampFloat(halfThick + 0.5f - d, 0.0f, 1.0f);
            if (cov > 0.01f) {
                uint8_t pa = Mul255(a, static_cast<uint8_t>(cov * 255.0f));
                BlendPixelClipped(x, y, PackPremulARGB(pa, rC, gC, bC), sim, checkClip);
            }
        }
    }
}

void Renderer::FillTriangle(float x0, float y0, float x1, float y1, float x2, float y2,
                            uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC,
                            const SnowSim& sim, bool checkClip) {
    float minX = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
    float maxX = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
    float minY = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
    float maxY = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);

    int ix0 = ClampInt(static_cast<int>(floorf(minX - 1.0f)), 0, m_width);
    int iy0 = ClampInt(static_cast<int>(floorf(minY - 1.0f)), 0, m_height);
    int ix1 = ClampInt(static_cast<int>(ceilf(maxX + 1.0f)), 0, m_width);
    int iy1 = ClampInt(static_cast<int>(ceilf(maxY + 1.0f)), 0, m_height);
    if (ix0 >= ix1 || iy0 >= iy1) return;
    MarkDirty(ix0, iy0, ix1, iy1);

    auto edge = [](float ax, float ay, float bx, float by, float px, float py) {
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
    };
    float area = edge(x0, y0, x1, y1, x2, y2);
    if (fabsf(area) < 1e-4f) return;
    float sign = area > 0.0f ? 1.0f : -1.0f;

    uint32_t col = PackPremulARGB(a, rC, gC, bC);
    for (int y = iy0; y < iy1; ++y) {
        float py = y + 0.5f;
        for (int x = ix0; x < ix1; ++x) {
            float px = x + 0.5f;
            float e0 = edge(x0, y0, x1, y1, px, py) * sign;
            float e1 = edge(x1, y1, x2, y2, px, py) * sign;
            float e2 = edge(x2, y2, x0, y0, px, py) * sign;
            if (e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f) {
                BlendPixelClipped(x, y, col, sim, checkClip);
            }
        }
    }
}

void Renderer::DrawWindowSnow(const SnowSim& sim) {
    int count = sim.PileCount();
    const WindowSnowPile* piles = sim.Piles();
    int cornerFadeBins = ClampInt(static_cast<int>(3.0f * sim.DpiScale()), 2, 6);

    for (int i = 0; i < count; ++i) {
        const WindowSnowPile& p = piles[i];
        if (!p.heights || p.binCount <= 0) continue;

        int topY = p.rect.top;
        if (topY <= 0 || topY >= m_height) continue;

        int minDrawY = topY;
        int maxDrawX = p.rect.left;
        int minDrawX = p.rect.right;
        bool drewAny = false;

        for (int b = 0; b < p.binCount; ++b) {
            if (p.occluded && p.occluded[b]) continue;
            int hFixed = p.heights[b];
            if (hFixed < 4) continue;

            // Slight taper near rounded Win11 corners
            if (b < cornerFadeBins) {
                hFixed = (hFixed * (b + 1)) / (cornerFadeBins + 1);
            } else if (b >= p.binCount - cornerFadeBins) {
                int fromRight = p.binCount - 1 - b;
                hFixed = (hFixed * (fromRight + 1)) / (cornerFadeBins + 1);
            }
            if (hFixed < 4) continue;

            int xStart = p.rect.left + b * kBinWidth;
            int xEnd = xStart + kBinWidth;
            if (xStart < 0) xStart = 0;
            if (xEnd > p.rect.right) xEnd = p.rect.right;
            if (xEnd > m_width) xEnd = m_width;
            if (xStart >= xEnd) continue;

            int ceilY = sim.GetCeilingYForPile(i, xStart);
            if (xEnd - 1 > xStart) {
                int ceilR = sim.GetCeilingYForPile(i, xEnd - 1);
                if (ceilR > ceilY) ceilY = ceilR;
            }
            if (ceilY > topY) continue;

            int fullPx = hFixed >> 4;
            int fracAlpha = ((hFixed & 15) * 240) >> 4;
            int yTop = topY - fullPx;
            if (yTop < ceilY) {
                yTop = ceilY;
                fracAlpha = 0;
            }

            if (yTop - 1 < minDrawY) minDrawY = yTop - 1;
            if (xStart < minDrawX) minDrawX = xStart;
            if (xEnd > maxDrawX) maxDrawX = xEnd;
            drewAny = true;

            // Subpixel anti-aliased top rim pixel (direct row write on freshly cleared surface)
            if (fracAlpha > 8 && yTop - 1 >= ceilY && yTop - 1 >= 0) {
                uint8_t rr, gg, bb;
                GetPileRimRGB(sim.CurrentSeason(), rr, gg, bb);
                uint32_t topCol = PackPremulARGB(static_cast<uint8_t>(fracAlpha), rr, gg, bb);
                uint32_t* rowTop = m_pixels + static_cast<size_t>(yTop - 1) * m_width;
                for (int x = xStart; x < xEnd; ++x) rowTop[x] = BlendSrcOver(rowTop[x], topCol);
            }

            // Fill body with seasonal shading + subtle frost sparkle glints (direct row span loop!)
            int spanH = topY - yTop;
            uint32_t frameTick = static_cast<uint32_t>(GetTickCount64() / 160ULL);
            for (int y = yTop; y < topY; ++y) {
                if (y < 0 || y >= m_height) continue;
                int distTop = y - yTop;
                uint32_t col = GetPileColor(sim.CurrentSeason(), b, distTop, spanH, topY - 1 - y, 240);
                uint32_t* row = m_pixels + static_cast<size_t>(y) * m_width;
                for (int x = xStart; x < xEnd; ++x) row[x] = BlendSrcOver(row[x], col);
                if (sim.CurrentSeason() == Season::Winter && distTop == 1 && spanH >= 4) {
                    uint32_t sp = ((static_cast<uint32_t>(b) * 2654435761u) ^ (frameTick + p.visualSeed)) & 1023u;
                    if (sp == 7u && xStart < m_width) {
                        row[xStart] = BlendSrcOver(row[xStart], PackPremulARGB(220, 255, 255, 255));
                    }
                }
            }
            // Delicate cool ambient-occlusion contact shadow directly under settled snow on window top edge!
            if (spanH >= 3 && topY >= 0 && topY < m_height) {
                uint8_t aoA = static_cast<uint8_t>(ClampInt(22 + spanH * 3, 20, 56));
                uint32_t aoCol = (sim.CurrentSeason() == Season::Winter)
                    ? PackPremulARGB(aoA, 96, 134, 186)
                    : PackPremulARGB(aoA, 38, 46, 54);
                uint32_t* aoRow = m_pixels + static_cast<size_t>(topY) * m_width;
                for (int x = xStart; x < xEnd; ++x) aoRow[x] = BlendSrcOver(aoRow[x], aoCol);
            }
        }

        if (drewAny) {
            MarkDirty(minDrawX - 2, minDrawY - 2, maxDrawX + 2, topY + 2);
        }
    }
}

void Renderer::DrawGroundSnow(const SnowSim& sim) {
    const uint16_t* g = sim.GroundSnow();
    int bins = sim.GroundBins();
    int groundY = sim.GroundY();
    if (!g || bins <= 0 || groundY <= 0 || groundY > m_height) return;

    int minY = groundY;
    int minX = m_width;
    int maxX = 0;
    bool drewAny = false;

    int maxGroundPx = static_cast<int>(ceilf(kMaxGroundSnowPx * sim.DpiScale())) + 4;
    bool checkClip = false;
    for (int i = 0; i < sim.PileCount(); ++i) {
        if (sim.Piles()[i].rect.bottom > groundY - maxGroundPx) {
            checkClip = true;
            break;
        }
    }

    for (int b = 0; b < bins; ++b) {
        int hFixed = g[b];
        if (hFixed < 4) continue;

        int xStart = b * kBinWidth;
        int xEnd = xStart + kBinWidth;
        if (xEnd > m_width) xEnd = m_width;
        if (xStart >= xEnd) continue;

        int fullPx = hFixed >> 4;
        int fracAlpha = ((hFixed & 15) * 242) >> 4;
        int yTop = groundY - fullPx;
        if (yTop < 0) yTop = 0;

        if (yTop - 1 < minY) minY = yTop - 1;
        if (xStart < minX) minX = xStart;
        if (xEnd > maxX) maxX = xEnd;
        drewAny = true;

        if (fracAlpha > 8 && yTop - 1 >= 0) {
            uint8_t rr, gg, bb;
            GetPileRimRGB(sim.CurrentSeason(), rr, gg, bb);
            uint32_t topCol = PackPremulARGB(static_cast<uint8_t>(fracAlpha), rr, gg, bb);
            uint32_t* rowTop = m_pixels + static_cast<size_t>(yTop - 1) * m_width;
            if (!checkClip) {
                for (int x = xStart; x < xEnd; ++x) rowTop[x] = BlendSrcOver(rowTop[x], topCol);
            } else {
                for (int x = xStart; x < xEnd; ++x) {
                    if (!sim.IsPixelBehindAnyWindow(x, yTop - 1)) rowTop[x] = BlendSrcOver(rowTop[x], topCol);
                }
            }
        }

        int spanH = groundY - yTop;
        for (int y = yTop; y < groundY; ++y) {
            int distTop = y - yTop;
            uint32_t col = GetPileColor(sim.CurrentSeason(), b, distTop, spanH, groundY - 1 - y, 242);
            uint32_t* row = m_pixels + static_cast<size_t>(y) * m_width;
            if (!checkClip) {
                for (int x = xStart; x < xEnd; ++x) row[x] = col; // Fast direct write on empty cleared bottom band
            } else {
                for (int x = xStart; x < xEnd; ++x) {
                    if (!sim.IsPixelBehindAnyWindow(x, y)) row[x] = col;
                }
            }
        }
    }

    if (drewAny) {
        MarkDirty(minX - 2, minY - 2, maxX + 2, groundY + 2);
    }
}

void Renderer::DrawWindowOverhangs(const SnowSim& sim) {
    int count = sim.PileCount();
    const WindowSnowPile* piles = sim.Piles();
    Season season = sim.CurrentSeason();
    float s = sim.DpiScale();

    for (int i = 0; i < count; ++i) {
        const WindowSnowPile& p = piles[i];
        if (p.overhangLevel < 16 || p.width < static_cast<int>(90.0f * s)) continue;
        float growth = ClampFloat(static_cast<float>(p.overhangLevel) / 100.0f, 0.0f, 1.0f);
        int botY = p.rect.bottom;
        if (botY <= 10 || botY >= m_height - 6) continue;

        uint32_t h = p.visualSeed;
        auto nextH = [&]() -> uint32_t {
            h = h * 1664525u + 1013904223u;
            return h;
        };

        int spacing = static_cast<int>(38.0f * s);
        if (spacing < 22) spacing = 22;
        int xStart = p.rect.left + static_cast<int>(18.0f * s);
        int xEnd = p.rect.right - static_cast<int>(18.0f * s);

        int slotIdx = 0;
        for (int hx = xStart; hx < xEnd && slotIdx < 64; hx += spacing, ++slotIdx) {
            uint32_t r0 = nextH();
            if ((r0 & 3u) == 0u) continue; // Organic gaps!
            if (((p.overhangMask >> slotIdx) & 1ULL) == 0ULL) continue; // Snapped off by user cursor or shake!
            int px = hx + static_cast<int>((r0 >> 8) % 14u) - 7;
            if (px <= p.rect.left + 8 || px >= p.rect.right - 8) continue;

            // Clip check only against windows in front of window i!
            bool occluded = false;
            for (int j = 0; j < i; ++j) {
                const RECT& front = piles[j].rect;
                if (px >= front.left && px < front.right && botY + 2 >= front.top && botY < front.bottom) {
                    occluded = true;
                    break;
                }
            }
            if (occluded) continue;

            float fLen = (7.0f + ((r0 >> 16) % 11u)) * growth * s;
            float fx = static_cast<float>(px);
            float fy = static_cast<float>(botY);

            if (season == Season::Winter) {
                // Sculpted multi-faceted crystalline icicle: frosted collar, ribbed taper, specular spine & gleaming droplet tip!
                float hw = (2.4f + ((r0 >> 2) & 3u) * 0.65f) * s;
                float iceLen = fLen * 1.25f;
                // Frosted root collar hugging the window bottom rim
                FillAACircle(fx, fy + 0.3f * s, hw * 1.05f, 185, 224, 244, 255, sim, false);
                FillAACircle(fx, fy + 0.2f * s, hw * 0.68f, 215, 248, 252, 255, sim, false);
                // Cool cyan-blue outer facet & deeper steel-blue right shadow ridge
                FillTriangle(fx - hw, fy - 0.3f, fx + hw, fy - 0.3f, fx, fy + iceLen, 205, 162, 218, 255, sim, false);
                FillTriangle(fx + hw * 0.1f, fy, fx + hw * 0.92f, fy, fx + hw * 0.12f, fy + iceLen * 0.88f, 110, 96, 152, 224, sim, false);
                // Subtle organic ridge bulge mid-way down longer icicles
                if (iceLen > 12.0f * s) {
                    FillTriangle(fx - hw * 0.72f, fy + iceLen * 0.30f, fx + hw * 0.72f, fy + iceLen * 0.30f,
                                 fx, fy + iceLen * 0.68f, 145, 198, 238, 255, sim, false);
                }
                // Bright white left-edge specular highlight spine
                DrawAACapsule(fx - hw * 0.36f, fy + 0.6f * s, fx - hw * 0.04f, fy + iceLen * 0.80f,
                              0.55f * s, 235, 255, 255, 255, sim, false);
                // Shimmering droplet tip (gentle pulse!)
                float dripGlow = 0.5f + 0.5f * sinf(static_cast<float>(GetTickCount64() % 3140ULL) * 0.002f + slotIdx * 1.7f);
                FillAACircle(fx, fy + iceLen + 0.5f * s, (1.15f + 0.35f * dripGlow) * s,
                             static_cast<uint8_t>(185 + 65 * dripGlow), 232, 248, 255, sim, false);
            } else if (season == Season::Spring) {
                // Hanging curved sakura vine with layered 5-petal blossom & golden stamen!
                DrawAACapsule(fx, fy - 0.5f, fx + 1.8f * s, fy + fLen * 0.80f, 0.85f * s, 220, 82, 162, 82, sim, false);
                float bx = fx + 1.8f * s, by = fy + fLen * 0.82f;
                for (int bp = 0; bp < 5; ++bp) {
                    float ang = bp * 1.2566f + slotIdx * 0.5f;
                    FillAACircle(bx + cosf(ang) * 1.9f * s * growth, by + sinf(ang) * 1.9f * s * growth,
                                 1.5f * s * growth, 235, 255, 176, 214, sim, false);
                }
                FillAACircle(bx, by, 1.0f * s * growth, 245, 255, 228, 118, sim, false);
            } else if (season == Season::Summer) {
                // Lush hanging green ivy tendril + twin leaves + sunlit bloom
                DrawAACapsule(fx, fy - 0.5f, fx - 1.6f * s, fy + fLen * 0.90f, 1.0f * s, 225, 56, 168, 68, sim, false);
                FillAACircle(fx + 0.8f * s, fy + fLen * 0.45f, 1.7f * s * growth, 220, 74, 198, 86, sim, false);
                FillAACircle(fx - 2.2f * s, fy + fLen * 0.65f, 1.6f * s * growth, 220, 62, 182, 78, sim, false);
                FillAACircle(fx - 1.6f * s, fy + fLen * 0.90f, 2.3f * s * growth, 242, 255, 218, 62, sim, false);
                FillAACircle(fx - 1.6f * s, fy + fLen * 0.90f, 0.9f * s * growth, 250, 128, 82, 32, sim, false);
            } else {
                // Autumn golden-crimson leaf cluster!
                uint8_t lr = (r0 & 4u) ? 248 : 226, lg = (r0 & 4u) ? 168 : 76, lb = 36;
                DrawAACapsule(fx, fy - 0.5f, fx + 1.1f * s, fy + fLen * 0.65f, 0.72f * s, 215, 118, 78, 42, sim, false);
                FillAACircle(fx + 1.1f * s, fy + fLen * 0.70f, 2.8f * s * growth, 236, lr, lg, lb, sim, false);
                FillAACircle(fx - 0.8f * s, fy + fLen * 0.52f, 2.0f * s * growth, 218, 255, 186, 62, sim, false);
            }
        }
    }
}

void Renderer::DrawSnowmanGeometry(float cx, float gy, float s, const SnowmanState& sm, const SnowSim& sim, bool checkClip) {
    static const uint8_t kScarfColors[4][3] = {
        { 225, 45, 52 }, { 46, 138, 230 }, { 36, 172, 108 }, { 240, 165, 30 }
    };
    const uint8_t* sc = kScarfColors[sm.scarfStyle & 3];
    uint8_t wv = sm.variant % 5;

    if (wv == 3) {
        // Variant 3: Cozy Chibi Winter Penguin in Scarf!
        FillAARoundRect(cx - 13.0f * s, gy - 2.5f * s, cx + 13.0f * s, gy + 0.5f * s, 1.5f * s, 90, 120, 150, 185, sim, checkClip);
        // Orange webbed feet
        FillAARoundRect(cx - 9.5f * s, gy - 4.0f * s, cx - 2.5f * s, gy - 0.5f * s, 1.5f * s, 254, 248, 138, 24, sim, checkClip);
        FillAARoundRect(cx + 2.5f * s, gy - 4.0f * s, cx + 9.5f * s, gy - 0.5f * s, 1.5f * s, 254, 248, 138, 24, sim, checkClip);
        // Flippers
        DrawAACapsule(cx - 10.5f * s, gy - 19.0f * s, cx - 15.0f * s, gy - 10.5f * s, 2.3f * s, 252, 34, 42, 62, sim, checkClip);
        DrawAACapsule(cx + 10.5f * s, gy - 19.0f * s, cx + 15.0f * s, gy - 10.5f * s, 2.3f * s, 252, 34, 42, 62, sim, checkClip);
        // Round slate-navy penguin body & snowy cream belly
        FillAACircle(cx, gy - 15.5f * s, 12.2f * s, 254, 38, 46, 68, sim, checkClip);
        FillAACircle(cx, gy - 13.5f * s, 8.5f * s, 254, 246, 250, 255, sim, checkClip);
        // Head + cheek shine
        FillAACircle(cx, gy - 29.0f * s, 9.2f * s, 254, 38, 46, 68, sim, checkClip);
        FillAACircle(cx - 3.0f * s, gy - 28.0f * s, 3.6f * s, 252, 246, 250, 255, sim, checkClip);
        FillAACircle(cx + 3.0f * s, gy - 28.0f * s, 3.6f * s, 252, 246, 250, 255, sim, checkClip);
        // Cozy scarf
        FillAARoundRect(cx - 8.5f * s, gy - 23.0f * s, cx + 8.5f * s, gy - 19.5f * s, 1.6f * s, 252, sc[0], sc[1], sc[2], sim, checkClip);
        DrawAACapsule(cx - 3.5f * s, gy - 20.5f * s, cx - 6.0f * s, gy - 13.5f * s, 1.8f * s, 252, sc[0], sc[1], sc[2], sim, checkClip);
        // Eyes + cute golden beak!
        FillAACircle(cx - 3.0f * s, gy - 29.2f * s, 1.25f * s, 255, 18, 22, 30, sim, checkClip);
        FillAACircle(cx + 3.0f * s, gy - 29.2f * s, 1.25f * s, 255, 18, 22, 30, sim, checkClip);
        FillTriangle(cx - 2.6f * s, gy - 27.2f * s, cx + 2.6f * s, gy - 27.2f * s, cx, gy - 24.4f * s, 255, 255, 168, 28, sim, checkClip);
        return;
    }
    if (wv == 4) {
        // Variant 4: Cozy Glowing Snow Igloo + Polar Flag!
        FillAARoundRect(cx - 17.0f * s, gy - 2.5f * s, cx + 17.0f * s, gy + 0.5f * s, 1.5f * s, 90, 120, 150, 185, sim, checkClip);
        FillShadedSnowball(cx, gy - 4.0f * s, 14.5f * s, sim, checkClip);
        FillAARoundRect(cx - 15.5f * s, gy - 5.0f * s, cx + 15.5f * s, gy - 0.5f * s, 2.0f * s, 252, 220, 236, 252, sim, checkClip);
        // Ice block courses
        DrawAACapsule(cx - 11.5f * s, gy - 10.0f * s, cx + 11.5f * s, gy - 10.0f * s, 0.45f * s, 130, 142, 182, 225, sim, checkClip);
        DrawAACapsule(cx - 8.0f * s, gy - 14.5f * s, cx + 8.0f * s, gy - 14.5f * s, 0.45f * s, 130, 142, 182, 225, sim, checkClip);
        // Warm glowing arched doorway
        FillAACircle(cx, gy - 6.8f * s, 5.2f * s, 250, 248, 252, 255, sim, checkClip);
        FillAACircle(cx, gy - 6.2f * s, 3.6f * s, 254, 255, 198, 86, sim, checkClip);
        FillAARoundRect(cx - 3.6f * s, gy - 6.2f * s, cx + 3.6f * s, gy - 0.8f * s, 0.8f * s, 254, 255, 178, 64, sim, checkClip);
        // Tiny flag on top!
        DrawAACapsule(cx, gy - 18.0f * s, cx, gy - 27.5f * s, 0.7f * s, 250, 110, 74, 44, sim, checkClip);
        FillTriangle(cx, gy - 27.5f * s, cx, gy - 22.0f * s, cx + 7.5f * s, gy - 24.8f * s, 252, sc[0], sc[1], sc[2], sim, checkClip);
        return;
    }

    if (wv == 2) {
        // Variant 2: Cute Winter Snow-Bunny!
        FillAARoundRect(cx - 14.0f * s, gy - 2.5f * s, cx + 14.0f * s, gy + 0.5f * s,
                        1.5f * s, 90, 120, 150, 185, sim, checkClip);
        // Bunny ears above head
        float rBot = 12.0f * s, yBot = gy - rBot + 1.0f * s;
        float rTop = 8.4f * s, yTop = yBot - rBot - rTop + 4.5f * s;
        DrawAACapsule(cx - 3.6f * s, yTop - 6.0f * s, cx - 5.2f * s, yTop - 16.5f * s, 2.5f * s, 250, 240, 248, 255, sim, checkClip);
        DrawAACapsule(cx + 3.6f * s, yTop - 6.0f * s, cx + 5.2f * s, yTop - 16.5f * s, 2.5f * s, 250, 240, 248, 255, sim, checkClip);
        DrawAACapsule(cx - 3.6f * s, yTop - 7.5f * s, cx - 5.0f * s, yTop - 15.2f * s, 1.2f * s, 235, 255, 175, 198, sim, checkClip);
        DrawAACapsule(cx + 3.6f * s, yTop - 7.5f * s, cx + 5.0f * s, yTop - 15.2f * s, 1.2f * s, 235, 255, 175, 198, sim, checkClip);
        FillShadedSnowball(cx, yBot, rBot, sim, checkClip);
        FillShadedSnowball(cx, yTop, rTop, sim, checkClip);
        // Scarf
        float neckY = yTop + rTop - 1.5f * s;
        FillAARoundRect(cx - 7.5f * s, neckY - 1.4f * s, cx + 7.5f * s, neckY + 2.2f * s, 1.6f * s, 250, sc[0], sc[1], sc[2], sim, checkClip);
        DrawAACapsule(cx - 3.5f * s, neckY + 1.5f * s, cx - 5.5f * s, neckY + 7.5f * s, 1.8f * s, 250, sc[0], sc[1], sc[2], sim, checkClip);
        // Rosy cheeks, crisp eyes, pink nose!
        FillAACircle(cx - 4.4f * s, yTop + 1.5f * s, 1.6f * s, 140, 255, 130, 165, sim, checkClip);
        FillAACircle(cx + 4.4f * s, yTop + 1.5f * s, 1.6f * s, 140, 255, 130, 165, sim, checkClip);
        FillAACircle(cx - 2.6f * s, yTop - 1.2f * s, 1.25f * s, 255, 18, 22, 30, sim, checkClip);
        FillAACircle(cx + 2.6f * s, yTop - 1.2f * s, 1.25f * s, 255, 18, 22, 30, sim, checkClip);
        FillAACircle(cx, yTop + 0.8f * s, 1.15f * s, 255, 255, 108, 148, sim, checkClip);
        return;
    }

    // Subtle ground snow shadow ellipse
    FillAARoundRect(cx - 14.0f * s, gy - 2.5f * s, cx + 14.0f * s, gy + 0.5f * s,
                    1.5f * s, 90, 120, 150, 185, sim, checkClip);

    // Stick arms
    DrawAACapsule(cx - 8.0f * s, gy - 25.0f * s, cx - 19.0f * s, gy - 32.0f * s, 1.0f * s, 240, 102, 66, 38, sim, checkClip);
    DrawAACapsule(cx - 16.0f * s, gy - 30.0f * s, cx - 19.0f * s, gy - 35.0f * s, 0.7f * s, 240, 102, 66, 38, sim, checkClip);
    DrawAACapsule(cx + 8.0f * s, gy - 25.0f * s, cx + 19.0f * s, gy - 31.0f * s, 1.0f * s, 240, 102, 66, 38, sim, checkClip);
    DrawAACapsule(cx + 16.0f * s, gy - 29.5f * s, cx + 20.0f * s, gy - 34.0f * s, 0.7f * s, 240, 102, 66, 38, sim, checkClip);

    // 3 stacked snowballs
    float rBot = 12.5f * s;
    float yBot = gy - rBot + 1.0f * s;
    float rMid = 9.5f * s;
    float yMid = gy - 2.0f * rBot - rMid + 4.5f * s;
    float rTop = 7.4f * s;
    float yTop = yMid - rMid - rTop + 2.5f * s;

    FillShadedSnowball(cx, yBot, rBot, sim, checkClip);
    FillShadedSnowball(cx, yMid, rMid, sim, checkClip);
    FillShadedSnowball(cx, yTop, rTop, sim, checkClip);

    // Coal buttons on torso
    FillAACircle(cx - 0.5f * s, yMid - 1.5f * s, 1.35f * s, 250, 22, 26, 34, sim, checkClip);
    FillAACircle(cx - 0.5f * s, yMid + 3.0f * s, 1.35f * s, 250, 22, 26, 34, sim, checkClip);

    // Cozy colorful scarf
    float neckY = yTop + rTop - 0.6f * s;
    FillAARoundRect(cx - 7.8f * s, neckY - 1.4f * s, cx + 7.8f * s, neckY + 2.5f * s,
                    1.7f * s, 250, sc[0], sc[1], sc[2], sim, checkClip);
    DrawAACapsule(cx - 3.5f * s, neckY + 1.5f * s, cx - 6.0f * s, neckY + 8.5f * s,
                  2.0f * s, 250, sc[0], sc[1], sc[2], sim, checkClip);
    DrawAACapsule(cx - 2.0f * s, neckY + 1.5f * s, cx - 3.2f * s, neckY + 7.0f * s,
                  1.5f * s, 235, static_cast<uint8_t>(sc[0] * 4 / 5), static_cast<uint8_t>(sc[1] * 4 / 5),
                  static_cast<uint8_t>(sc[2] * 4 / 5), sim, checkClip);

    // Hat positioned strictly ABOVE eyes (fixes face occlusion bug!)
    float hatBaseY = yTop - rTop + 1.4f * s;
    if (sm.hatStyle == 0 && sm.variant == 0) {
        FillAARoundRect(cx - 8.5f * s, hatBaseY - 1.8f * s, cx + 8.5f * s, hatBaseY + 0.6f * s,
                        1.0f * s, 252, 34, 38, 46, sim, checkClip);
        FillAARoundRect(cx - 5.5f * s, hatBaseY - 9.5f * s, cx + 5.5f * s, hatBaseY - 1.2f * s,
                        1.2f * s, 252, 44, 48, 58, sim, checkClip);
        FillAARoundRect(cx - 5.6f * s, hatBaseY - 3.4f * s, cx + 5.6f * s, hatBaseY - 1.4f * s,
                        0.4f * s, 252, sc[0], sc[1], sc[2], sim, checkClip);
        if (sm.snowDust > 0.15f) {
            uint8_t da = static_cast<uint8_t>(ClampFloat(sm.snowDust, 0.0f, 1.0f) * 230.0f);
            FillAARoundRect(cx - 5.0f * s, hatBaseY - 10.4f * s, cx + 5.0f * s, hatBaseY - 8.8f * s,
                            0.9f * s, da, 255, 255, 255, sim, checkClip);
        }
    } else {
        // Raised knit beanie sitting cleanly on crown above forehead!
        FillAACircle(cx, hatBaseY - 2.6f * s, 5.8f * s, 252, sc[0], sc[1], sc[2], sim, checkClip);
        FillAARoundRect(cx - 7.0f * s, hatBaseY - 2.8f * s, cx + 7.0f * s, hatBaseY + 0.2f * s,
                        1.4f * s, 254, 245, 250, 255, sim, checkClip);
        FillAACircle(cx, hatBaseY - 9.2f * s, 2.4f * s, 254, 255, 255, 255, sim, checkClip);
    }

    // Draw face LAST in high-contrast crisp ink so eyes & smile are ALWAYS visible!
    FillAACircle(cx - 2.6f * s, yTop - 1.1f * s, 1.25f * s, 255, 16, 20, 28, sim, checkClip);
    FillAACircle(cx + 2.3f * s, yTop - 1.1f * s, 1.25f * s, 255, 16, 20, 28, sim, checkClip);
    FillAACircle(cx - 2.3f * s, yTop + 2.5f * s, 0.85f * s, 250, 24, 28, 38, sim, checkClip);
    FillAACircle(cx - 0.8f * s, yTop + 3.2f * s, 0.85f * s, 250, 24, 28, 38, sim, checkClip);
    FillAACircle(cx + 0.8f * s, yTop + 3.2f * s, 0.85f * s, 250, 24, 28, 38, sim, checkClip);
    FillAACircle(cx + 2.2f * s, yTop + 2.5f * s, 0.85f * s, 250, 24, 28, 38, sim, checkClip);

    // Bright orange carrot nose
    FillTriangle(cx - 0.1f * s, yTop - 0.2f * s,
                 cx - 0.1f * s, yTop + 1.8f * s,
                 cx - 6.8f * s, yTop + 0.9f * s,
                 255, 255, 114, 22, sim, checkClip);
}

void Renderer::DrawFigurineForSeason(Season season, float cx, float gy, float s, const SnowmanState& sm, const SnowSim& sim, bool checkClip) {
    uint8_t v = sm.variant % 5;
    int pick = (v == 0 || v == 2) ? 0 : 1;
    int sIdx = static_cast<int>(season) & 3;
    int propSlot = 4 + sIdx * 2 + pick;
    int resId = 240 + sIdx * 2 + pick;
    if (!sim.UseClassicFigurines()) {
        if (const uint32_t* src = EnsurePropSprite(propSlot, resId)) {
            // Soft ground contact shadow
            FillAARoundRect(cx - 17.0f * s, gy - 3.0f * s, cx + 17.0f * s, gy + 1.0f * s, 2.0f * s, 90, 24, 32, 48, sim, checkClip);
            float drawSz = 56.0f * s;
            float x0f = cx - drawSz * 0.5f;
            float y0f = gy - drawSz + 5.0f * s;
            int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0; bool drew = false;
            BlitPropPremul(m_pixels, m_width, m_height, src, x0f, y0f, drawSz, sim, checkClip,
                           &ix0, &iy0, &ix1, &iy1, &drew);
            if (drew) MarkDirty(ix0, iy0, ix1, iy1);
            return;
        }
    }

    if (season == Season::Winter) {
        DrawSnowmanGeometry(cx, gy, s, sm, sim, checkClip);
        return;
    }

    if (season == Season::Spring) {
        FillAARoundRect(cx - 15.0f * s, gy - 2.5f * s, cx + 15.0f * s, gy + 0.5f * s, 1.5f * s, 95, 70, 50, 80, sim, checkClip);
        if (v == 0) {
            // Sakura Bonsai
            FillAARoundRect(cx - 12.0f * s, gy - 12.0f * s, cx + 12.0f * s, gy - 1.0f * s, 2.8f * s, 252, 198, 108, 76, sim, checkClip);
            FillAARoundRect(cx - 13.5f * s, gy - 14.5f * s, cx + 13.5f * s, gy - 10.5f * s, 1.8f * s, 252, 224, 134, 98, sim, checkClip);
            FillAARoundRect(cx - 10.5f * s, gy - 14.5f * s, cx + 10.5f * s, gy - 12.5f * s, 1.0f * s, 252, 74, 48, 36, sim, checkClip);
            DrawAACapsule(cx - 1.0f * s, gy - 13.5f * s, cx - 3.5f * s, gy - 25.0f * s, 2.3f * s, 252, 92, 58, 42, sim, checkClip);
            DrawAACapsule(cx - 3.5f * s, gy - 25.0f * s, cx + 2.5f * s, gy - 36.0f * s, 1.9f * s, 252, 98, 62, 46, sim, checkClip);
            DrawAACapsule(cx - 2.5f * s, gy - 26.0f * s, cx - 12.0f * s, gy - 31.0f * s, 1.4f * s, 252, 96, 60, 44, sim, checkClip);
            DrawAACapsule(cx + 0.5f * s, gy - 31.0f * s, cx + 11.0f * s, gy - 35.0f * s, 1.3f * s, 252, 96, 60, 44, sim, checkClip);
            FillAACircle(cx - 12.0f * s, gy - 32.5f * s, 7.5f * s, 248, 255, 160, 202, sim, checkClip);
            FillAACircle(cx + 11.0f * s, gy - 35.5f * s, 7.0f * s, 248, 255, 152, 198, sim, checkClip);
            FillAACircle(cx + 1.5f * s,  gy - 41.0f * s, 9.5f * s, 250, 255, 178, 214, sim, checkClip);
            FillAACircle(cx - 3.0f * s,  gy - 37.5f * s, 8.0f * s, 250, 255, 196, 224, sim, checkClip);
            FillAACircle(cx + 3.0f * s,  gy - 44.0f * s, 5.2f * s, 252, 255, 224, 238, sim, checkClip);
        } else if (v == 1) {
            // Pastel Tulip Planter Box (3 blooming tulips)
            FillAARoundRect(cx - 13.0f * s, gy - 11.5f * s, cx + 13.0f * s, gy - 1.0f * s, 2.2f * s, 252, 168, 114, 72, sim, checkClip);
            FillAARoundRect(cx - 14.0f * s, gy - 13.5f * s, cx + 14.0f * s, gy - 10.5f * s, 1.2f * s, 252, 194, 138, 92, sim, checkClip);
            const float tx[3] = { cx - 7.5f * s, cx, cx + 7.5f * s };
            const float th[3] = { 28.0f * s, 34.0f * s, 26.0f * s };
            const uint8_t tc[3][3] = { { 255, 128, 178 }, { 255, 214, 74 }, { 255, 132, 112 } };
            for (int k = 0; k < 3; ++k) {
                DrawAACapsule(tx[k], gy - 12.0f * s, tx[k], gy - th[k], 1.3f * s, 252, 68, 174, 76, sim, checkClip);
                FillAACircle(tx[k], gy - th[k] - 2.0f * s, 4.4f * s, 252, tc[k][0], tc[k][1], tc[k][2], sim, checkClip);
                FillAACircle(tx[k] - 1.5f * s, gy - th[k] - 5.2f * s, 2.2f * s, 252, tc[k][0], tc[k][1], tc[k][2], sim, checkClip);
                FillAACircle(tx[k] + 1.5f * s, gy - th[k] - 5.2f * s, 2.2f * s, 252, tc[k][0], tc[k][1], tc[k][2], sim, checkClip);
            }
        } else if (v == 2) {
            // Japanese Stone Lantern (Toro) with Sakura Crown & Warm Light!
            FillAARoundRect(cx - 10.0f * s, gy - 7.0f * s, cx + 10.0f * s, gy - 1.0f * s, 2.0f * s, 252, 148, 156, 168, sim, checkClip);
            FillAARoundRect(cx - 4.5f * s, gy - 20.0f * s, cx + 4.5f * s, gy - 6.0f * s, 1.5f * s, 252, 162, 170, 182, sim, checkClip);
            FillAARoundRect(cx - 8.5f * s, gy - 32.0f * s, cx + 8.5f * s, gy - 19.5f * s, 2.0f * s, 252, 172, 180, 194, sim, checkClip);
            FillAARoundRect(cx - 4.2f * s, gy - 29.5f * s, cx + 4.2f * s, gy - 22.0f * s, 1.2f * s, 252, 255, 214, 108, sim, checkClip);
            FillTriangle(cx - 13.0f * s, gy - 31.5f * s, cx + 13.0f * s, gy - 31.5f * s, cx, gy - 41.0f * s, 252, 138, 146, 160, sim, checkClip);
            FillAACircle(cx - 8.0f * s, gy - 35.0f * s, 4.5f * s, 248, 255, 178, 214, sim, checkClip);
            FillAACircle(cx + 7.0f * s, gy - 34.0f * s, 4.0f * s, 248, 255, 198, 224, sim, checkClip);
        } else if (v == 3) {
            // Spring Bluebird Perched on a Blooming Sakura Branch!
            FillAARoundRect(cx - 12.0f * s, gy - 8.0f * s, cx + 12.0f * s, gy - 1.0f * s, 2.5f * s, 252, 128, 138, 152, sim, checkClip);
            DrawAACapsule(cx - 12.0f * s, gy - 8.0f * s, cx + 13.0f * s, gy - 20.0f * s, 2.0f * s, 252, 98, 64, 46, sim, checkClip);
            FillAACircle(cx - 9.0f * s, gy - 11.0f * s, 4.2f * s, 250, 255, 184, 218, sim, checkClip);
            FillAACircle(cx + 12.0f * s, gy - 21.0f * s, 4.6f * s, 250, 255, 170, 208, sim, checkClip);
            // Bluebird body, warm peach chest, head, tail & beak
            FillAACircle(cx, gy - 20.0f * s, 7.2f * s, 254, 72, 168, 242, sim, checkClip);
            FillAACircle(cx - 2.0f * s, gy - 19.0f * s, 4.6f * s, 250, 255, 174, 128, sim, checkClip);
            DrawAACapsule(cx + 4.5f * s, gy - 19.0f * s, cx + 11.5f * s, gy - 14.5f * s, 1.8f * s, 252, 54, 132, 212, sim, checkClip);
            FillAACircle(cx - 3.5f * s, gy - 26.5f * s, 5.2f * s, 254, 86, 182, 250, sim, checkClip);
            FillAACircle(cx - 5.2f * s, gy - 27.2f * s, 1.0f * s, 255, 18, 22, 32, sim, checkClip);
            FillTriangle(cx - 7.8f * s, gy - 26.5f * s, cx - 7.8f * s, gy - 24.2f * s, cx - 12.2f * s, gy - 25.4f * s, 255, 255, 188, 42, sim, checkClip);
        } else {
            // Cute Emerald Spring Frog on Pink-Flowered Lilypad!
            FillAARoundRect(cx - 14.0f * s, gy - 5.0f * s, cx + 14.0f * s, gy - 0.8f * s, 2.0f * s, 250, 62, 172, 86, sim, checkClip);
            FillAACircle(cx + 10.5f * s, gy - 6.5f * s, 3.8f * s, 250, 255, 168, 208, sim, checkClip);
            FillAACircle(cx - 5.0f * s, gy - 10.0f * s, 7.6f * s, 254, 78, 204, 88, sim, checkClip);
            FillAACircle(cx - 5.0f * s, gy - 8.5f * s, 4.8f * s, 250, 178, 242, 162, sim, checkClip);
            FillAACircle(cx - 8.5f * s, gy - 17.0f * s, 3.0f * s, 254, 78, 204, 88, sim, checkClip);
            FillAACircle(cx - 1.5f * s, gy - 17.0f * s, 3.0f * s, 254, 78, 204, 88, sim, checkClip);
            FillAACircle(cx - 8.5f * s, gy - 17.0f * s, 1.5f * s, 255, 255, 232, 92, sim, checkClip);
            FillAACircle(cx - 1.5f * s, gy - 17.0f * s, 1.5f * s, 255, 255, 232, 92, sim, checkClip);
            FillAACircle(cx - 8.5f * s, gy - 17.0f * s, 0.8f * s, 255, 18, 20, 26, sim, checkClip);
            FillAACircle(cx - 1.5f * s, gy - 17.0f * s, 0.8f * s, 255, 18, 20, 26, sim, checkClip);
            FillAACircle(cx - 9.2f * s, gy - 12.2f * s, 1.4f * s, 160, 255, 118, 152, sim, checkClip);
            FillAACircle(cx - 0.8f * s, gy - 12.2f * s, 1.4f * s, 160, 255, 118, 152, sim, checkClip);
        }
        return;
    }

    if (season == Season::Summer) {
        FillAARoundRect(cx - 14.0f * s, gy - 2.5f * s, cx + 14.0f * s, gy + 0.5f * s, 1.5f * s, 95, 45, 70, 45, sim, checkClip);
        if (v == 0) {
            // Sunny Sunflower
            FillAARoundRect(cx - 10.5f * s, gy - 13.5f * s, cx + 10.5f * s, gy - 1.0f * s, 2.6f * s, 252, 206, 102, 62, sim, checkClip);
            FillAARoundRect(cx - 12.2f * s, gy - 16.5f * s, cx + 12.2f * s, gy - 12.0f * s, 1.6f * s, 252, 226, 124, 78, sim, checkClip);
            DrawAACapsule(cx, gy - 15.5f * s, cx, gy - 38.0f * s, 1.8f * s, 252, 56, 168, 66, sim, checkClip);
            DrawAACapsule(cx - 1.0f * s, gy - 23.0f * s, cx - 10.5f * s, gy - 28.5f * s, 2.6f * s, 252, 74, 192, 78, sim, checkClip);
            DrawAACapsule(cx + 1.0f * s, gy - 26.0f * s, cx + 10.5f * s, gy - 31.0f * s, 2.5f * s, 252, 66, 178, 72, sim, checkClip);
            float headY = gy - 41.0f * s;
            for (int p = 0; p < 12; ++p) {
                float ang = p * (3.14159265f / 6.0f);
                DrawAACapsule(cx + cosf(ang) * 5.0f * s, headY + sinf(ang) * 5.0f * s,
                              cx + cosf(ang) * 9.5f * s, headY + sinf(ang) * 9.5f * s,
                              2.6f * s, 252, 255, (p & 1) ? 212 : 188, 34, sim, checkClip);
            }
            FillAACircle(cx, headY, 6.8f * s, 255, 112, 64, 30, sim, checkClip);
            FillAACircle(cx - 1.0f * s, headY - 1.0f * s, 4.2f * s, 240, 140, 84, 40, sim, checkClip);
        } else if (v == 1) {
            // Cool Potted Cactus with Pink Blossom & Sunglasses!
            FillAARoundRect(cx - 10.5f * s, gy - 12.5f * s, cx + 10.5f * s, gy - 1.0f * s, 2.6f * s, 252, 208, 108, 66, sim, checkClip);
            FillAARoundRect(cx - 12.0f * s, gy - 15.0f * s, cx + 12.0f * s, gy - 11.0f * s, 1.4f * s, 252, 228, 128, 82, sim, checkClip);
            DrawAACapsule(cx, gy - 14.0f * s, cx, gy - 36.0f * s, 6.2f * s, 254, 62, 184, 78, sim, checkClip);
            DrawAACapsule(cx - 5.5f * s, gy - 23.0f * s, cx - 10.5f * s, gy - 27.0f * s, 3.0f * s, 252, 54, 168, 70, sim, checkClip);
            DrawAACapsule(cx + 5.5f * s, gy - 21.0f * s, cx + 10.5f * s, gy - 25.5f * s, 2.8f * s, 252, 54, 168, 70, sim, checkClip);
            FillAACircle(cx, gy - 43.0f * s, 3.6f * s, 252, 255, 114, 178, sim, checkClip);
            FillAARoundRect(cx - 5.8f * s, gy - 32.0f * s, cx - 0.5f * s, gy - 28.5f * s, 1.0f * s, 255, 22, 26, 36, sim, checkClip);
            FillAARoundRect(cx + 0.5f * s, gy - 32.0f * s, cx + 5.8f * s, gy - 28.5f * s, 1.0f * s, 255, 22, 26, 36, sim, checkClip);
            DrawAACapsule(cx - 1.0f * s, gy - 30.8f * s, cx + 1.0f * s, gy - 30.8f * s, 0.7f * s, 255, 22, 26, 36, sim, checkClip);
        } else if (v == 2) {
            // Tropical Pineapple with Shades on a Beach Towel!
            FillAARoundRect(cx - 14.0f * s, gy - 4.0f * s, cx + 14.0f * s, gy - 0.5f * s, 1.5f * s, 245, 56, 176, 245, sim, checkClip);
            FillAARoundRect(cx - 10.0f * s, gy - 4.0f * s, cx - 4.0f * s, gy - 0.5f * s, 0.5f * s, 245, 255, 255, 255, sim, checkClip);
            FillAARoundRect(cx + 4.0f * s, gy - 4.0f * s, cx + 10.0f * s, gy - 0.5f * s, 0.5f * s, 245, 255, 255, 255, sim, checkClip);
            DrawAACapsule(cx, gy - 28.0f * s, cx - 6.0f * s, gy - 39.0f * s, 2.2f * s, 252, 54, 178, 72, sim, checkClip);
            DrawAACapsule(cx, gy - 28.0f * s, cx, gy - 42.0f * s, 2.4f * s, 252, 68, 198, 86, sim, checkClip);
            DrawAACapsule(cx, gy - 28.0f * s, cx + 6.0f * s, gy - 39.0f * s, 2.2f * s, 252, 54, 178, 72, sim, checkClip);
            DrawAACapsule(cx, gy - 11.0f * s, cx, gy - 22.0f * s, 9.2f * s, 255, 248, 184, 34, sim, checkClip);
            FillAARoundRect(cx - 7.0f * s, gy - 21.0f * s, cx - 0.6f * s, gy - 16.5f * s, 1.2f * s, 255, 20, 24, 34, sim, checkClip);
            FillAARoundRect(cx + 0.6f * s, gy - 21.0f * s, cx + 7.0f * s, gy - 16.5f * s, 1.2f * s, 255, 20, 24, 34, sim, checkClip);
        } else if (v == 3) {
            // Golden Beach Sandcastle with Towers & Red Flag!
            FillAARoundRect(cx - 14.0f * s, gy - 13.0f * s, cx + 14.0f * s, gy - 1.0f * s, 2.2f * s, 254, 242, 198, 108, sim, checkClip);
            FillAARoundRect(cx - 15.5f * s, gy - 23.0f * s, cx - 8.5f * s, gy - 1.0f * s, 1.6f * s, 254, 232, 184, 92, sim, checkClip);
            FillAARoundRect(cx + 8.5f * s, gy - 23.0f * s, cx + 15.5f * s, gy - 1.0f * s, 1.6f * s, 254, 232, 184, 92, sim, checkClip);
            FillAARoundRect(cx - 7.0f * s, gy - 26.0f * s, cx + 7.0f * s, gy - 10.0f * s, 1.5f * s, 254, 250, 210, 122, sim, checkClip);
            FillAACircle(cx, gy - 5.8f * s, 4.2f * s, 254, 118, 76, 36, sim, checkClip);
            FillAARoundRect(cx - 4.2f * s, gy - 5.8f * s, cx + 4.2f * s, gy - 1.0f * s, 0.4f * s, 254, 118, 76, 36, sim, checkClip);
            DrawAACapsule(cx, gy - 26.0f * s, cx, gy - 37.0f * s, 0.7f * s, 252, 138, 92, 48, sim, checkClip);
            FillTriangle(cx, gy - 37.0f * s, cx, gy - 30.5f * s, cx + 8.5f * s, gy - 33.8f * s, 254, 245, 62, 68, sim, checkClip);
        } else {
            // Sunny Beach Umbrella & Watermelon Wedge!
            DrawAACapsule(cx + 4.0f * s, gy - 1.0f * s, cx - 2.0f * s, gy - 36.0f * s, 1.1f * s, 252, 238, 224, 198, sim, checkClip);
            FillTriangle(cx - 17.5f * s, gy - 25.0f * s, cx + 13.5f * s, gy - 25.0f * s, cx - 2.0f * s, gy - 41.0f * s, 254, 255, 76, 86, sim, checkClip);
            FillTriangle(cx - 8.5f * s, gy - 25.0f * s, cx + 4.5f * s, gy - 25.0f * s, cx - 2.0f * s, gy - 41.0f * s, 254, 255, 250, 245, sim, checkClip);
            // Watermelon slice at foot
            FillTriangle(cx - 14.0f * s, gy - 6.0f * s, cx + 4.0f * s, gy - 6.0f * s, cx - 5.0f * s, gy - 16.5f * s, 254, 48, 178, 72, sim, checkClip);
            FillTriangle(cx - 11.5f * s, gy - 6.5f * s, cx + 1.5f * s, gy - 6.5f * s, cx - 5.0f * s, gy - 15.0f * s, 254, 255, 72, 92, sim, checkClip);
            FillAACircle(cx - 5.0f * s, gy - 10.5f * s, 0.7f * s, 255, 24, 24, 28, sim, checkClip);
            FillAACircle(cx - 7.5f * s, gy - 8.5f * s, 0.7f * s, 255, 24, 24, 28, sim, checkClip);
            FillAACircle(cx - 2.5f * s, gy - 8.5f * s, 0.7f * s, 255, 24, 24, 28, sim, checkClip);
        }
        return;
    }

    // Autumn variations (0..4)
    FillAARoundRect(cx - 18.0f * s, gy - 2.5f * s, cx + 20.0f * s, gy + 0.5f * s, 1.5f * s, 95, 65, 35, 25, sim, checkClip);
    if (v == 0) {
        // Plump orange pumpkin + little red mushroom
        DrawAACapsule(cx - 2.0f * s, gy - 22.0f * s, cx - 1.0f * s, gy - 30.0f * s, 2.0f * s, 252, 74, 148, 56, sim, checkClip);
        DrawAACapsule(cx - 1.0f * s, gy - 30.0f * s, cx + 3.5f * s, gy - 33.0f * s, 1.4f * s, 252, 92, 172, 68, sim, checkClip);
        float pCx = cx - 2.0f * s, pCy = gy - 12.0f * s;
        FillAACircle(pCx - 7.5f * s, pCy + 0.5f * s, 10.5f * s, 252, 224, 96, 20, sim, checkClip);
        FillAACircle(pCx + 7.5f * s, pCy + 0.5f * s, 10.5f * s, 252, 224, 96, 20, sim, checkClip);
        FillAACircle(pCx, pCy, 11.8f * s, 254, 252, 132, 28, sim, checkClip);
        FillAACircle(pCx - 2.0f * s, pCy - 3.5f * s, 5.5f * s, 120, 255, 184, 72, sim, checkClip);
        float mx = cx + 15.0f * s;
        FillAARoundRect(mx - 2.6f * s, gy - 11.0f * s, mx + 2.6f * s, gy - 1.0f * s, 1.6f * s, 252, 245, 232, 212, sim, checkClip);
        FillAACircle(mx, gy - 11.5f * s, 6.2f * s, 252, 224, 58, 38, sim, checkClip);
        FillAARoundRect(mx - 6.6f * s, gy - 12.0f * s, mx + 6.6f * s, gy - 9.2f * s, 1.6f * s, 252, 224, 58, 38, sim, checkClip);
        FillAACircle(mx - 2.4f * s, gy - 14.0f * s, 1.3f * s, 252, 255, 246, 232, sim, checkClip);
        FillAACircle(mx + 2.2f * s, gy - 12.8f * s, 1.1f * s, 252, 255, 246, 232, sim, checkClip);
    } else if (v == 1) {
        // Cozy Glowing Jack-o'-Lantern with Witch Hat!
        float pCy = gy - 12.5f * s;
        FillAACircle(cx - 7.5f * s, pCy + 0.5f * s, 10.5f * s, 252, 218, 92, 18, sim, checkClip);
        FillAACircle(cx + 7.5f * s, pCy + 0.5f * s, 10.5f * s, 252, 218, 92, 18, sim, checkClip);
        FillAACircle(cx, pCy, 12.0f * s, 254, 248, 124, 24, sim, checkClip);
        FillTriangle(cx - 5.8f * s, pCy - 2.0f * s, cx - 2.0f * s, pCy - 2.0f * s, cx - 3.8f * s, pCy - 5.8f * s, 255, 255, 236, 108, sim, checkClip);
        FillTriangle(cx + 2.0f * s, pCy - 2.0f * s, cx + 5.8f * s, pCy - 2.0f * s, cx + 3.8f * s, pCy - 5.8f * s, 255, 255, 236, 108, sim, checkClip);
        FillAARoundRect(cx - 5.5f * s, pCy + 2.2f * s, cx + 5.5f * s, pCy + 5.0f * s, 1.4f * s, 255, 255, 224, 92, sim, checkClip);
        FillAARoundRect(cx - 12.0f * s, gy - 25.0f * s, cx + 12.0f * s, gy - 22.0f * s, 1.4f * s, 252, 48, 42, 66, sim, checkClip);
        FillTriangle(cx - 7.5f * s, gy - 24.5f * s, cx + 7.5f * s, gy - 24.5f * s, cx + 1.5f * s, gy - 41.0f * s, 252, 54, 48, 74, sim, checkClip);
        FillAARoundRect(cx - 7.2f * s, gy - 27.0f * s, cx + 7.2f * s, gy - 24.5f * s, 0.5f * s, 252, 168, 78, 220, sim, checkClip);
    } else if (v == 2) {
        // Cluster of 3 Autumn Forest Mushrooms on a mossy log!
        FillAARoundRect(cx - 15.0f * s, gy - 6.0f * s, cx + 15.0f * s, gy - 0.8f * s, 2.5f * s, 252, 108, 72, 46, sim, checkClip);
        FillAARoundRect(cx - 13.0f * s, gy - 7.2f * s, cx + 11.0f * s, gy - 4.5f * s, 1.2f * s, 240, 96, 152, 64, sim, checkClip);
        const float mx[3] = { cx - 8.0f * s, cx, cx + 8.5f * s };
        const float mh[3] = { 17.0f * s, 25.0f * s, 15.0f * s };
        const float mr[3] = { 6.2f * s, 8.8f * s, 5.4f * s };
        const uint8_t mc[3][3] = { { 246, 164, 42 }, { 196, 86, 42 }, { 228, 62, 44 } };
        for (int m = 0; m < 3; ++m) {
            FillAARoundRect(mx[m] - mr[m] * 0.35f, gy - mh[m], mx[m] + mr[m] * 0.35f, gy - 5.0f * s, 1.4f * s, 252, 244, 230, 206, sim, checkClip);
            FillAACircle(mx[m], gy - mh[m], mr[m], 252, mc[m][0], mc[m][1], mc[m][2], sim, checkClip);
        }
    } else if (v == 3) {
        // Cozy Autumn Hedgehog Carrying a Red Apple & Leaf!
        FillAACircle(cx + 2.0f * s, gy - 11.5f * s, 11.0f * s, 254, 128, 76, 42, sim, checkClip);
        FillAACircle(cx + 6.0f * s, gy - 14.0f * s, 8.2f * s, 252, 98, 56, 28, sim, checkClip);
        FillAACircle(cx - 8.5f * s, gy - 8.5f * s, 6.2f * s, 254, 240, 208, 174, sim, checkClip);
        FillAACircle(cx - 10.5f * s, gy - 10.2f * s, 1.15f * s, 255, 18, 20, 28, sim, checkClip);
        FillAACircle(cx - 14.5f * s, gy - 8.5f * s, 1.3f * s, 255, 24, 20, 22, sim, checkClip);
        FillAACircle(cx + 4.0f * s, gy - 23.0f * s, 4.8f * s, 254, 228, 48, 48, sim, checkClip);
        DrawAACapsule(cx + 4.0f * s, gy - 27.5f * s, cx + 6.5f * s, gy - 30.0f * s, 0.8f * s, 250, 96, 178, 58, sim, checkClip);
    } else {
        // Cute Mini Autumn Scarecrow with Straw Hat!
        DrawAACapsule(cx, gy - 1.0f * s, cx, gy - 30.0f * s, 1.4f * s, 252, 122, 82, 48, sim, checkClip);
        DrawAACapsule(cx - 12.0f * s, gy - 17.5f * s, cx + 12.0f * s, gy - 17.5f * s, 1.6f * s, 252, 146, 108, 62, sim, checkClip);
        FillAARoundRect(cx - 6.8f * s, gy - 21.0f * s, cx + 6.8f * s, gy - 6.5f * s, 2.2f * s, 252, 168, 92, 42, sim, checkClip);
        FillAARoundRect(cx - 6.5f * s, gy - 22.5f * s, cx + 6.5f * s, gy - 19.5f * s, 1.0f * s, 254, 222, 46, 46, sim, checkClip);
        FillAACircle(cx, gy - 28.5f * s, 6.8f * s, 254, 246, 134, 34, sim, checkClip);
        FillAACircle(cx - 2.2f * s, gy - 29.2f * s, 1.0f * s, 255, 24, 20, 22, sim, checkClip);
        FillAACircle(cx + 2.2f * s, gy - 29.2f * s, 1.0f * s, 255, 24, 20, 22, sim, checkClip);
        FillAARoundRect(cx - 10.5f * s, gy - 35.5f * s, cx + 10.5f * s, gy - 33.0f * s, 1.2f * s, 254, 238, 198, 92, sim, checkClip);
        FillTriangle(cx - 6.5f * s, gy - 35.0f * s, cx + 6.5f * s, gy - 35.0f * s, cx + 0.8f * s, gy - 44.5f * s, 254, 224, 182, 74, sim, checkClip);
    }
}

void Renderer::DrawSnowman(const SnowSim& sim) {
    const SnowmanState& sm = sim.Snowman();
    if (!sm.present) return;

    Season season = sim.CurrentSeason();
    float s = sim.DpiScale() * sm.popScale;
    float cx = sm.x;
    float gy = sm.y;

    bool checkClip = false;
    int boundTop = static_cast<int>(gy - 60.0f * s);
    int boundLeft = static_cast<int>(cx - 26.0f * s);
    int boundRight = static_cast<int>(cx + 26.0f * s);
    for (int i = 0; i < sim.PileCount(); ++i) {
        const RECT& r = sim.Piles()[i].rect;
        if (r.right > boundLeft && r.left < boundRight && r.bottom > boundTop && r.top < gy) {
            checkClip = true;
            break;
        }
    }

    int dustLevel = static_cast<int>(sm.snowDust * 4.0f);
    if (sm.popScale >= 0.999f) {
        int boxSz = static_cast<int>(ceilf(68.0f * sim.DpiScale()));
        if ((boxSz & 1) == 1) boxSz += 1;
        bool needBake = !m_snowmanCache.pixels || m_snowmanCache.size != boxSz ||
                        m_cachedSeason != season || m_cachedScarf != sm.scarfStyle ||
                        m_cachedHat != sm.hatStyle || m_cachedVariant != sm.variant ||
                        m_cachedDustLevel != dustLevel || fabsf(m_cachedDpi - sim.DpiScale()) > 0.01f;
        if (needBake) {
            HANDLE heap = GetProcessHeap();
            if (m_snowmanCache.pixels) HeapFree(heap, 0, m_snowmanCache.pixels);
            m_snowmanCache.size = boxSz;
            m_snowmanCache.pixels = static_cast<uint32_t*>(HeapAlloc(heap, HEAP_ZERO_MEMORY, sizeof(uint32_t) * boxSz * boxSz));

            uint32_t* savedPixels = m_pixels;
            int savedW = m_width, savedH = m_height;
            uint8_t* savedCurrTiles = m_currTiles;
            RECT savedDirty = m_currDirtyRect;

            m_pixels = m_snowmanCache.pixels;
            m_width = boxSz;
            m_height = boxSz;
            m_currTiles = nullptr;

            float localCx = boxSz * 0.5f;
            float localGy = boxSz - 4.0f * sim.DpiScale();
            DrawFigurineForSeason(season, localCx, localGy, sim.DpiScale(), sm, sim, false);

            m_pixels = savedPixels;
            m_width = savedW;
            m_height = savedH;
            m_currTiles = savedCurrTiles;
            m_currDirtyRect = savedDirty;

            m_cachedSeason = season;
            m_cachedScarf = sm.scarfStyle;
            m_cachedHat = sm.hatStyle;
            m_cachedVariant = sm.variant;
            m_cachedDustLevel = dustLevel;
            m_cachedDpi = sim.DpiScale();
        }
        int dstX = static_cast<int>(cx - m_snowmanCache.size * 0.5f);
        int dstY = static_cast<int>(gy - (m_snowmanCache.size - 4.0f * sim.DpiScale()));
        BlitSprite(m_snowmanCache, dstX, dstY, 255, sim, checkClip);
        return;
    }

    DrawFigurineForSeason(season, cx, gy, s, sm, sim, checkClip);
}

void Renderer::DrawPlow(const SnowSim& sim) {
    const PlowState& pl = sim.Plow();
    if (pl.phase == PlowPhase::Idle || pl.truckDestroyed) return;

    if (pl.cleanerKind == CleanerKind::Walker) {
        // Walking seasonal character cleaner using the NEW HD companion sprites + animated Shovel / Broom / Rake!
        float s = sim.DpiScale();
        float bx = pl.x;
        float gy = pl.y;
        float workerX = bx + 18.0f * s;
        float bladeTipX = bx + 56.0f * s;
        Season season = sim.CurrentSeason();

        bool checkClip = false;
        int boundTop = static_cast<int>(gy - 64.0f * s);
        int boundLeft = static_cast<int>(bx - 20.0f * s);
        int boundRight = static_cast<int>(bladeTipX + 34.0f * s);
        for (int i = 0; i < sim.PileCount(); ++i) {
            const RECT& r = sim.Piles()[i].rect;
            if (r.right > boundLeft && r.left < boundRight && r.bottom > boundTop && r.top < gy) {
                checkClip = true;
                break;
            }
        }

        float dir = (pl.phase == PlowPhase::ReversingOut) ? -1.0f : 1.0f;
        float sweepPush = (pl.phase == PlowPhase::EnteringAndClearing) ? sinf(pl.walkPhase * 1.18f) * 4.2f * s : 0.0f;
        float bob = fabsf(cosf(pl.walkPhase)) * 3.0f * s;
        float lean = dir * (0.06f + sinf(pl.walkPhase * 1.05f) * 0.045f);

        // Ground contact shadow hugging the character
        FillAARoundRect(workerX - 16.0f * s, gy - 2.6f * s, workerX + 16.0f * s, gy + 1.2f * s, 1.8f * s, 108, 14, 18, 28, sim, checkClip);

        // HD Companion Sprite with smooth walking bounce & slight forward lean
        float sprSz = 50.0f * s;
        int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0; bool drew = false;
        BlitChibiEventSprite(m_pixels, m_width, m_height, pl.cleanerChibi,
                             workerX, gy - sprSz * 0.44f - bob, sprSz, lean, (dir < 0.0f),
                             255, sim, checkClip, &ix0, &iy0, &ix1, &iy1, &drew);
        if (drew) MarkDirty(ix0, iy0, ix1, iy1);

        // Animated Seasonal Cleaner Tool (Shovel / Fan Broom / Leaf Rake) synced to walking push!
        float handX = workerX + dir * 13.0f * s + sweepPush * 0.45f;
        float handY = gy - 17.5f * s - bob * 0.7f;
        float toolTipX = workerX + dir * 32.0f * s + sweepPush;
        float toolTipY = gy - 2.4f * s;
        DrawAACapsule(handX - dir * 8.0f * s, handY - 11.0f * s, toolTipX, toolTipY, 1.4f * s, 254, 152, 102, 54, sim, checkClip);
        DrawAACapsule(handX - dir * 8.5f * s, handY - 11.4f * s, handX - dir * 6.0f * s, handY - 8.4f * s, 1.8f * s, 255, 224, 178, 118, sim, checkClip);

        if (season == Season::Winter) {
            FillAARoundRect(toolTipX - 4.0f * s, toolTipY - 8.5f * s, toolTipX + 7.5f * s, toolTipY + 1.2f * s, 1.6f * s, 255, 192, 214, 240, sim, checkClip);
            DrawAACapsule(toolTipX + 6.8f * s, toolTipY - 8.0f * s, toolTipX + 7.6f * s, toolTipY + 1.0f * s, 1.05f * s, 255, 255, 206, 48, sim, checkClip);
        } else if (season == Season::Spring) {
            FillTriangle(toolTipX - 4.0f * s, toolTipY - 7.5f * s, toolTipX - 7.0f * s, toolTipY + 1.4f * s,
                         toolTipX + 8.5f * s, toolTipY + 1.4f * s, 254, 245, 208, 118, sim, checkClip);
            DrawAACapsule(toolTipX - 4.0f * s, toolTipY - 7.5f * s, toolTipX + 3.5f * s, toolTipY - 4.2f * s, 1.3f * s, 252, 255, 138, 188, sim, checkClip);
        } else {
            uint8_t rakeR = (season == Season::Autumn) ? 236 : 92;
            uint8_t rakeG = (season == Season::Autumn) ? 138 : 204;
            uint8_t rakeB = (season == Season::Autumn) ? 38  : 84;
            DrawAACapsule(toolTipX - 3.5f * s, toolTipY - 9.2f * s, toolTipX + 6.2f * s, toolTipY - 4.2f * s, 1.4f * s, 254, rakeR, rakeG, rakeB, sim, checkClip);
            for (int t = 0; t < 4; ++t) {
                float px = toolTipX - 2.2f * s + t * 2.7f * s;
                DrawAACapsule(px, toolTipY - 7.0f * s, px + dir * 2.2f * s, toolTipY + 1.0f * s, 0.75f * s, 252, 165, 178, 192, sim, checkClip);
            }
        }
        FillAACircle(handX, handY, 2.3f * s, 255, 244, 246, 252, sim, checkClip);

        // Progressively growing ball pushed ahead of the shovel / broom / rake!
        if (pl.carriedSnow > 0.2f && pl.phase == PlowPhase::EnteringAndClearing) {
            float pileR = ClampFloat(2.6f + sqrtf(pl.carriedSnow) * 1.42f, 2.6f, 16.0f) * s;
            float ballCx = bladeTipX + pileR * 0.45f;
            float ballCy = gy - pileR * 0.65f;
            if (season == Season::Winter) FillShadedSnowball(ballCx, ballCy, pileR, sim, checkClip);
            else {
                uint8_t mr = (season == Season::Spring) ? 255 : (season == Season::Summer ? 78 : 244);
                uint8_t mg = (season == Season::Spring) ? 178 : (season == Season::Summer ? 202 : 122);
                uint8_t mb = (season == Season::Spring) ? 212 : (season == Season::Summer ? 84  : 32);
                FillAACircle(ballCx, ballCy, pileR, 245, mr, mg, mb, sim, checkClip);
            }
        }
        return;
    }

    float scaleMul = pl.isGiant ? 2.15f : 1.0f;
    float s = sim.DpiScale() * scaleMul;
    float bx = pl.x;
    float gy = pl.y;

    float truckW = 104.0f * s;
    float bladeExt = 18.0f * s;

    bool checkClip = false;
    int boundTop = static_cast<int>(gy - 66.0f * s);
    int boundLeft = static_cast<int>(bx - 10.0f * s);
    int boundRight = static_cast<int>(bx + truckW + bladeExt + 60.0f * s);
    for (int i = 0; i < sim.PileCount(); ++i) {
        const RECT& r = sim.Piles()[i].rect;
        if (r.right > boundLeft && r.left < boundRight && r.bottom > boundTop && r.top < gy) {
            checkClip = true;
            break;
        }
    }

    // Warm translucent headlight cone projecting ahead
    float hlX = bx + truckW - 2.0f * s;
    float hlY = gy - 19.0f * s;
    FillTriangle(hlX, hlY - 2.0f * s,
                 hlX + 68.0f * s, gy - 30.0f * s,
                 hlX + 68.0f * s, gy - 1.0f * s,
                 48, 255, 238, 150, sim, checkClip);

    // High-detail seasonal cleaner truck sprites (230..233)
    // Exact measured pixel grounding (botPad out of 128) & wheel hubs so tires sit flush on gy and SPIN smoothly!
    int tIdx = static_cast<int>(sim.CurrentSeason()) & 3;
    if (const uint32_t* tSrc = EnsurePropSprite(tIdx, 230 + tIdx)) {
        struct TruckSpec { float maxY; float rearX; float frontX; float hubY; float wheelR; float beaconX; float beaconY; };
        static const TruckSpec kSpecs[4] = {
            { 95.0f, 28.0f,  86.0f, 84.5f, 9.2f, 69.0f, 43.0f }, // Winter snowplow
            { 99.0f, 29.0f,  79.0f, 87.5f, 9.6f, 87.0f, 35.0f }, // Spring sweeper
            { 96.0f, 32.0f, 100.0f, 85.0f, 9.4f, 75.0f, 38.0f }, // Summer pickup
            { 96.0f, 30.0f,  76.0f, 85.5f, 9.2f, 81.0f, 42.0f }  // Autumn leaf vacuum
        };
        const TruckSpec& ts = kSpecs[tIdx];
        float drawSz = 118.0f * s;
        float pxScale = drawSz / static_cast<float>(kPropSpriteSize);
        // Zero jitter! Only ultra-gentle steady glide (0.2px max when pushing snow)
        float glideY = (pl.carriedSnow > 1.0f && pl.phase == PlowPhase::EnteringAndClearing)
            ? sinf(pl.wheelAngle * 0.6f) * 0.25f * s : 0.0f;
        float x0f = bx + 2.0f * s;
        // Align exact bottom tire pixel row (ts.maxY) flush with ground gy!
        float y0f = gy - (ts.maxY + 0.5f) * pxScale + glideY;

        // Crisp grounded contact shadow hugging the tires on gy
        FillAARoundRect(x0f + 12.0f * pxScale, gy - 2.6f * s, x0f + 114.0f * pxScale, gy + 1.4f * s,
                        2.0f * s, 118, 12, 16, 26, sim, checkClip);

        int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0; bool drew = false;
        BlitPropPremul(m_pixels, m_width, m_height, tSrc, x0f, y0f, drawSz, sim, checkClip,
                       &ix0, &iy0, &ix1, &iy1, &drew);

        // Real rotating spoked wheel overlays synced directly to pl.wheelAngle!
        auto drawSpinningWheel = [&](float hubX128, float hubY128, float r128) {
            float wcx = x0f + hubX128 * pxScale;
            float wcy = y0f + hubY128 * pxScale;
            float wr  = r128 * pxScale;
            float rimR = wr * 0.60f;
            // Subtle dark tire interior ring so spinning spokes pop cleanly over the static sprite hub
            FillAACircle(wcx, wcy, rimR + 0.8f * s, 215, 36, 40, 48, sim, checkClip);
            FillAACircle(wcx, wcy, rimR * 0.82f, 235, 168, 176, 188, sim, checkClip);
            // 5 rotating metallic spokes
            for (int k = 0; k < 5; ++k) {
                float ang = pl.wheelAngle + k * 1.256637f;
                float ex = wcx + cosf(ang) * rimR * 0.88f;
                float ey = wcy + sinf(ang) * rimR * 0.88f;
                DrawAACapsule(wcx, wcy, ex, ey, 0.95f * s, 245, 42, 46, 54, sim, checkClip);
            }
            // Center lug hub cap
            FillAACircle(wcx, wcy, rimR * 0.28f, 255, 224, 230, 240, sim, checkClip);
            FillAACircle(wcx, wcy, rimR * 0.14f, 255, 58, 62, 72, sim, checkClip);
        };
        drawSpinningWheel(ts.rearX,  ts.hubY, ts.wheelR);
        drawSpinningWheel(ts.frontX, ts.hubY, ts.wheelR);

        // Flashing amber roof beacon halo aligned directly to each truck's measured beacon lamp
        float bPulse = 0.5f + 0.5f * sinf(pl.beaconPhase);
        FillAACircle(x0f + ts.beaconX * pxScale, y0f + ts.beaconY * pxScale, (8.0f + 5.0f * bPulse) * s,
                     static_cast<uint8_t>(40 + 70 * bPulse), 255, 198, 42, sim, checkClip);

        // Progressively growing snow / petal / leaf ball pushed ahead of the blade / brush / vacuum!
        if (pl.carriedSnow > 0.2f && pl.phase == PlowPhase::EnteringAndClearing) {
            float pileR = ClampFloat(3.5f + sqrtf(pl.carriedSnow) * 1.5f, 3.5f, 18.0f) * s;
            float ballCx = x0f + 120.0f * pxScale + pileR * 0.45f;
            float ballCy = gy - pileR * 0.72f;
            Season season = sim.CurrentSeason();
            if (season == Season::Winter) FillShadedSnowball(ballCx, ballCy, pileR, sim, checkClip);
            else {
                uint8_t mr = (season == Season::Spring) ? 255 : (season == Season::Summer ? 78 : 244);
                uint8_t mg = (season == Season::Spring) ? 178 : (season == Season::Summer ? 202 : 122);
                uint8_t mb = (season == Season::Spring) ? 212 : (season == Season::Summer ? 84  : 32);
                FillAACircle(ballCx, ballCy, pileR, 245, mr, mg, mb, sim, checkClip);
            }
        }
        if (drew) MarkDirty(ix0, iy0, ix1, iy1);
        return;
    }

    // Subtle ground shadow under truck
    FillAARoundRect(bx + 6.0f * s, gy - 3.0f * s, bx + truckW + 4.0f * s, gy + 0.5f * s,
                    1.5f * s, 110, 20, 28, 40, sim, checkClip);

    // Exhaust pipe behind cab
    FillAARoundRect(bx + 34.0f * s, gy - 47.0f * s, bx + 38.0f * s, gy - 26.0f * s,
                    1.0f * s, 245, 95, 105, 118, sim, checkClip);
    FillAARoundRect(bx + 33.0f * s, gy - 48.0f * s, bx + 37.5f * s, gy - 45.0f * s,
                    0.8f * s, 245, 70, 78, 88, sim, checkClip);

    Season season = sim.CurrentSeason();
    // Seasonal vehicle colors (cab, bed, trim, beacon)
    uint8_t cabR = 252, cabG = 130, cabB = 20;
    uint8_t bedR = 230, bedG = 112, bedB = 18;
    uint8_t trimR = 255, trimG = 155, trimB = 45;
    uint8_t bcnR = 255, bcnG = 195, bcnB = 35;
    if (season == Season::Spring) {
        cabR = 54; cabG = 196; cabB = 128;   // Mint-green park sweeper
        bedR = 232; bedG = 244; bedB = 238;  // Clean cream hopper
        trimR = 255; trimG = 155; trimB = 198;
        bcnR = 88; bcnG = 240; bcnB = 150;
    } else if (season == Season::Summer) {
        cabR = 46; cabG = 162; cabB = 68;    // Emerald garden tractor
        bedR = 246; bedG = 202; bedB = 24;   // Sunny yellow leaf catcher
        trimR = 92; trimG = 196; trimB = 96;
        bcnR = 255; bcnG = 212; bcnB = 40;
    } else if (season == Season::Autumn) {
        cabR = 204; cabG = 78, cabB = 38;    // Copper-terracotta leaf loader
        bedR = 236; bedG = 148; bedB = 36;
        trimR = 255; trimG = 178; trimB = 56;
        bcnR = 255; bcnG = 140; bcnB = 32;
    }

    // Rear spreader / hopper / collector bed
    FillAARoundRect(bx + 4.0f * s, gy - 36.0f * s, bx + 54.0f * s, gy - 14.0f * s,
                    2.5f * s, 252, bedR, bedG, bedB, sim, checkClip);
    FillAARoundRect(bx + 6.0f * s, gy - 38.0f * s, bx + 52.0f * s, gy - 34.5f * s,
                    1.2f * s, 252, trimR, trimG, trimB, sim, checkClip);
    // Hazard stripe on rear
    for (int st = 0; st < 3; ++st) {
        float sy0 = gy - 27.0f * s + st * 4.0f * s;
        uint8_t isY = (st & 1) == 0;
        FillAARoundRect(bx + 4.5f * s, sy0, bx + 11.0f * s, sy0 + 3.2f * s,
                        0.4f * s, 245, isY ? 255 : 40, isY ? 210 : 42, isY ? 25 : 48, sim, checkClip);
    }

    // Reverse backup lamp on rear when reversing
    if (pl.phase == PlowPhase::ReversingOut && sinf(pl.beaconPhase * 1.4f) > 0.0f) {
        FillAACircle(bx + 3.5f * s, gy - 18.0f * s, 5.5f * s, 95, 255, 245, 200, sim, checkClip);
        FillAACircle(bx + 4.0f * s, gy - 18.0f * s, 2.2f * s, 250, 255, 255, 245, sim, checkClip);
    }

    // Hood / engine nose + subtle cleanerModel variants (0=classic, 1=heavy 6x6 grader, 2=utility buggy)
    if (pl.cleanerModel == 2) {
        // Open utility roll-cage buggy!
        DrawAACapsule(bx + 54.0f * s, gy - 41.0f * s, bx + 90.0f * s, gy - 41.0f * s, 2.0f * s, 252, 48, 56, 68, sim, checkClip);
        DrawAACapsule(bx + 56.0f * s, gy - 14.0f * s, bx + 56.0f * s, gy - 41.0f * s, 1.8f * s, 252, 48, 56, 68, sim, checkClip);
        DrawAACapsule(bx + 89.0f * s, gy - 14.0f * s, bx + 86.0f * s, gy - 41.0f * s, 1.8f * s, 252, 48, 56, 68, sim, checkClip);
        FillAARoundRect(bx + 84.0f * s, gy - 27.0f * s, bx + truckW, gy - 14.0f * s,
                        3.5f * s, 254, trimR, trimG, trimB, sim, checkClip);
        FillAACircle(bx + 72.0f * s, gy - 32.0f * s, 3.6f * s, 250, 255, 206, 48, sim, checkClip); // Driver safety helmet!
    } else {
        // Cab (right side of truck body)
        FillAARoundRect(bx + 54.0f * s, gy - 44.0f * s, bx + 94.0f * s, gy - 14.0f * s,
                        4.0f * s, 254, cabR, cabG, cabB, sim, checkClip);
        // Hood / engine nose
        FillAARoundRect(bx + 84.0f * s, gy - 31.0f * s, bx + truckW, gy - 14.0f * s,
                        3.5f * s, 254, static_cast<uint8_t>(cabR * 9 / 10), static_cast<uint8_t>(cabG * 9 / 10),
                        static_cast<uint8_t>(cabB * 9 / 10), sim, checkClip);
        // Windshield / side window
        FillAARoundRect(bx + 62.0f * s, gy - 40.0f * s, bx + 87.0f * s, gy - 27.5f * s,
                        2.5f * s, 245, 145, 210, 245, sim, checkClip);
        DrawAACapsule(bx + 67.0f * s, gy - 38.0f * s, bx + 72.0f * s, gy - 29.5f * s,
                      1.1f * s, 160, 255, 255, 255, sim, checkClip);
        FillAACircle(bx + 75.5f * s, gy - 34.0f * s, 3.2f * s, 210, 42, 52, 68, sim, checkClip);
        FillAARoundRect(bx + 71.5f * s, gy - 31.5f * s, bx + 79.5f * s, gy - 27.5f * s,
                        1.5f * s, 210, 42, 52, 68, sim, checkClip);
    }

    // Headlight bulb
    FillAACircle(bx + truckW - 2.0f * s, gy - 21.0f * s, 2.4f * s, 255, 255, 248, 175, sim, checkClip);

    // Dark heavy chassis bar
    FillAARoundRect(bx + 4.0f * s, gy - 16.0f * s, bx + truckW + 2.0f * s, gy - 9.5f * s,
                    2.0f * s, 255, 44, 50, 60, sim, checkClip);

    // Flashing / rotating roof beacon
    float beaconX = bx + 72.0f * s;
    float beaconY = gy - 46.5f * s;
    float pulse = 0.5f + 0.5f * sinf(pl.beaconPhase);
    FillAACircle(beaconX, beaconY, (7.0f + 5.0f * pulse) * s,
                 static_cast<uint8_t>(45 + 85 * pulse), bcnR, bcnG, bcnB, sim, checkClip);
    FillAARoundRect(beaconX - 3.2f * s, beaconY - 3.2f * s, beaconX + 3.2f * s, beaconY + 2.5f * s,
                    1.5f * s, 255, bcnR, bcnG, bcnB, sim, checkClip);

    // Hydraulic arm & front attachment tailored per season
    DrawAACapsule(bx + truckW - 2.0f * s, gy - 13.0f * s,
                  bx + truckW + 10.0f * s, gy - 10.0f * s,
                  2.2f * s, 255, 78, 86, 98, sim, checkClip);
    DrawAACapsule(bx + truckW + 1.0f * s, gy - 19.0f * s,
                  bx + truckW + 11.0f * s, gy - 15.0f * s,
                  1.4f * s, 255, 140, 150, 165, sim, checkClip);

    float bladeBaseX = bx + truckW + 8.0f * s;
    float bladeTipX = bx + truckW + bladeExt;
    if (season == Season::Spring) {
        // Spinning pink cylindrical street-sweeper brush!
        float brushX = bladeTipX - 3.0f * s;
        float brushY = gy - 7.5f * s;
        float brushR = 7.5f * s;
        FillAACircle(brushX, brushY, brushR, 250, 255, 138, 188, sim, checkClip);
        for (int b = 0; b < 4; ++b) {
            float a = pl.wheelAngle * 1.8f + b * (3.14159265f * 0.25f);
            float bdx = cosf(a) * brushR * 0.9f;
            float bdy = sinf(a) * brushR * 0.9f;
            DrawAACapsule(brushX - bdx, brushY - bdy, brushX + bdx, brushY + bdy,
                          1.0f * s, 235, 255, 214, 234, sim, checkClip);
        }
        FillAACircle(brushX, brushY, 2.2f * s, 255, 70, 80, 92, sim, checkClip);
    } else if (season == Season::Summer) {
        // Garden tractor front leaf-collector scoop
        DrawAACapsule(bladeBaseX, gy - 20.0f * s, bladeTipX, gy - 2.5f * s,
                      3.0f * s, 255, 246, 202, 28, sim, checkClip);
        DrawAACapsule(bladeTipX - 4.0f * s, gy - 3.0f * s, bladeTipX + 2.0f * s, gy - 2.0f * s,
                      1.8f * s, 255, 62, 168, 72, sim, checkClip);
    } else if (season == Season::Autumn) {
        // Wide autumn leaf-rake & scoop blade
        DrawAACapsule(bladeBaseX, gy - 22.0f * s, bladeTipX, gy - 3.0f * s,
                      3.0f * s, 255, 226, 98, 36, sim, checkClip);
        for (int t = 0; t < 3; ++t) {
            float ty = gy - 17.0f * s + t * 6.0f * s;
            DrawAACapsule(bladeBaseX + t * 2.5f * s, ty, bladeTipX + 3.0f * s, ty + 2.0f * s,
                          1.0f * s, 255, 92, 98, 110, sim, checkClip);
        }
    } else {
        // Angled yellow snowplow blade + steel scraper
        DrawAACapsule(bladeBaseX, gy - 23.0f * s, bladeTipX, gy - 3.0f * s,
                      3.2f * s, 255, 245, 195, 24, sim, checkClip);
        DrawAACapsule(bladeTipX - 2.0f * s, gy - 6.0f * s, bladeTipX + 1.0f * s, gy - 1.5f * s,
                      1.8f * s, 255, 130, 142, 155, sim, checkClip);
    }

    // Progressively growing & rolling ball ahead of the blade!
    if (pl.carriedSnow > 0.2f) {
        float pileR = ClampFloat(2.4f + sqrtf(pl.carriedSnow) * 1.48f, 2.4f, 17.0f) * s;
        float ballCx = bladeTipX + pileR * 0.55f;
        float ballCy = gy - pileR * 0.65f;
        if (season == Season::Winter) {
            FillShadedSnowball(ballCx, ballCy, pileR, sim, checkClip);
        } else {
            uint8_t mr = 255, mg = 178, mb = 212;
            if (season == Season::Summer) { mr = 78; mg = 202; mb = 84; }
            else if (season == Season::Autumn) { mr = 244; mg = 122; mb = 32; }
            FillAACircle(ballCx, ballCy, pileR, 245, mr, mg, mb, sim, checkClip);
        }
        // Rolling texture speckle so you can actually see the ball rotating!
        for (int k = 0; k < 2; ++k) {
            float ang = pl.carriedAngle + k * 2.1f;
            float sx = ballCx + cosf(ang) * pileR * 0.45f;
            float sy = ballCy + sinf(ang) * pileR * 0.45f;
            uint8_t sr = (season == Season::Winter) ? 205 : 255;
            uint8_t sg = (season == Season::Winter) ? 225 : 235;
            uint8_t sb = (season == Season::Winter) ? 248 : 180;
            FillAACircle(sx, sy, pileR * 0.16f, 175, sr, sg, sb, sim, checkClip);
        }
    }

    // Rotating wheels (3 tandem heavy wheels for cleanerModel==1!)
    float wheelR = 10.0f * s;
    float wheelCenters[3] = { bx + 16.0f * s, bx + 38.0f * s, bx + 81.0f * s };
    int wheelCount = (pl.cleanerModel == 1) ? 3 : 2;
    if (wheelCount == 2) wheelCenters[0] = bx + 24.0f * s;
    if (wheelCount == 2) wheelCenters[1] = bx + 81.0f * s;
    float wheelY = gy - wheelR;
    for (int w = 0; w < wheelCount; ++w) {
        float wx = wheelCenters[w];
        FillAACircle(wx, wheelY, wheelR, 255, 32, 36, 44, sim, checkClip);
        FillAACircle(wx, wheelY, wheelR * 0.55f, 255, 185, 196, 208, sim, checkClip);
        FillAACircle(wx, wheelY, wheelR * 0.22f, 255, 72, 80, 92, sim, checkClip);
        // Rotating spoke line
        float dx = cosf(pl.wheelAngle) * wheelR * 0.46f;
        float dy = sinf(pl.wheelAngle) * wheelR * 0.46f;
        DrawAACapsule(wx - dx, wheelY - dy, wx + dx, wheelY + dy,
                      0.8f * s, 220, 72, 80, 92, sim, checkClip);
        DrawAACapsule(wx + dy, wheelY - dx, wx - dy, wheelY + dx,
                      0.8f * s, 220, 72, 80, 92, sim, checkClip);
    }
}

void Renderer::BlitSprite(const Sprite& spr, int dstX, int dstY, uint8_t globalAlpha, const SnowSim& sim, bool checkClip) {
    if (!spr.pixels || spr.size <= 0) return;
    int sz = spr.size;
    int x0 = dstX;
    int y0 = dstY;
    int x1 = dstX + sz;
    int y1 = dstY + sz;
    if (x1 <= 0 || y1 <= 0 || x0 >= m_width || y0 >= m_height) return;

    int sx0 = x0 < 0 ? -x0 : 0;
    int sy0 = y0 < 0 ? -y0 : 0;
    int sx1 = x1 > m_width ? sz - (x1 - m_width) : sz;
    int sy1 = y1 > m_height ? sz - (y1 - m_height) : sz;

    int rx0 = x0 + sx0;
    int ry0 = y0 + sy0;
    int rx1 = x0 + sx1;
    int ry1 = y0 + sy1;

    const RECT* ovRects[8] = {};
    int ovCount = 0;
    if (checkClip) {
        int pCount = sim.PileCount();
        const WindowSnowPile* piles = sim.Piles();
        for (int w = 0; w < pCount; ++w) {
            const RECT& r = piles[w].rect;
            if (rx1 > r.left && rx0 < r.right && ry1 > r.top && ry0 < r.bottom) {
                if (ovCount < 8) ovRects[ovCount++] = &r;
            }
        }
    }

    MarkDirty(rx0, ry0, rx1, ry1);

    for (int sy = sy0; sy < sy1; ++sy) {
        int py = y0 + sy;
        uint32_t* rowDst = m_pixels + static_cast<size_t>(py) * m_width + x0;
        const uint32_t* rowSrc = spr.pixels + static_cast<size_t>(sy) * sz;
        for (int sx = sx0; sx < sx1; ++sx) {
            uint32_t sp = rowSrc[sx];
            if (sp == 0) continue;
            if (ovCount > 0) {
                int px = x0 + sx;
                bool blocked = false;
                for (int w = 0; w < ovCount; ++w) {
                    const RECT& r = *ovRects[w];
                    if (px >= r.left && px < r.right && py >= r.top && py < r.bottom) {
                        blocked = true;
                        break;
                    }
                }
                if (blocked) continue;
            }
            if (globalAlpha != 255) sp = ScalePremul(sp, globalAlpha);
            rowDst[sx] = BlendSrcOver(rowDst[sx], sp);
        }
    }
}

void Renderer::DrawSnowflakes(const SnowSim& sim) {
    int count = sim.SnowflakeCount();
    const Snowflake* flakes = sim.Snowflakes();
    bool checkClip = sim.PileCount() > 0;

    for (int i = 0; i < count; ++i) {
        const Snowflake& f = flakes[i];
        if (!f.active) continue;
        int ix = static_cast<int>(f.x);
        int iy = static_cast<int>(f.y);
        if (iy < -10 || iy >= m_height) continue;

        const Sprite& spr = m_sprites[f.spriteIdx & 3];
        int half = spr.size >> 1;
        BlitSprite(spr, ix - half, iy - half, f.alpha, sim, checkClip);
    }
}

void Renderer::DrawParticles(const SnowSim& sim) {
    const Particle* parts = sim.Particles();
    bool checkClip = sim.PileCount() > 0;
    for (int i = 0; i < kMaxParticles; ++i) {
        const Particle& p = parts[i];
        if (!p.active) continue;
        int ix = static_cast<int>(p.x);
        int iy = static_cast<int>(p.y);
        if (ix < -10 || ix >= m_width + 10 || iy < -10 || iy >= m_height + 10) continue;

        float lifeRatio = ClampFloat(p.life / p.maxLife, 0.0f, 1.0f);
        uint8_t a = static_cast<uint8_t>(p.alpha * lifeRatio);
        if (p.kind == 0) {
            const Sprite& spr = m_sprites[sim.CurrentSeason() == Season::Winter ? (p.size >= 3 ? 1 : 0) : (p.variant & 3)];
            int half = spr.size >> 1;
            BlitSprite(spr, ix - half, iy - half, a, sim, checkClip);
        } else if (p.kind == 2) {
            // Fire / explosion spark
            float rad = p.size * (0.6f + 0.6f * lifeRatio);
            uint8_t fg = static_cast<uint8_t>(85 + 165 * lifeRatio);
            uint8_t fb = static_cast<uint8_t>(20 + 70 * lifeRatio * lifeRatio);
            FillAACircle(p.x, p.y, rad, a, 255, fg, fb, sim, checkClip);
        } else if (p.kind == 3) {
            // Frost / ice crystal shard
            float rad = p.size * (0.65f + 0.45f * lifeRatio);
            FillAACircle(p.x, p.y, rad, a, 165, 240, 255, sim, checkClip);
        } else if (p.kind == 4) {
            // Rain streak or splash droplet
            if (p.variant == 0) {
                float dx = p.vx * 0.020f;
                float dy = p.vy * 0.020f;
                DrawAACapsule(p.x - dx, p.y - dy, p.x, p.y, 0.75f * sim.DpiScale(), a, 165, 218, 255, sim, checkClip);
            } else {
                FillAACircle(p.x, p.y, 1.3f * sim.DpiScale(), a, 185, 232, 255, sim, checkClip);
            }
        } else if (p.kind == 5) {
            // Omen violet shadow wisp
            FillAACircle(p.x, p.y, p.size * (0.7f + 0.4f * lifeRatio), a, 148, 86, 255, sim, checkClip);
        } else if (p.kind == 6) {
            // Warm glowing summer/spring firefly orb
            FillAACircle(p.x, p.y, p.size * 1.4f, static_cast<uint8_t>(a / 2), 255, 225, 110, sim, checkClip);
            FillAACircle(p.x, p.y, p.size * 0.55f, a, 255, 250, 185, sim, checkClip);
        } else {
            float rad = p.size * (1.0f + (1.0f - lifeRatio) * 1.4f);
            FillAACircle(p.x, p.y, rad, a, 215, 222, 232, sim, checkClip);
        }
    }
}

void Renderer::DrawSpecialPlowEvents(const SnowSim& sim) {
    const PlowState& pl = sim.Plow();
    if (pl.phase != PlowPhase::SpecialEventSeq) return;
    float s = sim.DpiScale();
    float scaleMul = pl.isGiant ? 2.15f : 1.0f;
    float truckFrontX = pl.x + (104.0f + 18.0f) * scaleMul * s;
    float truckMidY = pl.y - 16.0f * scaleMul * s;

    if (pl.specialEvent == PlowSpecialEvent::ScorpionHarpoon) {
        float sx = pl.evtX, sy = pl.evtY;
        float bob = sinf(pl.evtTimer * 6.5f) * 2.0f * s;
        float sprSz = 62.0f * s;
        float tilt = (pl.evtStage == 1) ? -0.09f : 0.03f;
        // Ground shadow + fiery golden aura behind HD Scorpion sprite
        FillAARoundRect(sx - 18.0f * s, sy - 2.6f * s, sx + 18.0f * s, sy + 1.2f * s, 1.8f * s, 118, 12, 12, 18, sim, false);
        FillAACircle(sx, sy - sprSz * 0.44f + bob, 24.0f * s, 46, 255, 174, 38, sim, false);
        int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0; bool drew = false;
        BlitChibiEventSprite(m_pixels, m_width, m_height, ChibiType::Scorpion,
                             sx, sy - sprSz * 0.44f + bob, sprSz, tilt, true,
                             255, sim, false, &ix0, &iy0, &ix1, &iy1, &drew);
        if (drew) MarkDirty(ix0, iy0, ix1, iy1);

        if (pl.evtStage <= 1) {
            float reach = (pl.evtStage == 0) ? ClampFloat(pl.evtTimer / 0.35f, 0.0f, 1.0f) : 1.0f;
            float ox = sx - 16.0f * s, oy = sy - 26.0f * s + bob;
            float tipX = ox + (truckFrontX - ox) * reach;
            float tipY = oy + (truckMidY - oy) * reach;
            // Whip-curved chain segments + glowing kunai spearhead!
            const int segs = 7;
            float pxPrev = ox, pyPrev = oy;
            for (int k = 1; k <= segs; ++k) {
                float t = static_cast<float>(k) / segs;
                float whip = sinf(t * 3.14159f) * sinf(pl.evtTimer * 18.0f) * (pl.evtStage == 0 ? 5.0f : 1.8f) * s;
                float nx = ox + (tipX - ox) * t;
                float ny = oy + (tipY - oy) * t + whip;
                DrawAACapsule(pxPrev, pyPrev, nx, ny, 1.8f * s, 195, 255, 178, 36, sim, false);
                DrawAACapsule(pxPrev, pyPrev, nx, ny, 0.85f * s, 255, 255, 240, 172, sim, false);
                pxPrev = nx; pyPrev = ny;
            }
            FillAACircle(tipX, tipY, 7.0f * s, 125, 255, 176, 42, sim, false);
            FillTriangle(tipX - 9.0f * s, tipY, tipX + 3.0f * s, tipY - 4.5f * s, tipX + 3.0f * s, tipY + 4.5f * s,
                         255, 255, 238, 145, sim, false);
        }
    } else if (pl.specialEvent == PlowSpecialEvent::SubZeroFreeze) {
        float sx = pl.evtX, sy = pl.evtY;
        float bob = sinf(pl.evtTimer * 5.8f) * 2.0f * s;
        float sprSz = 62.0f * s;
        float tilt = (pl.evtStage == 1) ? -0.07f : 0.02f;
        // Ground shadow + icy sapphire halo behind HD Sub-Zero sprite
        FillAARoundRect(sx - 18.0f * s, sy - 2.6f * s, sx + 18.0f * s, sy + 1.2f * s, 1.8f * s, 112, 10, 20, 36, sim, false);
        FillAACircle(sx, sy - sprSz * 0.44f + bob, 26.0f * s, 52, 72, 196, 255, sim, false);
        int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0; bool drew = false;
        BlitChibiEventSprite(m_pixels, m_width, m_height, ChibiType::SubZero,
                             sx, sy - sprSz * 0.44f + bob, sprSz, tilt, true,
                             255, sim, false, &ix0, &iy0, &ix1, &iy1, &drew);
        if (drew) MarkDirty(ix0, iy0, ix1, iy1);

        if (pl.evtStage == 1) {
            float ox = sx - 16.0f * s, oy = sy - 26.0f * s + bob;
            DrawAACapsule(ox, oy, truckFrontX, truckMidY, 7.2f * s, 85, 86, 212, 255, sim, false);
            DrawAACapsule(ox, oy, truckFrontX, truckMidY, 3.8f * s, 180, 148, 238, 255, sim, false);
            DrawAACapsule(ox, oy, truckFrontX, truckMidY, 1.4f * s, 250, 240, 254, 255, sim, false);
            // Frost burst impact flare on the truck nose
            float pulse = 0.8f + 0.25f * sinf(pl.evtTimer * 24.0f);
            FillAACircle(truckFrontX, truckMidY, 18.0f * s * pulse, 92, 140, 232, 255, sim, false);
            FillAACircle(truckFrontX, truckMidY, 8.5f * s * pulse, 210, 232, 252, 255, sim, false);
        }
    } else { // OmenPortal
        float vx = pl.evtX, vy = pl.evtY;
        float rOuter = (22.0f + sinf(pl.evtTimer * 8.0f) * 3.5f) * scaleMul * s;
        FillAACircle(vx, vy, rOuter + 10.0f * s, 96, 132, 62, 245, sim, false);
        FillAACircle(vx, vy, rOuter + 3.0f * s, 175, 82, 34, 172, sim, false);
        FillAACircle(vx, vy, rOuter, 235, 28, 14, 58, sim, false);
        FillAACircle(vx, vy, rOuter * 0.56f, 250, 12, 8, 22, sim, false);
        // HD Omen emerging from his swirling violet shadow vortex!
        float omenFade = ClampFloat(sinf(ClampFloat(pl.evtTimer * 1.15f, 0.0f, 3.14159f)), 0.0f, 1.0f);
        float omenSz = (52.0f + sinf(pl.evtTimer * 5.0f) * 2.5f) * scaleMul * s;
        int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0; bool drew = false;
        BlitChibiEventSprite(m_pixels, m_width, m_height, ChibiType::Omen,
                             vx, vy - 6.0f * s + sinf(pl.evtTimer * 4.2f) * 3.0f * s,
                             omenSz, sinf(pl.evtTimer * 3.0f) * 0.06f, true,
                             static_cast<uint8_t>(240.0f * omenFade), sim, false,
                             &ix0, &iy0, &ix1, &iy1, &drew);
        if (drew) MarkDirty(ix0, iy0, ix1, iy1);
        // Orbiting shadow wisps
        for (int k = 0; k < 4; ++k) {
            float a = pl.evtTimer * 5.2f + k * 1.5708f;
            float wx = vx + cosf(a) * rOuter * 0.88f;
            float wy = vy + sinf(a) * rOuter * 0.72f;
            FillAACircle(wx, wy, 3.2f * s, 195, 168, 102, 255, sim, false);
        }
    }
}

void Renderer::DrawAmbientSkyAndWeather(const SnowSim& sim) {
    float s = sim.DpiScale();
    // Subtle distant storm lightning top glow
    if (sim.LightningFlash() > 0.05f) {
        uint8_t la = static_cast<uint8_t>(sim.LightningFlash() * 42.0f);
        FillAARoundRect(0.0f, 0.0f, static_cast<float>(m_width), 48.0f * s, 0.0f, la, 200, 228, 255, sim, false);
    }

    const AmbientSkyEvent& amb = sim.Ambient();
    if (!amb.active) return;
    float p = ClampFloat(amb.timer / (amb.duration > 0.1f ? amb.duration : 1.0f), 0.0f, 1.0f);
    float fade = sinf(p * 3.14159265f);
    if (fade < 0.04f) return;

    if (amb.kind == 0) {
        // Shooting star behind desktop windows
        float tx = amb.x - amb.vx * 0.09f;
        float ty = amb.y - amb.vy * 0.09f;
        uint8_t a = static_cast<uint8_t>(fade * 215.0f);
        DrawAACapsule(tx, ty, amb.x, amb.y, 1.1f * s, static_cast<uint8_t>(a / 2), 165, 220, 255, sim, true);
        FillAACircle(amb.x, amb.y, 2.0f * s, a, 255, 252, 240, sim, true);
    } else {
        // Warm drifting summer/spring firefly / blossom gleam
        uint8_t a = static_cast<uint8_t>(fade * 195.0f);
        float px = amb.x + sinf(p * 9.0f) * 14.0f * s;
        float py = amb.y + cosf(p * 7.0f) * 8.0f * s;
        FillAACircle(px, py, 5.0f * s, static_cast<uint8_t>(a / 3), 255, 226, 120, sim, true);
        FillAACircle(px, py, 1.9f * s, a, 255, 250, 205, sim, true);
    }
}

void Renderer::DrawThrowProjectile(const SnowSim& sim) {
    const ThrowProjectile& tp = sim.Projectile();
    if (!tp.active) return;
    float s = sim.DpiScale();
    if (tp.season == Season::Winter) {
        FillShadedSnowball(tp.x, tp.y, 5.2f * s, sim, false);
    } else if (tp.season == Season::Spring) {
        FillAACircle(tp.x, tp.y, 5.0f * s, 245, 255, 168, 208, sim, false);
        FillAACircle(tp.x, tp.y, 2.0f * s, 250, 255, 225, 125, sim, false);
    } else if (tp.season == Season::Summer) {
        FillAACircle(tp.x, tp.y, 4.8f * s, 245, 92, 212, 88, sim, false);
    } else {
        FillAACircle(tp.x, tp.y, 5.2f * s, 245, 248, 126, 32, sim, false);
    }
}

void Renderer::DrawHomelanderAttack(const SnowSim& sim) {
    const PlowState& pl = sim.Plow();
    float s = sim.DpiScale();

    // Expanding fiery shockwave ring on explosion
    if (pl.blastTimer > 0.0f && pl.blastTimer < 0.7f) {
        float t = pl.blastTimer / 0.7f;
        float rOuter = (18.0f + t * 138.0f) * s;
        uint8_t aCore = static_cast<uint8_t>((1.0f - t) * 225.0f);
        if (t < 0.35f) {
            FillAACircle(pl.blastX, pl.blastY, rOuter * 0.55f, aCore, 255, 222, 138, sim, false);
        }
        FillAACircle(pl.blastX, pl.blastY, rOuter, static_cast<uint8_t>(aCore * 0.38f), 255, 110, 35, sim, false);
    }

    if (pl.phase != PlowPhase::HomelanderAttack || pl.hlStage == HomelanderStage::None) return;

    float hoverBob = sinf(pl.hlTimer * 5.2f) * 3.5f * s;
    float hx = pl.hlX;
    float hy = pl.hlY + hoverBob;
    float sprSz = 78.0f * s;
    bool laserGlow = (pl.hlStage == HomelanderStage::Charging || pl.hlStage == HomelanderStage::FiringLaser);
    float tilt = (pl.hlStage == HomelanderStage::FiringLaser) ? 0.06f : sinf(pl.hlTimer * 2.6f) * 0.04f;

    // Dramatic red/gold atmospheric hover halo behind HD Homelander sprite
    FillAACircle(hx, hy, sprSz * (laserGlow ? 0.48f : 0.38f), laserGlow ? 68 : 34,
                 laserGlow ? 255 : 220, laserGlow ? 54 : 184, laserGlow ? 48 : 88, sim, false);

    int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0; bool drew = false;
    BlitChibiEventSprite(m_pixels, m_width, m_height, ChibiType::Homelander,
                         hx, hy, sprSz, tilt, false, 255, sim, false,
                         &ix0, &iy0, &ix1, &iy1, &drew);
    if (drew) MarkDirty(ix0, iy0, ix1, iy1);

    // Eyes aligned to HD chibi Homelander face region (~y - 0.16*sz, x +/- 0.085*sz)
    float eL = hx - 6.6f * s, eR = hx + 6.6f * s, ey = hy - 12.2f * s;
    if (laserGlow) {
        float pulse = 0.85f + 0.25f * sinf(pl.hlTimer * 28.0f);
        FillAACircle(eL, ey, 6.2f * s * pulse, 175, 255, 42, 42, sim, false);
        FillAACircle(eR, ey, 6.2f * s * pulse, 175, 255, 42, 42, sim, false);
        FillAACircle(eL, ey, 2.2f * s, 255, 255, 238, 224, sim, false);
        FillAACircle(eR, ey, 2.2f * s, 255, 255, 238, 224, sim, false);
    }

    if (pl.hlStage == HomelanderStage::FiringLaser) {
        float scaleMul = pl.isGiant ? 2.15f : 1.0f;
        float tx = pl.x + 58.0f * scaleMul * s;
        float ty = pl.y - 22.0f * scaleMul * s;
        // Multi-layer crimson outer plasma + blinding hot white core!
        DrawAACapsule(eL, ey, tx - 6.0f * s, ty, 5.4f * s, 105, 255, 36, 36, sim, false);
        DrawAACapsule(eR, ey, tx + 6.0f * s, ty, 5.4f * s, 105, 255, 36, 36, sim, false);
        DrawAACapsule(eL, ey, tx - 6.0f * s, ty, 2.8f * s, 225, 255, 62, 54, sim, false);
        DrawAACapsule(eR, ey, tx + 6.0f * s, ty, 2.8f * s, 225, 255, 62, 54, sim, false);
        DrawAACapsule(eL, ey, tx - 6.0f * s, ty, 1.2f * s, 255, 255, 244, 232, sim, false);
        DrawAACapsule(eR, ey, tx + 6.0f * s, ty, 1.2f * s, 255, 255, 244, 232, sim, false);
        FillAACircle(tx, ty, 16.0f * s, 145, 255, 118, 42, sim, false);
        FillAACircle(tx, ty, 7.5f * s, 250, 255, 240, 198, sim, false);
    }
}

bool Renderer::Present(HWND hwnd, POINT windowPos, const RECT* dirtyRect) {
    if (!hwnd || !m_hdcMem) return false;

    SIZE sizeWnd = { m_width, m_height };
    POINT ptSrc = { 0, 0 };
    BLENDFUNCTION blend = {};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;

    UPDATELAYEREDWINDOWINFO ulwi = {};
    ulwi.cbSize = sizeof(ulwi);
    ulwi.hdcDst = nullptr;
    ulwi.pptDst = &windowPos;
    ulwi.psize = &sizeWnd;
    ulwi.hdcSrc = m_hdcMem;
    ulwi.pptSrc = &ptSrc;
    ulwi.crKey = 0;
    ulwi.pblend = &blend;
    ulwi.dwFlags = ULW_ALPHA;
    ulwi.prcDirty = dirtyRect;

    return UpdateLayeredWindowIndirect(hwnd, &ulwi) != FALSE;
}

void Renderer::RenderAndPresent(HWND hwnd, const SnowSim& sim, POINT windowPos) {
    if (!m_pixels) return;
    if (sim.CurrentSeason() != m_bakedSeason) {
        BakeSprites(m_dpiScale, sim.CurrentSeason());
    }
    ClearPrevTiles();

    DrawAmbientSkyAndWeather(sim);
    DrawWindowOverhangs(sim);
    DrawWindowSnow(sim);
    DrawGroundSnow(sim);
    DrawSnowman(sim);
    DrawPlow(sim);
    DrawHomelanderAttack(sim);
    DrawSpecialPlowEvents(sim);
    DrawParticles(sim);
    DrawSnowflakes(sim);
    DrawThrowProjectile(sim);

    RECT unionRect = {};
    bool prevValid = (m_prevDirtyRect.left < m_prevDirtyRect.right && m_prevDirtyRect.top < m_prevDirtyRect.bottom);
    bool currValid = (m_currDirtyRect.left < m_currDirtyRect.right && m_currDirtyRect.top < m_currDirtyRect.bottom);

    if (m_forceFullPresent) {
        Present(hwnd, windowPos, nullptr);
        m_forceFullPresent = false;
    } else if (prevValid || currValid) {
        if (prevValid && currValid) {
            UnionRect(&unionRect, &m_prevDirtyRect, &m_currDirtyRect);
        } else if (currValid) {
            unionRect = m_currDirtyRect;
        } else {
            unionRect = m_prevDirtyRect;
        }
        // Pad & 8px-align dirty box so fractional DPI DWM never leaves 1-2px ghost lines
        unionRect.left   = (unionRect.left   > 12) ? ((unionRect.left - 12) & ~7) : 0;
        unionRect.top    = (unionRect.top    > 12) ? ((unionRect.top  - 12) & ~7) : 0;
        unionRect.right  = (unionRect.right  + 19) & ~7;
        unionRect.bottom = (unionRect.bottom + 19) & ~7;
        if (unionRect.right  > m_width)  unionRect.right  = m_width;
        if (unionRect.bottom > m_height) unionRect.bottom = m_height;
        Present(hwnd, windowPos, &unionRect);
    }

    uint8_t* tmp = m_prevTiles;
    m_prevTiles = m_currTiles;
    m_currTiles = tmp;
    m_prevDirtyRect = m_currDirtyRect;
    m_prevMinTx = m_currMinTx; m_prevMaxTx = m_currMaxTx;
    m_prevMinTy = m_currMinTy; m_prevMaxTy = m_currMaxTy;
}

void Renderer::ClearAndPresentEmpty(HWND hwnd, POINT windowPos) {
    if (!m_pixels) return;
    ClearPrevTiles();
    Present(hwnd, windowPos, nullptr);
    memset(m_prevTiles, 0, m_tileCount);
    m_prevDirtyRect = { m_width, m_height, 0, 0 };
    m_prevMinTx = m_tileCols; m_prevMaxTx = -1;
    m_prevMinTy = m_tileRows; m_prevMaxTy = -1;
    m_forceFullPresent = true;
}

} // namespace ds
