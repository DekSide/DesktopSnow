#include "win_theme.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace ds {
namespace WinTheme {

namespace {

bool RegReadDword(const wchar_t* subKey, const wchar_t* valName, DWORD defVal, DWORD* outVal) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        *outVal = defVal;
        return false;
    }
    DWORD val = defVal, sz = sizeof(val), type = 0;
    bool ok = (RegQueryValueExW(hKey, valName, nullptr, &type, reinterpret_cast<BYTE*>(&val), &sz) == ERROR_SUCCESS && type == REG_DWORD);
    RegCloseKey(hKey);
    *outVal = ok ? val : defVal;
    return ok;
}

bool RegWriteDword(const wchar_t* subKey, const wchar_t* valName, DWORD val) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subKey, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    bool ok = (RegSetValueExW(hKey, valName, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val)) == ERROR_SUCCESS);
    RegCloseKey(hKey);
    return ok;
}

bool RegWriteSz(const wchar_t* subKey, const wchar_t* valName, const wchar_t* val) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subKey, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    DWORD bytes = static_cast<DWORD>((lstrlenW(val) + 1) * sizeof(wchar_t));
    bool ok = (RegSetValueExW(hKey, valName, 0, REG_SZ, reinterpret_cast<const BYTE*>(val), bytes) == ERROR_SUCCESS);
    RegCloseKey(hKey);
    return ok;
}

void BroadcastThemeChange() {
    DWORD_PTR res = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
                        SMTO_ABORTIFHUNG, 120, &res);
    SendMessageTimeoutW(HWND_BROADCAST, WM_THEMECHANGED, 0, 0,
                        SMTO_ABORTIFHUNG, 120, &res);
}

constexpr wchar_t kPersonalizeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr wchar_t kDwmKey[]         = L"Software\\Microsoft\\Windows\\DWM";
constexpr wchar_t kExplorerAdvKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
constexpr wchar_t kExplorerAccKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";
constexpr wchar_t kSearchKey[]      = L"Software\\Microsoft\\Windows\\CurrentVersion\\Search";
constexpr wchar_t kDesktopKey[]     = L"Control Panel\\Desktop";

struct AccentSpec {
    const wchar_t* name;
    uint8_t r, g, b;
};

static const AccentSpec kAccents[kWinAccentCount] = {
    { L"iOS Ледяной", 104, 210, 255 },
    { L"Сакура",      255, 134, 194 },
    { L"Изумруд",      64, 218, 148 },
    { L"Аврора",      132, 198, 255 },
    { L"Индиго",      120, 114, 255 },
    { L"Графит",      162, 170, 188 },
    { L"Янтарь",      255, 172,  68 },
    { L"Кримзон",     255,  88, 112 }
};

struct WallPalette {
    const wchar_t* name;
    const wchar_t* desc;
    // Dark variant: skyTop, skyBot, w1, w2, w3, glow
    uint8_t dTop[3], dBot[3], dW1[3], dW2[3], dW3[3], dGlow[3];
    // Light variant
    uint8_t lTop[3], lBot[3], lW1[3], lW2[3], lW3[3], lGlow[3];
};

static const WallPalette kWalls[kMacWallpaperCount] = {
    {
        L"Tahoe Glass", L"Слоистые волны жидкого стекла",
        {  8,  20,  44 }, {  5,  10,  24 }, {  18, 112, 168 }, {  36, 182, 214 }, { 126, 226, 255 }, {  92, 232, 255 },
        { 196, 232, 252 }, { 238, 248, 255 }, { 112, 198, 238 }, {  62, 164, 218 }, { 184, 234, 255 }, { 255, 255, 255 }
    },
    {
        L"Sequoia Dusk", L"Глубокие альпийские хребты",
        {  14,  28,  42 }, {   8,  14,  22 }, {  24,  62,  68 }, {  38,  98,  86 }, {  18,  44,  48 }, { 255, 186, 112 },
        { 252, 218, 186 }, { 218, 236, 244 }, {  92, 148, 142 }, {  52, 108, 112 }, {  32,  76,  82 }, { 255, 236, 192 }
    },
    {
        L"Sonoma Silk", L"Шёлковые ленты над космосом",
        {  10,  18,  52 }, {   6,  10,  28 }, {  24,  88, 182 }, {  42, 178, 196 }, {  18,  42,  96 }, { 108, 224, 255 },
        { 208, 234, 252 }, { 236, 246, 255 }, {  68, 148, 228 }, {  92, 204, 218 }, { 164, 212, 248 }, { 255, 255, 255 }
    },
    {
        L"Ventura Bloom", L"Тёплое стекло и лепестки",
        {  28,  14,  52 }, {  12,   8,  26 }, { 162,  52,  96 }, { 238, 112,  74 }, { 255, 184,  88 }, { 255, 142, 108 },
        { 252, 228, 214 }, { 234, 216, 248 }, { 232, 118, 128 }, { 252, 168,  96 }, { 162, 116, 222 }, { 255, 224, 186 }
    },
    {
        L"Monterey Waves", L"Индиго и неоновая волна",
        {  22,  10,  48 }, {   8,   6,  22 }, {  88,  34, 168 }, { 196,  48, 148 }, { 112,  82, 242 }, { 242, 108, 212 },
        { 226, 212, 252 }, { 248, 228, 244 }, { 136,  86, 224 }, { 228, 112, 186 }, { 174, 144, 248 }, { 255, 232, 250 }
    },
    {
        L"Aurora Night", L"Северное сияние и тишина",
        {   6,  14,  28 }, {   4,   8,  18 }, {  18, 128, 118 }, {  48, 218, 164 }, {  96, 138, 252 }, {  88, 248, 198 },
        { 204, 244, 238 }, { 234, 242, 255 }, {  64, 198, 168 }, { 112, 158, 238 }, {  44, 148, 142 }, { 232, 255, 248 }
    },
    {
        L"Obsidian Arc", L"Минимализм титана Total Black",
        {   6,   7,  10 }, {   2,   2,   4 }, {  22,  24,  30 }, {  36,  38,  46 }, {  14,  15,  19 }, { 148, 160, 184 },
        { 232, 234, 238 }, { 248, 249, 252 }, { 188, 192, 200 }, { 156, 162, 174 }, { 214, 218, 226 }, { 255, 255, 255 }
    },
    {
        L"Sakura Dawn", L"Утренний свет и облака",
        {  38,  18,  44 }, {  18,  10,  26 }, { 168,  72, 126 }, { 238, 134, 172 }, { 118,  74, 148 }, { 255, 194, 214 },
        { 255, 236, 242 }, { 242, 232, 252 }, { 248, 158, 188 }, { 255, 198, 186 }, { 196, 158, 224 }, { 255, 244, 248 }
    }
};

struct ThumbSlot {
    bool ready = false;
    int w = 0, h = 0;
    uint32_t* px = nullptr;
};
ThumbSlot g_thumbs[kMacWallpaperCount * 2] = {};

inline uint32_t HashDither(int x, int y) {
    uint32_t h = static_cast<uint32_t>(x * 374761393 + y * 668265263);
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

inline float SmoothStep(float e0, float e1, float x) {
    float t = ClampFloat((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Fast, gorgeous original macOS layered liquid-glass wave shader (zero banding, silky crests, soft aurora glow!)
void RenderWallpaperBuffer(uint32_t* dst, int w, int h, int idx, bool darkVariant, bool bgraOrder) {
    const WallPalette& wp = kWalls[ClampInt(idx, 0, kMacWallpaperCount - 1)];
    const uint8_t* topC = darkVariant ? wp.dTop : wp.lTop;
    const uint8_t* botC = darkVariant ? wp.dBot : wp.lBot;
    const uint8_t* w1C  = darkVariant ? wp.dW1  : wp.lW1;
    const uint8_t* w2C  = darkVariant ? wp.dW2  : wp.lW2;
    const uint8_t* w3C  = darkVariant ? wp.dW3  : wp.lW3;
    const uint8_t* gC   = darkVariant ? wp.dGlow : wp.lGlow;

    float seed = static_cast<float>(idx) * 1.37f;
    float invW = 1.0f / (w > 1 ? static_cast<float>(w - 1) : 1.0f);
    float invH = 1.0f / (h > 1 ? static_cast<float>(h - 1) : 1.0f);

    // Precompute smooth wave ridge curves per column (massive speedup at 1080p/1440p/4K!)
    float* r1 = new float[w];
    float* r2 = new float[w];
    float* r3 = new float[w];
    for (int x = 0; x < w; ++x) {
        float u = x * invW;
        if (idx == 6) {
            // Obsidian clean titanium arcs
            float c1 = (u - 0.52f) * 1.9f;
            float c2 = (u - 0.44f) * 1.6f;
            r1[x] = 0.28f + c1 * c1 * 0.38f;
            r2[x] = 0.56f + c2 * c2 * 0.26f;
            r3[x] = 0.78f - sinf(u * 2.8f) * 0.14f;
        } else if (idx == 1) {
            // Sequoia layered angular-smooth mountain ridges
            r1[x] = 0.46f + 0.09f * sinf(u * 4.5f + 0.4f) + 0.04f * cosf(u * 10.2f);
            r2[x] = 0.62f + 0.10f * cosf(u * 3.8f + 1.1f) + 0.03f * sinf(u * 13.0f);
            r3[x] = 0.78f + 0.07f * sinf(u * 5.2f + 2.4f);
        } else {
            // Flowing macOS liquid-glass silk waves
            r1[x] = 0.38f + 0.13f * sinf(u * 3.4f + seed) + 0.05f * cosf(u * 6.8f - seed * 0.7f);
            r2[x] = 0.56f + 0.14f * sinf(u * 3.1f + seed + 1.7f) + 0.06f * sinf(u * 5.6f + 0.5f);
            r3[x] = 0.74f + 0.11f * cosf(u * 2.9f + seed + 0.8f) + 0.04f * sinf(u * 7.2f + 1.2f);
        }
    }

    float sunX = (idx == 1 || idx == 3) ? 0.72f : (idx == 5 ? 0.50f : 0.32f);
    float sunY = (idx == 1) ? 0.30f : (idx == 5 ? 0.24f : 0.28f);
    float sunStr = darkVariant ? 0.36f : 0.45f;
    float edgeMul = darkVariant ? 0.34f : 0.22f;

    for (int y = 0; y < h; ++y) {
        float v = y * invH;
        float skyR = topC[0] + (botC[0] - topC[0]) * v;
        float skyG = topC[1] + (botC[1] - topC[1]) * v;
        float skyB = topC[2] + (botC[2] - topC[2]) * v;
        float dy = (v - sunY) * 1.15f;
        float dy2 = dy * dy;
        uint32_t* row = dst + static_cast<size_t>(y) * w;

        for (int x = 0; x < w; ++x) {
            float u = x * invW;
            float r = skyR, g = skyG, b = skyB;

            // Soft atmospheric radial glow behind ridges
            float dx = u - sunX;
            float gd2 = dx * dx * 1.2f + dy2;
            if (gd2 < 0.75f) {
                float gl = (1.0f - gd2 / 0.75f);
                gl = gl * gl * sunStr;
                r += (gC[0] - r) * gl;
                g += (gC[1] - g) * gl;
                b += (gC[2] - b) * gl;
            }

            // Layer 1 (back silk wave)
            float d1 = v - r1[x];
            if (d1 > -0.02f) {
                float a1 = SmoothStep(-0.01f, 0.012f, d1);
                float shade1 = ClampFloat(1.0f - d1 * 1.35f, 0.28f, 1.0f);
                float lr = w1C[0] * shade1 + gC[0] * 0.14f;
                float lg = w1C[1] * shade1 + gC[1] * 0.14f;
                float lb = w1C[2] * shade1 + gC[2] * 0.14f;
                // Luminous frosted rim crest
                if (d1 < 0.032f && d1 > -0.008f) {
                    float crest = (1.0f - fabsf(d1) / 0.032f);
                    crest = crest * crest * edgeMul;
                    lr += (255.0f - lr) * crest;
                    lg += (255.0f - lg) * crest;
                    lb += (255.0f - lb) * crest;
                }
                r += (lr - r) * a1 * 0.88f;
                g += (lg - g) * a1 * 0.88f;
                b += (lb - b) * a1 * 0.88f;
            }

            // Layer 2 (mid translucent glass ribbon)
            float d2 = v - r2[x];
            if (d2 > -0.02f) {
                float a2 = SmoothStep(-0.009f, 0.011f, d2);
                float shade2 = ClampFloat(1.0f - d2 * 1.45f, 0.25f, 1.0f);
                float lr = w2C[0] * shade2 + gC[0] * 0.10f;
                float lg = w2C[1] * shade2 + gC[1] * 0.10f;
                float lb = w2C[2] * shade2 + gC[2] * 0.10f;
                if (d2 < 0.026f && d2 > -0.006f) {
                    float crest = (1.0f - fabsf(d2) / 0.026f);
                    crest = crest * crest * (edgeMul * 1.15f);
                    lr += (255.0f - lr) * crest;
                    lg += (255.0f - lg) * crest;
                    lb += (255.0f - lb) * crest;
                }
                r += (lr - r) * a2 * 0.86f;
                g += (lg - g) * a2 * 0.86f;
                b += (lb - b) * a2 * 0.86f;
            }

            // Layer 3 (foreground crisp velvet curve)
            float d3 = v - r3[x];
            if (d3 > -0.02f) {
                float a3 = SmoothStep(-0.008f, 0.010f, d3);
                float shade3 = ClampFloat(1.0f - d3 * 1.6f, 0.22f, 1.0f);
                float lr = w3C[0] * shade3;
                float lg = w3C[1] * shade3;
                float lb = w3C[2] * shade3;
                if (d3 < 0.020f && d3 > -0.006f) {
                    float crest = (1.0f - fabsf(d3) / 0.020f);
                    crest = crest * crest * (edgeMul * 1.25f);
                    lr += (255.0f - lr) * crest;
                    lg += (255.0f - lg) * crest;
                    lb += (255.0f - lb) * crest;
                }
                r += (lr - r) * a3 * 0.94f;
                g += (lg - g) * a3 * 0.94f;
                b += (lb - b) * a3 * 0.94f;
            }

            // Gentle anti-banding micro-dither (+/- 0.7)
            float dth = (static_cast<float>(HashDither(x, y) & 255u) / 255.0f - 0.5f) * 1.4f;
            uint8_t r8 = static_cast<uint8_t>(ClampFloat(r + dth, 0.0f, 255.0f));
            uint8_t g8 = static_cast<uint8_t>(ClampFloat(g + dth, 0.0f, 255.0f));
            uint8_t b8 = static_cast<uint8_t>(ClampFloat(b + dth, 0.0f, 255.0f));
            if (bgraOrder) {
                row[x] = 0xFF000000u | (static_cast<uint32_t>(r8) << 16) | (static_cast<uint32_t>(g8) << 8) | b8;
            } else {
                row[x] = 0xFF000000u | (static_cast<uint32_t>(b8) << 16) | (static_cast<uint32_t>(g8) << 8) | r8;
            }
        }
    }

    delete[] r1;
    delete[] r2;
    delete[] r3;
}

bool GetWallpapersDir(wchar_t* outDir, int cap) {
    wchar_t base[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, base))) return false;
    swprintf_s(outDir, cap, L"%s\\DesktopSnow", base);
    CreateDirectoryW(outDir, nullptr);
    swprintf_s(outDir, cap, L"%s\\DesktopSnow\\wallpapers", base);
    CreateDirectoryW(outDir, nullptr);
    return true;
}

bool SavePixelsAsPngWic(const wchar_t* path, const uint32_t* bgraPixels, int w, int h) {
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool didCo = SUCCEEDED(hrCo);
    bool ok = false;
    IWICImagingFactory* pFac = nullptr;
    IWICStream* pStream = nullptr;
    IWICBitmapEncoder* pEnc = nullptr;
    IWICBitmapFrameEncode* pFrame = nullptr;
    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pFac))) || !pFac) break;
        if (FAILED(pFac->CreateStream(&pStream)) || !pStream) break;
        if (FAILED(pStream->InitializeFromFilename(path, GENERIC_WRITE))) break;
        if (FAILED(pFac->CreateEncoder(GUID_ContainerFormatPng, nullptr, &pEnc)) || !pEnc) break;
        if (FAILED(pEnc->Initialize(pStream, WICBitmapEncoderNoCache))) break;
        if (FAILED(pEnc->CreateNewFrame(&pFrame, nullptr)) || !pFrame) break;
        if (FAILED(pFrame->Initialize(nullptr))) break;
        if (FAILED(pFrame->SetSize(w, h))) break;
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
        if (FAILED(pFrame->SetPixelFormat(&pf))) break;
        if (FAILED(pFrame->WritePixels(h, w * 4, w * h * 4, reinterpret_cast<BYTE*>(const_cast<uint32_t*>(bgraPixels))))) break;
        if (FAILED(pFrame->Commit())) break;
        if (FAILED(pEnc->Commit())) break;
        ok = true;
    } while (false);
    if (pFrame) pFrame->Release();
    if (pEnc) pEnc->Release();
    if (pStream) pStream->Release();
    if (pFac) pFac->Release();
    if (didCo) CoUninitialize();
    return ok;
}

void ReadWhMod(const wchar_t* modId, WindhawkModStatus& out, const wchar_t* valName = L"theme") {
    out = {};
    wchar_t baseKey[160] = {};
    swprintf_s(baseKey, L"SOFTWARE\\Windhawk\\Engine\\Mods\\%s", modId);
    HKEY hMod = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, baseKey, 0, KEY_READ | KEY_WOW64_64KEY, &hMod) != ERROR_SUCCESS) {
        // Also check 64-bit DLL presence directly in ProgramData
        wchar_t dllPattern[MAX_PATH] = {};
        swprintf_s(dllPattern, L"C:\\ProgramData\\Windhawk\\Engine\\Mods\\64\\%s_*.dll", modId);
        WIN32_FIND_DATAW fd = {};
        HANDLE hFind = FindFirstFileW(dllPattern, &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            out.installed = true;
            lstrcpynW(out.theme, L"установлен", 48);
            FindClose(hFind);
        }
        return;
    }
    RegCloseKey(hMod);
    out.installed = true;

    wchar_t setKey[192] = {};
    swprintf_s(setKey, L"%s\\Settings", baseKey);
    HKEY hSet = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, setKey, 0, KEY_READ | KEY_WOW64_64KEY, &hSet) == ERROR_SUCCESS) {
        DWORD sz = sizeof(out.theme), type = 0;
        if (RegQueryValueExW(hSet, valName, nullptr, &type, reinterpret_cast<BYTE*>(out.theme), &sz) != ERROR_SUCCESS ||
            type != REG_SZ || !out.theme[0]) {
            lstrcpynW(out.theme, L"активен", 48);
        }
        RegCloseKey(hSet);
    } else {
        lstrcpynW(out.theme, L"активен", 48);
    }
}

bool CopyUnicodeToClipboard(const wchar_t* text) {
    if (!text) return false;
    size_t bytes = (static_cast<size_t>(lstrlenW(text)) + 1) * sizeof(wchar_t);
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) { CloseClipboard(); return false; }
    void* p = GlobalLock(hMem);
    if (p) {
        memcpy(p, text, bytes);
        GlobalUnlock(hMem);
        SetClipboardData(CF_UNICODETEXT, hMem);
    } else {
        GlobalFree(hMem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

} // namespace

WindhawkStatus ReadWindhawkStatus() {
    WindhawkStatus st = {};
    const wchar_t* candidates[3] = {
        L"C:\\Program Files\\Windhawk\\windhawk.exe",
        L"C:\\Program Files (x86)\\Windhawk\\windhawk.exe",
        L""
    };
    wchar_t localApp[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localApp))) {
        swprintf_s(st.exePath, L"%s\\Programs\\Windhawk\\windhawk.exe", localApp);
        candidates[2] = st.exePath;
    }
    st.exePath[0] = 0;
    for (int i = 0; i < 3; ++i) {
        if (candidates[i][0] && GetFileAttributesW(candidates[i]) != INVALID_FILE_ATTRIBUTES) {
            st.appInstalled = true;
            lstrcpynW(st.exePath, candidates[i], MAX_PATH);
            break;
        }
    }
    ReadWhMod(L"windows-11-taskbar-styler",             st.taskbar);
    ReadWhMod(L"windows-11-start-menu-styler",          st.startMenu);
    ReadWhMod(L"windows-11-file-explorer-styler",       st.explorer);
    ReadWhMod(L"windows-11-notification-center-styler", st.notifCenter);
    ReadWhMod(L"taskbar-dock-animation",                st.dockAnim);
    ReadWhMod(L"windows-animations",                    st.winAnim, L"minimize_restore.effect_style");
    return st;
}

bool OpenWindhawk() {
    WindhawkStatus st = ReadWindhawkStatus();
    if (st.appInstalled && st.exePath[0]) {
        return reinterpret_cast<intptr_t>(ShellExecuteW(nullptr, L"open", st.exePath, nullptr, nullptr, SW_SHOWNORMAL)) > 32;
    }
    return reinterpret_cast<intptr_t>(ShellExecuteW(nullptr, L"open", L"https://windhawk.net/", nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

bool CopyLiquidGlassPresetGuide() {
    const wchar_t* guide =
        L"DesktopSnow · Пресет Windows 11 24H2 Liquid Glass (Windhawk)\r\n"
        L"===========================================================\r\n"
        L"1. Windows 11 Taskbar Styler        -> theme: LiquidGlass2\r\n"
        L"2. Windows 11 Start Menu Styler     -> theme: LiquidGlass2\r\n"
        L"3. Windows 11 File Explorer Styler  -> theme: Translucent / LiquidGlass\r\n"
        L"4. Windows 11 Notification Center   -> theme: TranslucentShell\r\n"
        L"5. Taskbar Dock Animation           -> включён (плавное увеличение иконок)\r\n"
        L"6. Windows Animations               -> minimize: genie, close: thanos\r\n"
        L"Официальный сайт Windhawk: https://windhawk.net/\r\n";
    wchar_t dir[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, dir))) {
        wchar_t path[MAX_PATH] = {};
        swprintf_s(path, L"%s\\DesktopSnow", dir);
        CreateDirectoryW(path, nullptr);
        swprintf_s(path, L"%s\\DesktopSnow\\windhawk_liquid_glass_guide.txt", dir);
        HANDLE hf = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            const WORD bom = 0xFEFF;
            WriteFile(hf, &bom, 2, &written, nullptr);
            WriteFile(hf, guide, static_cast<DWORD>(lstrlenW(guide) * sizeof(wchar_t)), &written, nullptr);
            CloseHandle(hf);
        }
    }
    return CopyUnicodeToClipboard(guide);
}

WinThemeState ReadState() {
    WinThemeState st = {};
    DWORD v = 1;
    RegReadDword(kPersonalizeKey, L"EnableTransparency", 1, &v);
    st.transparencyOn = (v != 0);
    RegReadDword(kPersonalizeKey, L"AppsUseLightTheme", 0, &v);
    st.appsDark = (v == 0);
    RegReadDword(kPersonalizeKey, L"SystemUsesLightTheme", 0, &v);
    st.systemDark = (v == 0);
    RegReadDword(kDwmKey, L"ColorPrevalence", 0, &v);
    st.titlebarAccent = (v != 0);
    RegReadDword(kExplorerAdvKey, L"TaskbarAl", 1, &v);
    st.taskbarCenter = (v != 0);

    APPBARDATA abd = { sizeof(abd) };
    UINT abState = static_cast<UINT>(SHAppBarMessage(ABM_GETSTATE, &abd));
    st.taskbarAutoHide = (abState & ABS_AUTOHIDE) != 0;

    DWORD sb = 1, wdg = 1, tv = 1;
    RegReadDword(kSearchKey, L"SearchboxTaskbarMode", 2, &sb);
    RegReadDword(kExplorerAdvKey, L"TaskbarDa", 1, &wdg);
    RegReadDword(kExplorerAdvKey, L"ShowTaskViewButton", 1, &tv);
    st.taskbarMinimal = (sb == 0 && wdg == 0 && tv == 0);

    ANIMATIONINFO ai = { sizeof(ai) };
    if (SystemParametersInfoW(SPI_GETANIMATION, sizeof(ai), &ai, 0)) {
        st.winAnimations = (ai.iMinAnimate != 0);
    }
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kDesktopKey, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t buf[16] = {};
        DWORD sz = sizeof(buf), type = 0;
        if (RegQueryValueExW(hKey, L"MenuShowDelay", nullptr, &type, reinterpret_cast<BYTE*>(buf), &sz) == ERROR_SUCCESS) {
            st.fastMenus = (_wtoi(buf) <= 120);
        }
        RegCloseKey(hKey);
    }
    return st;
}

bool SetTransparency(bool on) {
    bool ok = RegWriteDword(kPersonalizeKey, L"EnableTransparency", on ? 1u : 0u);
    BroadcastThemeChange();
    return ok;
}

bool SetAppsDarkTheme(bool dark) {
    bool ok = RegWriteDword(kPersonalizeKey, L"AppsUseLightTheme", dark ? 0u : 1u);
    BroadcastThemeChange();
    return ok;
}

bool SetSystemDarkTheme(bool dark) {
    bool ok = RegWriteDword(kPersonalizeKey, L"SystemUsesLightTheme", dark ? 0u : 1u);
    BroadcastThemeChange();
    return ok;
}

bool SetTitlebarAccent(bool on) {
    bool ok = RegWriteDword(kDwmKey, L"ColorPrevalence", on ? 1u : 0u);
    BroadcastThemeChange();
    return ok;
}

bool SetAccentPreset(int idx) {
    idx = ClampInt(idx, 0, kWinAccentCount - 1);
    const AccentSpec& a = kAccents[idx];
    // DWM colorization ARGB (0xAARRGGBB) and Explorer AccentColor (0xAABBGGRR)
    DWORD argb = (0xC4u << 24) | (static_cast<DWORD>(a.r) << 16) | (static_cast<DWORD>(a.g) << 8) | a.b;
    DWORD abgr = (0xFFu << 24) | (static_cast<DWORD>(a.b) << 16) | (static_cast<DWORD>(a.g) << 8) | a.r;
    bool ok = RegWriteDword(kDwmKey, L"AccentColor", abgr);
    RegWriteDword(kDwmKey, L"ColorizationColor", argb);
    RegWriteDword(kDwmKey, L"ColorizationAfterglow", argb);
    RegWriteDword(kExplorerAccKey, L"AccentColorMenu", abgr);
    RegWriteDword(kExplorerAccKey, L"StartColorMenu", abgr);
    BroadcastThemeChange();
    return ok;
}

bool SetTaskbarCenter(bool center) {
    bool ok = RegWriteDword(kExplorerAdvKey, L"TaskbarAl", center ? 1u : 0u);
    DWORD_PTR res = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"TraySettings"), SMTO_ABORTIFHUNG, 100, &res);
    return ok;
}

bool SetTaskbarAutoHide(bool on) {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    APPBARDATA abd = { sizeof(abd), tray };
    UINT cur = static_cast<UINT>(SHAppBarMessage(ABM_GETSTATE, &abd));
    abd.lParam = on ? (cur | ABS_AUTOHIDE) : (cur & ~ABS_AUTOHIDE);
    SHAppBarMessage(ABM_SETSTATE, &abd);
    return true;
}

bool SetTaskbarMinimal(bool minimal) {
    RegWriteDword(kSearchKey, L"SearchboxTaskbarMode", minimal ? 0u : 2u);
    RegWriteDword(kExplorerAdvKey, L"TaskbarDa", minimal ? 0u : 1u);
    RegWriteDword(kExplorerAdvKey, L"ShowTaskViewButton", minimal ? 0u : 1u);
    BroadcastThemeChange();
    return true;
}

bool SetWindowAnimations(bool on) {
    ANIMATIONINFO ai = { sizeof(ai), on ? 1 : 0 };
    return SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != FALSE;
}

bool SetFastMenus(bool fast) {
    return RegWriteSz(kDesktopKey, L"MenuShowDelay", fast ? L"60" : L"400");
}

void ApplyIosLiquidGlassPreset() {
    SetTransparency(true);
    SetAppsDarkTheme(true);
    SetSystemDarkTheme(true);
    SetTitlebarAccent(false);
    SetAccentPreset(0); // iOS Ice
    SetTaskbarCenter(true);
    SetTaskbarMinimal(true);
    SetWindowAnimations(true);
    SetFastMenus(true);
}

void ResetWindowsDefaults() {
    SetTransparency(true);
    SetTitlebarAccent(false);
    SetTaskbarAutoHide(false);
    SetTaskbarMinimal(false);
    SetWindowAnimations(true);
    SetFastMenus(false);
}

void RestartExplorer() {
    ShellExecuteW(nullptr, L"open", L"cmd.exe", L"/c taskkill /F /IM explorer.exe && start explorer.exe", nullptr, SW_HIDE);
}

void OpenPersonalizationSettings(int page) {
    const wchar_t* uri = (page == 1) ? L"ms-settings:themes"
                       : (page == 2) ? L"ms-settings:taskbar"
                                     : L"ms-settings:personalization-colors";
    ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
}

void ApplyWindowBackdrop(HWND hwnd, int backdropMode) {
    if (!hwnd) return;
    // Windows 11 22H2+ DWMWA_SYSTEMBACKDROP_TYPE (38): 1=None, 2=Mica, 3=Acrylic, 4=Tabbed
    DWORD val = (backdropMode == 1) ? 2u : (backdropMode == 2 ? 3u : (backdropMode == 3 ? 4u : 1u));
    DwmSetWindowAttribute(hwnd, 38, &val, sizeof(val));
}

const wchar_t* GetAccentName(int idx) {
    return kAccents[ClampInt(idx, 0, kWinAccentCount - 1)].name;
}

void GetAccentRgb(int idx, uint8_t& r, uint8_t& g, uint8_t& b) {
    const AccentSpec& a = kAccents[ClampInt(idx, 0, kWinAccentCount - 1)];
    r = a.r; g = a.g; b = a.b;
}

const wchar_t* GetWallpaperName(int idx) {
    return kWalls[ClampInt(idx, 0, kMacWallpaperCount - 1)].name;
}

const wchar_t* GetWallpaperDesc(int idx) {
    return kWalls[ClampInt(idx, 0, kMacWallpaperCount - 1)].desc;
}

int GetSeasonWallpaperIdx(Season s) {
    switch (s) {
    case Season::Winter: return 5; // Aurora Night
    case Season::Spring: return 7; // Sakura Dawn
    case Season::Summer: return 0; // Tahoe Glass
    default:             return 3; // Ventura Bloom
    }
}

bool SaveOriginalWallpaperIfEmpty(wchar_t* buf, int cap) {
    if (!buf || cap < 8 || buf[0] != 0) return false;
    return SystemParametersInfoW(SPI_GETDESKWALLPAPER, static_cast<UINT>(cap), buf, 0) != FALSE;
}

bool GenerateAndApplyWallpaper(int idx, bool darkVariant, int targetW, int targetH,
                               const wchar_t* backupPath, wchar_t* outSavedPath, int outCap) {
    (void)backupPath;
    idx = ClampInt(idx, 0, kMacWallpaperCount - 1);
    int w = ClampInt(targetW, 1280, 2560);
    int h = ClampInt(targetH, 720, 1440);
    wchar_t dir[MAX_PATH] = {};
    if (!GetWallpapersDir(dir, MAX_PATH)) return false;

    wchar_t filePath[MAX_PATH] = {};
    swprintf_s(filePath, L"%s\\macos_%d_%s_%dx%d.png", dir, idx, darkVariant ? L"dark" : L"light", w, h);

    if (GetFileAttributesW(filePath) == INVALID_FILE_ATTRIBUTES) {
        uint32_t* px = new uint32_t[static_cast<size_t>(w) * h];
        RenderWallpaperBuffer(px, w, h, idx, darkVariant, true);
        bool saved = SavePixelsAsPngWic(filePath, px, w, h);
        delete[] px;
        if (!saved) return false;
    }

    RegWriteSz(kDesktopKey, L"WallpaperStyle", L"10"); // Fill
    RegWriteSz(kDesktopKey, L"TileWallpaper", L"0");
    bool applied = SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, filePath,
                                         SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE) != FALSE;
    if (outSavedPath && outCap > 0) lstrcpynW(outSavedPath, filePath, outCap);
    return applied;
}

bool RestoreWallpaper(const wchar_t* backupPath) {
    if (!backupPath || !backupPath[0]) return false;
    return SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, const_cast<wchar_t*>(backupPath),
                                 SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE) != FALSE;
}

bool OpenWallpapersFolder() {
    wchar_t dir[MAX_PATH] = {};
    if (!GetWallpapersDir(dir, MAX_PATH)) return false;
    return reinterpret_cast<intptr_t>(ShellExecuteW(nullptr, L"open", dir, nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

const uint32_t* GetWallpaperThumb(int idx, bool darkVariant, int w, int h) {
    idx = ClampInt(idx, 0, kMacWallpaperCount - 1);
    int slotIdx = idx * 2 + (darkVariant ? 1 : 0);
    ThumbSlot& sl = g_thumbs[slotIdx];
    if (sl.ready && sl.w == w && sl.h == h && sl.px) return sl.px;
    delete[] sl.px;
    sl.px = new uint32_t[static_cast<size_t>(w) * h];
    sl.w = w; sl.h = h;
    RenderWallpaperBuffer(sl.px, w, h, idx, darkVariant, true);
    sl.ready = true;
    return sl.px;
}

void ReleaseWallpaperCache() {
    for (int i = 0; i < kMacWallpaperCount * 2; ++i) {
        delete[] g_thumbs[i].px;
        g_thumbs[i].px = nullptr;
        g_thumbs[i].ready = false;
    }
}

} // namespace WinTheme
} // namespace ds
