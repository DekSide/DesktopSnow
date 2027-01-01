#include "dynamic_island.h"
#include <mmsystem.h>
#include <shellapi.h>
#include <commdlg.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wincodec.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "comdlg32.lib")

namespace ds {

namespace {

constexpr wchar_t kIslandClass[] = L"DesktopSnowIslandWnd";
constexpr wchar_t kPerchClass[] = L"DesktopSnowChibiPerch";
constexpr float kTwoPi = 6.2831853f;
constexpr float kInvTwoPi = 1.0f / 6.2831853f;
constexpr int kTimerPresetsMin[4] = { 5, 15, 25, 45 };

bool IsProcessRunningW(const wchar_t* exeName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = {};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exeName) == 0) { found = true; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

void FriendlyAppNameFromKey(const wchar_t* keyName, wchar_t* out, int cap) {
    if (!keyName || !out || cap <= 1) return;
    const wchar_t* last = wcsrchr(keyName, L'#');
    const wchar_t* src = last ? (last + 1) : keyName;
    lstrcpynW(out, src, cap);
    wchar_t* dot = wcsrchr(out, L'.');
    if (dot && _wcsicmp(dot, L".exe") == 0) *dot = 0;
    wchar_t* und = wcschr(out, L'_');
    if (und && last == nullptr) *und = 0;
}

bool CheckConsentStoreActive(const wchar_t* capName, wchar_t* outApp, int cap, int* outCount = nullptr) {
    if (outCount) *outCount = 0;
    wchar_t base[160] = {};
    swprintf_s(base, L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\%s", capName);
    int foundCount = 0;
    auto scanKey = [&](const wchar_t* path) {
        HKEY hk = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_READ, &hk) != ERROR_SUCCESS) return;
        wchar_t sub[256] = {};
        DWORD idx = 0, subLen = 256;
        while (RegEnumKeyExW(hk, idx++, sub, &subLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
            if (_wcsicmp(sub, L"NonPackaged") != 0) {
                HKEY hSub = nullptr;
                if (RegOpenKeyExW(hk, sub, 0, KEY_READ, &hSub) == ERROR_SUCCESS) {
                    ULONGLONG tStart = 0, tStop = 0;
                    DWORD sz = sizeof(ULONGLONG);
                    RegQueryValueExW(hSub, L"LastUsedTimeStart", nullptr, nullptr, reinterpret_cast<BYTE*>(&tStart), &sz);
                    sz = sizeof(ULONGLONG);
                    RegQueryValueExW(hSub, L"LastUsedTimeStop", nullptr, nullptr, reinterpret_cast<BYTE*>(&tStop), &sz);
                    RegCloseKey(hSub);
                    // Windows sets LastUsedTimeStart > LastUsedTimeStop when actively streaming (or tStop == 0 first time)!
                    if (tStart > 0 && (tStop == 0 || tStart > tStop)) {
                        if (foundCount == 0) FriendlyAppNameFromKey(sub, outApp, cap);
                        ++foundCount;
                    }
                }
            }
            subLen = 256;
        }
        RegCloseKey(hk);
    };
    scanKey(base);
    wchar_t np[200] = {};
    swprintf_s(np, L"%s\\NonPackaged", base);
    scanKey(np);
    if (outCount) *outCount = foundCount;
    return foundCount > 0;
}

bool FindShareXExe(wchar_t outPath[MAX_PATH]) {
    const wchar_t* cands[2] = {
        L"C:\\Program Files\\ShareX\\ShareX.exe",
        L"C:\\Program Files (x86)\\ShareX\\ShareX.exe"
    };
    for (int i = 0; i < 2; ++i) {
        if (GetFileAttributesW(cands[i]) != INVALID_FILE_ATTRIBUTES) {
            lstrcpynW(outPath, cands[i], MAX_PATH);
            return true;
        }
    }
    return false;
}

void UrlEncodeUtf8(const wchar_t* in, wchar_t* out, int cap) {
    char utf8[384] = {};
    int n = WideCharToMultiByte(CP_UTF8, 0, in, -1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
    int o = 0;
    static const wchar_t kHex[] = L"0123456789ABCDEF";
    for (int i = 0; i < n - 1 && o + 4 < cap; ++i) {
        unsigned char c = static_cast<unsigned char>(utf8[i]);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = static_cast<wchar_t>(c);
        } else {
            out[o++] = L'%';
            out[o++] = kHex[(c >> 4) & 0xF];
            out[o++] = kHex[c & 0xF];
        }
    }
    out[o] = 0;
}

bool CaptureFullScreenPngAndClipboard(HWND hwnd, wchar_t* outFile, int cap) {
    int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (w <= 0 || h <= 0) return false;
    HDC hdcScr = GetDC(nullptr);
    HDC hdcMem = CreateCompatibleDC(hdcScr);
    HBITMAP hbm = CreateCompatibleBitmap(hdcScr, w, h);
    HBITMAP old = static_cast<HBITMAP>(SelectObject(hdcMem, hbm));
    BitBlt(hdcMem, 0, 0, w, h, hdcScr, x, y, SRCCOPY);

    // 1) Copy directly to clipboard (CF_DIB) so Ctrl+V works IMMEDIATELY!
    bool okClip = false;
    BITMAPINFOHEADER bi = {};
    bi.biSize = sizeof(bi); bi.biWidth = w; bi.biHeight = h; bi.biPlanes = 1; bi.biBitCount = 24; bi.biCompression = BI_RGB;
    DWORD stride = ((w * 3 + 3) & ~3u);
    DWORD imgSz = stride * h;
    HGLOBAL hDib = GlobalAlloc(GMEM_MOVEABLE, sizeof(bi) + imgSz);
    if (hDib) {
        BYTE* pDib = static_cast<BYTE*>(GlobalLock(hDib));
        if (pDib) {
            memcpy(pDib, &bi, sizeof(bi));
            if (GetDIBits(hdcMem, hbm, 0, h, pDib + sizeof(bi), reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS)) {
                GlobalUnlock(hDib);
                if (OpenClipboard(hwnd)) {
                    EmptyClipboard();
                    if (SetClipboardData(CF_DIB, hDib)) { okClip = true; hDib = nullptr; }
                    CloseClipboard();
                }
            } else GlobalUnlock(hDib);
        }
        if (hDib) GlobalFree(hDib);
    }

    // 2) Save compact PNG to Pictures\Screenshots via WIC
    bool okFile = false;
    wchar_t picDir[MAX_PATH] = {};
    if (SHGetFolderPathW(nullptr, CSIDL_MYPICTURES, nullptr, 0, picDir) == S_OK) {
        wchar_t shotDir[MAX_PATH] = {};
        swprintf_s(shotDir, L"%s\\Screenshots", picDir);
        CreateDirectoryW(shotDir, nullptr);
        SYSTEMTIME st = {}; GetLocalTime(&st);
        swprintf_s(outFile, static_cast<size_t>(cap), L"%s\\DesktopSnow_%04d%02d%02d_%02d%02d%02d.png",
                   shotDir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        IWICImagingFactory* pFac = nullptr;
        IWICBitmap* pWb = nullptr;
        IWICStream* pStm = nullptr;
        IWICBitmapEncoder* pEnc = nullptr;
        IWICBitmapFrameEncode* pFrm = nullptr;
        do {
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pFac)))) break;
            if (FAILED(pFac->CreateBitmapFromHBITMAP(hbm, nullptr, WICBitmapIgnoreAlpha, &pWb))) break;
            if (FAILED(pFac->CreateStream(&pStm))) break;
            if (FAILED(pStm->InitializeFromFilename(outFile, GENERIC_WRITE))) break;
            if (FAILED(pFac->CreateEncoder(GUID_ContainerFormatPng, nullptr, &pEnc))) break;
            if (FAILED(pEnc->Initialize(pStm, WICBitmapEncoderNoCache))) break;
            if (FAILED(pEnc->CreateNewFrame(&pFrm, nullptr))) break;
            if (FAILED(pFrm->Initialize(nullptr))) break;
            if (FAILED(pFrm->SetSize(static_cast<UINT>(w), static_cast<UINT>(h)))) break;
            WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
            pFrm->SetPixelFormat(&pf);
            if (FAILED(pFrm->WriteSource(pWb, nullptr))) break;
            if (FAILED(pFrm->Commit())) break;
            if (FAILED(pEnc->Commit())) break;
            okFile = true;
        } while (false);
        if (pFrm) pFrm->Release();
        if (pEnc) pEnc->Release();
        if (pStm) pStm->Release();
        if (pWb) pWb->Release();
        if (pFac) pFac->Release();
        if (SUCCEEDED(hrCo)) CoUninitialize();
    }

    SelectObject(hdcMem, old); DeleteObject(hbm); DeleteDC(hdcMem); ReleaseDC(nullptr, hdcScr);
    return okClip || okFile;
}

int StripClipboardToPlainText(HWND hwnd) {
    if (!OpenClipboard(hwnd)) return -1;
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    int charLen = -1;
    if (hData) {
        const wchar_t* src = static_cast<const wchar_t*>(GlobalLock(hData));
        if (src) {
            size_t len = wcslen(src);
            charLen = static_cast<int>(len);
            HGLOBAL hCopy = GlobalAlloc(GMEM_MOVEABLE, (len + 1) * sizeof(wchar_t));
            if (hCopy) {
                wchar_t* dst = static_cast<wchar_t*>(GlobalLock(hCopy));
                if (dst) { memcpy(dst, src, (len + 1) * sizeof(wchar_t)); GlobalUnlock(hCopy); }
                GlobalUnlock(hData);
                EmptyClipboard();
                SetClipboardData(CF_UNICODETEXT, hCopy);
            } else { GlobalUnlock(hData); charLen = -1; }
        }
    }
    CloseClipboard();
    return charLen;
}

bool CopyTextToClipboardW(HWND hwnd, const wchar_t* txt) {
    if (!txt || !OpenClipboard(hwnd)) return false;
    size_t len = wcslen(txt);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (len + 1) * sizeof(wchar_t));
    if (!hMem) { CloseClipboard(); return false; }
    wchar_t* dst = static_cast<wchar_t*>(GlobalLock(hMem));
    if (dst) { memcpy(dst, txt, (len + 1) * sizeof(wchar_t)); GlobalUnlock(hMem); }
    EmptyClipboard();
    SetClipboardData(CF_UNICODETEXT, hMem);
    CloseClipboard();
    return true;
}

bool SampleCursorHexToClipboard(HWND hwnd, wchar_t outHex[16]) {
    POINT pt = {}; GetCursorPos(&pt);
    HDC dc = GetDC(nullptr);
    COLORREF c = GetPixel(dc, pt.x, pt.y);
    ReleaseDC(nullptr, dc);
    if (c == CLR_INVALID) return false;
    swprintf_s(outHex, 16, L"#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    return CopyTextToClipboardW(hwnd, outHex);
}

void PlayTimerChime() {
    // 3.1s 22050Hz 16-bit mono warm harmonic 2-phrase crystal bell chime in memory
    static constexpr int kRate = 22050;
    static constexpr int kSamples = 68355;
    static uint8_t s_wav[44 + kSamples * 2] = {};
    static bool s_built = false;
    if (!s_built) {
        s_built = true;
        uint32_t dataBytes = kSamples * 2;
        uint32_t riffSize = 36 + dataBytes;
        memcpy(s_wav + 0, "RIFF", 4);
        memcpy(s_wav + 4, &riffSize, 4);
        memcpy(s_wav + 8, "WAVEfmt ", 8);
        uint32_t fmtSz = 16; uint16_t pcm = 1, ch = 1;
        uint32_t rate = kRate, byteRate = kRate * 2;
        uint16_t blockAlign = 2, bps = 16;
        memcpy(s_wav + 16, &fmtSz, 4); memcpy(s_wav + 20, &pcm, 2);
        memcpy(s_wav + 22, &ch, 2);    memcpy(s_wav + 24, &rate, 4);
        memcpy(s_wav + 28, &byteRate, 4); memcpy(s_wav + 32, &blockAlign, 2);
        memcpy(s_wav + 34, &bps, 2);
        memcpy(s_wav + 36, "data", 4); memcpy(s_wav + 40, &dataBytes, 4);

        static const float kNotes[8] = {
            1046.50f, 1318.51f, 1567.98f, 2093.00f,
            1046.50f, 1318.51f, 1567.98f, 2093.00f
        };
        static const float kStartT[8] = {
            0.00f, 0.16f, 0.32f, 0.50f,
            1.28f, 1.44f, 1.60f, 1.78f
        };
        int16_t* dst = reinterpret_cast<int16_t*>(s_wav + 44);
        for (int i = 0; i < kSamples; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(kRate);
            float sum = 0.0f;
            for (int n = 0; n < 8; ++n) {
                float nt = t - kStartT[n];
                if (nt <= 0.0f) continue;
                float env = (nt < 0.010f ? nt / 0.010f : 1.0f) * expf(-nt * 2.5f);
                sum += env * (0.68f * sinf(kTwoPi * kNotes[n] * nt) +
                              0.22f * sinf(kTwoPi * kNotes[n] * 2.0f * nt) +
                              0.08f * sinf(kTwoPi * kNotes[n] * 3.0f * nt));
            }
            float tailFade = (t > 2.75f) ? ClampFloat((3.10f - t) / 0.35f, 0.0f, 1.0f) : 1.0f;
            int v = static_cast<int>(ClampFloat(sum * tailFade * 7600.0f, -32000.0f, 32000.0f));
            dst[i] = static_cast<int16_t>(v);
        }
    }
    PlaySoundW(reinterpret_cast<LPCWSTR>(s_wav), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

inline uint32_t Div255(uint32_t x) {
    uint32_t t = x + 128u;
    return (t + (t >> 8)) >> 8;
}

inline uint32_t BlendSrcOver(uint32_t dst, uint32_t src) {
    if (dst == 0) return src;
    uint32_t sa = (src >> 24) & 0xFFu;
    if (sa == 255) return src;
    if (sa == 0) return dst;
    uint32_t invA = 255u - sa;
    uint32_t oa  = sa + Div255(((dst >> 24) & 0xFFu) * invA);
    uint32_t orr = ((src >> 16) & 0xFFu) + Div255(((dst >> 16) & 0xFFu) * invA);
    uint32_t og  = ((src >>  8) & 0xFFu) + Div255(((dst >>  8) & 0xFFu) * invA);
    uint32_t ob  = ( src        & 0xFFu) + Div255(( dst        & 0xFFu) * invA);
    if (oa  > 255) oa  = 255;
    if (orr > 255) orr = 255;
    if (og  > 255) og  = 255;
    if (ob  > 255) ob  = 255;
    return (oa << 24) | (orr << 16) | (og << 8) | ob;
}

inline float RoundedBoxSdf(float px, float py, float halfW, float halfH, float rad) {
    float qx = fabsf(px) - (halfW - rad);
    float qy = fabsf(py) - (halfH - rad);
    float mx = qx > 0.0f ? qx : 0.0f;
    float my = qy > 0.0f ? qy : 0.0f;
    float inner = qx > qy ? qx : qy;
    if (inner > 0.0f) inner = 0.0f;
    return sqrtf(mx * mx + my * my) + inner - rad;
}

// Crisp diagonal chamfered octagon SDF (for Crystal & Cyber-HUD silhouettes)
inline float ChamferBoxSdf(float px, float py, float halfW, float halfH, float cut) {
    float ax = fabsf(px) - halfW;
    float ay = fabsf(py) - halfH;
    float diag = (fabsf(px) + fabsf(py) - (halfW + halfH - cut)) * 0.70710678f;
    float m = ax > ay ? ax : ay;
    return m > diag ? m : diag;
}

inline float SmoothMin(float a, float b, float k) {
    if (k <= 0.01f) return a < b ? a : b;
    float h = ClampFloat(0.5f + 0.5f * (b - a) / k, 0.0f, 1.0f);
    return b + (a - b) * h - k * h * (1.0f - h);
}

void GetTempColor(float tempC, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (tempC < 0.0f) { r = 175; g = 192; b = 215; }
    else if (tempC < 65.0f) { r = 248; g = 252; b = 255; } // normal = white
    else if (tempC < 80.0f) { r = 255; g = 212; b = 82; }  // warm/mid = yellow
    else { r = 255; g = 96; b = 110; }                      // high = red
}

void GetLoadColor(float pct, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (pct < 55.0f) { r = 248; g = 252; b = 255; }       // normal = white
    else if (pct < 80.0f) { r = 255; g = 212; b = 82; }   // moderate = yellow
    else { r = 255; g = 96; b = 110; }                    // high = red
}

void GetBatteryColor(int pct, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (pct <= 20) { r = 255; g = 96; b = 110; }
    else if (pct < 50) { r = 255; g = 212; b = 82; }
    else { r = 108; g = 236; b = 172; }
}

bool GetAppDataFilePath(const wchar_t* fileName, wchar_t* out, DWORD cap) {
    wchar_t dir[MAX_PATH] = {};
    if (SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, dir) != S_OK || !dir[0]) return false;
    wchar_t sub[MAX_PATH] = {};
    swprintf_s(sub, L"%s\\DesktopSnow", dir);
    CreateDirectoryW(sub, nullptr);
    swprintf_s(out, cap, L"%s\\%s", sub, fileName);
    return true;
}

uint64_t HashStringWithFont(int fontIdx, const wchar_t* s) {
    uint64_t h = 14695981039346656037ull ^ static_cast<uint64_t>(fontIdx * 1315423911u);
    while (*s) {
        h ^= static_cast<uint64_t>(*s++);
        h *= 1099511628211ull;
    }
    return h;
}

void FormatTimeMmSs(int64_t ms, wchar_t* out, int cap) {
    if (ms < 0) ms = 0;
    int sec = static_cast<int>(ms / 1000LL);
    swprintf_s(out, static_cast<size_t>(cap), L"%d:%02d", sec / 60, sec % 60);
}

struct QuickCity {
    const wchar_t* label;
    const wchar_t* fullName;
    float lat;
    float lon;
};
const QuickCity kQuickCities[4] = {
    { L"\u041c\u043e\u0441\u043a\u0432\u0430", L"\u041c\u043e\u0441\u043a\u0432\u0430", 55.7558f, 37.6173f },
    { L"\u0421\u041f\u0431", L"\u0421\u0430\u043d\u043a\u0442-\u041f\u0435\u0442\u0435\u0440\u0431\u0443\u0440\u0433", 59.9343f, 30.3351f },
    { L"\u041c\u0438\u043d\u0441\u043a", L"\u041c\u0438\u043d\u0441\u043a", 53.9006f, 27.5590f },
    { L"\u0410\u043b\u043c\u0430\u0442\u044b", L"\u0410\u043b\u043c\u0430\u0442\u044b", 43.2220f, 76.8512f }
};

} // namespace

void DynamicIsland::InitCosLut() {
    for (int i = 0; i < 256; ++i) {
        m_cosLut[i] = cosf(kTwoPi * (static_cast<float>(i) / 256.0f));
    }
}

inline float DynamicIsland::FastCos(float rad) const {
    float norm = rad * kInvTwoPi;
    norm -= floorf(norm);
    return m_cosLut[static_cast<int>(norm * 256.0f) & 255];
}

inline float DynamicIsland::FastSin(float rad) const {
    return FastCos(rad - 1.5707963f);
}

bool DynamicIsland::Init(HINSTANCE hInst, int monLeft, int monTop, int screenW, float dpiScale,
                         int opacityPct, ChibiType chibi, bool showLyricsOnPill,
                         bool liveWeatherSync, bool adaptiveCoverGlass,
                         bool vinylMode, int pomodoroMinutes) {
    m_hInst = hInst;
    m_monLeft = monLeft;
    m_monTop = monTop;
    m_screenW = screenW;
    m_dpiScale = dpiScale >= 0.75f ? dpiScale : 1.0f;
    m_opacityPct = ClampInt(opacityPct, 10, 85);
    m_chibi = chibi;
    m_showLyricsOnPill = showLyricsOnPill;
    m_liveWeatherSync = liveWeatherSync;
    m_adaptiveCoverGlass = adaptiveCoverGlass;
    m_vinylMode = vinylMode;
    m_pomodoroMinutes = ClampInt(pomodoroMinutes, 1, 90);
    m_timerTotalSec = m_pomodoroMinutes * 60;
    m_timerRemainSec = static_cast<float>(m_timerTotalSec);
    m_chibiEngine.Reset();
    InitCosLut();

    WNDCLASSEXW wcPerch = {};
    wcPerch.cbSize = sizeof(wcPerch);
    wcPerch.style = CS_DBLCLKS;
    wcPerch.lpfnWndProc = PerchWndProc;
    wcPerch.hInstance = hInst;
    wcPerch.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wcPerch.lpszClassName = kPerchClass;
    RegisterClassExW(&wcPerch);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = kIslandClass;
    RegisterClassExW(&wc);

    m_canvasW = static_cast<int>(ceilf(540.0f * m_dpiScale));
    m_canvasH = static_cast<int>(ceilf(356.0f * m_dpiScale));
    m_wndLeft = m_monLeft + (m_screenW - m_canvasW) / 2;
    m_wndTop = m_monTop;

    m_curW = 182.0f * m_dpiScale;
    m_curH = 38.0f * m_dpiScale;
    m_curRad = 19.0f * m_dpiScale;
    m_prevCurW = m_curW;
    m_prevCurH = m_curH;

    m_hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kIslandClass, L"DesktopSnowIsland", WS_POPUP | WS_VISIBLE,
        m_wndLeft, m_wndTop, m_canvasW, m_canvasH,
        nullptr, nullptr, hInst, this);

    if (!m_hwnd) return false;

    DragAcceptFiles(m_hwnd, TRUE);
    AddClipboardFormatListener(m_hwnd);
    LoadPinnedApps();
    LoadNotes();
    m_t9.LoadUserWords();
    m_eqEngine.Init();
    RecreateSurfaceAndFonts();
    m_forceRedraw = true;
    return true;
}

void DynamicIsland::Shutdown() {
    m_eqEngine.Shutdown();
    ChibiEngine::ReleaseSharedSprites();
    DestroyPerchSurface();
    if (m_hwnd) {
        RemoveClipboardFormatListener(m_hwnd);
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    FreeSurface();
    FreeFontsAndTextCache();
}

void DynamicIsland::FreeSurface() {
    if (m_hdcMem) {
        if (m_hbmpOld) { SelectObject(m_hdcMem, m_hbmpOld); m_hbmpOld = nullptr; }
        if (m_hbmp) { DeleteObject(m_hbmp); m_hbmp = nullptr; }
        DeleteDC(m_hdcMem);
        m_hdcMem = nullptr;
    }
    m_pixels = nullptr;
}

void DynamicIsland::FreeFontsAndTextCache() {
    if (m_ssHdc) {
        if (m_ssOldFont) { SelectObject(m_ssHdc, m_ssOldFont); m_ssOldFont = nullptr; }
        if (m_ssBmpOld) { SelectObject(m_ssHdc, m_ssBmpOld); m_ssBmpOld = nullptr; }
        if (m_ssBmp) { DeleteObject(m_ssBmp); m_ssBmp = nullptr; }
        DeleteDC(m_ssHdc);
        m_ssHdc = nullptr;
    }
    m_ssPixels = nullptr;
    for (int i = 0; i < 4; ++i) {
        if (m_fonts3x[i]) { DeleteObject(m_fonts3x[i]); m_fonts3x[i] = nullptr; }
    }
    HANDLE heap = GetProcessHeap();
    for (int i = 0; i < kTextCacheCap; ++i) {
        if (m_textCache[i].alpha) {
            HeapFree(heap, 0, m_textCache[i].alpha);
            m_textCache[i].alpha = nullptr;
        }
        m_textCache[i].valid = false;
    }
}

void DynamicIsland::RecreateSurfaceAndFonts() {
    FreeSurface();
    FreeFontsAndTextCache();

    m_canvasW = static_cast<int>(ceilf(540.0f * m_dpiScale));
    m_canvasH = static_cast<int>(ceilf(356.0f * m_dpiScale));
    m_wndLeft = m_monLeft + (m_screenW - m_canvasW) / 2;
    m_wndTop = m_monTop;

    HDC hdcScreen = GetDC(nullptr);
    m_hdcMem = CreateCompatibleDC(hdcScreen);
    m_ssHdc = CreateCompatibleDC(hdcScreen);

    auto makeDib = [&](int w, int h, HBITMAP& bmp, HBITMAP& old, HDC dc, uint32_t*& ptr) {
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bmp = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bmp && bits) {
            old = static_cast<HBITMAP>(SelectObject(dc, bmp));
            ptr = static_cast<uint32_t*>(bits);
            memset(ptr, 0, static_cast<size_t>(w) * h * 4);
        }
    };

    makeDib(m_canvasW, m_canvasH, m_hbmp, m_hbmpOld, m_hdcMem, m_pixels);
    m_ssW = static_cast<int>(ceilf(1440.0f * m_dpiScale));
    m_ssH = static_cast<int>(ceilf(112.0f * m_dpiScale));
    makeDib(m_ssW, m_ssH, m_ssBmp, m_ssBmpOld, m_ssHdc, m_ssPixels);
    ReleaseDC(nullptr, hdcScreen);

    const int sizes3x[4] = {
        static_cast<int>(roundf(20.5f * 3.0f * m_dpiScale)), // 0: Minimalist clock
        static_cast<int>(roundf(12.2f * 3.0f * m_dpiScale)), // 1: Primary value / karaoke
        static_cast<int>(roundf(10.5f * 3.0f * m_dpiScale)), // 2: Small label / tabs
        static_cast<int>(roundf(16.5f * 3.0f * m_dpiScale))  // 3: Big temp / stat
    };
    const wchar_t* faces[4] = {
        L"Segoe UI Light", L"Segoe UI Semilight", L"Segoe UI", L"Segoe UI Semilight"
    };
    const int weights[4] = { FW_LIGHT, FW_NORMAL, FW_NORMAL, FW_SEMIBOLD };

    for (int i = 0; i < 4; ++i) {
        m_fonts3x[i] = CreateFontW(-sizes3x[i], 0, 0, 0, weights[i], FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, faces[i]);
        if (i == 0 && m_ssHdc && m_fonts3x[i]) {
            m_ssOldFont = static_cast<HFONT>(SelectObject(m_ssHdc, m_fonts3x[i]));
        }
    }

    if (m_hwnd) {
        SetWindowPos(m_hwnd, m_pinnedTop ? HWND_TOPMOST : HWND_NOTOPMOST, m_wndLeft, m_wndTop, m_canvasW, m_canvasH,
                     SWP_NOACTIVATE | (m_enabled && !m_hiddenFullscreen ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    }
    m_prevDirty = { 0, 0, m_canvasW, m_canvasH };
    m_forceRedraw = true;
}

void DynamicIsland::OnDisplayMetrics(int monLeft, int monTop, int screenW, float dpiScale) {
    float newDpi = dpiScale >= 0.75f ? dpiScale : 1.0f;
    bool dpiChanged = fabsf(newDpi - m_dpiScale) > 0.01f;
    m_monLeft = monLeft;
    m_monTop = monTop;
    m_screenW = screenW;
    m_dpiScale = newDpi;

    if (dpiChanged) {
        RecreateSurfaceAndFonts();
    } else {
        m_wndLeft = m_monLeft + (m_screenW - m_canvasW) / 2;
        m_wndTop = m_monTop;
        if (m_hwnd) {
            SetWindowPos(m_hwnd, m_pinnedTop ? HWND_TOPMOST : HWND_NOTOPMOST, m_wndLeft, m_wndTop, m_canvasW, m_canvasH, SWP_NOACTIVATE);
        }
    }
    m_forceRedraw = true;
}

void DynamicIsland::SetEnabled(bool enabled) {
    if (m_enabled == enabled) return;
    m_enabled = enabled;
    if (!m_enabled) {
        m_expanded = false;
        m_citySearchMode = false;
        if (m_hwnd) ShowWindow(m_hwnd, SW_HIDE);
    } else {
        if (m_hwnd && !m_hiddenFullscreen) {
            ShowWindow(m_hwnd, SW_SHOWNA);
            SetWindowPos(m_hwnd, m_pinnedTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        m_forceRedraw = true;
    }
}

void DynamicIsland::SetOpacity(int opacityPct) {
    int clamped = ClampInt(opacityPct, 10, 100);
    if (m_opacityPct == clamped) return;
    m_opacityPct = clamped;
    m_forceRedraw = true;
}

void DynamicIsland::SetChibi(ChibiType chibi) {
    if (m_chibi == chibi) return;
    m_chibi = chibi;
    m_forceRedraw = true;
}

void DynamicIsland::SetShowLyricsOnPill(bool show) {
    m_showLyricsOnPill = show;
    m_forceRedraw = true;
}

void DynamicIsland::SetT9Enabled(bool enabled) {
    if (m_t9Enabled == enabled) return;
    m_t9Enabled = enabled;
    if (!m_t9Enabled) m_t9Sugs = {};
    else RefreshT9Suggestions();
    m_forceRedraw = true;
}

namespace {

inline bool IsNoteWordChar(wchar_t c) {
    return iswalnum(c) || c == L'\u0451' || c == L'\u0401' || c == L'_' || c == L'-';
}

} // namespace

void DynamicIsland::ClampNoteCaret() {
    int len = lstrlenW(m_notes[m_activeNoteIdx].body);
    m_noteCaret = ClampInt(m_noteCaret, 0, len);
    if (m_noteSelStart >= 0 && m_noteSelEnd >= 0) {
        m_noteSelStart = ClampInt(m_noteSelStart, 0, len);
        m_noteSelEnd = ClampInt(m_noteSelEnd, 0, len);
        if (m_noteSelStart == m_noteSelEnd) ClearNoteSelection();
    } else {
        ClearNoteSelection();
    }
}

bool DynamicIsland::DeleteNoteSelection(wchar_t* body) {
    if (!body || !HasNoteSelection()) return false;
    int len = lstrlenW(body);
    int lo = m_noteSelStart < m_noteSelEnd ? m_noteSelStart : m_noteSelEnd;
    int hi = m_noteSelStart > m_noteSelEnd ? m_noteSelStart : m_noteSelEnd;
    lo = ClampInt(lo, 0, len);
    hi = ClampInt(hi, 0, len);
    if (hi > lo) {
        memmove(body + lo, body + hi, static_cast<size_t>(len - hi + 1) * sizeof(wchar_t));
        m_noteCaret = lo;
    }
    ClearNoteSelection();
    return hi > lo;
}

void DynamicIsland::InsertNoteTextAtCaret(wchar_t* body, int cap, const wchar_t* ins, int insLen) {
    if (!body || !ins || insLen <= 0 || cap <= 1) return;
    int len = lstrlenW(body);
    m_noteCaret = ClampInt(m_noteCaret, 0, len);
    int avail = (cap - 1) - len;
    if (avail <= 0) return;
    if (insLen > avail) insLen = avail;
    memmove(body + m_noteCaret + insLen, body + m_noteCaret, static_cast<size_t>(len - m_noteCaret + 1) * sizeof(wchar_t));
    memcpy(body + m_noteCaret, ins, static_cast<size_t>(insLen) * sizeof(wchar_t));
    m_noteCaret += insLen;
}

void DynamicIsland::MoveNoteCaret(int newPos, bool extendSel) {
    int len = lstrlenW(m_notes[m_activeNoteIdx].body);
    newPos = ClampInt(newPos, 0, len);
    if (extendSel) {
        if (m_noteSelStart < 0) m_noteSelStart = m_noteCaret;
        m_noteSelEnd = newPos;
        if (m_noteSelStart == m_noteSelEnd) ClearNoteSelection();
    } else {
        ClearNoteSelection();
    }
    m_noteCaret = newPos;
    m_animTime = 0.0f;
    RefreshT9Suggestions();
    m_forceRedraw = true;
}

int DynamicIsland::NoteWordLeft(const wchar_t* body, int pos) const {
    int len = lstrlenW(body);
    pos = ClampInt(pos, 0, len);
    while (pos > 0 && !IsNoteWordChar(body[pos - 1])) --pos;
    while (pos > 0 && IsNoteWordChar(body[pos - 1])) --pos;
    return pos;
}

int DynamicIsland::NoteWordRight(const wchar_t* body, int pos) const {
    int len = lstrlenW(body);
    pos = ClampInt(pos, 0, len);
    while (pos < len && IsNoteWordChar(body[pos])) ++pos;
    while (pos < len && !IsNoteWordChar(body[pos])) ++pos;
    return pos;
}

int DynamicIsland::NoteLineMove(const wchar_t* body, int pos, int dir) const {
    int len = lstrlenW(body);
    pos = ClampInt(pos, 0, len);
    int lineStart = pos;
    while (lineStart > 0 && body[lineStart - 1] != L'\n') --lineStart;
    int col = pos - lineStart;
    if (dir < 0) {
        if (lineStart == 0) return 0;
        int prevEnd = lineStart - 1;
        int prevStart = prevEnd;
        while (prevStart > 0 && body[prevStart - 1] != L'\n') --prevStart;
        int prevLen = prevEnd - prevStart;
        return prevStart + (col < prevLen ? col : prevLen);
    } else {
        int lineEnd = pos;
        while (lineEnd < len && body[lineEnd] != L'\n') ++lineEnd;
        if (lineEnd >= len) return len;
        int nextStart = lineEnd + 1;
        int nextEnd = nextStart;
        while (nextEnd < len && body[nextEnd] != L'\n') ++nextEnd;
        int nextLen = nextEnd - nextStart;
        return nextStart + (col < nextLen ? col : nextLen);
    }
}

void DynamicIsland::RefreshT9Suggestions() {
    m_t9Sugs = {};
    if (!m_t9Enabled) return;
    if (m_activeTab == IslandTab::Notes) {
        const wchar_t* body = m_notes[m_activeNoteIdx].body;
        int len = lstrlenW(body);
        int caret = ClampInt(m_noteCaret, 0, len);
        int start = T9Engine::ExtractLastWordStart(body, caret);
        if (caret > start) {
            wchar_t tmp[48] = {};
            int wlen = caret - start;
            if (wlen > 46) wlen = 46;
            memcpy(tmp, body + start, static_cast<size_t>(wlen) * sizeof(wchar_t));
            tmp[wlen] = 0;
            m_t9.Suggest(tmp, &m_t9Sugs);
        }
    } else if (m_activeTab == IslandTab::Weather && m_citySearchMode) {
        int len = lstrlenW(m_searchQuery);
        int start = T9Engine::ExtractLastWordStart(m_searchQuery, len);
        if (len > start) m_t9.Suggest(m_searchQuery + start, &m_t9Sugs);
    }
}

bool DynamicIsland::ApplyT9Suggestion(int idx) {
    if (!m_t9Enabled || idx < 0 || idx >= m_t9Sugs.count) return false;
    bool isSearch = (m_activeTab == IslandTab::Weather && m_citySearchMode);
    wchar_t* buf = isSearch ? m_searchQuery : m_notes[m_activeNoteIdx].body;
    int cap = isSearch ? 45 : 509;
    int len = lstrlenW(buf);
    int endPos = isSearch ? len : ClampInt(m_noteCaret, 0, len);
    int start = T9Engine::ExtractLastWordStart(buf, endPos);
    const wchar_t* repl = m_t9Sugs.items[idx];
    int rlen = lstrlenW(repl);
    if (!isSearch) {
        int tailLen = len - endPos;
        bool addSpace = (endPos == len || buf[endPos] != L' ');
        int insLen = rlen + (addSpace ? 1 : 0);
        if (start + insLen + tailLen >= cap) return false;
        memmove(buf + start + insLen, buf + endPos, static_cast<size_t>(tailLen + 1) * sizeof(wchar_t));
        memcpy(buf + start, repl, static_cast<size_t>(rlen) * sizeof(wchar_t));
        if (addSpace) buf[start + rlen] = L' ';
        m_noteCaret = start + insLen;
        ClearNoteSelection();
        SaveNotes();
    } else {
        if (start + rlen + 1 >= cap) return false;
        memcpy(buf + start, repl, static_cast<size_t>(rlen) * sizeof(wchar_t));
        buf[start + rlen] = 0;
        if (m_weatherPtr && lstrlenW(m_searchQuery) >= 2) {
            m_weatherPtr->RequestCitySearch(m_searchQuery);
            m_searchPendingSend = false;
        }
    }
    m_t9Sugs = {};
    m_forceRedraw = true;
    return true;
}

bool DynamicIsland::TryT9AutoCorrectAtCaret(wchar_t* buf, int cap) {
    if (!m_t9Enabled || !buf) return false;
    int len = lstrlenW(buf);
    int endPos = ClampInt(m_noteCaret, 0, len);
    int start = T9Engine::ExtractLastWordStart(buf, endPos);
    if (endPos <= start) return false;
    int wlen = endPos - start;
    if (wlen >= 38) return false;
    wchar_t word[40] = {};
    memcpy(word, buf + start, static_cast<size_t>(wlen) * sizeof(wchar_t));
    word[wlen] = 0;
    wchar_t fixed[48] = {};
    bool didFix = m_t9.AutoCorrect(word, fixed, 48);
    const wchar_t* useWord = didFix ? fixed : word;
    if (!didFix) m_t9.LearnWord(word);

    int sStart = start;
    while (sStart > 0 && buf[sStart - 1] != L'\n' && buf[sStart - 1] != L'.' &&
           buf[sStart - 1] != L'!' && buf[sStart - 1] != L'?') {
        --sStart;
    }
    bool hasPrevWord = false, prevHasPunct = false;
    int p = start;
    while (p > sStart && buf[p - 1] == L' ') --p;
    if (p > sStart) {
        hasPrevWord = true;
        wchar_t pc = buf[p - 1];
        prevHasPunct = (pc == L',' || pc == L';' || pc == L':' || pc == L'-' || pc == L'\u2014' || pc == L'(');
    }
    bool commaBefore = (hasPrevWord && !prevHasPunct && T9Engine::NeedsCommaBefore(useWord));
    bool commaAfter = (!commaBefore && T9Engine::NeedsCommaAfterIntro(useWord, !hasPrevWord));
    if (!didFix && !commaBefore && !commaAfter) return false;

    wchar_t repl[64] = {};
    int insPos = start;
    if (commaBefore && start > 0 && buf[start - 1] == L' ') {
        insPos = start - 1;
        swprintf_s(repl, commaAfter ? L", %s," : L", %s", useWord);
    } else if (commaAfter) {
        swprintf_s(repl, L"%s,", useWord);
    } else {
        lstrcpynW(repl, useWord, 64);
    }
    int rlen = lstrlenW(repl);
    int tailLen = len - endPos;
    if (insPos + rlen + tailLen < cap) {
        memmove(buf + insPos + rlen, buf + endPos, static_cast<size_t>(tailLen + 1) * sizeof(wchar_t));
        memcpy(buf + insPos, repl, static_cast<size_t>(rlen) * sizeof(wchar_t));
        m_noteCaret = insPos + rlen;
        return true;
    }
    return false;
}

bool DynamicIsland::TryT9AutoCorrectBuffer(wchar_t* buf, int cap) {
    if (!m_t9Enabled || !buf) return false;
    if (buf == m_notes[m_activeNoteIdx].body) return TryT9AutoCorrectAtCaret(buf, cap);
    int len = lstrlenW(buf);
    int start = T9Engine::ExtractLastWordStart(buf, len);
    if (len <= start) return false;
    wchar_t word[40] = {};
    int wlen = len - start;
    if (wlen >= 38) return false;
    memcpy(word, buf + start, static_cast<size_t>(wlen) * sizeof(wchar_t));
    word[wlen] = 0;
    wchar_t fixed[48] = {};
    bool didFix = m_t9.AutoCorrect(word, fixed, 48);
    if (!didFix) { m_t9.LearnWord(word); return false; }
    int rlen = lstrlenW(fixed);
    if (start + rlen < cap) {
        memcpy(buf + start, fixed, static_cast<size_t>(rlen) * sizeof(wchar_t));
        buf[start + rlen] = 0;
        return true;
    }
    return false;
}

void DynamicIsland::SetLiveWeatherSync(bool on) {
    m_liveWeatherSync = on;
    m_forceRedraw = true;
}

void DynamicIsland::SetAdaptiveCoverGlass(bool on) {
    m_adaptiveCoverGlass = on;
    m_forceRedraw = true;
}

void DynamicIsland::SetVinylMode(bool on) {
    m_vinylMode = on;
    m_forceRedraw = true;
}

void DynamicIsland::SetPomodoroMinutes(int mins) {
    m_pomodoroMinutes = ClampInt(mins, 1, 90);
    if (!m_timerRunning) {
        m_timerTotalSec = m_pomodoroMinutes * 60;
        m_timerRemainSec = static_cast<float>(m_timerTotalSec);
    }
    m_forceRedraw = true;
}

void DynamicIsland::SetLyricOffsetMs(int offsetMs) {
    m_lyricOffsetMs = ClampInt(offsetMs, -3000, 3000);
    m_forceRedraw = true;
}

void DynamicIsland::SetTheme(IslandTheme theme) {
    if (m_theme == theme) return;
    m_theme = theme;
    m_forceRedraw = true;
}

void DynamicIsland::SetSeason(Season s) {
    if (m_season == s) return;
    m_season = s;
    if (m_theme == IslandTheme::AutoSeason) m_forceRedraw = true;
}

void DynamicIsland::SetPinnedTop(bool pinned) {
    bool changed = (m_pinnedTop != pinned);
    m_pinnedTop = pinned;
    HWND zOrder = m_pinnedTop ? HWND_TOPMOST : HWND_NOTOPMOST;
    if (m_pinnedTop) {
        m_hiddenFullscreen = false;
        if (m_enabled && m_hwnd) {
            ShowWindow(m_hwnd, SW_SHOWNA);
            SetWindowPos(m_hwnd, zOrder, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        if (m_enabled && m_perched && m_hwndPerch) {
            ShowWindow(m_hwndPerch, SW_SHOWNA);
            SetWindowPos(m_hwndPerch, zOrder, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
    } else {
        if (m_hwnd) {
            SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        if (m_hwndPerch) {
            SetWindowPos(m_hwndPerch, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
    if (changed) m_forceRedraw = true;
}

void DynamicIsland::SetExtraOptions(bool layoutCapsInd, bool lowBatAlert, bool breakRem, int breakMin,
                                    bool miniEq, bool holidays, bool speechBubbles, bool uptimeCurrency, int friendshipXp) {
    m_showLayoutCapsInd = layoutCapsInd;
    m_lowBatteryAlert = lowBatAlert;
    m_breakReminderEnabled = breakRem;
    m_breakReminderMin = ClampInt(breakMin, 15, 120);
    m_showMiniEqEdge = miniEq;
    m_holidayEasterEggs = holidays;
    m_chibiSpeechBubbles = speechBubbles;
    m_showUptimeCurrency = uptimeCurrency;
    m_friendshipXp = friendshipXp > 0 ? friendshipXp : 0;
    m_chibiEngine.SetFriendshipXp(m_friendshipXp);
    m_forceRedraw = true;
}

void DynamicIsland::SetAudioVisualOptions(bool visualizerOn, bool extEqOn, bool nightTintOn) {
    m_musicVisualizerEnabled = visualizerOn;
    m_extendedEqEnabled = extEqOn;
    m_nightTintEnabled = nightTintOn;
    m_eqEngine.SetEnabled(extEqOn);
    m_forceRedraw = true;
}

void DynamicIsland::SetCursorHugEnabled(bool enabled) {
    m_cursorHugEnabled = enabled;
    if (!m_cursorHugEnabled && m_hugActive) {
        ReleaseCursorHug();
    }
    m_forceRedraw = true;
}

void DynamicIsland::SetNotchMode(bool enabled) {
    if (m_notchMode != enabled) {
        m_notchMode = enabled;
        m_forceRedraw = true;
    }
}

void DynamicIsland::SetNotchOptions(int style, int size, bool showBat, bool showColor, bool showPin, bool showGear, bool showDnd, bool hoverExpand) {
    m_notchStyle = ClampInt(style, 0, 9);
    m_notchSize = ClampInt(size, 0, 2);
    m_notchShowBattery = showBat;
    m_notchShowColorBtn = showColor;
    m_notchShowPinBtn = showPin;
    m_notchShowGearBtn = showGear;
    m_notchShowDndBadge = showDnd;
    m_hoverExpandEnabled = hoverExpand;
    m_forceRedraw = true;
}

void DynamicIsland::SetNotchAdvanced(int rimStyle, int widthPreset, int earStyle, int cornerStyle,
                                     bool audioGlow, bool showSeconds, bool showDate, bool showSysMini,
                                     bool showWeatherMini, bool showMusicBar, bool showCapsDot, bool chargeGlow,
                                     int autoCollapseSec, int scrollAction) {
    m_notchRimStyle = ClampInt(rimStyle, 0, 9);
    m_notchWidthPreset = ClampInt(widthPreset, 0, 2);
    m_notchEarStyle = ClampInt(earStyle, 0, 3);
    m_notchCornerStyle = ClampInt(cornerStyle, 0, 2);
    m_notchAudioGlow = audioGlow;
    m_notchShowSeconds = showSeconds;
    m_notchShowDate = showDate;
    m_notchShowSysMini = showSysMini;
    m_notchShowWeatherMini = showWeatherMini;
    m_notchShowMusicBar = showMusicBar;
    m_notchShowCapsDot = showCapsDot;
    m_notchChargeGlow = chargeGlow;
    m_autoCollapseSec = ClampInt(autoCollapseSec, 0, 60);
    m_scrollAction = ClampInt(scrollAction, 0, 2);
    m_forceRedraw = true;
}

const wchar_t* DynamicIsland::GetNotchStyleName(int idx) {
    switch (ClampInt(idx, 0, 9)) {
    case 0: return L"\u0427\u0451\u0440\u043d\u044b\u0439";
    case 1: return L"\u041e\u0431\u0441\u0438\u0434\u0438\u0430\u043d";
    case 2: return L"\u041a\u0430\u0440\u0431\u043e\u043d";
    case 3: return L"\u0417\u0438\u043c\u0430";
    case 4: return L"\u0421\u0430\u043a\u0443\u0440\u0430";
    case 5: return L"\u041b\u0435\u0442\u043e";
    case 6: return L"\u041e\u0441\u0435\u043d\u044c";
    case 7: return L"\u0421\u0438\u043d\u0442\u0432\u0435\u0439";
    case 8: return L"\u041d\u0430\u0432\u0438";
    default: return L"\u0412\u0443\u043b\u043a\u0430\u043d";
    }
}

const wchar_t* DynamicIsland::GetNotchRimStyleName(int idx) {
    switch (ClampInt(idx, 0, 9)) {
    case 0: return L"\u0411\u0435\u0437 \u043e\u0431\u0432.";
    case 1: return L"\u0413\u0440\u0430\u0444\u0438\u0442";
    case 2: return L"\u0425\u0440\u043e\u043c";
    case 3: return L"\u0410\u0432\u0440\u043e\u0440\u0430";
    case 4: return L"\u041d\u0435\u043e\u043d";
    case 5: return L"\u0410\u0443\u0434\u0438\u043e";
    case 6: return L"\u0421\u0435\u0437\u043e\u043d";
    case 7: return L"\u0417\u043e\u043b\u043e\u0442\u043e";
    case 8: return L"\u041a\u0440\u0438\u043c\u0437\u043e\u043d";
    default: return L"\u041b\u0430\u0439\u043c";
    }
}

bool DynamicIsland::IsDndActive() const {
    return m_dndUntilMs > 0 && GetTickCount64() < m_dndUntilMs;
}

void DynamicIsland::SetDndMinutes(int mins) {
    if (mins <= 0) { m_dndUntilMs = 0; m_dndSelectedMin = 0; }
    else {
        m_dndUntilMs = GetTickCount64() + static_cast<uint64_t>(mins) * 60000ULL;
        m_dndSelectedMin = mins;
    }
    m_forceRedraw = true;
}

void DynamicIsland::ShowSpeechBubble(const wchar_t* text, float durationSec) {
    if (!m_chibiSpeechBubbles || !text || !text[0]) return;
    lstrcpynW(m_speechText, text, 64);
    m_speechTimer = durationSec;
    m_forceRedraw = true;
}

void DynamicIsland::AddFriendshipXp(int delta) {
    if (delta <= 0) return;
    int oldLvl = ChibiEngine::FriendshipLevelFromXp(m_friendshipXp);
    m_friendshipXp += delta;
    m_chibiEngine.SetFriendshipXp(m_friendshipXp);
    int newLvl = ChibiEngine::FriendshipLevelFromXp(m_friendshipXp);
    m_pendingCmd.saveXp = true;
    m_pendingCmd.xpDelta += delta;
    if (newLvl > oldLvl) {
        wchar_t buf[64] = {};
        swprintf_s(buf, L"\u0423\u0440.%d! %s", newLvl, ChibiEngine::GetAccessoryName(newLvl));
        ShowSpeechBubble(buf, 5.0f);
        m_pendingCmd.triggerHolidayBurst = true;
    }
}

const wchar_t* DynamicIsland::GetThemeDisplayName(IslandTheme theme) {
    switch (theme) {
    case IslandTheme::AutoSeason:      return L"\u0410\u0432\u0442\u043e (\u0441\u0435\u0437\u043e\u043d)";
    case IslandTheme::LiquidGlass:     return L"\u041a\u0430\u043f\u043b\u044f / \u0421\u0442\u0435\u043a\u043b\u043e";
    case IslandTheme::FrostBreeze:     return L"\u041a\u0440\u0438\u0441\u0442\u0430\u043b\u043b";
    case IslandTheme::SakuraGlow:      return L"\u041e\u0431\u043b\u0430\u043a\u043e";
    case IslandTheme::EmeraldSun:      return L"\u0411\u043e\u0442\u0430\u043d\u0438\u043a\u0430";
    case IslandTheme::AutumnAmber:     return L"\u0420\u0435\u0442\u0440\u043e / \u0412\u0438\u043d\u0438\u043b";
    case IslandTheme::CyberNeon:       return L"\u041a\u0438\u0431\u0435\u0440-HUD";
    case IslandTheme::Obsidian:        return L"DekStyle Black";
    case IslandTheme::WinterSnowFrame: return L"\u0417\u0438\u043c\u043d\u044f\u044f \u0441\u043a\u0430\u0437\u043a\u0430";
    case IslandTheme::SpringBonsai:    return L"\u0421\u0430\u0434 \u0431\u043e\u043d\u0441\u0430\u0439";
    case IslandTheme::SummerSunflower: return L"\u041f\u043e\u0434\u0441\u043e\u043b\u043d\u0443\u0445\u0438";
    case IslandTheme::AutumnPumpkin:   return L"\u0422\u044b\u043a\u0432\u044b / \u041e\u0441\u0435\u043d\u044c";
    case IslandTheme::MatteCharcoal:   return L"\u041c\u0430\u0442. \u0443\u0433\u043e\u043b\u044c";
    case IslandTheme::MatteSlate:      return L"\u041c\u0430\u0442. \u0441\u043b\u0430\u043d\u0435\u0446";
    case IslandTheme::MatteNavy:       return L"\u041c\u0430\u0442. \u0438\u043d\u0434\u0438\u0433\u043e";
    case IslandTheme::MatteForest:     return L"\u041c\u0430\u0442. \u0445\u0432\u043e\u044f";
    case IslandTheme::MatteBurgundy:   return L"\u041c\u0430\u0442. \u0431\u043e\u0440\u0434\u043e";
    default:                           return L"\u041a\u0430\u043f\u043b\u044f / \u0421\u0442\u0435\u043a\u043b\u043e";
    }
}

void DynamicIsland::GetEffectiveThemeColors(uint8_t& baseR, uint8_t& baseG, uint8_t& baseB,
                                            uint8_t& accR, uint8_t& accG, uint8_t& accB,
                                            uint8_t& altR, uint8_t& altG, uint8_t& altB,
                                            uint8_t& rimR, uint8_t& rimG, uint8_t& rimB) const {
    IslandTheme eff = m_theme;
    if (eff == IslandTheme::AutoSeason) {
        if (m_season == Season::Winter) eff = IslandTheme::FrostBreeze;
        else if (m_season == Season::Spring) eff = IslandTheme::SakuraGlow;
        else if (m_season == Season::Summer) eff = IslandTheme::EmeraldSun;
        else eff = IslandTheme::AutumnAmber;
    }
    switch (eff) {
    case IslandTheme::FrostBreeze:
        baseR = 14; baseG = 30; baseB = 56; accR = 108; accG = 232; accB = 255;
        altR = 164; altG = 212; altB = 255; rimR = 214; rimG = 246; rimB = 255; break;
    case IslandTheme::SakuraGlow:
        baseR = 46; baseG = 18; baseB = 44; accR = 255; accG = 144; accB = 202;
        altR = 255; altG = 206; altB = 232; rimR = 255; rimG = 222; rimB = 242; break;
    case IslandTheme::EmeraldSun:
        baseR = 14; baseG = 38; baseB = 32; accR = 82; accG = 242; accB = 164;
        altR = 255; altG = 222; altB = 88; rimR = 206; rimG = 255; rimB = 228; break;
    case IslandTheme::AutumnAmber:
        baseR = 44; baseG = 22; baseB = 15; accR = 255; accG = 164; accB = 64;
        altR = 255; altG = 106; altB = 72; rimR = 255; rimG = 224; rimB = 178; break;
    case IslandTheme::CyberNeon:
        baseR = 24; baseG = 12; baseB = 48; accR = 242; accG = 92; accB = 255;
        altR = 72; altG = 242; altB = 255; rimR = 220; rimG = 190; rimB = 255; break;
    case IslandTheme::Obsidian:
        baseR = 4; baseG = 5; baseB = 7; accR = 228; accG = 232; accB = 242;
        altR = 112; altG = 122; altB = 142; rimR = 68; rimG = 74; rimB = 90; break;
    case IslandTheme::WinterSnowFrame:
        baseR = 16; baseG = 36; baseB = 68; accR = 156; accG = 238; accB = 255;
        altR = 234; altG = 248; altB = 255; rimR = 244; rimG = 250; rimB = 255; break;
    case IslandTheme::SpringBonsai:
        baseR = 52; baseG = 24; baseB = 44; accR = 255; accG = 172; accB = 208;
        altR = 162; altG = 232; altB = 164; rimR = 255; rimG = 224; rimB = 236; break;
    case IslandTheme::SummerSunflower:
        baseR = 24; baseG = 50; baseB = 26; accR = 255; accG = 218; accB = 58;
        altR = 108; altG = 226; altB = 116; rimR = 255; rimG = 232; rimB = 118; break;
    case IslandTheme::AutumnPumpkin:
        baseR = 48; baseG = 22; baseB = 12; accR = 255; accG = 148; accB = 40;
        altR = 232; altG = 92; altB = 42; rimR = 255; rimG = 202; rimB = 104; break;
    case IslandTheme::MatteCharcoal:
        baseR = 20; baseG = 21; baseB = 25; accR = 218; accG = 222; accB = 232;
        altR = 132; altG = 136; altB = 148; rimR = 54; rimG = 56; rimB = 64; break;
    case IslandTheme::MatteSlate:
        baseR = 32; baseG = 35; baseB = 42; accR = 186; accG = 198; accB = 218;
        altR = 120; altG = 132; altB = 152; rimR = 72; rimG = 78; rimB = 92; break;
    case IslandTheme::MatteNavy:
        baseR = 14; baseG = 22; baseB = 40; accR = 112; accG = 172; accB = 255;
        altR = 76; altG = 118; altB = 196; rimR = 48; rimG = 68; rimB = 108; break;
    case IslandTheme::MatteForest:
        baseR = 15; baseG = 30; baseB = 24; accR = 96; accG = 214; accB = 152;
        altR = 64; altG = 148; altB = 108; rimR = 48; rimG = 86; rimB = 68; break;
    case IslandTheme::MatteBurgundy:
        baseR = 36; baseG = 16; baseB = 22; accR = 242; accG = 112; accB = 138;
        altR = 168; altG = 68; altB = 92; rimR = 92; rimG = 48; rimB = 60; break;
    default: // LiquidGlass
        baseR = 16; baseG = 24; baseB = 40; accR = 92; accG = 228; accB = 255;
        altR = 172; altG = 128; altB = 255; rimR = 228; rimG = 244; rimB = 255; break;
    }
    if (m_nightTintEnabled) {
        SYSTEMTIME stN = {};
        GetLocalTime(&stN);
        if (stN.wHour >= 22 || stN.wHour < 7) {
            baseR = static_cast<uint8_t>(ClampInt(baseR + 10, 0, 255));
            baseB = static_cast<uint8_t>(ClampInt(baseB - 12, 0, 255));
            rimR  = static_cast<uint8_t>(ClampInt((rimR * 9 + 255) / 10, 0, 255));
            rimG  = static_cast<uint8_t>(ClampInt((rimG * 85) / 100, 0, 255));
            rimB  = static_cast<uint8_t>(ClampInt((rimB * 65) / 100, 0, 255));
        }
    }
}

void DynamicIsland::SetSearchInputFocus(bool enable) {
    if (!m_hwnd) return;
    LONG_PTR ex = GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
    if (enable) {
        if (ex & WS_EX_NOACTIVATE) {
            SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, ex & ~WS_EX_NOACTIVATE);
        }
        SetForegroundWindow(m_hwnd);
        SetFocus(m_hwnd);
    } else {
        if (!(ex & WS_EX_NOACTIVATE)) {
            SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, ex | WS_EX_NOACTIVATE);
        }
    }
}

void DynamicIsland::ShowChibiBanner(const wchar_t* name) {
    if (!name || !name[0]) return;
    lstrcpynW(m_chibiBannerText, name, 48);
    m_chibiBannerTimer = 2.2f;
}

void DynamicIsland::TriggerGuestNow() {
    m_guestSeed++;
    m_guestType = ChibiEngine::GetGuestPartner(m_chibi, m_guestSeed);
    m_guestActive = true;
    m_guestTimer = 11.5f;
    m_chibiEngine.OnDuoSpark();
    wchar_t buf[48] = {};
    swprintf_s(buf, L"\u0414\u0443\u044d\u0442: %s", ChibiEngine::GetChibiDisplayName(m_guestType));
    ShowChibiBanner(buf);
    m_forceRedraw = true;
}

bool DynamicIsland::ConsumePerchBrush(HWND* outHwnd, int* outScreenX, float* outRadiusPx) {
    if (!m_perchBrushPending) return false;
    m_perchBrushPending = false;
    if (outHwnd) *outHwnd = m_perchBrushHwnd;
    if (outScreenX) *outScreenX = m_perchBrushScreenX;
    if (outRadiusPx) *outRadiusPx = 14.0f * m_dpiScale;
    return true;
}

bool DynamicIsland::EnsurePerchSurface() {
    int sz = static_cast<int>(ceilf(76.0f * m_dpiScale));
    if ((sz & 1) == 1) sz++;
    if (m_hwndPerch && m_perchSize == sz && m_perchPixels) return true;
    DestroyPerchSurface();

    m_perchSize = sz;
    HDC hdcScreen = GetDC(nullptr);
    m_perchHdc = CreateCompatibleDC(hdcScreen);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = sz;
    bmi.bmiHeader.biHeight = -sz;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    m_perchBmp = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdcScreen);
    if (!m_perchBmp || !bits) {
        DestroyPerchSurface();
        return false;
    }
    m_perchOldBmp = static_cast<HBITMAP>(SelectObject(m_perchHdc, m_perchBmp));
    m_perchPixels = static_cast<uint32_t*>(bits);
    memset(m_perchPixels, 0, static_cast<size_t>(sz) * sz * 4);

    m_hwndPerch = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (m_pinnedTop ? WS_EX_TOPMOST : 0),
        kPerchClass, L"", WS_POPUP,
        m_monLeft, m_monTop, sz, sz,
        nullptr, nullptr, m_hInst, this);
    return m_hwndPerch != nullptr;
}

void DynamicIsland::DestroyPerchSurface() {
    if (m_hwndPerch) { DestroyWindow(m_hwndPerch); m_hwndPerch = nullptr; }
    if (m_perchHdc) {
        if (m_perchOldBmp) { SelectObject(m_perchHdc, m_perchOldBmp); m_perchOldBmp = nullptr; }
        if (m_perchBmp) { DeleteObject(m_perchBmp); m_perchBmp = nullptr; }
        DeleteDC(m_perchHdc);
        m_perchHdc = nullptr;
    }
    m_perchPixels = nullptr;
}

void DynamicIsland::AttachPerchToPoint(POINT screenPt) {
    HWND best = nullptr;
    float bestRel = 0.72f;
    if (m_latestWins && m_latestWinCount > 0) {
        int lx = screenPt.x - m_monLeft;
        int ly = screenPt.y - m_monTop;
        for (int i = 0; i < m_latestWinCount; ++i) {
            const RECT& r = m_latestWins[i].rect;
            if (lx >= r.left && lx <= r.right && ly >= r.top - 48 && ly <= r.bottom) {
                best = m_latestWins[i].hwnd;
                int w = r.right - r.left;
                if (w > 20) bestRel = ClampFloat(static_cast<float>(lx - r.left) / static_cast<float>(w), 0.08f, 0.92f);
                break;
            }
        }
        if (!best) {
            best = m_latestWins[0].hwnd;
            int w = m_latestWins[0].rect.right - m_latestWins[0].rect.left;
            if (w > 20) bestRel = ClampFloat(static_cast<float>((screenPt.x - m_monLeft) - m_latestWins[0].rect.left) / static_cast<float>(w), 0.08f, 0.92f);
        }
    }
    m_perchedHwnd = best;
    m_perchRelX = bestRel;
    if (best && EnsurePerchSurface()) {
        m_perched = true;
        UpdatePerchTarget(m_latestWins, m_latestWinCount);
        ShowWindow(m_hwndPerch, SW_SHOWNA);
        m_forceRedraw = true;
    }
}

void DynamicIsland::NotifyForegroundApp(HWND fg) {
    if (!fg || fg == m_hwnd || fg == m_hwndPerch) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return;
    m_lastFgApp = fg;
}

void DynamicIsland::ExtractAppIcon(PinnedAppItem& item) {
    item.hasIcon = false;
    memset(item.iconPixels, 0, sizeof(item.iconPixels));
    SHFILEINFOW sfi = {};
    if (!SHGetFileInfoW(item.path, 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) || !sfi.hIcon) {
        return;
    }
    const int sz = 28;
    HDC hdcScreen = GetDC(nullptr);
    HDC hdc = CreateCompatibleDC(hdcScreen);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = sz;
    bmi.bmiHeader.biHeight = -sz;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    uint32_t* bits = nullptr;
    HBITMAP hbm = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    ReleaseDC(nullptr, hdcScreen);
    if (hbm && bits) {
        HBITMAP old = static_cast<HBITMAP>(SelectObject(hdc, hbm));
        memset(bits, 0, sz * sz * 4);
        DrawIconEx(hdc, 0, 0, sfi.hIcon, sz, sz, 0, nullptr, DI_NORMAL);
        bool anyAlpha = false;
        for (int i = 0; i < sz * sz; ++i) {
            if ((bits[i] >> 24) != 0) { anyAlpha = true; break; }
        }
        for (int i = 0; i < sz * sz; ++i) {
            uint32_t p = bits[i];
            uint32_t a = anyAlpha ? ((p >> 24) & 0xFFu) : ((p & 0x00FFFFFFu) ? 255u : 0u);
            uint32_t r = (p >> 16) & 0xFFu;
            uint32_t g = (p >> 8) & 0xFFu;
            uint32_t b = p & 0xFFu;
            item.iconPixels[i] = PackPremulARGB(static_cast<uint8_t>(a), static_cast<uint8_t>(r),
                                                static_cast<uint8_t>(g), static_cast<uint8_t>(b));
        }
        item.hasIcon = true;
        SelectObject(hdc, old);
        DeleteObject(hbm);
    }
    DeleteDC(hdc);
    DestroyIcon(sfi.hIcon);
}

static void DeriveAppLabel(const wchar_t* path, wchar_t* out, int cap) {
    const wchar_t* base = wcsrchr(path, L'\\');
    if (!base) base = wcsrchr(path, L'/');
    base = base ? (base + 1) : path;
    lstrcpynW(out, base, cap);
    int len = lstrlenW(out);
    if (len > 4) {
        if (_wcsicmp(out + len - 4, L".exe") == 0 || _wcsicmp(out + len - 4, L".lnk") == 0) {
            out[len - 4] = 0;
        }
    }
}

bool DynamicIsland::AddPinnedApp(const wchar_t* path) {
    if (!path || !path[0]) return false;
    for (int i = 0; i < m_pinCount; ++i) {
        if (_wcsicmp(m_pinnedApps[i].path, path) == 0) return false;
    }
    if (m_pinCount >= kMaxPinnedApps) return false;
    PinnedAppItem& it = m_pinnedApps[m_pinCount++];
    lstrcpynW(it.path, path, MAX_PATH);
    DeriveAppLabel(path, it.label, 24);
    ExtractAppIcon(it);
    SavePinnedApps();
    m_forceRedraw = true;
    return true;
}

void DynamicIsland::RemovePinnedApp(int idx) {
    if (idx < 0 || idx >= m_pinCount) return;
    for (int i = idx; i + 1 < m_pinCount; ++i) m_pinnedApps[i] = m_pinnedApps[i + 1];
    m_pinCount--;
    m_pinnedApps[m_pinCount] = {};
    SavePinnedApps();
    m_forceRedraw = true;
}

void DynamicIsland::LaunchPinnedApp(int idx) {
    if (idx < 0 || idx >= m_pinCount) return;
    ShellExecuteW(nullptr, L"open", m_pinnedApps[idx].path, nullptr, nullptr, SW_SHOWNORMAL);
    wchar_t b[48] = {};
    swprintf_s(b, L"\u0417\u0430\u043f\u0443\u0441\u043a: %s", m_pinnedApps[idx].label);
    ShowChibiBanner(b);
}

void DynamicIsland::PickAndPinApp() {
    wchar_t fileBuf[MAX_PATH] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = L"\u041f\u0440\u043e\u0433\u0440\u0430\u043c\u043c\u044b \u0438 \u044f\u0440\u043b\u044b\u043a\u0438 (*.exe;*.lnk)\0*.exe;*.lnk\0\u0412\u0441\u0435 \u0444\u0430\u0439\u043b\u044b (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NODEREFERENCELINKS;
    ofn.lpstrTitle = L"\u0417\u0430\u043a\u0440\u0435\u043f\u0438\u0442\u044c \u043f\u0440\u0438\u043b\u043e\u0436\u0435\u043d\u0438\u0435";
    SetSearchInputFocus(true);
    BOOL ok = GetOpenFileNameW(&ofn);
    SetSearchInputFocus(false);
    if (ok && fileBuf[0]) {
        if (AddPinnedApp(fileBuf)) {
            ShowChibiBanner(L"\u041f\u0440\u0438\u043b\u043e\u0436\u0435\u043d\u0438\u0435 \u0437\u0430\u043a\u0440\u0435\u043f\u043b\u0435\u043d\u043e!");
        }
    }
    m_forceRedraw = true;
}

void DynamicIsland::PinActiveForegroundApp() {
    if (!m_lastFgApp || !IsWindow(m_lastFgApp)) {
        ShowChibiBanner(L"\u041d\u0435\u0442 \u0430\u043a\u0442\u0438\u0432\u043d\u043e\u0433\u043e \u043e\u043a\u043d\u0430");
        return;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(m_lastFgApp, &pid);
    if (!pid || pid == GetCurrentProcessId()) return;
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return;
    wchar_t path[MAX_PATH] = {};
    DWORD sz = MAX_PATH;
    bool ok = QueryFullProcessImageNameW(hProc, 0, path, &sz) != FALSE;
    CloseHandle(hProc);
    if (ok && path[0]) {
        if (AddPinnedApp(path)) {
            wchar_t lbl[24] = {};
            DeriveAppLabel(path, lbl, 24);
            wchar_t b[48] = {};
            swprintf_s(b, L"\u0417\u0430\u043a\u0440\u0435\u043f.: %s", lbl);
            ShowChibiBanner(b);
        } else {
            ShowChibiBanner(L"\u0423\u0436\u0435 \u0437\u0430\u043a\u0440\u0435\u043f\u043b\u0435\u043d\u043e / \u043b\u0438\u043c\u0438\u0442 8");
        }
    }
}

void DynamicIsland::LoadPinnedApps() {
    m_pinCount = 0;
    wchar_t fp[MAX_PATH] = {};
    if (!GetAppDataFilePath(L"pinned_apps.txt", fp, MAX_PATH)) return;
    HANDLE h = CreateFileW(fp, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD fsz = GetFileSize(h, nullptr);
    if (fsz > 0 && fsz < 65536) {
        char buf[65536] = {};
        DWORD rd = 0;
        if (ReadFile(h, buf, fsz, &rd, nullptr) && rd > 0) {
            buf[rd] = 0;
            char* line = buf;
            while (line && *line && m_pinCount < kMaxPinnedApps) {
                char* nl = line;
                while (*nl && *nl != '\r' && *nl != '\n') ++nl;
                char saved = *nl;
                *nl = 0;
                if (*line) {
                    wchar_t wp[MAX_PATH] = {};
                    MultiByteToWideChar(CP_UTF8, 0, line, -1, wp, MAX_PATH);
                    if (wp[0] && GetFileAttributesW(wp) != INVALID_FILE_ATTRIBUTES) {
                        PinnedAppItem& it = m_pinnedApps[m_pinCount++];
                        lstrcpynW(it.path, wp, MAX_PATH);
                        DeriveAppLabel(wp, it.label, 24);
                        ExtractAppIcon(it);
                    }
                }
                if (!saved) break;
                line = nl + 1;
                while (*line == '\r' || *line == '\n') ++line;
            }
        }
    }
    CloseHandle(h);
}

void DynamicIsland::SavePinnedApps() const {
    wchar_t fp[MAX_PATH] = {};
    if (!GetAppDataFilePath(L"pinned_apps.txt", fp, MAX_PATH)) return;
    HANDLE h = CreateFileW(fp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    for (int i = 0; i < m_pinCount; ++i) {
        char u8[MAX_PATH * 3 + 4] = {};
        int n = WideCharToMultiByte(CP_UTF8, 0, m_pinnedApps[i].path, -1, u8, MAX_PATH * 3, nullptr, nullptr);
        if (n > 1) {
            u8[n - 1] = '\n';
            DWORD wr = 0;
            WriteFile(h, u8, static_cast<DWORD>(n), &wr, nullptr);
        }
    }
    CloseHandle(h);
}

void DynamicIsland::LoadNotes() {
    m_noteCount = 0;
    m_activeNoteIdx = 0;
    wchar_t fp[MAX_PATH] = {};
    if (GetAppDataFilePath(L"notes.txt", fp, MAX_PATH)) {
        HANDLE h = CreateFileW(fp, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD fsz = GetFileSize(h, nullptr);
            if (fsz > 0 && fsz < 65000) {
                char* buf = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, fsz + 2));
                if (buf) {
                    DWORD rd = 0;
                    if (ReadFile(h, buf, fsz, &rd, nullptr) && rd > 0) {
                        buf[rd] = 0;
                        char* p = buf;
                        while (p && m_noteCount < kMaxNotes) {
                            char* sep = strchr(p, '\x1E');
                            if (sep) *sep = 0;
                            if (*p || m_noteCount == 0) {
                                IslandNote& nt = m_notes[m_noteCount++];
                                nt.pinned = false;
                                if (*p == '\x1C') { nt.pinned = true; ++p; }
                                swprintf_s(nt.title, nt.pinned ? L"\u2605%d" : L"#%d", m_noteCount);
                                MultiByteToWideChar(CP_UTF8, 0, p, -1, nt.body, 512);
                            }
                            if (!sep) break;
                            p = sep + 1;
                        }
                    }
                    HeapFree(GetProcessHeap(), 0, buf);
                }
            }
            CloseHandle(h);
        }
    }
    if (m_noteCount <= 0) {
        m_noteCount = 1;
        swprintf_s(m_notes[0].title, L"#1");
        m_notes[0].body[0] = 0;
    }
    m_noteCaret = lstrlenW(m_notes[0].body);
    ClearNoteSelection();
}

void DynamicIsland::SaveNotes() const {
    wchar_t fp[MAX_PATH] = {};
    if (!GetAppDataFilePath(L"notes.txt", fp, MAX_PATH)) return;
    HANDLE h = CreateFileW(fp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    for (int i = 0; i < m_noteCount; ++i) {
        if (i > 0) {
            char sep = '\x1E';
            DWORD wr = 0;
            WriteFile(h, &sep, 1, &wr, nullptr);
        }
        if (m_notes[i].pinned) {
            char pinMark = '\x1C';
            DWORD wr = 0;
            WriteFile(h, &pinMark, 1, &wr, nullptr);
        }
        char u8[1600] = {};
        int n = WideCharToMultiByte(CP_UTF8, 0, m_notes[i].body, -1, u8, sizeof(u8), nullptr, nullptr);
        if (n > 1) {
            DWORD wr = 0;
            WriteFile(h, u8, static_cast<DWORD>(n - 1), &wr, nullptr);
        }
    }
    CloseHandle(h);
}

void DynamicIsland::TestAddNote(const wchar_t* body) {
    if (m_noteCount >= kMaxNotes) return;
    IslandNote& nt = m_notes[m_noteCount++];
    swprintf_s(nt.title, L"#%d", m_noteCount);
    lstrcpynW(nt.body, body ? body : L"", 512);
    m_activeNoteIdx = m_noteCount - 1;
    m_noteCaret = lstrlenW(nt.body);
    ClearNoteSelection();
}

bool DynamicIsland::TestNotesEditing() {
    int savedIdx = m_activeNoteIdx;
    int savedCaret = m_noteCaret;
    int savedSS = m_noteSelStart, savedSE = m_noteSelEnd;
    wchar_t savedBody[512] = {};
    lstrcpynW(savedBody, m_notes[savedIdx].body, 512);

    wchar_t* b = m_notes[savedIdx].body;
    lstrcpynW(b, L"привет мир тест", 512);
    m_noteCaret = lstrlenW(b); // 15
    ClearNoteSelection();

    // Word left jumps: 15 -> 11 ("тест") -> 7 ("мир") -> 0 ("привет")
    int w1 = NoteWordLeft(b, 15);
    int w2 = NoteWordLeft(b, w1);
    int w3 = NoteWordLeft(b, w2);
    // Word right jumps: 0 -> 7 -> 11 -> 15
    int r1 = NoteWordRight(b, 0);
    int r2 = NoteWordRight(b, r1);
    int r3 = NoteWordRight(b, r2);
    bool wordNavOk = (w1 == 11 && w2 == 7 && w3 == 0 && r1 == 7 && r2 == 11 && r3 == 15);

    // Mid-string insertion at caret
    m_noteCaret = 7;
    InsertNoteTextAtCaret(b, 509, L"новый ", 6);
    bool insertOk = (wcscmp(b, L"привет новый мир тест") == 0) && (m_noteCaret == 13);

    // Ctrl+A select-all + replace with typed text
    m_noteSelStart = 0;
    m_noteSelEnd = lstrlenW(b);
    m_noteCaret = m_noteSelEnd;
    bool selOk = HasNoteSelection();
    DeleteNoteSelection(b);
    InsertNoteTextAtCaret(b, 509, L"готово", 6);
    bool replaceOk = (wcscmp(b, L"готово") == 0) && (m_noteCaret == 6) && !HasNoteSelection();

    // Restore original note untouched
    lstrcpynW(b, savedBody, 512);
    m_noteCaret = savedCaret;
    m_noteSelStart = savedSS;
    m_noteSelEnd = savedSE;
    return wordNavOk && insertOk && selOk && replaceOk;
}

void DynamicIsland::StartReturnToIsland() {
    if (!m_perched) return;
    m_retActive = true;
    m_retStartX = m_perchCurScreenX;
    m_retStartY = m_perchCurScreenY;
    m_retProgress = 0.0f;
    m_retKind = GetReturnAnimFor(m_chibi);
    switch (m_retKind) {
    case ReturnAnimKind::ShadowPortal: m_retDuration = 0.56f; break;
    case ReturnAnimKind::LightningZip: m_retDuration = 0.44f; break;
    case ReturnAnimKind::WebSwing:     m_retDuration = 0.68f; break;
    case ReturnAnimKind::JetFlight:    m_retDuration = 0.62f; break;
    default:                           m_retDuration = 0.60f; break;
    }
    m_perchDragging = false;
    m_perchWalking = false;
    m_chibiEngine.OnChibiClicked();
    if (m_hwndPerch) ShowWindow(m_hwndPerch, SW_SHOWNA);
    m_forceRedraw = true;
}

void DynamicIsland::TestBeginReturn(float startX, float startY) {
    m_perched = true;
    m_perchCurScreenX = startX;
    m_perchCurScreenY = startY;
    StartReturnToIsland();
}

bool DynamicIsland::TestStepReturn(float dt, bool* outPerched, bool* outReturning, float* outProgress, float* outY) {
    AdvanceReturnAnimation(dt);
    if (outPerched) *outPerched = m_perched;
    if (outReturning) *outReturning = m_retActive;
    if (outProgress) *outProgress = m_retProgress;
    if (outY) *outY = m_perchCurScreenY;
    return true;
}

void DynamicIsland::AdvanceReturnAnimation(float dt) {
    if (!m_retActive) return;
    float tx = m_wndLeft + m_canvasW * 0.5f + m_shiftX + (m_curW * 0.5f) - 24.0f * m_dpiScale;
    float ty = m_wndTop + 10.0f * m_dpiScale + m_shiftY + (m_expanded ? 21.0f * m_dpiScale : m_curH * 0.5f);
    m_retProgress += dt / (m_retDuration > 0.2f ? m_retDuration : 0.2f);
    float t = ClampFloat(m_retProgress, 0.0f, 1.0f);
    float ease = t * t * (3.0f - 2.0f * t);
    float cx = m_retStartX + (tx - m_retStartX) * ease;
    float cy = m_retStartY + (ty - m_retStartY) * ease;
    float arcH = ClampFloat(fabsf(m_retStartY - ty), 45.0f, 180.0f) * 0.42f;
    constexpr float kPi = 3.14159265f;
    switch (m_retKind) {
    case ReturnAnimKind::WebSwing:
        cx += sinf(t * kPi) * ((tx >= m_retStartX ? 1.0f : -1.0f) * 48.0f * m_dpiScale);
        cy += sinf(t * kPi) * 28.0f * m_dpiScale;
        break;
    case ReturnAnimKind::JetFlight:
    case ReturnAnimKind::GrappleZip:
        cy -= sinf(t * kPi) * arcH * 0.45f;
        break;
    case ReturnAnimKind::WindUpdraft:
        cx += sinf(t * kPi * 3.0f) * 26.0f * m_dpiScale * (1.0f - t);
        break;
    case ReturnAnimKind::LightningZip:
        if (t > 0.1f && t < 0.9f) cx += (((static_cast<int>(t * 6.0f)) & 1) ? 22.0f : -22.0f) * m_dpiScale;
        break;
    case ReturnAnimKind::ShadowPortal:
        if (t < 0.5f) { cx = m_retStartX; cy = m_retStartY; }
        else          { cx = tx; cy = ty; }
        break;
    default:
        cy -= sinf(t * kPi) * arcH;
        break;
    }
    m_perchCurScreenX = cx;
    m_perchCurScreenY = cy;
    if (m_retProgress >= 1.0f) {
        m_retActive = false;
        m_perched = false;
        m_hugActive = false;
        m_hugHasPrevCursor = false;
        m_hugShakeScore = 0.0f;
        m_perchedHwnd = nullptr;
        if (m_hwndPerch) ShowWindow(m_hwndPerch, SW_HIDE);
        m_chibiEngine.OnDuoSpark();
        m_forceRedraw = true;
    }
}

void DynamicIsland::TogglePerch(const TrackedWindow* wins, int count) {
    m_latestWins = wins;
    m_latestWinCount = count;
    if (m_perched) {
        StartReturnToIsland();
        return;
    }
    if (wins && count > 0 && EnsurePerchSurface()) {
        m_perched = true;
        m_retActive = false;
        m_perchedHwnd = wins[0].hwnd;
        m_perchRelX = 0.78f;
        UpdatePerchTarget(wins, count);
        ShowWindow(m_hwndPerch, SW_SHOWNA);
        m_forceRedraw = true;
    }
}

void DynamicIsland::UpdatePerchTarget(const TrackedWindow* wins, int count) {
    m_latestWins = wins;
    m_latestWinCount = count;
    if (!m_perched || !m_hwndPerch) return;
    if (m_perchDragging || m_retActive || m_hugActive) return;

    const TrackedWindow* target = nullptr;
    for (int i = 0; i < count; ++i) {
        if (wins[i].hwnd == m_perchedHwnd) {
            target = &wins[i];
            break;
        }
    }
    if (!target) {
        StartReturnToIsland();
        return;
    }

    float s = m_dpiScale;
    float px = m_monLeft + target->rect.left + (target->rect.right - target->rect.left) * m_perchRelX;
    float py = m_monTop + target->rect.top - 16.0f * s;
    float minX = m_monLeft + target->rect.left + 22.0f * s;
    float maxX = m_monLeft + target->rect.right - 22.0f * s;
    if (maxX > minX) px = ClampFloat(px, minX, maxX);
    if (py < m_monTop + 2.0f * s) py = m_monTop + 2.0f * s;
    m_perchCurScreenX = px;
    m_perchCurScreenY = py;
}

void DynamicIsland::GetChibiOverlayTarget(float* outX, float* outY) const {
    if (m_perched && m_hwndPerch) {
        if (outX) *outX = m_perchCurScreenX - m_monLeft;
        if (outY) *outY = m_perchCurScreenY - m_monTop;
        return;
    }
    float cx = m_wndLeft - m_monLeft + m_canvasW * 0.5f + m_shiftX + (m_curW * 0.5f) - 24.0f * m_dpiScale;
    float cy = 10.0f * m_dpiScale + m_shiftY + (m_expanded ? 21.0f * m_dpiScale : m_curH * 0.5f);
    if (outX) *outX = cx;
    if (outY) *outY = cy;
}

LRESULT CALLBACK DynamicIsland::PerchWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DynamicIsland* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<DynamicIsland*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<DynamicIsland*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandlePerchMessage(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT DynamicIsland::HandlePerchMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST: {
        if (m_hugActive) return HTTRANSPARENT;
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        ScreenToClient(hwnd, &pt);
        float c = m_perchSize * 0.5f;
        float dx = pt.x - c, dy = pt.y - c;
        return (dx * dx + dy * dy <= (20.0f * m_dpiScale) * (20.0f * m_dpiScale)) ? HTCLIENT : HTTRANSPARENT;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN: {
        m_perchDragging = true;
        SetCapture(hwnd);
        POINT cur = {};
        GetCursorPos(&cur);
        m_chibiPressScreen = cur;
        m_perchDragOffset.x = static_cast<LONG>(m_perchCurScreenX) - cur.x;
        m_perchDragOffset.y = static_cast<LONG>(m_perchCurScreenY) - cur.y;
        return 0;
    }
    case WM_MOUSEMOVE:
        if (m_perchDragging) {
            POINT cur = {};
            GetCursorPos(&cur);
            m_perchCurScreenX = static_cast<float>(cur.x + m_perchDragOffset.x);
            m_perchCurScreenY = static_cast<float>(cur.y + m_perchDragOffset.y);
        }
        return 0;
    case WM_LBUTTONUP:
        if (m_perchDragging) {
            m_perchDragging = false;
            ReleaseCapture();
            POINT cur = {};
            GetCursorPos(&cur);
            int moved = abs(cur.x - m_chibiPressScreen.x) + abs(cur.y - m_chibiPressScreen.y);
            if (moved < 5) {
                m_chibiEngine.OnChibiClicked();
            } else {
                AttachPerchToPoint(cur);
            }
        } else {
            m_chibiEngine.OnChibiClicked();
        }
        return 0;
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (delta != 0) {
            int step = (delta > 0) ? -1 : 1;
            int next = (static_cast<int>(m_chibi) + step + kChibiCount) % kChibiCount;
            SetChibi(static_cast<ChibiType>(next));
            m_chibiEngine.OnChibiClicked();
            m_pendingCmd.saveChibi = true;
            m_pendingCmd.chibi = m_chibi;
            m_forceRedraw = true;
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONUP:
        TogglePerch(m_latestWins, m_latestWinCount);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void DynamicIsland::NotifyIdleState(float idleSec) {
    m_userIdleSec = idleSec;
}

void DynamicIsland::StartCursorHug() {
    if (!m_cursorHugEnabled || m_hugActive || m_perched || m_retActive || !m_enabled) return;
    if (!EnsurePerchSurface()) return;
    POINT cur = {};
    if (!GetCursorPos(&cur)) return;

    m_hugActive = true;
    m_hugPhase = 0.0f;
    m_hugLeapT = 0.0f;
    m_hugLeapStartX = static_cast<float>(m_wndLeft + m_canvasW * 0.5f);
    m_hugLeapStartY = static_cast<float>(m_wndTop + 26.0f * m_dpiScale);
    m_hugPrevCursor = cur;
    m_hugHasPrevCursor = true;
    m_hugLastVelX = 0.0f;
    m_hugShakeScore = 0.0f;
    m_perched = true;
    m_perchedHwnd = nullptr;
    m_perchCurScreenX = m_hugLeapStartX;
    m_perchCurScreenY = m_hugLeapStartY;
    SetWindowPos(m_hwndPerch, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    ShowWindow(m_hwndPerch, SW_SHOWNA);
    ShowSpeechBubble(L"\u041e\u0431\u043d\u0438\u043c\u0430\u0448\u043a\u0438! \u041f\u043e\u0442\u0440\u044f\u0441\u0438 \u043c\u044b\u0448\u043a\u043e\u0439", 3.6f);
    m_forceRedraw = true;
}

void DynamicIsland::ReleaseCursorHug() {
    if (!m_hugActive) return;
    m_hugActive = false;
    m_hugHasPrevCursor = false;
    m_hugShakeScore = 0.0f;
    m_hugCooldown = 28.0f;
    ShowSpeechBubble(L"\u041e\u0439, \u043a\u0430\u043a \u0449\u0435\u043a\u043e\u0442\u043d\u043e!", 2.8f);
    StartReturnToIsland();
}

void DynamicIsland::UpdateCursorHug(float dt) {
    if (m_hugCooldown > 0.0f) {
        m_hugCooldown -= dt;
        if (m_hugCooldown < 0.0f) m_hugCooldown = 0.0f;
    }

    if (!m_hugActive) {
        if (m_cursorHugEnabled && m_userIdleSec >= 6.0f && m_hugCooldown <= 0.0f &&
            !m_perched && !m_retActive && !m_expanded && m_enabled && !m_hiddenFullscreen) {
            StartCursorHug();
        }
        return;
    }

    if (m_retActive) return;

    m_hugPhase += dt;
    POINT cur = {};
    if (!GetCursorPos(&cur)) return;

    float targetX = static_cast<float>(cur.x) + 12.0f * m_dpiScale;
    float targetY = static_cast<float>(cur.y) + 16.0f * m_dpiScale;

    if (m_hugLeapT < 1.0f) {
        m_hugLeapT = ClampFloat(m_hugLeapT + dt / 0.42f, 0.0f, 1.0f);
        float ease = 1.0f - (1.0f - m_hugLeapT) * (1.0f - m_hugLeapT);
        float arc = sinf(m_hugLeapT * 3.14159265f) * 48.0f * m_dpiScale;
        m_perchCurScreenX = m_hugLeapStartX + (targetX - m_hugLeapStartX) * ease;
        m_perchCurScreenY = m_hugLeapStartY + (targetY - m_hugLeapStartY) * ease - arc;
    } else {
        float lerp = ClampFloat(dt * 16.0f, 0.0f, 1.0f);
        m_perchCurScreenX += (targetX - m_perchCurScreenX) * lerp;
        m_perchCurScreenY += (targetY - m_perchCurScreenY) * lerp;
    }

    // Shake-cursor detector: rapid direction reversals knock the hugging chibi off!
    m_hugShakeScore -= dt * 2.2f;
    if (m_hugShakeScore < 0.0f) m_hugShakeScore = 0.0f;

    if (m_hugHasPrevCursor) {
        float dx = static_cast<float>(cur.x - m_hugPrevCursor.x);
        float dy = static_cast<float>(cur.y - m_hugPrevCursor.y);
        if (fabsf(dx) >= 8.0f) {
            if ((dx > 0.0f && m_hugLastVelX < -8.0f) || (dx < 0.0f && m_hugLastVelX > 8.0f)) {
                m_hugShakeScore += 1.25f;
            }
            m_hugLastVelX = dx;
        } else if (fabsf(dy) >= 14.0f) {
            m_hugShakeScore += 0.35f;
        }
    }
    m_hugPrevCursor = cur;
    m_hugHasPrevCursor = true;

    if (m_hugShakeScore >= 3.2f) {
        ReleaseCursorHug();
    }
}

bool DynamicIsland::TestCursorHugCycle() {
    m_hugActive = false;
    m_perched = false;
    m_retActive = false;
    m_hugCooldown = 0.0f;
    m_userIdleSec = 7.0f;
    m_expanded = false;
    m_hiddenFullscreen = false;
    bool prevEn = m_enabled;
    m_enabled = true;
    m_hugActive = true;
    m_perched = true;
    m_perchedHwnd = nullptr;
    m_hugPhase = 0.0f;
    m_hugLeapT = 0.0f;
    m_hugLeapStartX = 500.0f;
    m_hugLeapStartY = 30.0f;
    m_hugShakeScore = 0.0f;
    m_hugHasPrevCursor = true;
    m_hugPrevCursor = { 200, 200 };
    m_hugLastVelX = 25.0f;
    // Simulate main loop calling UpdatePerchTarget while hugging (must NOT cancel hug!)
    UpdatePerchTarget(m_latestWins, m_latestWinCount);
    bool survivedPerchUpdate = (m_hugActive && m_perched && !m_retActive);
    m_hugShakeScore = 3.8f;
    bool hugged = m_hugActive && survivedPerchUpdate;
    ReleaseCursorHug();
    bool released = (!m_hugActive && m_retActive);
    m_retActive = false;
    m_perched = false;
    m_enabled = prevEn;
    return hugged && released;
}

void DynamicIsland::UpdateEqBandFromPoint(POINT pt) {
    if (m_eqAreaRect.right <= m_eqAreaRect.left || m_eqAreaRect.bottom <= m_eqAreaRect.top) return;
    float w = static_cast<float>(m_eqAreaRect.right - m_eqAreaRect.left);
    float h = static_cast<float>(m_eqAreaRect.bottom - m_eqAreaRect.top);
    int b = ClampInt(static_cast<int>(((pt.x - m_eqAreaRect.left) / w) * kEqBandCount), 0, kEqBandCount - 1);
    float normY = 1.0f - ClampFloat((pt.y - m_eqAreaRect.top) / h, 0.0f, 1.0f);
    float db = (normY * 24.0f) - 12.0f;
    m_eqActiveBand = b;
    m_eqEngine.SetBandGainDb(b, db);
    m_forceRedraw = true;
}

void DynamicIsland::RenderAndPresentPerch(const AudioTelemetry& audio) {
    if (!m_perched || !m_hwndPerch || !m_perchPixels || m_hiddenFullscreen || !m_enabled) return;
    memset(m_perchPixels, 0, static_cast<size_t>(m_perchSize) * m_perchSize * 4);

    float c = m_perchSize * 0.5f;
    ChibiCanvas cv = { m_perchPixels, m_perchSize, m_perchSize, m_dpiScale };

    POINT cur = {};
    float lx = 0.0f, ly = 0.0f;
    if (GetCursorPos(&cur)) {
        float dx = static_cast<float>(cur.x) - m_perchCurScreenX;
        float dy = static_cast<float>(cur.y) - m_perchCurScreenY;
        float d = sqrtf(dx * dx + dy * dy);
        if (d > 1.0f && d < 220.0f * m_dpiScale) {
            float amt = 1.0f - d / (220.0f * m_dpiScale);
            lx = (dx / d) * 1.4f * m_dpiScale * amt;
            ly = (dy / d) * 1.05f * m_dpiScale * amt;
        }
    }
    if (m_hugActive) {
        m_chibiEngine.DrawHugging(cv, m_chibi, c, c, m_dpiScale * 1.08f, 255, m_hugPhase);
    } else if (m_retActive) {
        float s = m_dpiScale;
        if (m_retKind == ReturnAnimKind::ShadowPortal) {
            float shrink = (m_retProgress < 0.5f) ? (1.0f - m_retProgress * 1.9f) : ((m_retProgress - 0.5f) * 1.9f);
            float sc = (shrink > 0.08f ? shrink : 0.08f) * s * 1.05f;
            m_chibiEngine.Draw(cv, m_chibi, c, c, sc, 255, lx, ly, audio.bass, false);
        } else {
            m_chibiEngine.Draw(cv, m_chibi, c, c, s * 1.05f, 255, lx, ly, audio.bass, false);
        }
    } else if (m_guestActive) {
        m_chibiEngine.DrawDuo(cv, m_chibi, m_guestType, c + 8.0f * m_dpiScale, c - 9.0f * m_dpiScale,
                              c + 2.0f * m_dpiScale, m_dpiScale * 0.92f, 255, lx, ly, audio.bass, true);
    } else {
        m_chibiEngine.Draw(cv, m_chibi, c, c, m_dpiScale * 1.05f, 255, lx, ly, audio.bass, true,
                           m_perchWalking ? m_perchWalkPhase : 0.0f,
                           m_perchWalking ? m_perchWalkDir : 0.0f);
    }

    POINT ptDst = { static_cast<LONG>(roundf(m_perchCurScreenX - c)),
                    static_cast<LONG>(roundf(m_perchCurScreenY - c)) };
    SIZE sz = { m_perchSize, m_perchSize };
    POINT ptSrc = { 0, 0 };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(m_hwndPerch, nullptr, &ptDst, &sz, m_perchHdc, &ptSrc, 0, &bf, ULW_ALPHA);
}

void DynamicIsland::ForceCollapse() {
    if (m_expanded) {
        m_expanded = false;
        m_citySearchMode = false;
        m_forceRedraw = true;
    }
}

void DynamicIsland::GetDesktopLyrics(wchar_t* prev2Out, wchar_t* prevOut, wchar_t* curOut, wchar_t* nextOut, wchar_t* next2Out,
                                     int cap, bool* playingOut, bool* hasLrcOut, wchar_t* titleOut, wchar_t* artistOut,
                                     int64_t* posOut, int64_t* durOut, const uint32_t** coverOut) const {
    if (prev2Out && cap > 0) prev2Out[0] = 0;
    if (prevOut && cap > 0)  prevOut[0] = 0;
    if (curOut && cap > 0)   curOut[0] = 0;
    if (nextOut && cap > 0)  nextOut[0] = 0;
    if (next2Out && cap > 0) next2Out[0] = 0;
    if (titleOut && cap > 0) lstrcpynW(titleOut, m_trackTitle, cap);
    if (artistOut && cap > 0) lstrcpynW(artistOut, m_trackArtist, cap);
    if (playingOut) *playingOut = (m_hasMedia && m_isPlaying);
    if (hasLrcOut)  *hasLrcOut  = (m_hasMedia && m_lyricCount > 0);
    if (coverOut)   *coverOut   = m_hasCover ? m_coverPixels : nullptr;

    uint64_t nowMs = GetTickCount64();
    int64_t livePosMs = m_posMs;
    if (m_hasMedia && m_isPlaying && nowMs > m_tlStampMs) livePosMs += static_cast<int64_t>(nowMs - m_tlStampMs);
    if (m_durMs > 0 && livePosMs > m_durMs) livePosMs = m_durMs;
    if (posOut) *posOut = livePosMs;
    if (durOut) *durOut = m_durMs;

    if (!m_hasMedia || m_lyricCount <= 0) {
        if (m_hasMedia && curOut && cap > 0) lstrcpynW(curOut, m_trackTitle, cap);
        return;
    }
    int64_t syncPos = livePosMs + m_lyricOffsetMs;
    int idx = -1;
    for (int i = 0; i < m_lyricCount; ++i) {
        if (m_lyrics[i].timeMs <= syncPos + 120) idx = i;
        else break;
    }
    if (idx < 0) idx = 0;
    if (idx - 2 >= 0 && prev2Out) lstrcpynW(prev2Out, m_lyrics[idx - 2].text, cap);
    if (idx - 1 >= 0 && prevOut)  lstrcpynW(prevOut,  m_lyrics[idx - 1].text, cap);
    if (curOut)                   lstrcpynW(curOut,   m_lyrics[idx].text, cap);
    if (idx + 1 < m_lyricCount && nextOut)  lstrcpynW(nextOut,  m_lyrics[idx + 1].text, cap);
    if (idx + 2 < m_lyricCount && next2Out) lstrcpynW(next2Out, m_lyrics[idx + 2].text, cap);
}

void DynamicIsland::ControlMedia(int action) {
    if (!m_mediaPtr) return;
    if (action == 0) m_mediaPtr->SkipPrevious();
    else if (action == 1) m_mediaPtr->TogglePlayPause();
    else if (action == 2) m_mediaPtr->SkipNext();
    m_forceRedraw = true;
}

bool DynamicIsland::SelfTestKaraokeGlow(const AudioTelemetry& audio, const HardwareTelemetry& hw) {
    bool prevHas = m_hasMedia, prevPlay = m_isPlaying, prevExp = m_expanded;
    int prevCnt = m_lyricCount;
    int64_t prevPos = m_posMs, prevDur = m_durMs;
    uint64_t prevStamp = m_tlStampMs;

    LrcLine sample[3] = {};
    int parsed = ParseLrcLyrics(
        "[00:01.00]<00:01.00>\u0421\u0432\u0435\u0442\u044f\u0442 <00:01.55>\u0437\u0432\u0451\u0437\u0434\u044b <00:02.15>\u043d\u0430\u0434 \u043d\u043e\u0447\u043d\u044b\u043c \u043e\u043a\u043d\u043e\u043c\r\n"
        "[00:03.50]\u0421\u043d\u0435\u0433 \u043a\u0440\u0443\u0436\u0438\u0442\u0441\u044f \u0432 \u0442\u0438\u0448\u0438\u043d\u0435\r\n"
        "[00:06.00]Glowing word by word",
        sample, 3);
    if (parsed != 3 || sample[0].wordTagCount < 3 || sample[0].wordTagRelMs[1] != 550) {
        return false;
    }

    m_hasMedia = true;
    m_isPlaying = true;
    m_expanded = false;
    m_curW = 296.0f * m_dpiScale;
    m_curH = 42.0f * m_dpiScale;
    m_curRad = 21.0f * m_dpiScale;
    m_lyricCount = 3;
    for (int i = 0; i < 3; ++i) m_lyrics[i] = sample[i];
    m_lyricsVer++;
    m_durMs = 180000;
    m_tlStampMs = GetTickCount64();

    // Render word-by-word across line 0, then trigger swap to line 1!
    m_posMs = 1600;
    RenderAndPresent(audio, hw);
    bool spanOk = (m_wordSpanCount == 5);

    m_posMs = 3600;
    RenderAndPresent(audio, hw);
    bool swapTriggeredOk = (m_lineTransT < 0.05f) && (m_prevPillText[0] != 0);

    m_lineTransT = 0.45f;
    RenderAndPresent(audio, hw);

    // Restore prior state cleanly
    m_hasMedia = prevHas;
    m_isPlaying = prevPlay;
    m_expanded = prevExp;
    m_lyricCount = prevCnt;
    m_posMs = prevPos;
    m_durMs = prevDur;
    m_tlStampMs = prevStamp;
    m_prevLyricIdx = -2;
    m_curPillText[0] = 0;
    m_prevPillText[0] = 0;
    m_lineTransT = 1.0f;
    m_cachedWordLineIdx = -99;
    m_lyricsVer++;
    return spanOk && swapTriggeredOk;
}

bool DynamicIsland::IsAnimatingOrActive() const {
    float target = m_expanded ? 1.0f : 0.0f;
    return fabsf(m_expandT - target) > 0.004f || fabsf(m_expandVel) > 0.02f ||
           fabsf(m_curW - m_targetW * m_dpiScale) > 0.35f ||
           fabsf(m_curH - m_targetH * m_dpiScale) > 0.35f ||
           fabsf(m_curRad - m_targetRad * m_dpiScale) > 0.2f ||
           fabsf(m_shiftX) > 0.25f || fabsf(m_shiftY) > 0.25f ||
           fabsf(m_hoverT - (m_hovered ? 1.0f : 0.0f)) > 0.01f ||
           m_pullAmt > 0.01f || m_hovered || m_citySearchMode || m_lineTransT < 1.0f ||
           m_guestActive || m_timerFinishTimer > 0.0f || m_chibiBannerTimer > 0.0f ||
           (m_notchMode && (m_notchRimStyle == 3 || m_notchRimStyle == 4 || m_notchRimStyle == 7)) ||
           (m_hasMedia && m_isPlaying && m_showLyricsOnPill) ||
           m_chibiEngine.IsIdlePerforming() || m_chibiEngine.IsReacting();
}

bool DynamicIsland::NeedsFastFrame(const AudioTelemetry& audio) const {
    bool perchActive = m_perched && (m_retActive || m_hugActive || m_perchDragging || m_perchWalking || m_guestActive ||
                                     m_nearCursor || m_chibiEngine.IsReacting() || audio.active);
    return IsAnimatingOrActive() || m_expanded || m_hovered || m_nearCursor || m_retActive || m_hugActive ||
           perchActive || audio.active || m_timerRunning || (m_hasMedia && m_isPlaying);
}

LRESULT CALLBACK DynamicIsland::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DynamicIsland* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<DynamicIsland*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<DynamicIsland*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT DynamicIsland::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST: {
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        ScreenToClient(hwnd, &pt);
        float cx = m_canvasW * 0.5f + m_shiftX;
        float topY = (m_notchMode ? 0.0f : 10.0f * m_dpiScale) + (m_notchMode ? 0.0f : m_shiftY);
        float cy = topY + m_curH * 0.5f;
        float d = RoundedBoxSdf(pt.x - cx, pt.y - cy, m_curW * 0.5f, m_curH * 0.5f, m_curRad);
        return d <= 4.0f * m_dpiScale ? HTCLIENT : HTTRANSPARENT;
    }

    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wParam);
        UINT cnt = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
        int added = 0;
        for (UINT i = 0; i < cnt; ++i) {
            wchar_t path[MAX_PATH] = {};
            if (DragQueryFileW(hDrop, i, path, MAX_PATH) > 0) {
                if (AddPinnedApp(path)) ++added;
            }
        }
        DragFinish(hDrop);
        if (added > 0) {
            m_expanded = true;
            m_activeTab = IslandTab::Telemetry;
            ShowChibiBanner(L"\u041f\u0440\u0438\u043b\u043e\u0436\u0435\u043d\u0438\u0435 \u0437\u0430\u043a\u0440\u0435\u043f\u043b\u0435\u043d\u043e!");
            m_forceRedraw = true;
        }
        return 0;
    }

    case WM_CLIPBOARDUPDATE: {
        if (OpenClipboard(hwnd)) {
            HANDLE hClip = GetClipboardData(CF_UNICODETEXT);
            if (hClip) {
                const wchar_t* pTxt = static_cast<const wchar_t*>(GlobalLock(hClip));
                if (pTxt && pTxt[0]) {
                    wchar_t clean[128] = {};
                    int cl = 0;
                    for (int i = 0; pTxt[i] && cl < 126; ++i) {
                        wchar_t c = pTxt[i];
                        if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
                        clean[cl++] = c;
                    }
                    clean[cl] = 0;
                    if (cl > 0 && (m_clipCount == 0 || wcscmp(m_clips[0], clean) != 0)) {
                        int dup = -1;
                        for (int i = 1; i < m_clipCount; ++i) {
                            if (wcscmp(m_clips[i], clean) == 0) { dup = i; break; }
                        }
                        int limit = (dup >= 0) ? dup : (m_clipCount < kMaxClips ? m_clipCount++ : kMaxClips - 1);
                        for (int i = limit; i > 0; --i) lstrcpynW(m_clips[i], m_clips[i - 1], 128);
                        lstrcpynW(m_clips[0], clean, 128);
                        if (m_expanded && m_activeTab == IslandTab::Notes && m_clipViewMode) m_forceRedraw = true;
                    }
                }
                GlobalUnlock(hClip);
            }
            CloseClipboard();
        }
        return 0;
    }

    case WM_MOUSEACTIVATE:
        return (m_expanded && ((m_activeTab == IslandTab::Weather && m_citySearchMode) ||
                               (m_activeTab == IslandTab::Notes && m_noteEditMode))) ? MA_ACTIVATE : MA_NOACTIVATE;

    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (delta != 0) {
            // Configurable collapsed scroll action! (1=Volume, 2=Companions)
            if (!m_expanded) {
                if (m_scrollAction == 1 && m_audioPtr) {
                    m_audioPtr->AdjustVolumePct((delta > 0) ? 4 : -4);
                    ShowSpeechBubble(L"\u0413\u0440\u043e\u043c\u043a\u043e\u0441\u0442\u044c", 1.2f);
                    m_forceRedraw = true;
                    return 0;
                } else if (m_scrollAction == 2 && !m_perched) {
                    int step = (delta > 0) ? -1 : 1;
                    int next = (static_cast<int>(m_chibi) + step + kChibiCount) % kChibiCount;
                    SetChibi(static_cast<ChibiType>(next));
                    m_chibiEngine.OnChibiClicked();
                    ShowChibiBanner(ChibiEngine::GetChibiDisplayName(m_chibi));
                    m_pendingCmd.saveChibi = true;
                    m_pendingCmd.chibi = m_chibi;
                    m_forceRedraw = true;
                    return 0;
                }
                return 0;
            }
            POINT cur = {};
            if (GetCursorPos(&cur)) ScreenToClient(hwnd, &cur);
            if (m_activeTab == IslandTab::Music && m_audioPtr && PtInRect(&m_volHitRect, cur)) {
                int stepVol = (delta > 0) ? 4 : -4;
                m_audioPtr->AdjustVolumePct(stepVol);
                m_forceRedraw = true;
                return 0;
            }
            if (PtInRect(&m_chibiHitRect, cur) && !m_perched) {
                int step = (delta > 0) ? -1 : 1;
                int next = (static_cast<int>(m_chibi) + step + kChibiCount) % kChibiCount;
                SetChibi(static_cast<ChibiType>(next));
                m_chibiEngine.OnChibiClicked();
                ShowChibiBanner(ChibiEngine::GetChibiDisplayName(m_chibi));
                m_pendingCmd.saveChibi = true;
                m_pendingCmd.chibi = m_chibi;
                m_forceRedraw = true;
                return 0;
            }
            int curTab = static_cast<int>(m_activeTab);
            int step = (delta > 0) ? -1 : 1;
            m_activeTab = static_cast<IslandTab>((curTab + step + 6) % 6);
            m_citySearchMode = false;
            m_noteEditMode = false;
            SetSearchInputFocus(false);
            if (m_activeTab == IslandTab::Telemetry) m_expandJustTriggered = true;
            m_forceRedraw = true;
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        if (m_expanded) {
            POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                         static_cast<int>(static_cast<short>(HIWORD(lParam))) };
            if (m_activeTab == IslandTab::Telemetry) {
                for (int i = 0; i < m_pinCount; ++i) {
                    if (PtInRect(&m_pinRects[i], pt)) {
                        RemovePinnedApp(i);
                        ShowChibiBanner(L"\u041e\u0442\u043a\u0440\u0435\u043f\u043b\u0435\u043d\u043e");
                        return 0;
                    }
                }
            }
            if (PtInRect(&m_chibiHitRect, pt) || PtInRect(&m_guestHitRect, pt)) {
                TriggerGuestNow();
                return 0;
            }
        }
        return 0;
    }

    case WM_MBUTTONUP: {
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        if (PtInRect(&m_chibiHitRect, pt) && !m_perched) {
            int next = (static_cast<int>(m_chibi) + 1) % kChibiCount;
            SetChibi(static_cast<ChibiType>(next));
            m_chibiEngine.OnChibiClicked();
            ShowChibiBanner(ChibiEngine::GetChibiDisplayName(m_chibi));
            m_pendingCmd.saveChibi = true;
            m_pendingCmd.chibi = m_chibi;
            m_forceRedraw = true;
        } else if (m_guestActive) {
            TriggerGuestNow();
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        if (m_expanded && m_activeTab == IslandTab::Music && m_extendedEqEnabled &&
            PtInRect(&m_eqAreaRect, pt) && m_eqAreaRect.right > m_eqAreaRect.left) {
            m_eqDragging = true;
            SetCapture(hwnd);
            UpdateEqBandFromPoint(pt);
            return 0;
        }
        if (m_expanded && m_activeTab == IslandTab::Music && m_audioPtr &&
            PtInRect(&m_volHitRect, pt) && m_volHitRect.right > m_volHitRect.left) {
            m_volDragging = true;
            SetCapture(hwnd);
            float frac = ClampFloat(static_cast<float>(pt.x - m_volHitRect.left) /
                                    static_cast<float>(m_volHitRect.right - m_volHitRect.left), 0.0f, 1.0f);
            m_audioPtr->SetVolume01(frac);
            m_forceRedraw = true;
            return 0;
        }
        if (PtInRect(&m_chibiHitRect, pt) && !m_perched) {
            m_chibiPressed = true;
            GetCursorPos(&m_chibiPressScreen);
            SetCapture(hwnd);
        }
        return 0;
    }

    case WM_MOUSEMOVE: {
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        if (m_eqDragging && (wParam & MK_LBUTTON)) {
            UpdateEqBandFromPoint(pt);
            return 0;
        }
        if (m_volDragging && (wParam & MK_LBUTTON) && m_audioPtr && m_volHitRect.right > m_volHitRect.left) {
            float frac = ClampFloat(static_cast<float>(pt.x - m_volHitRect.left) /
                                    static_cast<float>(m_volHitRect.right - m_volHitRect.left), 0.0f, 1.0f);
            m_audioPtr->SetVolume01(frac);
            m_forceRedraw = true;
            return 0;
        }
        if (m_chibiPressed && (wParam & MK_LBUTTON)) {
            POINT scr = {};
            GetCursorPos(&scr);
            int ddx = scr.x - m_chibiPressScreen.x;
            int ddy = scr.y - m_chibiPressScreen.y;
            if (ddx * ddx + ddy * ddy > static_cast<int>(22.0f * m_dpiScale * 22.0f * m_dpiScale)) {
                m_chibiPressed = false;
                ReleaseCapture();
                AttachPerchToPoint(scr);
                return 0;
            }
        }
        m_hoveringChibi = PtInRect(&m_chibiHitRect, pt) != FALSE;
        if (!m_hovered) {
            m_hovered = true;
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            m_forceRedraw = true;
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_hovered = false;
        m_hoveringChibi = false;
        m_forceRedraw = true;
        return 0;

    case WM_LBUTTONUP: {
        if (m_eqDragging) {
            m_eqDragging = false;
            m_eqActiveBand = -1;
            m_eqEngine.SaveToRegistry();
            ReleaseCapture();
            m_forceRedraw = true;
            return 0;
        }
        if (m_volDragging) {
            m_volDragging = false;
            ReleaseCapture();
            m_forceRedraw = true;
            return 0;
        }
        if (m_chibiPressed) {
            m_chibiPressed = false;
            ReleaseCapture();
        }
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        m_chibiEngine.NotifyUserActivity();

        if (!m_expanded) {
            m_expanded = true;
            m_expandJustTriggered = true;
            m_forceRedraw = true;
            return 0;
        }

        // Expanded hit-test checks (prioritize specific buttons before close area)
        int hit = HIT_NONE;
        for (int i = 0; i < m_hitCount; ++i) {
            if (PtInRect(&m_hits[i].rc, pt)) {
                hit = m_hits[i].kind;
                break;
            }
        }

        switch (hit) {
        case HIT_TAB_SYSTEM:
            m_activeTab = IslandTab::Telemetry;
            m_citySearchMode = false;
            m_noteEditMode = false;
            SetSearchInputFocus(false);
            m_expandJustTriggered = true;
            break;
        case HIT_TAB_MUSIC:
            m_activeTab = IslandTab::Music;
            m_citySearchMode = false;
            m_noteEditMode = false;
            SetSearchInputFocus(false);
            break;
        case HIT_TAB_WEATHER:
            m_activeTab = IslandTab::Weather;
            m_noteEditMode = false;
            break;
        case HIT_TAB_TIMER:
            m_activeTab = IslandTab::Timer;
            m_citySearchMode = false;
            m_noteEditMode = false;
            SetSearchInputFocus(false);
            break;
        case HIT_TAB_NOTES:
            m_activeTab = IslandTab::Notes;
            m_citySearchMode = false;
            SetSearchInputFocus(false);
            break;
        case HIT_CHIBI:
            if (m_perched) TogglePerch(m_latestWins, m_latestWinCount);
            else if (GetKeyState(VK_CONTROL) < 0) {
                int next = (static_cast<int>(m_chibi) + 1) % kChibiCount;
                SetChibi(static_cast<ChibiType>(next));
                m_chibiEngine.OnChibiClicked();
                ShowChibiBanner(ChibiEngine::GetChibiDisplayName(m_chibi));
                m_pendingCmd.saveChibi = true;
                m_pendingCmd.chibi = m_chibi;
            } else {
                m_chibiEngine.OnChibiClicked();
            }
            break;
        case HIT_CHIBI_NEXT: {
            int next = (static_cast<int>(m_chibi) + 1) % kChibiCount;
            SetChibi(static_cast<ChibiType>(next));
            m_chibiEngine.OnChibiClicked();
            ShowChibiBanner(ChibiEngine::GetChibiDisplayName(m_chibi));
            m_pendingCmd.saveChibi = true;
            m_pendingCmd.chibi = m_chibi;
            break;
        }
        case HIT_CHIBI_DUO:
            TriggerGuestNow();
            break;
        case HIT_THEME_NEXT: {
            int nextT = (static_cast<int>(m_theme) + 1) % kThemeCount;
            m_theme = static_cast<IslandTheme>(nextT);
            m_pendingCmd.saveTheme = true;
            m_pendingCmd.theme = m_theme;
            wchar_t b[48] = {};
            swprintf_s(b, L"\u0422\u0435\u043c\u0430: %s", GetThemeDisplayName(m_theme));
            ShowChibiBanner(b);
            break;
        }
        case HIT_PIN_TOP:
            SetPinnedTop(!m_pinnedTop);
            m_pendingCmd.savePinnedTop = true;
            m_pendingCmd.pinnedTop = m_pinnedTop;
            ShowChibiBanner(m_pinnedTop ? L"\u041f\u043e\u0432\u0435\u0440\u0445 \u043e\u043a\u043e\u043d: \u0412\u041a\u041b" : L"\u041f\u043e\u0432\u0435\u0440\u0445 \u043e\u043a\u043e\u043d: \u0412\u042b\u041a\u041b");
            break;
        case HIT_GUEST_CHIBI:
            if (GetKeyState(VK_CONTROL) < 0) {
                TriggerGuestNow();
            } else {
                m_chibiEngine.OnDuoSpark();
                m_guestTimer = 10.0f;
            }
            break;
        case HIT_MEDIA_COVER:
            m_vinylMode = !m_vinylMode;
            m_pendingCmd.saveVinyl = true;
            m_pendingCmd.vinylMode = m_vinylMode;
            break;
        case HIT_MEDIA_PREV:
            if (m_mediaPtr) m_mediaPtr->SkipPrevious();
            break;
        case HIT_MEDIA_PLAYPAUSE:
            if (m_mediaPtr) m_mediaPtr->TogglePlayPause();
            break;
        case HIT_MEDIA_NEXT:
            if (m_mediaPtr) m_mediaPtr->SkipNext();
            break;
        case HIT_MEDIA_VOL_MUTE:
            if (m_audioPtr) m_audioPtr->ToggleMute();
            break;
        case HIT_MEDIA_VOL_ROLLER:
            if (m_audioPtr && m_volHitRect.right > m_volHitRect.left) {
                float frac = ClampFloat(static_cast<float>(pt.x - m_volHitRect.left) /
                                        static_cast<float>(m_volHitRect.right - m_volHitRect.left), 0.0f, 1.0f);
                m_audioPtr->SetVolume01(frac);
            }
            break;
        case HIT_MEDIA_SYNC_MINUS:
            m_lyricOffsetMs = ClampInt(m_lyricOffsetMs - 200, -3000, 3000);
            m_pendingCmd.saveLyricOffset = true;
            m_pendingCmd.lyricOffsetMs = m_lyricOffsetMs;
            break;
        case HIT_MEDIA_SYNC_PLUS:
            m_lyricOffsetMs = ClampInt(m_lyricOffsetMs + 200, -3000, 3000);
            m_pendingCmd.saveLyricOffset = true;
            m_pendingCmd.lyricOffsetMs = m_lyricOffsetMs;
            break;
        case HIT_MEDIA_VIZ_TOGGLE:
            m_musicVisualizerEnabled = !m_musicVisualizerEnabled;
            m_pendingCmd.saveAudioFx = true;
            m_pendingCmd.musicVisualizerEnabled = m_musicVisualizerEnabled;
            m_pendingCmd.extendedEqEnabled = m_extendedEqEnabled;
            break;
        case HIT_MEDIA_EQ_TOGGLE:
            m_extendedEqEnabled = !m_extendedEqEnabled;
            m_eqEngine.SetEnabled(m_extendedEqEnabled);
            m_pendingCmd.saveAudioFx = true;
            m_pendingCmd.musicVisualizerEnabled = m_musicVisualizerEnabled;
            m_pendingCmd.extendedEqEnabled = m_extendedEqEnabled;
            break;
        case HIT_MEDIA_EQ_STATUS:
            if (!m_eqEngine.IsVirtualCableDetected()) {
                m_eqEngine.RescanVirtualCable();
            }
            if (m_eqEngine.IsVirtualCableDetected()) {
                m_eqEngine.SetEnabled(!m_eqEngine.IsDspRunning());
            }
            m_forceRedraw = true;
            break;
        case HIT_MEDIA_EQ_PRESET_0:
        case HIT_MEDIA_EQ_PRESET_0 + 1:
        case HIT_MEDIA_EQ_PRESET_0 + 2:
        case HIT_MEDIA_EQ_PRESET_0 + 3:
        case HIT_MEDIA_EQ_PRESET_4:
            m_eqEngine.ApplyPreset(hit - HIT_MEDIA_EQ_PRESET_0);
            m_eqEngine.SaveToRegistry();
            m_forceRedraw = true;
            break;
        case HIT_MEDIA_SEEK:
            if (m_mediaPtr && m_durMs > 0 && m_seekHitRect.right > m_seekHitRect.left) {
                float frac = ClampFloat(static_cast<float>(pt.x - m_seekHitRect.left) /
                                        static_cast<float>(m_seekHitRect.right - m_seekHitRect.left), 0.0f, 1.0f);
                m_mediaPtr->SeekToMs(static_cast<int64_t>(frac * static_cast<float>(m_durMs)));
            }
            break;
        case HIT_WEATHER_SEARCH_BOX:
            m_citySearchMode = !m_citySearchMode;
            SetSearchInputFocus(m_citySearchMode);
            if (m_citySearchMode) {
                m_searchQuery[0] = 0;
            }
            break;
        case HIT_WEATHER_REFRESH:
            if (m_weatherPtr) m_weatherPtr->RequestRefresh();
            break;
        case HIT_WEATHER_LIVE_TOGGLE:
            m_liveWeatherSync = !m_liveWeatherSync;
            m_pendingCmd.saveLiveWeatherSync = true;
            m_pendingCmd.liveWeatherSync = m_liveWeatherSync;
            break;
        case HIT_TIMER_MODE:
            m_stopwatchMode = !m_stopwatchMode;
            m_timerRunning = false;
            m_timerFinishTimer = 0.0f;
            if (m_stopwatchMode) m_stopwatchSec = 0.0f;
            break;
        case HIT_T9_TOGGLE:
            SetT9Enabled(!m_t9Enabled);
            m_pendingCmd.saveT9 = true;
            m_pendingCmd.t9Enabled = m_t9Enabled;
            ShowChibiBanner(m_t9Enabled ? L"\u04229: \u0412\u041a\u041b" : L"\u04229: \u0412\u042b\u041a\u041b");
            break;
        case HIT_PIN_APP_ADD:
            PickAndPinApp();
            break;
        case HIT_PIN_APP_ACTIVE:
            PinActiveForegroundApp();
            break;
        case HIT_NOTE_ADD:
            if (m_noteCount < kMaxNotes) {
                m_activeNoteIdx = m_noteCount++;
                swprintf_s(m_notes[m_activeNoteIdx].title, L"#%d", m_noteCount);
                m_notes[m_activeNoteIdx].body[0] = 0;
                m_noteCaret = 0;
                ClearNoteSelection();
                m_noteEditMode = true;
                SetSearchInputFocus(true);
                SaveNotes();
            }
            break;
        case HIT_NOTE_DEL:
            if (m_noteCount > 1) {
                for (int i = m_activeNoteIdx; i + 1 < m_noteCount; ++i) m_notes[i] = m_notes[i + 1];
                m_noteCount--;
                if (m_activeNoteIdx >= m_noteCount) m_activeNoteIdx = m_noteCount - 1;
                for (int i = 0; i < m_noteCount; ++i) swprintf_s(m_notes[i].title, L"#%d", i + 1);
            } else {
                m_notes[0].body[0] = 0;
            }
            m_noteCaret = lstrlenW(m_notes[m_activeNoteIdx].body);
            ClearNoteSelection();
            SaveNotes();
            break;
        case HIT_NOTE_PIN: {
            m_notes[m_activeNoteIdx].pinned = !m_notes[m_activeNoteIdx].pinned;
            // Bubble pinned notes to the front cleanly while tracking active note
            IslandNote cur = m_notes[m_activeNoteIdx];
            if (cur.pinned && m_activeNoteIdx > 0) {
                for (int i = m_activeNoteIdx; i > 0; --i) m_notes[i] = m_notes[i - 1];
                m_notes[0] = cur;
                m_activeNoteIdx = 0;
            }
            for (int i = 0; i < m_noteCount; ++i) {
                swprintf_s(m_notes[i].title, m_notes[i].pinned ? L"\u2605%d" : L"#%d", i + 1);
            }
            SaveNotes();
            break;
        }
        case HIT_NOTE_CLIP:
            m_clipViewMode = !m_clipViewMode;
            m_noteEditMode = false;
            SetSearchInputFocus(false);
            break;
        case HIT_NOTE_EDITOR:
            m_clipViewMode = false;
            m_noteEditMode = true;
            ClampNoteCaret();
            SetSearchInputFocus(true);
            break;
        case HIT_NOTE_COPY:
            if (OpenClipboard(hwnd)) {
                EmptyClipboard();
                const wchar_t* txt = m_notes[m_activeNoteIdx].body;
                size_t bytes = (lstrlenW(txt) + 1) * sizeof(wchar_t);
                HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
                if (hg) {
                    void* dst = GlobalLock(hg);
                    if (dst) { memcpy(dst, txt, bytes); GlobalUnlock(hg); }
                    SetClipboardData(CF_UNICODETEXT, hg);
                }
                CloseClipboard();
                ShowChibiBanner(L"\u0421\u043a\u043e\u043f\u0438\u0440\u043e\u0432\u0430\u043d\u043e!");
            }
            break;
        case HIT_TIMER_START_PAUSE:
            if (!m_stopwatchMode && m_timerRemainSec <= 0.5f) {
                m_timerRemainSec = static_cast<float>(m_timerTotalSec);
            }
            m_timerRunning = !m_timerRunning;
            m_timerFinishTimer = 0.0f;
            break;
        case HIT_TIMER_RESET:
            m_timerRunning = false;
            m_timerFinishTimer = 0.0f;
            if (m_stopwatchMode) {
                m_stopwatchSec = 0.0f;
            } else {
                m_timerTotalSec = m_pomodoroMinutes * 60;
                m_timerRemainSec = static_cast<float>(m_timerTotalSec);
            }
            break;
        case HIT_TIMER_MINUS1:
            m_stopwatchMode = false;
            m_pomodoroMinutes = ClampInt(m_pomodoroMinutes - 1, 1, 90);
            m_timerTotalSec = m_pomodoroMinutes * 60;
            if (!m_timerRunning) m_timerRemainSec = static_cast<float>(m_timerTotalSec);
            else m_timerRemainSec = ClampFloat(m_timerRemainSec - 60.0f, 5.0f, 5400.0f);
            m_pendingCmd.savePomodoro = true;
            m_pendingCmd.pomodoroMinutes = m_pomodoroMinutes;
            break;
        case HIT_TAB_HOME:
            m_activeTab = IslandTab::Home;
            m_citySearchMode = false;
            m_noteEditMode = false;
            SetSearchInputFocus(false);
            break;
        case HIT_HOME_REGION:
            m_expanded = false;
            ShellExecuteW(nullptr, L"open", L"ms-screenclip:", nullptr, nullptr, SW_SHOWNORMAL);
            ShowSpeechBubble(L"\u0412\u044b\u0434\u0435\u043b\u0438\u0442\u0435 \u043e\u0431\u043b\u0430\u0441\u0442\u044c", 2.6f);
            break;
        case HIT_HOME_FULLSCREEN: {
            wchar_t saved[MAX_PATH] = {};
            m_expanded = false;
            if (CaptureFullScreenPngAndClipboard(m_hwnd, saved, MAX_PATH)) {
                ShowSpeechBubble(L"\u0421\u043a\u0440\u0438\u043d\u0448\u043e\u0442 PNG \u0432 \u0431\u0443\u0444\u0435\u0440\u0435!", 3.2f);
            } else {
                ShowSpeechBubble(L"\u041e\u0448\u0438\u0431\u043a\u0430 \u0441\u043a\u0440\u0438\u043d\u0448\u043e\u0442\u0430", 3.0f);
            }
            break;
        }
        case HIT_HOME_OCR: {
            wchar_t sx[MAX_PATH] = {};
            m_expanded = false;
            if (FindShareXExe(sx)) {
                ShellExecuteW(nullptr, L"open", sx, L"-OCR", nullptr, SW_SHOWNORMAL);
                ShowSpeechBubble(L"\u0412\u044b\u0434\u0435\u043b\u0438\u0442\u0435 \u0442\u0435\u043a\u0441\u0442 (ShareX OCR)", 3.0f);
            } else {
                ShellExecuteW(nullptr, L"open", L"ms-screenclip:", nullptr, nullptr, SW_SHOWNORMAL);
                ShowSpeechBubble(L"\u0412 \u041d\u043e\u0436\u043d\u0438\u0446\u0430\u0445 \u043d\u0430\u0436\u043c\u0438\u0442\u0435 \u00ab\u0422\u0435\u043a\u0441\u0442\u00bb", 3.5f);
            }
            break;
        }
        case HIT_HOME_QR: {
            wchar_t txt[192] = {};
            if (OpenClipboard(m_hwnd)) {
                HANDLE hD = GetClipboardData(CF_UNICODETEXT);
                if (hD) {
                    const wchar_t* s = static_cast<const wchar_t*>(GlobalLock(hD));
                    if (s) { lstrcpynW(txt, s, 192); GlobalUnlock(hD); }
                }
                CloseClipboard();
            }
            if (txt[0]) {
                wchar_t enc[512] = {};
                UrlEncodeUtf8(txt, enc, 512);
                wchar_t url[640] = {};
                swprintf_s(url, L"https://api.qrserver.com/v1/create-qr-code/?size=360x360&data=%s", enc);
                ShellExecuteW(nullptr, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
                ShowSpeechBubble(L"QR-\u043a\u043e\u0434 \u0441\u043e\u0437\u0434\u0430\u043d!", 2.5f);
            } else {
                ShowSpeechBubble(L"\u0421\u043d\u0430\u0447\u0430\u043b\u0430 \u0441\u043a\u043e\u043f\u0438\u0440\u0443\u0439\u0442\u0435 \u0442\u0435\u043a\u0441\u0442!", 3.2f);
            }
            break;
        }
        case HIT_HOME_COLOR:
            m_colorPickerArmed = true;
            m_colorPickerWaitRelease = true;
            m_expanded = false;
            ShowSpeechBubble(L"\u041a\u043b\u0438\u043a \u043f\u043e \u043b\u044e\u0431\u043e\u043c\u0443 \u0446\u0432\u0435\u0442\u0443 (Esc \u2014 \u043e\u0442\u043c.)", 4.5f);
            break;
        case HIT_HOME_PLAIN: {
            int nChars = StripClipboardToPlainText(m_hwnd);
            if (nChars >= 0) {
                wchar_t pb[48] = {};
                swprintf_s(pb, L"\u0427\u0438\u0441\u0442\u044b\u0439 \u0442\u0435\u043a\u0441\u0442: %d \u0441\u0438\u043c\u0432.", nChars);
                ShowSpeechBubble(pb, 2.8f);
            } else ShowSpeechBubble(L"\u0411\u0443\u0444\u0435\u0440 \u043f\u0443\u0441\u0442", 2.4f);
            break;
        }
        case HIT_HOME_REC: {
            wchar_t sx[MAX_PATH] = {};
            m_expanded = false;
            if (FindShareXExe(sx)) {
                ShellExecuteW(nullptr, L"open", sx, L"-ScreenRecorder", nullptr, SW_SHOWNORMAL);
                ShowSpeechBubble(L"\u0417\u0430\u043f\u0438\u0441\u044c \u044d\u043a\u0440\u0430\u043d\u0430 (ShareX)", 3.0f);
            } else {
                INPUT in[6] = {};
                in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_LWIN;
                in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = VK_MENU;
                in[2].type = INPUT_KEYBOARD; in[2].ki.wVk = 'R';
                in[3].type = INPUT_KEYBOARD; in[3].ki.wVk = 'R';       in[3].ki.dwFlags = KEYEVENTF_KEYUP;
                in[4].type = INPUT_KEYBOARD; in[4].ki.wVk = VK_MENU;   in[4].ki.dwFlags = KEYEVENTF_KEYUP;
                in[5].type = INPUT_KEYBOARD; in[5].ki.wVk = VK_LWIN;   in[5].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(6, in, sizeof(INPUT));
                ShowSpeechBubble(L"\u0417\u0430\u043f\u0438\u0441\u044c (Game Bar)", 2.8f);
            }
            break;
        }
        case HIT_HOME_CMD:
            if (reinterpret_cast<intptr_t>(ShellExecuteW(nullptr, L"open", L"wt.exe", nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
                ShellExecuteW(nullptr, L"open", L"cmd.exe", nullptr, nullptr, SW_SHOWNORMAL);
            }
            break;
        case HIT_HOME_TRASH:
            SHEmptyRecycleBinW(m_hwnd, nullptr, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND);
            ShowSpeechBubble(L"\u041a\u043e\u0440\u0437\u0438\u043d\u0430 \u043e\u0447\u0438\u0449\u0435\u043d\u0430!", 2.6f);
            break;
        case HIT_HOME_LOCK:
            m_expanded = false;
            LockWorkStation();
            break;
        case HIT_HOME_FOCUS25:
            m_stopwatchMode = false;
            m_pomodoroMinutes = 25;
            m_timerTotalSec = 25 * 60;
            m_timerRemainSec = static_cast<float>(m_timerTotalSec);
            m_timerRunning = true;
            m_activeTab = IslandTab::Timer;
            ShowSpeechBubble(L"\u0424\u043e\u043a\u0443\u0441 25 \u043c\u0438\u043d!", 2.6f);
            break;
        case HIT_SYS_DISCORD_MIC:
            // 100% REAL two-way synced Windows default Microphone endpoint mute!
            if (m_audioPtr && m_audioPtr->ToggleMicMute()) {
                m_micAvailable = m_audioPtr->GetMicState(&m_micMuted);
            } else {
                ShowSpeechBubble(L"\u041c\u0438\u043a\u0440\u043e\u0444\u043e\u043d \u043d\u0435 \u043d\u0430\u0439\u0434\u0435\u043d", 2.5f);
            }
            m_forceRedraw = true;
            break;
        case HIT_SYS_DISCORD_DEAF:
            // 100% REAL two-way synced Discord.exe WASAPI audio session mute!
            if (m_audioPtr && m_discordAudioFound) {
                m_audioPtr->ToggleDiscordMute();
                m_audioPtr->GetDiscordAudioState(&m_discordAudioFound, &m_discordMuted);
            } else if (!m_discordRunning) {
                ShowSpeechBubble(L"Discord \u043d\u0435 \u0437\u0430\u043f\u0443\u0449\u0435\u043d", 2.5f);
            } else {
                ShowSpeechBubble(L"\u0412 Discord \u043d\u0435\u0442 \u0430\u0443\u0434\u0438\u043e\u0441\u0435\u0441\u0441\u0438\u0438", 2.5f);
            }
            m_forceRedraw = true;
            break;
        case HIT_SYS_PRIVACY_OPEN:
            ShellExecuteW(nullptr, L"open",
                          m_privacyCamActive ? L"ms-settings:privacy-webcam" : L"ms-settings:privacy-microphone",
                          nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case HIT_SYS_BATTERY_REFRESH:
            if (m_batteryPtr) m_batteryPtr->RequestRefresh();
            ShowSpeechBubble(L"\u041e\u0431\u043d\u043e\u0432\u043b\u044f\u044e \u0437\u0430\u0440\u044f\u0434...", 2.0f);
            break;
        case HIT_SYS_DND_30:  SetDndMinutes(30); break;
        case HIT_SYS_DND_60:  SetDndMinutes(60); break;
        case HIT_SYS_DND_120: SetDndMinutes(120); break;
        case HIT_SYS_DND_OFF: SetDndMinutes(0); break;
        case HIT_NOTCH_SETTINGS:
            m_pendingCmd.openSettings = true;
            break;
        case HIT_TIMER_PLUS1:
            m_stopwatchMode = false;
            m_pomodoroMinutes = ClampInt(m_pomodoroMinutes + 1, 1, 90);
            m_timerTotalSec = m_pomodoroMinutes * 60;
            if (!m_timerRunning) m_timerRemainSec = static_cast<float>(m_timerTotalSec);
            else m_timerRemainSec = ClampFloat(m_timerRemainSec + 60.0f, 5.0f, 5400.0f);
            m_pendingCmd.savePomodoro = true;
            m_pendingCmd.pomodoroMinutes = m_pomodoroMinutes;
            break;
        default:
            if (hit >= HIT_TIMER_PRESET_0 && hit <= HIT_TIMER_PRESET_3) {
                int idx = hit - HIT_TIMER_PRESET_0;
                m_stopwatchMode = false;
                m_pomodoroMinutes = kTimerPresetsMin[idx];
                m_timerTotalSec = m_pomodoroMinutes * 60;
                m_timerRemainSec = static_cast<float>(m_timerTotalSec);
                m_timerRunning = true;
                m_timerFinishTimer = 0.0f;
                m_pendingCmd.savePomodoro = true;
                m_pendingCmd.pomodoroMinutes = m_pomodoroMinutes;
            } else if (hit >= HIT_WEATHER_RESULT_0 && hit <= HIT_WEATHER_RESULT_4) {
                int idx = hit - HIT_WEATHER_RESULT_0;
                if (idx < m_citySearch.count) {
                    const auto& item = m_citySearch.items[idx];
                    if (m_weatherPtr) m_weatherPtr->SetCity(item.name, item.lat, item.lon);
                    m_pendingCmd.saveCity = true;
                    lstrcpynW(m_pendingCmd.cityName, item.name, 64);
                    m_pendingCmd.cityLat = item.lat;
                    m_pendingCmd.cityLon = item.lon;
                    m_citySearchMode = false;
                    SetSearchInputFocus(false);
                }
            } else if (hit >= HIT_WEATHER_PRESET_0 && hit <= HIT_WEATHER_PRESET_3) {
                int idx = hit - HIT_WEATHER_PRESET_0;
                if (m_weatherPtr) m_weatherPtr->SetCity(kQuickCities[idx].fullName, kQuickCities[idx].lat, kQuickCities[idx].lon);
                m_pendingCmd.saveCity = true;
                lstrcpynW(m_pendingCmd.cityName, kQuickCities[idx].fullName, 64);
                m_pendingCmd.cityLat = kQuickCities[idx].lat;
                m_pendingCmd.cityLon = kQuickCities[idx].lon;
                m_citySearchMode = false;
                SetSearchInputFocus(false);
            } else if (hit >= HIT_PIN_APP_0 && hit <= HIT_PIN_APP_7) {
                LaunchPinnedApp(hit - HIT_PIN_APP_0);
            } else if (hit >= HIT_T9_SUG_0 && hit <= HIT_T9_SUG_3) {
                ApplyT9Suggestion(hit - HIT_T9_SUG_0);
            } else if (hit >= HIT_NOTE_CHECK_0 && hit <= HIT_NOTE_CHECK_7) {
                int cIdx = hit - HIT_NOTE_CHECK_0;
                if (cIdx < m_checklistCount) {
                    int pos = m_checklistLineIdx[cIdx];
                    wchar_t* b = m_notes[m_activeNoteIdx].body;
                    int blen = lstrlenW(b);
                    if (pos + 2 < blen && b[pos] == L'[' && b[pos + 2] == L']') {
                        b[pos + 1] = (b[pos + 1] == L' ') ? L'x' : L' ';
                        SaveNotes();
                        if (b[pos + 1] == L'x') AddFriendshipXp(1);
                    }
                }
            } else if (hit >= HIT_CLIP_ITEM_0 && hit <= HIT_CLIP_ITEM_7) {
                int ci = hit - HIT_CLIP_ITEM_0;
                if (ci < m_clipCount) {
                    wchar_t* b = m_notes[m_activeNoteIdx].body;
                    InsertNoteTextAtCaret(b, 509, m_clips[ci], lstrlenW(m_clips[ci]));
                    m_clipViewMode = false;
                    SaveNotes();
                    ShowSpeechBubble(L"\u0412\u0441\u0442\u0430\u0432\u043b\u0435\u043d\u043e \u0438\u0437 \u0431\u0443\u0444\u0435\u0440\u0430!", 2.4f);
                }
            } else if (hit >= HIT_NOTE_TAB_0 && hit <= HIT_NOTE_TAB_11) {
                int idx = hit - HIT_NOTE_TAB_0;
                if (idx < m_noteCount) {
                    m_activeNoteIdx = idx;
                    m_noteCaret = lstrlenW(m_notes[m_activeNoteIdx].body);
                    ClearNoteSelection();
                    RefreshT9Suggestions();
                }
            } else if (hit == HIT_CLOSE_AREA) {
                m_expanded = false;
                m_citySearchMode = false;
                m_noteEditMode = false;
                SetSearchInputFocus(false);
            }
            break;
        }
        m_forceRedraw = true;
        return 0;
    }

    case WM_CHAR: {
        wchar_t ch = static_cast<wchar_t>(wParam);
        if (m_expanded && m_activeTab == IslandTab::Notes && m_noteEditMode) {
            wchar_t* body = m_notes[m_activeNoteIdx].body;
            if (ch == 0x7F) return 0; // Ctrl+Backspace handled in WM_KEYDOWN
            if (ch == L'\t') {
                if (m_t9Enabled && m_t9Sugs.count > 0) ApplyT9Suggestion(0);
                return 0;
            }
            ClampNoteCaret();
            if (ch == L'\b') {
                if (!DeleteNoteSelection(body) && m_noteCaret > 0) {
                    int len = lstrlenW(body);
                    memmove(body + m_noteCaret - 1, body + m_noteCaret, static_cast<size_t>(len - m_noteCaret + 1) * sizeof(wchar_t));
                    m_noteCaret--;
                }
                SaveNotes();
            } else if (ch == L'\r') {
                DeleteNoteSelection(body);
                if (m_t9Enabled) {
                    TryT9AutoCorrectAtCaret(body, 509);
                    int sStart = m_noteCaret;
                    while (sStart > 0 && body[sStart - 1] != L'\n' && body[sStart - 1] != L'.' &&
                           body[sStart - 1] != L'!' && body[sStart - 1] != L'?') --sStart;
                    if (m_noteCaret - sStart >= 4) {
                        bool hasSpace = false;
                        for (int k = sStart; k < m_noteCaret; ++k) if (body[k] == L' ') { hasSpace = true; break; }
                        wchar_t lastC = body[m_noteCaret - 1];
                        if (hasSpace && lastC != L'.' && lastC != L'!' && lastC != L'?' && lastC != L',') {
                            wchar_t tmpS[256] = {};
                            int sl = ClampInt(m_noteCaret - sStart, 0, 250);
                            memcpy(tmpS, body + sStart, static_cast<size_t>(sl) * sizeof(wchar_t));
                            tmpS[sl] = 0;
                            if (T9Engine::IsQuestionSentence(tmpS)) {
                                InsertNoteTextAtCaret(body, 509, L"?", 1);
                            }
                        }
                    }
                }
                InsertNoteTextAtCaret(body, 509, L"\n", 1);
                SaveNotes();
            } else if (ch >= 32) {
                DeleteNoteSelection(body);
                // Smart em-dash at caret: " - " -> " — "
                if (m_t9Enabled && ch == L' ' && m_noteCaret >= 2 &&
                    body[m_noteCaret - 1] == L'-' && body[m_noteCaret - 2] == L' ') {
                    body[m_noteCaret - 1] = L'\u2014';
                    InsertNoteTextAtCaret(body, 509, L" ", 1);
                    SaveNotes();
                    RefreshT9Suggestions();
                    m_animTime = 0.0f;
                    m_forceRedraw = true;
                    return 0;
                }
                // Double-space at caret -> auto sentence-end (. or ?) + space!
                if (m_t9Enabled && ch == L' ' && m_noteCaret >= 4 && body[m_noteCaret - 1] == L' ') {
                    int sStart = m_noteCaret - 1;
                    while (sStart > 0 && body[sStart - 1] != L'\n' && body[sStart - 1] != L'.' &&
                           body[sStart - 1] != L'!' && body[sStart - 1] != L'?') --sStart;
                    wchar_t prevC = body[m_noteCaret - 2];
                    if (m_noteCaret - 1 - sStart >= 2 && prevC != L'.' && prevC != L'!' && prevC != L'?' && prevC != L',') {
                        wchar_t tmpS[256] = {};
                        int sl = ClampInt((m_noteCaret - 1) - sStart, 0, 250);
                        memcpy(tmpS, body + sStart, static_cast<size_t>(sl) * sizeof(wchar_t));
                        tmpS[sl] = 0;
                        body[m_noteCaret - 1] = T9Engine::SentenceEndPunct(tmpS);
                        InsertNoteTextAtCaret(body, 509, L" ", 1);
                        SaveNotes();
                        RefreshT9Suggestions();
                        m_animTime = 0.0f;
                        m_forceRedraw = true;
                        return 0;
                    }
                }
                bool isBoundary = (ch == L' ' || ch == L',' || ch == L'.' || ch == L'!' || ch == L'?' || ch == L';' || ch == L':');
                if (m_t9Enabled && isBoundary) {
                    TryT9AutoCorrectAtCaret(body, 509);
                }
                wchar_t outCh = ch;
                if (m_t9Enabled && iswalpha(ch) && m_noteCaret >= 2) {
                    int p = m_noteCaret;
                    while (p > 0 && body[p - 1] == L' ') --p;
                    if (p > 0 && (body[p - 1] == L'.' || body[p - 1] == L'!' || body[p - 1] == L'?')) {
                        outCh = static_cast<wchar_t>(towupper(ch));
                    }
                }
                InsertNoteTextAtCaret(body, 509, &outCh, 1);
                SaveNotes();
            }
            m_animTime = 0.0f;
            RefreshT9Suggestions();
            m_forceRedraw = true;
            return 0;
        }
        if (m_expanded && m_activeTab == IslandTab::Weather && m_citySearchMode) {
            if (ch == L'\t') {
                if (m_t9Enabled && m_t9Sugs.count > 0) ApplyT9Suggestion(0);
                return 0;
            }
            int len = lstrlenW(m_searchQuery);
            if (ch == L'\b') {
                if (len > 0) {
                    m_searchQuery[len - 1] = 0;
                    m_lastSearchInputMs = GetTickCount64();
                    m_searchPendingSend = true;
                }
            } else if (ch == L'\r') {
                if (m_t9Enabled) TryT9AutoCorrectBuffer(m_searchQuery, 45);
                if (m_weatherPtr && lstrlenW(m_searchQuery) >= 2) {
                    m_weatherPtr->RequestCitySearch(m_searchQuery);
                    m_searchPendingSend = false;
                }
            } else if (ch >= 32 && len < 44) {
                if (m_t9Enabled && ch == L' ') {
                    TryT9AutoCorrectBuffer(m_searchQuery, 45);
                    len = lstrlenW(m_searchQuery);
                }
                if (len < 44) {
                    m_searchQuery[len] = ch;
                    m_searchQuery[len + 1] = 0;
                }
                m_lastSearchInputMs = GetTickCount64();
                m_searchPendingSend = true;
            }
            RefreshT9Suggestions();
            m_forceRedraw = true;
        }
        return 0;
    }

    case WM_KILLFOCUS:
    case WM_ACTIVATE:
        if (msg == WM_KILLFOCUS || (msg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE)) {
            if (m_expanded) {
                m_expanded = false;
                m_citySearchMode = false;
                m_noteEditMode = false;
                SetSearchInputFocus(false);
                m_forceRedraw = true;
            }
        }
        return 0;

    case WM_KEYDOWN: {
        bool ctrl = (GetKeyState(VK_CONTROL) < 0);
        bool shift = (GetKeyState(VK_SHIFT) < 0);
        if (wParam == VK_ESCAPE && m_expanded) {
            if (m_noteEditMode) {
                m_noteEditMode = false;
                ClearNoteSelection();
                SetSearchInputFocus(false);
            } else if (m_citySearchMode) {
                m_citySearchMode = false;
                SetSearchInputFocus(false);
            } else {
                m_expanded = false;
            }
            m_forceRedraw = true;
        } else if (m_expanded && m_activeTab == IslandTab::Notes && m_noteEditMode) {
            wchar_t* body = m_notes[m_activeNoteIdx].body;
            int len = lstrlenW(body);
            ClampNoteCaret();
            if (wParam == 'A' && ctrl) {
                if (len > 0) {
                    m_noteSelStart = 0;
                    m_noteSelEnd = len;
                    m_noteCaret = len;
                }
                m_forceRedraw = true;
            } else if (wParam == VK_LEFT) {
                if (!shift && HasNoteSelection()) {
                    int lo = m_noteSelStart < m_noteSelEnd ? m_noteSelStart : m_noteSelEnd;
                    MoveNoteCaret(lo, false);
                } else {
                    MoveNoteCaret(ctrl ? NoteWordLeft(body, m_noteCaret) : (m_noteCaret - 1), shift);
                }
            } else if (wParam == VK_RIGHT) {
                if (!shift && HasNoteSelection()) {
                    int hi = m_noteSelStart > m_noteSelEnd ? m_noteSelStart : m_noteSelEnd;
                    MoveNoteCaret(hi, false);
                } else {
                    MoveNoteCaret(ctrl ? NoteWordRight(body, m_noteCaret) : (m_noteCaret + 1), shift);
                }
            } else if (wParam == VK_UP) {
                MoveNoteCaret(NoteLineMove(body, m_noteCaret, -1), shift);
            } else if (wParam == VK_DOWN) {
                MoveNoteCaret(NoteLineMove(body, m_noteCaret, 1), shift);
            } else if (wParam == VK_HOME) {
                int target = 0;
                if (!ctrl) {
                    target = m_noteCaret;
                    while (target > 0 && body[target - 1] != L'\n') --target;
                }
                MoveNoteCaret(target, shift);
            } else if (wParam == VK_END) {
                int target = len;
                if (!ctrl) {
                    target = m_noteCaret;
                    while (target < len && body[target] != L'\n') ++target;
                }
                MoveNoteCaret(target, shift);
            } else if (wParam == VK_DELETE) {
                if (!DeleteNoteSelection(body)) {
                    if (ctrl) {
                        int endW = NoteWordRight(body, m_noteCaret);
                        if (endW > m_noteCaret) {
                            memmove(body + m_noteCaret, body + endW, static_cast<size_t>(len - endW + 1) * sizeof(wchar_t));
                        }
                    } else if (m_noteCaret < len) {
                        memmove(body + m_noteCaret, body + m_noteCaret + 1, static_cast<size_t>(len - m_noteCaret) * sizeof(wchar_t));
                    }
                }
                SaveNotes();
                RefreshT9Suggestions();
                m_forceRedraw = true;
            } else if (wParam == VK_BACK && ctrl) {
                if (!DeleteNoteSelection(body)) {
                    int ws = NoteWordLeft(body, m_noteCaret);
                    if (ws < m_noteCaret) {
                        memmove(body + ws, body + m_noteCaret, static_cast<size_t>(len - m_noteCaret + 1) * sizeof(wchar_t));
                        m_noteCaret = ws;
                    }
                }
                SaveNotes();
                RefreshT9Suggestions();
                m_forceRedraw = true;
            } else if (wParam == 'V' && ctrl) {
                if (OpenClipboard(hwnd)) {
                    HANDLE hClip = GetClipboardData(CF_UNICODETEXT);
                    if (hClip) {
                        const wchar_t* pTxt = static_cast<const wchar_t*>(GlobalLock(hClip));
                        if (pTxt) {
                            DeleteNoteSelection(body);
                            wchar_t clean[512] = {};
                            int cl = 0;
                            for (int i = 0; pTxt[i] && cl < 508; ++i) {
                                if (pTxt[i] == L'\r') continue;
                                clean[cl++] = pTxt[i];
                            }
                            InsertNoteTextAtCaret(body, 509, clean, cl);
                            GlobalUnlock(hClip);
                            SaveNotes();
                            RefreshT9Suggestions();
                            m_forceRedraw = true;
                        }
                    }
                    CloseClipboard();
                }
            } else if ((wParam == 'C' || wParam == 'X') && ctrl) {
                if (OpenClipboard(hwnd)) {
                    EmptyClipboard();
                    int lo = 0, hi = len;
                    if (HasNoteSelection()) {
                        lo = m_noteSelStart < m_noteSelEnd ? m_noteSelStart : m_noteSelEnd;
                        hi = m_noteSelStart > m_noteSelEnd ? m_noteSelStart : m_noteSelEnd;
                    }
                    int cpLen = hi - lo;
                    size_t bytes = static_cast<size_t>(cpLen + 1) * sizeof(wchar_t);
                    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
                    if (hg) {
                        wchar_t* dst = static_cast<wchar_t*>(GlobalLock(hg));
                        if (dst) { memcpy(dst, body + lo, static_cast<size_t>(cpLen) * sizeof(wchar_t)); dst[cpLen] = 0; GlobalUnlock(hg); }
                        SetClipboardData(CF_UNICODETEXT, hg);
                    }
                    CloseClipboard();
                }
                if (wParam == 'X') {
                    if (HasNoteSelection()) DeleteNoteSelection(body);
                    else { body[0] = 0; m_noteCaret = 0; }
                    SaveNotes();
                    RefreshT9Suggestions();
                    m_forceRedraw = true;
                }
            }
        } else if (m_expanded && m_activeTab == IslandTab::Notes &&
                   wParam == 'C' && ctrl) {
            if (OpenClipboard(hwnd)) {
                EmptyClipboard();
                const wchar_t* txt = m_notes[m_activeNoteIdx].body;
                size_t bytes = (lstrlenW(txt) + 1) * sizeof(wchar_t);
                HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
                if (hg) {
                    void* dst = GlobalLock(hg);
                    if (dst) { memcpy(dst, txt, bytes); GlobalUnlock(hg); }
                    SetClipboardData(CF_UNICODETEXT, hg);
                }
                CloseClipboard();
            }
        } else if (m_expanded && m_activeTab == IslandTab::Weather && m_citySearchMode &&
                   wParam == 'V' && ctrl) {
            if (OpenClipboard(hwnd)) {
                HANDLE hClip = GetClipboardData(CF_UNICODETEXT);
                if (hClip) {
                    const wchar_t* pTxt = static_cast<const wchar_t*>(GlobalLock(hClip));
                    if (pTxt) {
                        lstrcpynW(m_searchQuery, pTxt, 45);
                        GlobalUnlock(hClip);
                        for (int i = 0; m_searchQuery[i]; ++i) {
                            if (m_searchQuery[i] == L'\r' || m_searchQuery[i] == L'\n') { m_searchQuery[i] = 0; break; }
                        }
                        if (m_weatherPtr && lstrlenW(m_searchQuery) >= 2) {
                            m_weatherPtr->RequestCitySearch(m_searchQuery);
                            m_searchPendingSend = false;
                        }
                        m_forceRedraw = true;
                    }
                }
                CloseClipboard();
            }
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

const TextCacheEntry* DynamicIsland::GetOrRenderText(int fontIdx, const wchar_t* text) {
    if (!m_ssHdc || !m_ssPixels || !text || !text[0] || fontIdx < 0 || fontIdx >= 4 || !m_fonts3x[fontIdx]) {
        return nullptr;
    }
    uint64_t h = HashStringWithFont(fontIdx, text);
    uint32_t tick = ++m_cacheCounter;

    int freeIdx = -1;
    int oldestIdx = 0;
    uint32_t oldestTick = 0xFFFFFFFFu;
    for (int i = 0; i < kTextCacheCap; ++i) {
        if (m_textCache[i].valid && m_textCache[i].hash == h) {
            m_textCache[i].lastUsedTick = tick;
            return &m_textCache[i];
        }
        if (!m_textCache[i].valid && freeIdx < 0) freeIdx = i;
        if (m_textCache[i].valid && m_textCache[i].lastUsedTick < oldestTick) {
            oldestTick = m_textCache[i].lastUsedTick;
            oldestIdx = i;
        }
    }

    int slot = freeIdx >= 0 ? freeIdx : oldestIdx;
    TextCacheEntry& e = m_textCache[slot];
    HANDLE heap = GetProcessHeap();
    if (e.alpha) { HeapFree(heap, 0, e.alpha); e.alpha = nullptr; }
    e.valid = false;

    int len = lstrlenW(text);
    SelectObject(m_ssHdc, m_fonts3x[fontIdx]);
    SIZE sz3x = {};
    if (!GetTextExtentPoint32W(m_ssHdc, text, len, &sz3x) || sz3x.cx <= 0 || sz3x.cy <= 0) {
        return nullptr;
    }

    int clearW = sz3x.cx + 12;
    int clearH = sz3x.cy + 6;
    if (clearW > m_ssW) clearW = m_ssW;
    if (clearH > m_ssH) clearH = m_ssH;

    for (int y = 0; y < clearH; ++y) {
        memset(m_ssPixels + static_cast<size_t>(y) * m_ssW, 0, static_cast<size_t>(clearW) * 4);
    }

    SetBkMode(m_ssHdc, TRANSPARENT);
    SetTextColor(m_ssHdc, RGB(255, 255, 255));
    ExtTextOutW(m_ssHdc, 3, 0, 0, nullptr, text, static_cast<UINT>(len), nullptr);

    int outW = (clearW + 2) / 3;
    int outH = (clearH + 2) / 3;
    e.alpha = static_cast<uint8_t*>(HeapAlloc(heap, HEAP_ZERO_MEMORY, static_cast<SIZE_T>(outW) * outH));
    if (!e.alpha) return nullptr;

    for (int oy = 0; oy < outH; ++oy) {
        int syBase = oy * 3;
        for (int ox = 0; ox < outW; ++ox) {
            int sxBase = ox * 3;
            uint32_t sum = 0;
            for (int dy = 0; dy < 3; ++dy) {
                int sy = syBase + dy;
                if (sy >= clearH) continue;
                const uint32_t* srow = m_ssPixels + static_cast<size_t>(sy) * m_ssW;
                for (int dx = 0; dx < 3; ++dx) {
                    int sx = sxBase + dx;
                    if (sx < clearW) sum += (srow[sx] >> 8) & 0xFFu;
                }
            }
            uint32_t a = (sum * 282u) / (9u * 255u);
            e.alpha[oy * outW + ox] = static_cast<uint8_t>(a > 255u ? 255u : a);
        }
    }

    e.hash = h;
    e.lastUsedTick = tick;
    e.width = static_cast<int16_t>(outW);
    e.height = static_cast<int16_t>(outH);
    e.valid = true;
    return &e;
}

int DynamicIsland::MeasureTextWidth(int fontIdx, const wchar_t* text) {
    const TextCacheEntry* e = GetOrRenderText(fontIdx, text);
    return e ? e->width : 0;
}

void DynamicIsland::BlendPixel(int x, int y, uint32_t premul) {
    if (x < 0 || x >= m_canvasW || y < 0 || y >= m_canvasH) return;
    uint32_t& dst = m_pixels[static_cast<size_t>(y) * m_canvasW + x];
    dst = BlendSrcOver(dst, premul);
}

void DynamicIsland::DrawTextStr(int fontIdx, float x, float y, const wchar_t* text,
                                uint8_t r, uint8_t g, uint8_t b, uint8_t a,
                                int maxClipW, int minScreenX, int minScreenY, int maxScreenY) {
    if (!m_pixels || a == 0) return;
    const TextCacheEntry* e = GetOrRenderText(fontIdx, text);
    if (!e || !e->alpha) return;

    int ix0 = static_cast<int>(roundf(x));
    int iy0 = static_cast<int>(roundf(y));
    int drawW = (maxClipW > 0 && e->width > maxClipW) ? maxClipW : e->width;
    int colStart = 0;
    if (minScreenX >= 0 && ix0 < minScreenX) {
        colStart = minScreenX - ix0;
    }
    if (colStart >= drawW) return;

    for (int row = 0; row < e->height; ++row) {
        int py = iy0 + row;
        if (py < 0 || py >= m_canvasH) continue;
        if (minScreenY >= 0 && py < minScreenY) continue;
        if (maxScreenY >= 0 && py >= maxScreenY) break;

        uint32_t vFade = 255u;
        if (minScreenY >= 0 && py - minScreenY < 4) {
            vFade = (vFade * static_cast<uint32_t>(py - minScreenY + 1)) / 5u;
        }
        if (maxScreenY >= 0 && maxScreenY - 1 - py < 4) {
            vFade = (vFade * static_cast<uint32_t>(maxScreenY - py)) / 5u;
        }

        const uint8_t* srcRow = e->alpha + row * e->width;
        for (int col = colStart; col < drawW; ++col) {
            uint8_t ga = srcRow[col];
            if (ga < 4) continue;
            if (vFade < 255u) ga = static_cast<uint8_t>(Div255(static_cast<uint32_t>(ga) * vFade));
            if (minScreenX >= 0 && colStart > 0 && col < colStart + 10) {
                ga = static_cast<uint8_t>((static_cast<uint32_t>(ga) * (col - colStart)) / 10u);
            }
            if (maxClipW > 0 && e->width > maxClipW && col > drawW - 12) {
                ga = static_cast<uint8_t>((static_cast<uint32_t>(ga) * (drawW - col)) / 12u);
            }
            int px = ix0 + col;
            if (px < 0 || px >= m_canvasW) continue;
            if (py + 1 < m_canvasH && (maxScreenY < 0 || py + 1 < maxScreenY)) {
                uint8_t sa = static_cast<uint8_t>(Div255(static_cast<uint32_t>(ga) * a) / 5u);
                if (sa > 3) BlendPixel(px, py + 1, static_cast<uint32_t>(sa) << 24);
            }
            uint8_t pa = static_cast<uint8_t>(Div255(static_cast<uint32_t>(ga) * a));
            BlendPixel(px, py, PackPremulARGB(pa, r, g, b));
        }
    }
}

float DynamicIsland::MeasurePrefixPx(int fontIdx, const wchar_t* text, int charCount) {
    if (!m_ssHdc || !text || fontIdx < 0 || fontIdx >= 4 || !m_fonts3x[fontIdx] || charCount <= 0) {
        return 1.0f;
    }
    SelectObject(m_ssHdc, m_fonts3x[fontIdx]);
    SIZE sz = {};
    if (!GetTextExtentPoint32W(m_ssHdc, text, charCount, &sz)) return 1.0f;
    return (static_cast<float>(sz.cx) + 3.0f) / 3.0f;
}

void DynamicIsland::ComputeLineWordSpans(int lineIdx, int fontIdx) {
    if (lineIdx < 0 || lineIdx >= m_lyricCount) {
        m_wordSpanCount = 0;
        m_cachedWordLineIdx = -99;
        return;
    }
    if (m_cachedWordLineIdx == lineIdx && m_cachedWordFontIdx == fontIdx && m_cachedWordVer == m_lyricsVer) {
        return;
    }
    m_cachedWordLineIdx = lineIdx;
    m_cachedWordFontIdx = fontIdx;
    m_cachedWordVer = m_lyricsVer;
    m_wordSpanCount = 0;

    const LrcLine& line = m_lyrics[lineIdx];
    const wchar_t* text = line.text;
    int len = lstrlenW(text);
    if (len <= 0) return;

    // Precompute true per-character spans ("побуквенно") so glow glides across each letter smoothly
    m_charCount = 0;
    float cTotalW = 0.0f;
    float cWeights[kMaxCharSpans] = {};
    int charLimit = len < kMaxCharSpans ? len : kMaxCharSpans;
    float prevPx = 0.0f;
    for (int ci = 0; ci < charLimit; ++ci) {
        float nextPx = MeasurePrefixPx(fontIdx, text, ci + 1);
        m_charX0[ci] = prevPx;
        m_charX1[ci] = nextPx > prevPx ? nextPx : (prevPx + 1.0f);
        prevPx = nextPx;
        wchar_t ch = text[ci];
        float cw = (ch == L' ' || ch == L'\t') ? 0.18f
                 : (ch == L',' || ch == L'.' || ch == L'!' || ch == L'?' || ch == L';' || ch == L':' || ch == L'\u2014') ? 1.55f
                 : 1.0f;
        cWeights[ci] = cw;
        cTotalW += cw;
        m_charCount++;
    }
    if (m_charCount > 0 && cTotalW > 0.0f) {
        float cAcc = 0.0f;
        for (int ci = 0; ci < m_charCount; ++ci) {
            m_charT0[ci] = cAcc / cTotalW;
            cAcc += cWeights[ci];
            m_charT1[ci] = cAcc / cTotalW;
        }
    }

    float weights[kMaxWordSpans] = {};
    float totalW = 0.0f;
    int i = 0;
    while (i < len) {
        while (i < len && (text[i] == L' ' || text[i] == L'\t')) ++i;
        if (i >= len) break;
        int c0 = i;
        while (i < len && text[i] != L' ' && text[i] != L'\t') ++i;
        int c1 = i;

        if (m_wordSpanCount < kMaxWordSpans) {
            WordSpan& ws = m_wordSpans[m_wordSpanCount];
            ws.x0 = (c0 < m_charCount) ? m_charX0[c0] : MeasurePrefixPx(fontIdx, text, c0);
            ws.x1 = ((c1 - 1) < m_charCount ? m_charX1[c1 - 1] : MeasurePrefixPx(fontIdx, text, c1)) + 0.6f;
            ws.relStartMs = -1;
            ws.relEndMs = -1;
            wchar_t lastCh = text[c1 - 1];
            bool punct = (lastCh == L',' || lastCh == L'.' || lastCh == L'!' ||
                          lastCh == L'?' || lastCh == L';' || lastCh == L':' || lastCh == L'\u2014');
            float w = 1.6f + static_cast<float>(c1 - c0) + (punct ? 1.3f : 0.0f);
            weights[m_wordSpanCount] = w;
            totalW += w;
            ++m_wordSpanCount;
        } else {
            WordSpan& last = m_wordSpans[kMaxWordSpans - 1];
            last.x1 = ((c1 - 1) < m_charCount ? m_charX1[c1 - 1] : MeasurePrefixPx(fontIdx, text, c1)) + 0.6f;
            weights[kMaxWordSpans - 1] += static_cast<float>(c1 - c0);
            totalW += static_cast<float>(c1 - c0);
        }
    }

    if (m_wordSpanCount <= 0 || totalW <= 0.0f) return;

    float acc = 0.0f;
    for (int w = 0; w < m_wordSpanCount; ++w) {
        m_wordSpans[w].t0Frac = acc / totalW;
        acc += weights[w];
        m_wordSpans[w].t1Frac = acc / totalW;
    }

    // Apply optional enhanced-LRC per-word timestamps if parsed
    if (line.wordTagCount > 0) {
        int tagIdx = 0;
        int prevC = 0;
        for (int w = 0; w < m_wordSpanCount; ++w) {
            while (tagIdx + 1 < line.wordTagCount &&
                   static_cast<int>(line.wordTagCharPos[tagIdx + 1]) <= prevC + 2) {
                ++tagIdx;
            }
            m_wordSpans[w].relStartMs = line.wordTagRelMs[tagIdx];
            if (tagIdx + 1 < line.wordTagCount) {
                m_wordSpans[w].relEndMs = line.wordTagRelMs[tagIdx + 1];
            }
            while (prevC < len && (text[prevC] == L' ' || text[prevC] == L'\t')) ++prevC;
            while (prevC < len && text[prevC] != L' ' && text[prevC] != L'\t') ++prevC;
        }
    }
}

void DynamicIsland::ComputeGlowState(int lineIdx, int64_t livePosMs,
                                     float* outGlowX, float* outWord0, float* outWord1) const {
    *outGlowX = 1e5f;
    *outWord0 = 0.0f;
    *outWord1 = 0.0f;
    if (lineIdx < 0 || lineIdx >= m_lyricCount || m_wordSpanCount <= 0) return;

    const LrcLine& line = m_lyrics[lineIdx];
    int64_t tLine = line.timeMs;
    int64_t nextT = (lineIdx + 1 < m_lyricCount) ? m_lyrics[lineIdx + 1].timeMs
                                               : (m_durMs > tLine ? m_durMs : tLine + 4200);
    int64_t gapMs = nextT - tLine;
    int nonSpace = 0;
    for (int i = 0; line.text[i]; ++i) {
        if (line.text[i] != L' ' && line.text[i] != L'\t') ++nonSpace;
    }
    int64_t estMs = ClampInt(260 + nonSpace * 66, 700, 6200);
    int64_t minHold = (gapMs * 72) / 100;
    int64_t maxHold = (gapMs * 90) / 100;
    int64_t singMs = (gapMs <= 3400)
        ? ((gapMs * 88) / 100)
        : ClampInt(static_cast<int>(estMs), static_cast<int>(minHold), static_cast<int>(maxHold));
    if (singMs < 550) singMs = 550;

    int64_t relMs = (livePosMs + m_lyricOffsetMs) - tLine;
    if (relMs <= 0) {
        *outGlowX = (m_charCount > 0 ? m_charX0[0] : m_wordSpans[0].x0) - 1.5f * m_dpiScale;
        *outWord0 = m_wordSpans[0].x0;
        *outWord1 = m_wordSpans[0].x1;
        return;
    }

    if (line.wordTagCount > 0) {
        for (int w = 0; w < m_wordSpanCount; ++w) {
            int64_t ws = m_wordSpans[w].relStartMs >= 0 ? m_wordSpans[w].relStartMs : 0;
            int64_t we = m_wordSpans[w].relEndMs > ws ? m_wordSpans[w].relEndMs : singMs;
            if (relMs <= we || w == m_wordSpanCount - 1) {
                float u = ClampFloat(static_cast<float>(relMs - ws) /
                                     static_cast<float>((we - ws) > 60 ? (we - ws) : 60), 0.0f, 1.0f);
                float xEnd = (w == m_wordSpanCount - 1) ? (m_wordSpans[w].x1 + 2.5f * m_dpiScale) : m_wordSpans[w].x1;
                *outGlowX = m_wordSpans[w].x0 + (xEnd - m_wordSpans[w].x0) * u;
                if (relMs <= we + 180) {
                    *outWord0 = m_wordSpans[w].x0;
                    *outWord1 = m_wordSpans[w].x1;
                }
                return;
            }
        }
    }

    // Use beat/vocal-paced norm when synced to this active line, strictly locked within +-8% of elapsed line time
    float rawNorm = ClampFloat(static_cast<float>(relMs) / static_cast<float>(singMs), 0.0f, 1.0f);
    float normT = rawNorm;
    if (m_vocalLineIdx == lineIdx) {
        normT = ClampFloat(m_vocalLineNorm, rawNorm - 0.07f, rawNorm + 0.07f);
        normT = ClampFloat(normT, 0.0f, 1.0f);
    }

    if (normT >= 1.0f && rawNorm >= 1.0f) {
        const WordSpan& last = m_wordSpans[m_wordSpanCount - 1];
        *outGlowX = last.x1 + 24.0f * m_dpiScale;
        return;
    }

    // Find active word span for gentle word highlight + interpolate smoothly letter-by-letter ("побуквенно")!
    for (int w = 0; w < m_wordSpanCount; ++w) {
        const WordSpan& ws = m_wordSpans[w];
        if (normT <= ws.t1Frac || w == m_wordSpanCount - 1) {
            *outWord0 = ws.x0;
            *outWord1 = ws.x1;
            break;
        }
    }

    if (m_charCount > 0) {
        for (int ci = 0; ci < m_charCount; ++ci) {
            if (normT <= m_charT1[ci] || ci == m_charCount - 1) {
                float span = m_charT1[ci] - m_charT0[ci];
                float u = ClampFloat((normT - m_charT0[ci]) / (span > 0.002f ? span : 0.002f), 0.0f, 1.0f);
                float cx1 = (ci == m_charCount - 1) ? (m_charX1[ci] + 2.5f * m_dpiScale) : m_charX1[ci];
                *outGlowX = m_charX0[ci] + (cx1 - m_charX0[ci]) * u;
                return;
            }
        }
    }

    const WordSpan& last = m_wordSpans[m_wordSpanCount - 1];
    *outGlowX = m_wordSpans[0].x0 + (last.x1 - m_wordSpans[0].x0) * normT;
}

void DynamicIsland::DrawKaraokeGlowLine(int fontIdx, float x, float y, const wchar_t* text,
                                        float glowX, float activeW0, float activeW1,
                                        uint8_t alpha, int maxClipW, int minScreenX, int minScreenY, int maxScreenY) {
    if (!m_pixels || alpha < 4) return;
    const TextCacheEntry* e = GetOrRenderText(fontIdx, text);
    if (!e || !e->alpha) return;

    int ix0 = static_cast<int>(roundf(x));
    int iy0 = static_cast<int>(roundf(y));
    int drawW = (maxClipW > 0 && e->width > maxClipW) ? maxClipW : e->width;
    int colStart = 0;
    if (minScreenX >= 0 && ix0 < minScreenX) {
        colStart = minScreenX - ix0;
    }
    if (colStart >= drawW) return;

    float s = m_dpiScale;
    uint8_t glowR = static_cast<uint8_t>(ClampFloat(130.0f + 85.0f * FastCos(m_iridPhase * 0.72f), 80.0f, 255.0f));
    uint8_t glowG = static_cast<uint8_t>(ClampFloat(208.0f + 40.0f * FastCos(m_iridPhase * 0.72f + 1.85f), 145.0f, 255.0f));
    uint8_t glowB = 255;
    if (m_adaptiveCoverGlass && m_hasMedia && m_hasCover) {
        float mix = 0.5f + 0.5f * FastCos(m_iridPhase * 0.7f);
        float cR = m_coverAccRGB[0] * (1.0f - mix) + m_coverAltRGB[0] * mix;
        float cG = m_coverAccRGB[1] * (1.0f - mix) + m_coverAltRGB[1] * mix;
        float cB = m_coverAccRGB[2] * (1.0f - mix) + m_coverAltRGB[2] * mix;
        glowR = static_cast<uint8_t>(glowR * 0.25f + cR * 0.75f);
        glowG = static_cast<uint8_t>(glowG * 0.25f + cG * 0.75f);
        glowB = static_cast<uint8_t>(glowB * 0.25f + cB * 0.75f);
    }

    // Pass 1: Soft optical aurora bloom around currently sung word & wavefront
    bool hasHalo = (glowX < static_cast<float>(e->width) + 22.0f * s);
    if (hasHalo) {
        float haloSpanMin = glowX - 24.0f * s;
        float haloSpanMax = glowX + 16.0f * s;
        if (activeW1 > activeW0) {
            if (activeW0 - 5.0f * s < haloSpanMin) haloSpanMin = activeW0 - 5.0f * s;
            if (activeW1 + 6.0f * s > haloSpanMax) haloSpanMax = activeW1 + 6.0f * s;
        }
        int hc0 = ClampInt(static_cast<int>(floorf(haloSpanMin)), colStart, drawW);
        int hc1 = ClampInt(static_cast<int>(ceilf(haloSpanMax)), colStart, drawW);
        float invSigma2 = 1.0f / (2.0f * (16.5f * s) * (16.5f * s));
        static const int kOffX[13] = { -2, 0, 2, -1, 1, -2, 0, 2, -1, 1, -2, 0, 2 };
        static const int kOffY[13] = { -2,-2,-2, -1,-1,  0, 0, 0,  1, 1,  2, 2, 2 };

        for (int row = -2; row < e->height + 2; ++row) {
            int py = iy0 + row;
            if (py < 0 || py >= m_canvasH) continue;
            if (minScreenY >= 0 && py < minScreenY) continue;
            if (maxScreenY >= 0 && py >= maxScreenY) break;

            for (int col = hc0; col < hc1; ++col) {
                int px = ix0 + col;
                if (px < 0 || px >= m_canvasW) continue;

                float dW = static_cast<float>(col) - glowX;
                float waveBell = expf(-(dW * dW) * invSigma2);
                float inWord = 0.0f;
                if (activeW1 > activeW0) {
                    float dWord = (col < activeW0) ? (activeW0 - col) : ((col > activeW1) ? (col - activeW1) : 0.0f);
                    inWord = ClampFloat(1.0f - dWord / (5.0f * s), 0.0f, 1.0f);
                }
                float haloAmt = ClampFloat(waveBell * 0.85f + inWord * 0.45f, 0.0f, 1.0f);
                if (haloAmt < 0.04f) continue;

                uint32_t sumA = 0;
                for (int k = 0; k < 13; ++k) {
                    int sx = col + kOffX[k], sy = row + kOffY[k];
                    if (sx >= 0 && sx < e->width && sy >= 0 && sy < e->height) {
                        uint32_t v = e->alpha[sy * e->width + sx];
                        sumA += (k == 6) ? (v * 2u) : v;
                    }
                }
                uint32_t avgA = sumA / 14u;
                if (avgA < 6u) continue;

                float fade = 1.0f;
                if (minScreenX >= 0 && colStart > 0 && col < colStart + 10) {
                    fade *= static_cast<float>(col - colStart) / 10.0f;
                }
                if (maxClipW > 0 && e->width > maxClipW && col > drawW - 12) {
                    fade *= static_cast<float>(drawW - col) / 12.0f;
                }
                uint8_t outHaloA = static_cast<uint8_t>(ClampFloat(
                    static_cast<float>(avgA) * haloAmt * 0.62f * (static_cast<float>(alpha) / 255.0f) * fade,
                    0.0f, 138.0f));
                if (outHaloA > 2) {
                    BlendPixel(px, py, PackPremulARGB(outHaloA, glowR, glowG, glowB));
                }
            }
        }
    }

    // Pass 2: Crisp letter-by-letter ("побуквенно") sweeping glow fill + subtle pulse on active letter/word
    float edgeW = 4.2f * s;
    float halfEdge = edgeW * 0.45f;
    float invPulseSigma2 = 1.0f / (2.0f * (9.5f * s) * (9.5f * s));

    for (int row = 0; row < e->height; ++row) {
        const uint8_t* srcRow = e->alpha + row * e->width;
        for (int col = colStart; col < drawW; ++col) {
            uint8_t ga = srcRow[col];
            if (ga < 4) continue;

            if (minScreenX >= 0 && colStart > 0 && col < colStart + 10) {
                ga = static_cast<uint8_t>((static_cast<uint32_t>(ga) * (col - colStart)) / 10u);
            }
            if (maxClipW > 0 && e->width > maxClipW && col > drawW - 12) {
                ga = static_cast<uint8_t>((static_cast<uint32_t>(ga) * (drawW - col)) / 12u);
            }

            float fcol = static_cast<float>(col);
            float lit = ClampFloat((glowX - fcol + halfEdge) / edgeW, 0.0f, 1.0f);
            lit = lit * lit * (3.0f - 2.0f * lit);

            float dW = fcol - glowX;
            float waveBell = expf(-(dW * dW) * invPulseSigma2);
            float inWord = 0.0f;
            if (activeW1 > activeW0) {
                float dWord = (fcol < activeW0) ? (activeW0 - fcol) : ((fcol > activeW1) ? (fcol - activeW1) : 0.0f);
                inWord = ClampFloat(1.0f - dWord / (2.2f * s), 0.0f, 1.0f);
            }

            int lift = static_cast<int>(roundf(-1.15f * s * inWord * (0.4f + 0.6f * waveBell)));
            int py = iy0 + row + lift;
            if (py < 0 || py >= m_canvasH) continue;
            if (minScreenY >= 0 && py < minScreenY) continue;
            if (maxScreenY >= 0 && py >= maxScreenY) continue;

            uint32_t vFade = 255u;
            if (minScreenY >= 0 && py - minScreenY < 4) vFade = (vFade * static_cast<uint32_t>(py - minScreenY + 1)) / 5u;
            if (maxScreenY >= 0 && maxScreenY - 1 - py < 4) vFade = (vFade * static_cast<uint32_t>(maxScreenY - py)) / 5u;
            if (vFade < 255u) ga = static_cast<uint8_t>(Div255(static_cast<uint32_t>(ga) * vFade));

            int px = ix0 + col;
            if (px < 0 || px >= m_canvasW) continue;

            float effLit = ClampFloat(lit + inWord * 0.35f, 0.0f, 1.0f);
            float aMul = 0.56f + 0.44f * effLit;
            float hot = ClampFloat(waveBell * 0.72f + inWord * 0.38f, 0.0f, 1.0f);

            uint8_t baseR = static_cast<uint8_t>(158.0f + (250.0f - 158.0f) * effLit);
            uint8_t baseG = static_cast<uint8_t>(186.0f + (253.0f - 186.0f) * effLit);
            uint8_t baseB = static_cast<uint8_t>(220.0f + (255.0f - 220.0f) * effLit);

            uint8_t fr = static_cast<uint8_t>(baseR + (glowR - baseR) * (hot * 0.42f));
            uint8_t fg = static_cast<uint8_t>(baseG + (glowG - baseG) * (hot * 0.42f));
            uint8_t fb = static_cast<uint8_t>(baseB + (glowB - baseB) * (hot * 0.42f));

            uint8_t pa = static_cast<uint8_t>(ClampFloat(static_cast<float>(Div255(static_cast<uint32_t>(ga) * alpha)) * aMul, 0.0f, 255.0f));
            if (py + 1 < m_canvasH && (maxScreenY < 0 || py + 1 < maxScreenY)) {
                uint8_t sa = static_cast<uint8_t>(pa / 5u);
                if (sa > 3) BlendPixel(px, py + 1, static_cast<uint32_t>(sa) << 24);
            }
            BlendPixel(px, py, PackPremulARGB(pa, fr, fg, fb));
        }
    }
}

void DynamicIsland::FillAACircle(float cx, float cy, float r, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) {
    int x0 = ClampInt(static_cast<int>(floorf(cx - r - 1.0f)), 0, m_canvasW);
    int y0 = ClampInt(static_cast<int>(floorf(cy - r - 1.0f)), 0, m_canvasH);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + r + 1.0f)), 0, m_canvasW);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + r + 1.0f)), 0, m_canvasH);
    float rOut2 = (r + 0.55f) * (r + 0.55f);
    float rIn = r - 0.55f;
    float rIn2 = rIn > 0.0f ? rIn * rIn : -1.0f;
    uint32_t solid = PackPremulARGB(a, rC, gC, bC);

    for (int y = y0; y < y1; ++y) {
        float dy = (y + 0.5f) - cy;
        float dy2 = dy * dy;
        for (int x = x0; x < x1; ++x) {
            float dx = (x + 0.5f) - cx;
            float d2 = dx * dx + dy2;
            if (d2 >= rOut2) continue;
            if (d2 <= rIn2) {
                BlendPixel(x, y, solid);
            } else {
                float cov = ClampFloat(r + 0.55f - sqrtf(d2), 0.0f, 1.0f);
                if (cov > 0.01f) {
                    BlendPixel(x, y, PackPremulARGB(static_cast<uint8_t>(Div255(static_cast<uint32_t>(a) * static_cast<uint8_t>(cov * 255.0f))), rC, gC, bC));
                }
            }
        }
    }
}

void DynamicIsland::DrawAACapsule(float x0, float y0, float x1, float y1, float halfThick,
                                  uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) {
    float minX = (x0 < x1 ? x0 : x1) - halfThick - 1.0f;
    float maxX = (x0 > x1 ? x0 : x1) + halfThick + 1.0f;
    float minY = (y0 < y1 ? y0 : y1) - halfThick - 1.0f;
    float maxY = (y0 > y1 ? y0 : y1) + halfThick + 1.0f;
    int ix0 = ClampInt(static_cast<int>(floorf(minX)), 0, m_canvasW);
    int iy0 = ClampInt(static_cast<int>(floorf(minY)), 0, m_canvasH);
    int ix1 = ClampInt(static_cast<int>(ceilf(maxX)), 0, m_canvasW);
    int iy1 = ClampInt(static_cast<int>(ceilf(maxY)), 0, m_canvasH);
    float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;

    for (int y = iy0; y < iy1; ++y) {
        for (int x = ix0; x < ix1; ++x) {
            float px = x + 0.5f, py = y + 0.5f;
            float t = len2 > 1e-5f ? ClampFloat(((px - x0) * dx + (py - y0) * dy) / len2, 0.0f, 1.0f) : 0.0f;
            float ex = px - (x0 + dx * t), ey = py - (y0 + dy * t);
            float cov = ClampFloat(halfThick + 0.5f - sqrtf(ex * ex + ey * ey), 0.0f, 1.0f);
            if (cov > 0.01f) {
                BlendPixel(x, y, PackPremulARGB(static_cast<uint8_t>(Div255(static_cast<uint32_t>(a) * static_cast<uint8_t>(cov * 255.0f))), rC, gC, bC));
            }
        }
    }
}

void DynamicIsland::FillAARoundRect(float x0, float y0, float x1, float y1, float rad,
                                    uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) {
    int ix0 = ClampInt(static_cast<int>(floorf(x0 - 1.0f)), 0, m_canvasW);
    int iy0 = ClampInt(static_cast<int>(floorf(y0 - 1.0f)), 0, m_canvasH);
    int ix1 = ClampInt(static_cast<int>(ceilf(x1 + 1.0f)), 0, m_canvasW);
    int iy1 = ClampInt(static_cast<int>(ceilf(y1 + 1.0f)), 0, m_canvasH);
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    float hw = (x1 - x0) * 0.5f, hh = (y1 - y0) * 0.5f;

    for (int y = iy0; y < iy1; ++y) {
        for (int x = ix0; x < ix1; ++x) {
            float d = RoundedBoxSdf(x + 0.5f - cx, y + 0.5f - cy, hw, hh, rad);
            if (d > 0.5f) continue;
            float cov = ClampFloat(0.5f - d, 0.0f, 1.0f);
            BlendPixel(x, y, PackPremulARGB(static_cast<uint8_t>(Div255(static_cast<uint32_t>(a) * static_cast<uint8_t>(cov * 255.0f))), rC, gC, bC));
        }
    }
}

void DynamicIsland::FillTriangle(float x0, float y0, float x1, float y1, float x2, float y2,
                                 uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) {
    float minX = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
    float maxX = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
    float minY = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
    float maxY = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
    int ix0 = ClampInt(static_cast<int>(floorf(minX)), 0, m_canvasW);
    int iy0 = ClampInt(static_cast<int>(floorf(minY)), 0, m_canvasH);
    int ix1 = ClampInt(static_cast<int>(ceilf(maxX)), 0, m_canvasW);
    int iy1 = ClampInt(static_cast<int>(ceilf(maxY)), 0, m_canvasH);
    auto edge = [](float ax, float ay, float bx, float by, float px, float py) {
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
    };
    float area = edge(x0, y0, x1, y1, x2, y2);
    if (fabsf(area) < 1e-4f) return;
    float sign = area > 0.0f ? 1.0f : -1.0f;
    uint32_t col = PackPremulARGB(a, rC, gC, bC);
    for (int y = iy0; y < iy1; ++y) {
        for (int x = ix0; x < ix1; ++x) {
            float px = x + 0.5f, py = y + 0.5f;
            if (edge(x0, y0, x1, y1, px, py) * sign >= 0.0f &&
                edge(x1, y1, x2, y2, px, py) * sign >= 0.0f &&
                edge(x2, y2, x0, y0, px, py) * sign >= 0.0f) {
                BlendPixel(x, y, col);
            }
        }
    }
}

void DynamicIsland::DrawIcon28(const uint32_t* src28x28, float x0, float y0, float size, uint8_t alpha) {
    if (!src28x28 || size <= 2.0f) return;
    int ix0 = ClampInt(static_cast<int>(floorf(x0)), 0, m_canvasW);
    int iy0 = ClampInt(static_cast<int>(floorf(y0)), 0, m_canvasH);
    int ix1 = ClampInt(static_cast<int>(ceilf(x0 + size)), 0, m_canvasW);
    int iy1 = ClampInt(static_cast<int>(ceilf(y0 + size)), 0, m_canvasH);
    for (int y = iy0; y < iy1; ++y) {
        int sy = ClampInt(static_cast<int>(((y + 0.5f - y0) / size) * 28.0f), 0, 27);
        for (int x = ix0; x < ix1; ++x) {
            int sx = ClampInt(static_cast<int>(((x + 0.5f - x0) / size) * 28.0f), 0, 27);
            uint32_t p = src28x28[sy * 28 + sx];
            uint32_t sa = (p >> 24) & 0xFFu;
            if (sa == 0) continue;
            if (alpha < 255) {
                uint32_t a = Div255(sa * alpha);
                uint32_t r = Div255(((p >> 16) & 0xFFu) * alpha);
                uint32_t g = Div255(((p >> 8) & 0xFFu) * alpha);
                uint32_t b = Div255((p & 0xFFu) * alpha);
                p = (a << 24) | (r << 16) | (g << 8) | b;
            }
            BlendPixel(x, y, p);
        }
    }
}

void DynamicIsland::DrawBatteryGlyph(float x, float y, float w, float h, int pct, uint8_t alpha) {
    uint8_t br, bg, bb;
    GetBatteryColor(pct, br, bg, bb);
    FillAARoundRect(x, y, x + w, y + h, 2.2f * m_dpiScale, static_cast<uint8_t>(alpha * 0.32f), 220, 234, 250);
    FillAARoundRect(x + w, y + h * 0.28f, x + w + 2.0f * m_dpiScale, y + h * 0.72f, 0.8f * m_dpiScale,
                    static_cast<uint8_t>(alpha * 0.55f), 220, 234, 250);
    float innerW = (w - 3.0f * m_dpiScale) * ClampFloat(pct / 100.0f, 0.0f, 1.0f);
    if (innerW > 1.0f) {
        FillAARoundRect(x + 1.5f * m_dpiScale, y + 1.5f * m_dpiScale, x + 1.5f * m_dpiScale + innerW,
                        y + h - 1.5f * m_dpiScale, 1.2f * m_dpiScale, alpha, br, bg, bb);
    }
}

void DynamicIsland::DrawMultilineText(float x, float y, float maxW, float maxH, const wchar_t* text,
                                      uint8_t r, uint8_t g, uint8_t b, uint8_t alpha, bool showCaret) {
    float lineH = 16.5f * m_dpiScale;
    float curY = y;
    int textLen = text ? lstrlenW(text) : 0;
    int caretIdx = ClampInt(m_noteCaret, 0, textLen);
    bool hasSel = HasNoteSelection();
    int selLo = hasSel ? (m_noteSelStart < m_noteSelEnd ? m_noteSelStart : m_noteSelEnd) : -1;
    int selHi = hasSel ? (m_noteSelStart > m_noteSelEnd ? m_noteSelStart : m_noteSelEnd) : -1;
    if (hasSel) {
        selLo = ClampInt(selLo, 0, textLen);
        selHi = ClampInt(selHi, 0, textLen);
    }

    float caretX = x, caretY = y;
    bool caretPlaced = false;

    wchar_t lineBuf[128] = {};
    int lLen = 0;
    int lineStartIdx = 0;

    auto measurePrefixW = [&](const wchar_t* line, int count) -> float {
        if (count <= 0) return 0.0f;
        wchar_t tmp[128] = {};
        if (count > 126) count = 126;
        memcpy(tmp, line, static_cast<size_t>(count) * sizeof(wchar_t));
        tmp[count] = 0;
        return static_cast<float>(MeasureTextWidth(2, tmp));
    };

    auto flushLine = [&](int lineEndIdx) {
        if (curY + lineH > y + maxH) return;
        lineBuf[lLen] = 0;

        if (hasSel && selHi > lineStartIdx && selLo < lineEndIdx) {
            int s0 = (selLo > lineStartIdx ? selLo : lineStartIdx) - lineStartIdx;
            int s1 = (selHi < lineEndIdx ? selHi : lineEndIdx) - lineStartIdx;
            if (s0 < 0) s0 = 0;
            if (s1 > lLen) s1 = lLen;
            if (s1 > s0) {
                float sx0 = x + measurePrefixW(lineBuf, s0);
                float sx1 = x + measurePrefixW(lineBuf, s1);
                FillAARoundRect(sx0 - 1.0f * m_dpiScale, curY + 0.5f * m_dpiScale,
                                sx1 + 1.0f * m_dpiScale, curY + 14.5f * m_dpiScale,
                                3.0f * m_dpiScale, static_cast<uint8_t>(alpha * 0.42f), 78, 178, 255);
            }
        }

        if (lLen > 0) {
            DrawTextStr(2, x, curY, lineBuf, r, g, b, alpha, static_cast<int>(maxW));
        }

        if (!caretPlaced && caretIdx >= lineStartIdx && caretIdx <= lineEndIdx) {
            int cOff = caretIdx - lineStartIdx;
            if (cOff > lLen) cOff = lLen;
            caretX = x + measurePrefixW(lineBuf, cOff);
            caretY = curY;
            caretPlaced = true;
        }

        curY += lineH;
        lLen = 0;
    };

    for (int i = 0; i < textLen; ++i) {
        wchar_t ch = text[i];
        if (ch == L'\n') {
            flushLine(i);
            lineStartIdx = i + 1;
            continue;
        }
        if (lLen < 120) {
            lineBuf[lLen++] = ch;
            lineBuf[lLen] = 0;
            if (static_cast<float>(MeasureTextWidth(2, lineBuf)) > maxW && lLen > 1) {
                int split = lLen - 1;
                while (split > 0 && lineBuf[split] != L' ') --split;
                if (split > 0) {
                    wchar_t tail[128] = {};
                    int tLen = lLen - split - 1;
                    memcpy(tail, lineBuf + split + 1, static_cast<size_t>(tLen) * sizeof(wchar_t));
                    int newStart = lineStartIdx + split + 1;
                    lLen = split;
                    flushLine(lineStartIdx + split);
                    lineStartIdx = newStart;
                    memcpy(lineBuf, tail, static_cast<size_t>(tLen) * sizeof(wchar_t));
                    lLen = tLen;
                } else {
                    wchar_t carry = lineBuf[lLen - 1];
                    int newStart = lineStartIdx + lLen - 1;
                    lLen--;
                    flushLine(newStart);
                    lineStartIdx = newStart;
                    lineBuf[lLen++] = carry;
                }
            }
        }
    }
    flushLine(textLen);
    if (!caretPlaced) {
        caretX = x;
        caretY = (curY > y) ? (curY - lineH) : y;
    }
    if (showCaret && ((m_animTime * 2.0f) - floorf(m_animTime * 2.0f)) < 0.55f) {
        float cx = ClampFloat(caretX + 0.5f * m_dpiScale, x, x + maxW - 1.0f);
        if (caretY + 13.0f * m_dpiScale <= y + maxH) {
            DrawAACapsule(cx, caretY + 1.5f * m_dpiScale, cx, caretY + 13.5f * m_dpiScale,
                          0.85f * m_dpiScale, alpha, 140, 232, 255);
        }
    }
}

void DynamicIsland::DrawRoundedCover(const uint32_t* src56x56, float x0, float y0, float size, float rad, uint8_t alpha) {
    if (!src56x56 || size <= 2.0f) return;
    int ix0 = ClampInt(static_cast<int>(floorf(x0)), 0, m_canvasW);
    int iy0 = ClampInt(static_cast<int>(floorf(y0)), 0, m_canvasH);
    int ix1 = ClampInt(static_cast<int>(ceilf(x0 + size)), 0, m_canvasW);
    int iy1 = ClampInt(static_cast<int>(ceilf(y0 + size)), 0, m_canvasH);
    float cx = x0 + size * 0.5f, cy = y0 + size * 0.5f, hs = size * 0.5f;

    for (int y = iy0; y < iy1; ++y) {
        int sy = ClampInt(static_cast<int>(((y + 0.5f - y0) / size) * kCoverSize), 0, kCoverSize - 1);
        for (int x = ix0; x < ix1; ++x) {
            float d = RoundedBoxSdf(x + 0.5f - cx, y + 0.5f - cy, hs, hs, rad);
            if (d > 0.5f) continue;
            float cov = ClampFloat(0.5f - d, 0.0f, 1.0f);
            int sx = ClampInt(static_cast<int>(((x + 0.5f - x0) / size) * kCoverSize), 0, kCoverSize - 1);
            uint32_t p = src56x56[sy * kCoverSize + sx];
            uint32_t sa = Div255(((p >> 24) & 0xFFu) * static_cast<uint32_t>(cov * alpha));
            uint32_t sr = Div255(((p >> 16) & 0xFFu) * static_cast<uint32_t>(cov * alpha));
            uint32_t sg = Div255(((p >>  8) & 0xFFu) * static_cast<uint32_t>(cov * alpha));
            uint32_t sb = Div255(( p        & 0xFFu) * static_cast<uint32_t>(cov * alpha));
            BlendPixel(x, y, (sa << 24) | (sr << 16) | (sg << 8) | sb);
        }
    }
}

void DynamicIsland::DrawVinylCover(const uint32_t* src56x56, float cx, float cy, float rad, float angleRad, uint8_t alpha) {
    if (rad <= 3.0f) return;
    int x0 = ClampInt(static_cast<int>(floorf(cx - rad - 1.0f)), 0, m_canvasW);
    int y0 = ClampInt(static_cast<int>(floorf(cy - rad - 1.0f)), 0, m_canvasH);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + rad + 1.0f)), 0, m_canvasW);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + rad + 1.0f)), 0, m_canvasH);
    float ca = cosf(-angleRad), sa = sinf(-angleRad);
    float labelR = rad * 0.48f;
    float spindleR = rad * 0.11f;

    for (int y = y0; y < y1; ++y) {
        float dy = (y + 0.5f) - cy;
        for (int x = x0; x < x1; ++x) {
            float dx = (x + 0.5f) - cx;
            float d = sqrtf(dx * dx + dy * dy);
            if (d > rad + 0.6f) continue;
            float cov = ClampFloat(rad + 0.5f - d, 0.0f, 1.0f);
            if (d < spindleR) {
                uint8_t holeA = static_cast<uint8_t>(cov * alpha * 0.55f);
                BlendPixel(x, y, PackPremulARGB(holeA, 18, 22, 32));
                continue;
            }
            if (src56x56 && d <= labelR) {
                float u = (dx * ca - dy * sa) / (labelR * 2.0f) + 0.5f;
                float v = (dx * sa + dy * ca) / (labelR * 2.0f) + 0.5f;
                int sx = ClampInt(static_cast<int>(u * kCoverSize), 0, kCoverSize - 1);
                int sy = ClampInt(static_cast<int>(v * kCoverSize), 0, kCoverSize - 1);
                uint32_t p = src56x56[sy * kCoverSize + sx];
                uint8_t pa = static_cast<uint8_t>(Div255(((p >> 24) & 0xFFu) * static_cast<uint32_t>(cov * alpha)));
                uint8_t pr = static_cast<uint8_t>(Div255(((p >> 16) & 0xFFu) * static_cast<uint32_t>(cov * alpha)));
                uint8_t pg = static_cast<uint8_t>(Div255(((p >>  8) & 0xFFu) * static_cast<uint32_t>(cov * alpha)));
                uint8_t pb = static_cast<uint8_t>(Div255(( p        & 0xFFu) * static_cast<uint32_t>(cov * alpha)));
                BlendPixel(x, y, (static_cast<uint32_t>(pa) << 24) | (static_cast<uint32_t>(pr) << 16) | (static_cast<uint32_t>(pg) << 8) | pb);
            } else {
                // Dark vinyl disc with circular groove rings + angled gleam
                float ring = 0.5f + 0.5f * FastSin(d * 2.4f);
                float glint = fabsf(dx + dy * 0.5f) / (d + 1.0f);
                float spec = ClampFloat(1.0f - glint * 1.4f, 0.0f, 1.0f);
                uint8_t lum = static_cast<uint8_t>(20.0f + ring * 12.0f + spec * 44.0f);
                uint8_t va = static_cast<uint8_t>(cov * alpha * 0.96f);
                BlendPixel(x, y, PackPremulARGB(va, lum, lum + 2, lum + 8));
            }
        }
    }
}

void DynamicIsland::DrawTimerArc(float cx, float cy, float rad, float frac, uint8_t alpha) {
    float cFrac = ClampFloat(frac, 0.0f, 1.0f);
    int segs = 28;
    float startA = -1.5707963f;
    float prevX = cx + cosf(startA) * rad, prevY = cy + sinf(startA) * rad;
    int maxSeg = static_cast<int>(ceilf(cFrac * segs));
    if (maxSeg < 1) return;
    for (int i = 1; i <= maxSeg; ++i) {
        float t = static_cast<float>(i) / segs;
        if (t > cFrac) t = cFrac;
        float a = startA + t * 6.2831853f;
        float nx = cx + cosf(a) * rad, ny = cy + sinf(a) * rad;
        DrawAACapsule(prevX, prevY, nx, ny, 0.85f * m_dpiScale, alpha, 98, 232, 255);
        prevX = nx; prevY = ny;
    }
}

void DynamicIsland::DrawWeatherIcon(int code, float cx, float cy, float size, uint8_t alpha) {
    float u = size * 0.1f;
    bool sunny = (code == 0 || code == 1);
    bool cloudy = (code >= 1 && code <= 48);
    bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82);
    bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
    bool storm = (code >= 95);

    if (sunny) {
        float sx = (code == 1) ? cx - 1.5f * u : cx;
        float sy = (code == 1) ? cy - 1.2f * u : cy;
        FillAACircle(sx, sy, 2.7f * u, alpha, 255, 206, 62);
        if (code == 0) {
            for (int r = 0; r < 8; ++r) {
                float a = r * 0.785398f;
                DrawAACapsule(sx + cosf(a) * 3.5f * u, sy + sinf(a) * 3.5f * u,
                              sx + cosf(a) * 4.5f * u, sy + sinf(a) * 4.5f * u,
                              0.55f * u, alpha, 255, 224, 96);
            }
        }
    }
    if (cloudy || rain || snow || storm) {
        float yOff = (rain || snow || storm) ? -0.8f * u : 0.4f * u;
        uint8_t cr = storm ? 160 : 230, cg = storm ? 172 : 240, cb = storm ? 196 : 255;
        FillAACircle(cx - 2.0f * u, cy + yOff, 2.2f * u, alpha, cr, cg, cb);
        FillAACircle(cx + 0.5f * u, cy - 1.1f * u + yOff, 2.6f * u, alpha, cr, cg, cb);
        FillAACircle(cx + 2.4f * u, cy + 0.3f * u + yOff, 1.9f * u, alpha, cr, cg, cb);
        FillAARoundRect(cx - 3.6f * u, cy + yOff, cx + 3.6f * u, cy + 2.2f * u + yOff, 1.1f * u, alpha, cr, cg, cb);
    }
    if (rain) {
        DrawAACapsule(cx - 1.8f * u, cy + 2.6f * u, cx - 2.4f * u, cy + 4.2f * u, 0.5f * u, alpha, 92, 198, 255);
        DrawAACapsule(cx + 0.4f * u, cy + 2.6f * u, cx - 0.2f * u, cy + 4.2f * u, 0.5f * u, alpha, 92, 198, 255);
        DrawAACapsule(cx + 2.4f * u, cy + 2.6f * u, cx + 1.8f * u, cy + 4.2f * u, 0.5f * u, alpha, 92, 198, 255);
    } else if (snow) {
        FillAACircle(cx - 2.0f * u, cy + 3.4f * u, 0.7f * u, alpha, 240, 248, 255);
        FillAACircle(cx + 0.4f * u, cy + 3.8f * u, 0.7f * u, alpha, 240, 248, 255);
        FillAACircle(cx + 2.5f * u, cy + 3.3f * u, 0.7f * u, alpha, 240, 248, 255);
    } else if (storm) {
        FillTriangle(cx + 0.4f * u, cy + 1.5f * u, cx - 1.0f * u, cy + 3.4f * u, cx + 0.5f * u, cy + 3.4f * u, alpha, 255, 218, 66);
        FillTriangle(cx + 0.2f * u, cy + 3.2f * u, cx + 1.5f * u, cy + 3.2f * u, cx - 0.6f * u, cy + 5.0f * u, alpha, 255, 218, 66);
    }
}

void DynamicIsland::UpdateCursorPull(float dt, float cx, float cy, float hw, float hh, float rad) {
    POINT pt = {};
    float targetPull = 0.0f;
    float targetDropX = cx, targetDropY = cy;
    float targetShiftX = 0.0f, targetShiftY = 0.0f;
    float targetLookX = 0.0f, targetLookY = 0.0f;

    if (GetCursorPos(&pt)) {
        if (!m_hasGlobalCursor) {
            m_lastGlobalCursor = pt;
            m_hasGlobalCursor = true;
        } else if (abs(pt.x - m_lastGlobalCursor.x) > 2 || abs(pt.y - m_lastGlobalCursor.y) > 2) {
            m_lastGlobalCursor = pt;
            m_chibiEngine.NotifyUserActivity();
        }
        float mx = static_cast<float>(pt.x - m_wndLeft);
        float my = static_cast<float>(pt.y - m_wndTop);
        float rx = mx - cx, ry = my - cy;
        float dEdge = RoundedBoxSdf(rx, ry, hw, hh, rad);
        float reach = 58.0f * m_dpiScale;

        float gazeDist = sqrtf(rx * rx + ry * ry);
        m_nearCursor = (gazeDist < 125.0f * m_dpiScale);
        if (gazeDist < 200.0f * m_dpiScale && gazeDist > 1.0f) {
            float gazeAmt = 1.0f - gazeDist / (200.0f * m_dpiScale);
            targetLookX = (rx / gazeDist) * 1.45f * m_dpiScale * gazeAmt;
            targetLookY = (ry / gazeDist) * 1.10f * m_dpiScale * gazeAmt;
        }

        if (dEdge < reach && dEdge > -18.0f * m_dpiScale) {
            float prox = dEdge > 0.0f
                ? ClampFloat(1.0f - dEdge / reach, 0.0f, 1.0f)
                : ClampFloat(1.0f + dEdge / (18.0f * m_dpiScale), 0.25f, 1.0f);
            prox = prox * prox * (3.0f - 2.0f * prox);
            targetPull = prox;

            float bx = ClampFloat(rx, -(hw - rad), hw - rad);
            float by = ClampFloat(ry, -(hh - rad), hh - rad);
            float ux = rx - bx, uy = ry - by;
            float uLen = sqrtf(ux * ux + uy * uy);
            if (uLen > 1e-4f) { ux /= uLen; uy /= uLen; }
            else { ux = 0.0f; uy = ry < 0.0f ? -1.0f : 1.0f; }

            float pullStretch = (dEdge > 0.0f ? 13.5f : 6.0f) * m_dpiScale * prox;
            targetDropX = cx + bx + ux * (rad * 0.72f + pullStretch);
            targetDropY = cy + by + uy * (rad * 0.72f + pullStretch);
            targetShiftX = ux * 2.2f * m_dpiScale * prox;
            targetShiftY = uy * 1.8f * m_dpiScale * prox;
        }
    }

    float follow = 1.0f - expf(-dt * 18.0f);
    m_pullAmt += (targetPull - m_pullAmt) * follow;
    if (m_pullAmt < 0.005f && targetPull == 0.0f) m_pullAmt = 0.0f;

    if (targetPull > 0.01f) {
        m_dropX += (targetDropX - m_dropX) * follow;
        m_dropY += (targetDropY - m_dropY) * follow;
    } else if (m_pullAmt > 0.005f) {
        m_dropX += (cx - m_dropX) * follow;
        m_dropY += (cy - m_dropY) * follow;
    } else {
        m_dropX = cx;
        m_dropY = cy;
    }
    m_shiftX += (targetShiftX - m_shiftX) * follow;
    m_shiftY += (targetShiftY - m_shiftY) * follow;
    m_lookX  += (targetLookX - m_lookX) * follow;
    m_lookY  += (targetLookY - m_lookY) * follow;
}

void DynamicIsland::FillRoundedGlass(float cx, float cy, float hw, float hh, float rad,
                                     const AudioTelemetry& audio, float timeSec, float hoverT) {
    float s = m_dpiScale;
    bool hasPull = m_pullAmt > 0.01f;
    float dropRad = 9.0f * s * m_pullAmt;
    float smoothK = 20.0f * s * m_pullAmt;

    float minX = cx - hw, maxX = cx + hw;
    float minY = cy - hh, maxY = cy + hh;
    if (hasPull) {
        float padDrop = dropRad + smoothK * 0.5f;
        if (m_dropX - padDrop < minX) minX = m_dropX - padDrop;
        if (m_dropX + padDrop > maxX) maxX = m_dropX + padDrop;
        if (m_dropY - padDrop < minY) minY = m_dropY - padDrop;
        if (m_dropY + padDrop > maxY) maxY = m_dropY + padDrop;
    }

    if (m_notchMode) {
        // Silky-smooth continuous Signed Distance Field (SDF) DekStyle Notch!
        // Zero jagged pixels: exact 256-level AA on exterior, concave ears, body->rim blend, AND outer glow halo!
        // 10 independent body styles (m_notchStyle 0..9)
        static const uint8_t kBodyTop[10][3] = {
            {  0,  0,  0 }, // 0 Pitch Black (OLED)
            { 20, 21, 27 }, // 1 Obsidian satin
            { 24, 25, 31 }, // 2 Carbon weave
            { 14, 28, 48 }, // 3 Winter Frost
            { 42, 18, 36 }, // 4 Spring Sakura
            { 14, 38, 28 }, // 5 Summer Meadow
            { 44, 22, 14 }, // 6 Autumn Maple
            { 30, 14, 52 }, // 7 Synthwave
            { 12, 22, 42 }, // 8 Deep Navy
            { 28, 16, 18 }  // 9 Volcanic ember
        };
        static const uint8_t kBodyBot[10][3] = {
            {  0,  0,  0 },
            { 10, 11, 15 },
            { 16, 17, 21 },
            {  8, 16, 28 },
            { 22, 10, 20 },
            {  8, 22, 18 },
            { 24, 12,  8 },
            { 14,  8, 28 },
            {  6, 12, 24 },
            { 14,  8, 10 }
        };
        int bs = ClampInt(m_notchStyle, 0, 9);
        int rs = ClampInt(m_notchRimStyle, 0, 9);
        bool hasRim = (rs != 0);
        float audioPulse = (m_notchAudioGlow && audio.active)
            ? ClampFloat(0.25f + audio.bass * 0.75f + audio.mid * 0.3f, 0.0f, 1.0f) : 0.0f;
        bool hasGlow = (rs == 3 || rs == 4 || rs == 5 || rs == 7 || rs == 8 || rs == 9);
        float glowPad = hasGlow ? ((m_expanded ? 8.0f : 7.0f) * s) : (2.0f * s);
        float earR = (m_notchEarStyle == 3) ? 0.0f
                   : (m_notchEarStyle == 0 ? (m_expanded ? 16.0f : 12.0f)
                   : (m_notchEarStyle == 2 ? (m_expanded ? 6.0f  : 5.0f)
                                           : (m_expanded ? 12.0f : 9.0f))) * s;
        float botR = (m_notchCornerStyle == 0 ? (m_expanded ? 28.0f : hh)
                    : (m_notchCornerStyle == 2 ? (m_expanded ? 10.0f : 7.0f)
                                               : (m_expanded ? 22.0f : 14.0f))) * s;
        if (botR > hh) botR = hh;
        float botY = cy + hh;
        float invBotY = (botY > 1.0f) ? (1.0f / botY) : 0.0f;
        float rimW = (rs == 1) ? (1.1f * s) : (1.55f * s);
        if (rs == 5 && audioPulse > 0.05f) rimW += audioPulse * 0.55f * s;

        int ox0 = ClampInt(static_cast<int>(floorf(cx - hw - earR - glowPad)), 0, m_canvasW - 1);
        int ox1 = ClampInt(static_cast<int>(ceilf (cx + hw + earR + glowPad)), 0, m_canvasW - 1);
        int oy1 = ClampInt(static_cast<int>(ceilf (botY + glowPad)), 0, m_canvasH - 1);

        // Season rim accent colors cached once per frame
        uint8_t seaR = 110, seaG = 224, seaB = 255;
        if (rs == 6) {
            uint8_t tbR, tbG, tbB, taR, taG, taB, tlR, tlG, tlB, trR, trG, trB;
            GetEffectiveThemeColors(tbR, tbG, tbB, taR, taG, taB, tlR, tlG, tlB, trR, trG, trB);
            seaR = taR; seaG = taG; seaB = taB;
        }

        // Exact continuous SDF of the notch silhouette (d < 0 inside, d > 0 outside)
        auto notchSdf = [&](float ax, float y) -> float {
            if (earR > 0.5f && y < earR && ax >= hw - 0.001f) {
                float dx = (hw + earR) - ax;
                float dy = earR - y;
                return earR - sqrtf(dx * dx + dy * dy);
            }
            float qx = ax - (hw - botR);
            float qy = y - (botY - botR);
            float ox = qx > 0.0f ? qx : 0.0f;
            float oy = qy > 0.0f ? qy : 0.0f;
            float outside = sqrtf(ox * ox + oy * oy);
            float inside = (qx > qy ? qx : qy);
            if (inside > 0.0f) inside = 0.0f;
            return outside + inside - botR;
        };

        auto rimColorAt = [&](float px, float y, float& rr, float& rg, float& rb) {
            float u = (px / (hw > 1.0f ? hw : 1.0f)) * 0.5f + 0.5f;
            float v = ClampFloat(y * invBotY, 0.0f, 1.0f);
            switch (rs) {
            case 1: rr = 78.0f; rg = 82.0f; rb = 96.0f; break; // Graphite hairline
            case 2: { // Chrome silver gradient
                float sh = 148.0f + 98.0f * (1.0f - v) * (0.6f + 0.4f * FastSin(u * 3.14159f + timeSec * 0.7f));
                rr = sh; rg = sh + 4.0f; rb = sh + 12.0f; break;
            }
            case 3: { // Aurora flowing rainbow-teal-violet
                float ph = u * 4.2f + v * 1.4f - timeSec * 1.6f;
                rr = 98.0f + 122.0f * (0.5f + 0.5f * FastSin(ph));
                rg = 198.0f + 54.0f * (0.5f + 0.5f * FastSin(ph + 2.1f));
                rb = 212.0f + 42.0f * (0.5f + 0.5f * FastSin(ph + 4.2f));
                break;
            }
            case 4: { // Neon cyan <-> magenta
                float p = 0.5f + 0.5f * FastSin(u * 3.2f + timeSec * 2.1f);
                rr = 64.0f + 188.0f * p;
                rg = 236.0f - 148.0f * p;
                rb = 255.0f;
                break;
            }
            case 5: { // Audio reactive glow
                float p = 0.5f + 0.5f * FastSin(u * 4.0f + timeSec * 3.2f);
                float lift = 0.45f + 0.55f * audioPulse;
                rr = (92.0f + 150.0f * p) * lift;
                rg = (210.0f - 70.0f * p) * lift;
                rb = 255.0f * lift;
                break;
            }
            case 6: rr = seaR; rg = seaG; rb = seaB; break; // Season accent
            case 7: { // Gold luxury shimmer
                float gl = 0.72f + 0.28f * FastSin(u * 5.0f - timeSec * 1.3f);
                rr = 255.0f * gl; rg = 204.0f * gl; rb = 96.0f * gl; break;
            }
            case 8: rr = 255.0f; rg = 64.0f; rb = 92.0f; break; // Crimson glow
            default: rr = 72.0f; rg = 248.0f; rb = 148.0f; break; // Matrix lime
            }
        };

        // Soft top-edge specular frost sheen for Winter style (bs==3)
        float bTR = kBodyTop[bs][0], bTG = kBodyTop[bs][1], bTB = kBodyTop[bs][2];
        float bBR = kBodyBot[bs][0], bBG = kBodyBot[bs][1], bBB = kBodyBot[bs][2];

        for (int y = 0; y <= oy1; ++y) {
            uint32_t* row = m_pixels + static_cast<size_t>(y) * m_canvasW;
            float fy = static_cast<float>(y) + 0.5f;
            float vy = ClampFloat(fy * invBotY, 0.0f, 1.0f);
            float baseR = bTR + (bBR - bTR) * vy;
            float baseG = bTG + (bBG - bTG) * vy;
            float baseB = bTB + (bBB - bTB) * vy;

            for (int x = ox0; x <= ox1; ++x) {
                float px = (static_cast<float>(x) + 0.5f) - cx;
                float ax = fabsf(px);
                if (y >= static_cast<int>(ceilf(earR + glowPad)) && ax > hw + glowPad) continue;

                float d = notchSdf(ax, fy);
                if (d > glowPad) continue;

                if (d >= 0.5f) {
                    // Exterior soft anti-aliased glow halo only!
                    if (hasGlow) {
                        float glowStr = (rs == 5) ? (0.14f + 0.36f * audioPulse) : 0.24f;
                        float ga = expf(-d * (0.48f / s)) * glowStr;
                        if (ga > 0.01f) {
                            float rr, rg, rb;
                            rimColorAt(px, fy, rr, rg, rb);
                            uint8_t a8 = static_cast<uint8_t>(ClampFloat(ga * 255.0f, 0.0f, 255.0f));
                            row[x] = BlendSrcOver(row[x], PackPremulARGB(a8,
                                static_cast<uint8_t>(ClampFloat(rr, 0.0f, 255.0f)),
                                static_cast<uint8_t>(ClampFloat(rg, 0.0f, 255.0f)),
                                static_cast<uint8_t>(ClampFloat(rb, 0.0f, 255.0f))));
                        }
                    }
                    continue;
                }

                // Interior body color (with crisp subtle textures for Carbon / Winter / Sakura / Volcanic)
                float cr = baseR, cg = baseG, cb = baseB;
                if (bs == 2 && (((x + y) & 3) == 0)) { cr += 4.5f; cg += 4.5f; cb += 5.5f; }
                else if (bs == 3 && vy > 0.78f) {
                    float fz = (vy - 0.78f) / 0.22f;
                    cr += 18.0f * fz; cg += 28.0f * fz; cb += 42.0f * fz;
                } else if (bs == 4 && vy < 0.35f) {
                    float sp = 1.0f - vy / 0.35f;
                    cr += 18.0f * sp; cg += 6.0f * sp; cb += 14.0f * sp;
                } else if (bs == 9) {
                    float em = ClampFloat(1.0f - fabsf(px) / (hw + 1.0f), 0.0f, 1.0f) * vy;
                    cr += 28.0f * em; cg += 6.0f * em;
                }
                if (hasRim) {
                    // Smooth 1.0px AA blend from body into rim outline — zero jagged steps!
                    float rimT = ClampFloat((rimW - (-d)) + 0.5f, 0.0f, 1.0f);
                    if (rimT > 0.004f) {
                        float rr, rg, rb;
                        rimColorAt(px, fy, rr, rg, rb);
                        cr += (rr - cr) * rimT;
                        cg += (rg - cg) * rimT;
                        cb += (rb - cb) * rimT;
                    }
                }
                uint8_t cov = static_cast<uint8_t>(ClampFloat((0.5f - d) * 255.0f, 0.0f, 255.0f));
                uint8_t r8 = static_cast<uint8_t>(ClampFloat(cr, 0.0f, 255.0f));
                uint8_t g8 = static_cast<uint8_t>(ClampFloat(cg, 0.0f, 255.0f));
                uint8_t b8 = static_cast<uint8_t>(ClampFloat(cb, 0.0f, 255.0f));
                if (cov == 255) {
                    row[x] = 0xFF000000u | (static_cast<uint32_t>(r8) << 16) | (static_cast<uint32_t>(g8) << 8) | b8;
                } else if (cov > 0) {
                    row[x] = BlendSrcOver(row[x], PackPremulARGB(cov, r8, g8, b8));
                }
            }
        }
        return;
    }

    float shadowPad = 8.0f * s;
    int x0 = ClampInt(static_cast<int>(floorf(minX - shadowPad)), 0, m_canvasW);
    int y0 = ClampInt(static_cast<int>(floorf(minY - 4.0f * s)), 0, m_canvasH);
    int x1 = ClampInt(static_cast<int>(ceilf(maxX + shadowPad)), 0, m_canvasW);
    int y1 = ClampInt(static_cast<int>(ceilf(maxY + shadowPad + 3.0f * s)), 0, m_canvasH);

    uint8_t tbR, tbG, tbB, taR, taG, taB, tlR, tlG, tlB, trR, trG, trB;
    GetEffectiveThemeColors(tbR, tbG, tbB, taR, taG, taB, tlR, tlG, tlB, trR, trG, trB);
    IslandTheme effTex = m_theme;
    if (effTex == IslandTheme::AutoSeason) {
        effTex = (m_season == Season::Winter) ? IslandTheme::FrostBreeze
               : (m_season == Season::Spring) ? IslandTheme::SakuraGlow
               : (m_season == Season::Summer) ? IslandTheme::EmeraldSun
                                              : IslandTheme::AutumnAmber;
    }
    float audioEnergy = audio.active ? ClampFloat(0.28f + audio.bass * 0.55f + audio.mid * 0.35f + audio.high * 0.30f, 0.0f, 1.0f) : 0.0f;
    float baseBodyAlpha = (m_notchMode || effTex == IslandTheme::Obsidian || effTex >= IslandTheme::WinterSnowFrame)
        ? 255.0f
        : ((static_cast<float>(m_opacityPct) / 100.0f) * 248.0f);
    if (m_expanded && baseBodyAlpha < 135.0f) {
        // Keep expanded UI cards comfortably readable even at ultra-transparent pill setting
        baseBodyAlpha += (140.0f - baseBodyAlpha) * 0.55f * ClampFloat(m_expandT, 0.0f, 1.0f);
    }
    float rimThick = 2.1f * s;
    float invHw = 1.0f / (hw > 1.0f ? hw : 1.0f);
    float invHh = 1.0f / (hh > 1.0f ? hh : 1.0f);
    float dropInfluenceR2 = (dropRad + smoothK + shadowPad + 4.0f) * (dropRad + smoothK + shadowPad + 4.0f);
    float baseRf = static_cast<float>(tbR), baseGf = static_cast<float>(tbG), baseBf = static_cast<float>(tbB);
    float glowRf = (static_cast<float>(taR) - baseRf) * 0.14f;
    float glowGf = (static_cast<float>(taG) - baseGf) * 0.14f;
    float glowBf = (static_cast<float>(taB) - baseBf) * 0.14f;

    // Style-specific geometry / silhouette flags
    bool isChamfer = (effTex == IslandTheme::FrostBreeze || effTex == IslandTheme::CyberNeon);
    bool isCyber   = (effTex == IslandTheme::CyberNeon);
    bool isCrystal = (effTex == IslandTheme::FrostBreeze);
    bool isCloud   = (effTex == IslandTheme::SakuraGlow);
    bool isBotan   = (effTex == IslandTheme::EmeraldSun);
    bool isRetro   = (effTex == IslandTheme::AutumnAmber);
    bool isMinimal = (effTex == IslandTheme::Obsidian || effTex >= IslandTheme::MatteCharcoal);
    float chamferCut = isCyber ? ((hh * 0.58f < 12.0f * s) ? hh * 0.58f : 12.0f * s)
                               : ((hh * 0.52f < 11.0f * s) ? hh * 0.52f : 11.0f * s);
    float effRimThick = isMinimal ? (1.15f * s) : (isCrystal || isCyber ? 2.4f * s : rimThick);
    bool hasInnerRing = (isCrystal || isCloud || isBotan || isRetro);
    float innerRingDist = isRetro ? (3.8f * s) : (isCloud ? 3.2f * s : 3.4f * s);

    if (isCyber || isCloud) {
        // Wider soft outer glow halo for Neon HUD and Cloud
        float haloPad = (isCyber ? 10.0f : 11.0f) * s;
        if (haloPad > shadowPad) {
            shadowPad = haloPad;
            x0 = ClampInt(static_cast<int>(floorf(minX - shadowPad)), 0, m_canvasW);
            y0 = ClampInt(static_cast<int>(floorf(minY - 6.0f * s)), 0, m_canvasH);
            x1 = ClampInt(static_cast<int>(ceilf(maxX + shadowPad)), 0, m_canvasW);
            y1 = ClampInt(static_cast<int>(ceilf(maxY + shadowPad + 3.0f * s)), 0, m_canvasH);
        }
    }

    for (int y = y0; y < y1; ++y) {
        float py = (y + 0.5f) - cy;
        float ny = py * invHh;
        float ddy = (y + 0.5f) - m_dropY;
        float ddy2 = ddy * ddy;
        uint32_t* row = m_pixels + static_cast<size_t>(y) * m_canvasW;

        // Fast interior bounds along scanline where |px| < (hw - cornerCut): exact SDF is pure flat strip
        float cornerSpan = isChamfer ? chamferCut : rad;
        float stripPad = hasInnerRing ? (innerRingDist + 1.8f * s) : (effRimThick + 1.2f);
        bool isFlatStripY = (!hasPull && fabsf(py) < (hh - stripPad) && hw > cornerSpan + 4.0f);
        int coreX0 = x1, coreX1 = x0;
        if (isFlatStripY) {
            coreX0 = ClampInt(static_cast<int>(ceilf(cx - (hw - cornerSpan) + 1.0f)), x0, x1);
            coreX1 = ClampInt(static_cast<int>(floorf(cx + (hw - cornerSpan) - 1.0f)), x0, x1);
        }

        // Fast interior scanline WITH subtle theme sheen (zero sqrtf!)
        if (isFlatStripY && audioEnergy <= 0.02f && ny >= -0.15f && coreX1 > coreX0) {
            float topLight = ClampFloat(0.55f - ny * 0.45f, 0.0f, 1.0f);
            float aF = baseBodyAlpha + 14.0f * hoverT;
            if (isMinimal) aF = 254.0f; // DekStyle pitch-black solid obsidian finish
            uint8_t baseA = static_cast<uint8_t>(ClampFloat(aF, 0.0f, 255.0f));
            float rBase = baseRf + glowRf + (isMinimal ? 2.5f : 20.0f) * topLight;
            float gBase = baseGf + glowGf + (isMinimal ? 2.5f : 24.0f) * topLight;
            float bBase = baseBf + glowBf + (isMinimal ? 3.5f : 32.0f) * topLight;
            if (isBotan && py > hh - stripPad - 2.6f * s) {
                rBase += 14.0f; gBase += 48.0f; bBase += 26.0f;
            }
            for (int fx = coreX0; fx < coreX1; ++fx) {
                float texAdd = 0.0f;
                int tx = fx, ty = y;
                switch (effTex) {
                case IslandTheme::FrostBreeze: {
                    float diag = FastSin((tx * 0.11f + ty * 0.16f));
                    int sp = ((tx * 73856093) ^ (ty * 19349663)) & 255;
                    texAdd = (diag > 0.86f ? (diag - 0.86f) * 70.0f : 0.0f) + (sp == 7 ? 20.0f : 0.0f);
                    break;
                }
                case IslandTheme::SakuraGlow: {
                    float p1 = FastSin(tx * 0.04f + timeSec * 0.35f + FastCos(ty * 0.05f));
                    texAdd = (p1 > 0.55f) ? (p1 - 0.55f) * 24.0f : 0.0f;
                    break;
                }
                case IslandTheme::EmeraldSun: {
                    float ray = FastSin((tx - ty * 1.4f) * 0.032f + timeSec * 0.4f);
                    texAdd = (ray > 0.6f ? (ray - 0.6f) * 24.0f : 0.0f);
                    break;
                }
                case IslandTheme::AutumnAmber: {
                    int gr = ((tx * 13 + ty * 29) & 15) - 8;
                    texAdd = gr * 0.42f;
                    break;
                }
                case IslandTheme::CyberNeon: {
                    texAdd = ((ty & 3) == 0 ? 7.0f : 0.0f);
                    break;
                }
                case IslandTheme::Obsidian:
                case IslandTheme::MatteCharcoal:
                case IslandTheme::MatteSlate:
                case IslandTheme::MatteNavy:
                case IslandTheme::MatteForest:
                case IslandTheme::MatteBurgundy: {
                    // Pure clean opaque matte finish (zero glass sheen, zero grain noise!)
                    texAdd = 0.0f;
                    break;
                }
                default: {
                    float c = FastSin(tx * 0.035f + timeSec * 0.5f) * FastCos(ty * 0.04f - timeSec * 0.35f);
                    texAdd = (c > 0.35f) ? (c - 0.35f) * 16.0f : 0.0f;
                    break;
                }
                }
                uint8_t ir = static_cast<uint8_t>(ClampFloat(rBase + texAdd, 0.0f, 255.0f));
                uint8_t ig = static_cast<uint8_t>(ClampFloat(gBase + texAdd * (isCloud ? 0.72f : 0.95f), 0.0f, 255.0f));
                uint8_t ib = static_cast<uint8_t>(ClampFloat(bBase + texAdd * (isRetro ? 0.52f : 1.05f), 0.0f, 255.0f));
                row[fx] = PackPremulARGB(baseA, ir, ig, ib);
            }
        }

        for (int x = x0; x < x1; ++x) {
            bool inFlatInterior = (isFlatStripY && x >= coreX0 && x < coreX1);
            if (inFlatInterior && audioEnergy <= 0.02f && ny >= -0.15f) continue;

            float px = (x + 0.5f) - cx;
            float d = inFlatInterior ? (fabsf(py) - hh)
                    : (isChamfer ? ChamferBoxSdf(px, py, hw, hh, chamferCut)
                                 : RoundedBoxSdf(px, py, hw, hh, rad));

            if (hasPull) {
                float ddx = (x + 0.5f) - m_dropX;
                float dd2 = ddx * ddx + ddy2;
                if (dd2 < dropInfluenceR2) {
                    d = SmoothMin(d, sqrtf(dd2) - dropRad, smoothK);
                }
            }

            if (d > 0.6f) {
                if (d < shadowPad) {
                    float sh = 1.0f - (d / shadowPad);
                    if (isCyber) {
                        // Bright neon outer glow (magenta top-left <-> cyan bottom-right)
                        float gt = ClampFloat((px * invHw) * 0.5f + 0.5f, 0.0f, 1.0f);
                        uint8_t ga = static_cast<uint8_t>(sh * sh * 105.0f);
                        if (ga > 1) {
                            uint8_t gr = static_cast<uint8_t>(242.0f * (1.0f - gt) + 56.0f * gt);
                            uint8_t gg = static_cast<uint8_t>(68.0f  * (1.0f - gt) + 232.0f * gt);
                            uint8_t gb = static_cast<uint8_t>(255.0f);
                            row[x] = PackPremulARGB(ga, gr, gg, gb);
                        }
                    } else if (isCloud) {
                        // Soft warm rose outer halo
                        uint8_t ga = static_cast<uint8_t>(sh * sh * 82.0f);
                        if (ga > 1) row[x] = PackPremulARGB(ga, 255, 168, 212);
                    } else {
                        uint8_t sa = static_cast<uint8_t>(sh * sh * 58.0f);
                        if (sa > 1) row[x] = static_cast<uint32_t>(sa) << 24;
                    }
                }
                continue;
            }

            float cov = ClampFloat(0.6f - d, 0.0f, 1.0f);
            float nx = px * invHw;

            float topLight = ClampFloat(0.55f - ny * 0.45f, 0.0f, 1.0f);
            float rF = baseRf + glowRf + (isMinimal ? 2.5f : 20.0f) * topLight;
            float gF = baseGf + glowGf + (isMinimal ? 2.5f : 24.0f) * topLight;
            float bF = baseBf + glowBf + (isMinimal ? 3.5f : 32.0f) * topLight;
            float aF = isMinimal ? 254.0f : (baseBodyAlpha + 14.0f * hoverT);

            if (!isMinimal && ny < -0.15f && d < -0.8f) {
                float meniscus = ClampFloat((-0.15f - ny) / 0.85f, 0.0f, 1.0f);
                float dome = 1.0f - nx * nx * 0.45f;
                float sheen = meniscus * meniscus * (dome > 0.0f ? dome : 0.0f);
                float sheenMul = (effTex == IslandTheme::LiquidGlass) ? 1.25f : 0.82f;
                rF += sheen * (50.0f * sheenMul) + sheen * glowRf * 1.4f;
                gF += sheen * (60.0f * sheenMul) + sheen * glowGf * 1.4f;
                bF += sheen * (78.0f * sheenMul) + sheen * glowBf * 1.4f;
                aF += sheen * 22.0f;
            }

            // Luminous bottom accent bar for Botanical style
            if (isBotan && py > hh - 4.5f * s && d < -0.4f) {
                float barT = ClampFloat((py - (hh - 4.5f * s)) / (3.2f * s), 0.0f, 1.0f);
                rF = rF * (1.0f - barT * 0.55f) + 92.0f * (barT * 0.55f);
                gF = gF * (1.0f - barT * 0.55f) + 238.0f * (barT * 0.55f);
                bF = bF * (1.0f - barT * 0.55f) + 158.0f * (barT * 0.55f);
            }

            // Crisp hairline double-border / inset brass frame / soft rose inner ring
            if (hasInnerRing && d < -(innerRingDist - 0.8f * s) && d > -(innerRingDist + 0.9f * s)) {
                float irT = 1.0f - fabsf(d + innerRingDist) / (0.85f * s);
                if (irT > 0.0f) {
                    float mixIn = irT * (isRetro ? 0.72f : (isCrystal ? 0.62f : 0.48f));
                    float irR = isRetro ? 255.0f : (isCrystal ? 175.0f : (isBotan ? 228.0f : 255.0f));
                    float irG = isRetro ? 204.0f : (isCrystal ? 242.0f : (isBotan ? 214.0f : 190.0f));
                    float irB = isRetro ? 112.0f : (isCrystal ? 255.0f : (isBotan ? 128.0f : 226.0f));
                    rF = rF * (1.0f - mixIn) + irR * mixIn;
                    gF = gF * (1.0f - mixIn) + irG * mixIn;
                    bF = bF * (1.0f - mixIn) + irB * mixIn;
                    aF = aF * (1.0f - mixIn * 0.6f) + 225.0f * (mixIn * 0.6f);
                }
            }

            if (audioEnergy > 0.02f) {
                float wave1 = 0.5f + 0.5f * FastSin(px * 0.028f + m_iridPhase + ny * 1.4f);
                float wave2 = 0.5f + 0.5f * FastCos(px * 0.020f - m_iridPhase * 0.7f + ny * 2.1f);
                float aurPhi = nx * 2.5f + m_iridPhase + wave1 * 1.3f;
                float ir = 0.55f + 0.45f * FastCos(aurPhi);
                float ig = 0.55f + 0.45f * FastCos(aurPhi + 2.094f);
                float ib = 0.55f + 0.45f * FastCos(aurPhi + 4.188f);
                if (m_adaptiveCoverGlass && m_hasCover) {
                    ir = ir * 0.35f + (m_coverAccRGB[0] * (1.0f - wave1) + m_coverAltRGB[0] * wave1) / 255.0f * 0.65f;
                    ig = ig * 0.35f + (m_coverAccRGB[1] * (1.0f - wave1) + m_coverAltRGB[1] * wave1) / 255.0f * 0.65f;
                    ib = ib * 0.35f + (m_coverAccRGB[2] * (1.0f - wave1) + m_coverAltRGB[2] * wave1) / 255.0f * 0.65f;
                }
                float mix = audioEnergy * (0.20f + 0.14f * wave2);
                rF += ir * 145.0f * mix;
                gF += ig * 145.0f * mix;
                bF += ib * 165.0f * mix;
                aF += audioEnergy * 24.0f;
            }

            if (d > -effRimThick) {
                float rimT = ClampFloat((d + effRimThick) / effRimThick, 0.0f, 1.0f);
                rimT = rimT * rimT;
                float topCatch = ClampFloat(-ny * 0.85f - nx * 0.22f + 0.28f, 0.0f, 1.0f);
                float botBounce = ClampFloat(ny * 0.75f + nx * 0.28f, 0.0f, 1.0f) * 0.55f;
                float shimmerBand = 0.78f + 0.22f * FastSin(nx * 3.6f + timeSec * 1.3f + ny * 1.8f);
                float spec = (0.34f + 0.66f * topCatch + botBounce + 0.22f * hoverT) * shimmerBand;
                if (isCyber || isCrystal) spec += 0.22f;
                if (isMinimal) spec = 0.55f + 0.25f * topCatch + 0.16f * hoverT;

                float rimR = static_cast<float>(trR), rimG = static_cast<float>(trG), rimB = static_cast<float>(trB);
                if (isCyber) {
                    float ct = ClampFloat(nx * 0.5f + 0.5f, 0.0f, 1.0f);
                    rimR = 242.0f * (1.0f - ct) + 64.0f * ct;
                    rimG = 78.0f  * (1.0f - ct) + 236.0f * ct;
                    rimB = 255.0f;
                }
                if (m_timerFinishTimer > 0.0f) {
                    float f = 0.5f + 0.5f * FastSin(timeSec * 10.0f);
                    rimR = 115.0f + 135.0f * f; rimG = 255.0f; rimB = 185.0f;
                    spec += 0.45f;
                } else if (m_adaptiveCoverGlass && m_hasMedia && m_hasCover) {
                    float tMix = 0.5f + 0.5f * FastCos(nx * 1.8f + ny * 1.2f + m_iridPhase);
                    rimR = m_coverAccRGB[0] * (1.0f - tMix) + m_coverAltRGB[0] * tMix;
                    rimG = m_coverAccRGB[1] * (1.0f - tMix) + m_coverAltRGB[1] * tMix;
                    rimB = m_coverAccRGB[2] * (1.0f - tMix) + m_coverAltRGB[2] * tMix;
                    if (audioEnergy > 0.02f) spec += audioEnergy * 0.45f;
                } else if (audioEnergy > 0.02f) {
                    float phi = (nx * 1.6f + ny * 1.2f) + m_iridPhase * 1.35f;
                    float cr = 0.55f + 0.45f * FastCos(phi);
                    float cg = 0.55f + 0.45f * FastCos(phi + 2.094f);
                    float cb = 0.55f + 0.45f * FastCos(phi + 4.188f);
                    float colorAmt = ClampFloat(audioEnergy * 0.95f, 0.0f, 0.92f);
                    rimR = rimR * (1.0f - colorAmt) + (cr * 255.0f) * colorAmt;
                    rimG = rimG * (1.0f - colorAmt) + (cg * 255.0f) * colorAmt;
                    rimB = rimB * (1.0f - colorAmt) + (cb * 255.0f) * colorAmt;
                    spec += audioEnergy * 0.45f;
                }

                float blendRim = ClampFloat(rimT * spec * (isMinimal ? 0.56f : 0.80f), 0.0f, 0.96f);
                rF = rF * (1.0f - blendRim) + rimR * blendRim;
                gF = gF * (1.0f - blendRim) + rimG * blendRim;
                bF = bF * (1.0f - blendRim) + rimB * blendRim;
                aF = aF * (1.0f - blendRim) + 235.0f * blendRim;
            }

            uint8_t ia = static_cast<uint8_t>(ClampFloat(aF * cov, 0.0f, 255.0f));
            uint8_t ir = static_cast<uint8_t>(ClampFloat(rF, 0.0f, 255.0f));
            uint8_t ig = static_cast<uint8_t>(ClampFloat(gF, 0.0f, 255.0f));
            uint8_t ib = static_cast<uint8_t>(ClampFloat(bF, 0.0f, 255.0f));
            row[x] = PackPremulARGB(ia, ir, ig, ib);
        }
    }

    // Crisp glowing L-shaped HUD corner brackets for Cyber-HUD style
    if (isCyber) {
        int bLen = static_cast<int>((m_expanded ? 16.0f : 11.0f) * s);
        int bThk = ClampInt(static_cast<int>(2.0f * s + 0.5f), 1, 3);
        int lx0 = static_cast<int>(cx - hw - 1.5f * s);
        int ly0 = static_cast<int>(cy - hh - 1.5f * s);
        int lx1 = static_cast<int>(cx + hw + 1.5f * s);
        int ly1 = static_cast<int>(cy + hh + 1.5f * s);
        uint32_t cCyan = PackPremulARGB(245, 72, 238, 255);
        uint32_t cMag  = PackPremulARGB(245, 248, 86, 255);
        auto drawRect = [&](int rx0, int ry0, int rx1, int ry1, uint32_t col) {
            rx0 = ClampInt(rx0, 0, m_canvasW); ry0 = ClampInt(ry0, 0, m_canvasH);
            rx1 = ClampInt(rx1, 0, m_canvasW); ry1 = ClampInt(ry1, 0, m_canvasH);
            for (int ry = ry0; ry < ry1; ++ry) {
                uint32_t* rr = m_pixels + static_cast<size_t>(ry) * m_canvasW;
                for (int rx = rx0; rx < rx1; ++rx) rr[rx] = col;
            }
        };
        // Top-left (cyan)
        drawRect(lx0, ly0, lx0 + bLen, ly0 + bThk, cCyan);
        drawRect(lx0, ly0, lx0 + bThk, ly0 + bLen, cCyan);
        // Bottom-right (cyan)
        drawRect(lx1 - bLen, ly1 - bThk, lx1, ly1, cCyan);
        drawRect(lx1 - bThk, ly1 - bLen, lx1, ly1, cCyan);
        // Top-right (magenta)
        drawRect(lx1 - bLen, ly0, lx1, ly0 + bThk, cMag);
        drawRect(lx1 - bThk, ly0, lx1, ly0 + bLen, cMag);
        // Bottom-left (magenta)
        drawRect(lx0, ly1 - bThk, lx0 + bLen, ly1, cMag);
        drawRect(lx0, ly1 - bLen, lx0 + bThk, ly1, cMag);
    }

    // Rich seasonal-framed opaque/semi-solid decorations (Snow / Bonsai / Sunflowers / Pumpkins!)
    if (effTex == IslandTheme::WinterSnowFrame || effTex == IslandTheme::SpringBonsai ||
        effTex == IslandTheme::SummerSunflower || effTex == IslandTheme::AutumnPumpkin) {
        auto paintDisc = [&](float dcx, float dcy, float rr, uint8_t da, uint8_t dr, uint8_t dg, uint8_t db) {
            int dx0 = ClampInt(static_cast<int>(floorf(dcx - rr - 1)), 0, m_canvasW);
            int dy0 = ClampInt(static_cast<int>(floorf(dcy - rr - 1)), 0, m_canvasH);
            int dx1 = ClampInt(static_cast<int>(ceilf(dcx + rr + 1)), 0, m_canvasW);
            int dy1 = ClampInt(static_cast<int>(ceilf(dcy + rr + 1)), 0, m_canvasH);
            for (int ry = dy0; ry < dy1; ++ry) {
                uint32_t* rrP = m_pixels + static_cast<size_t>(ry) * m_canvasW;
                for (int rx = dx0; rx < dx1; ++rx) {
                    float dd = sqrtf((rx + 0.5f - dcx) * (rx + 0.5f - dcx) + (ry + 0.5f - dcy) * (ry + 0.5f - dcy)) - rr;
                    if (dd > 0.7f) continue;
                    float cov = ClampFloat(0.7f - dd, 0.0f, 1.0f);
                    rrP[rx] = BlendSrcOver(rrP[rx], PackPremulARGB(static_cast<uint8_t>(da * cov), dr, dg, db));
                }
            }
        };
        float lx = cx - hw, rx = cx + hw, ty = cy - hh, by = cy + hh;
        if (effTex == IslandTheme::WinterSnowFrame) {
            int bumps = m_expanded ? 15 : 8;
            for (int i = 0; i < bumps; ++i) {
                float t = (i + 0.5f) / bumps;
                float bx = lx + 12.0f * s + t * (hw * 2.0f - 24.0f * s);
                float br = (4.8f + 2.6f * fabsf(FastSin(i * 2.1f))) * s;
                paintDisc(bx, ty + 3.0f * s, br, 115, 132, 198, 242); // cool ice shadow
                paintDisc(bx, ty + 1.4f * s, br * 0.96f, 244, 232, 246, 255); // soft snow body
                paintDisc(bx - br * 0.22f, ty + 0.4f * s, br * 0.52f, 220, 255, 255, 255); // bright crest
            }
            int icCount = m_expanded ? 3 : 2;
            for (int side = 0; side < 2; ++side) {
                for (int ic = 0; ic < icCount; ++ic) {
                    float ix = side == 0 ? (lx + (18.0f + ic * 14.0f) * s) : (rx - (18.0f + ic * 14.0f) * s);
                    float len = (ic == 0 ? 15.0f : (ic == 1 ? 10.0f : 7.0f)) * s;
                    for (int k = 0; k < 6; ++k) {
                        float u = k / 5.0f;
                        float radK = (2.5f * (1.0f - u * 0.82f)) * s;
                        paintDisc(ix, ty + 5.5f * s + u * len, radK, static_cast<uint8_t>(228 - u * 45), 174, 234, 255);
                        if (k < 4) paintDisc(ix - 0.5f * s, ty + 5.2f * s + u * len, radK * 0.42f, 220, 255, 255, 255);
                    }
                }
            }
        } else if (effTex == IslandTheme::SpringBonsai) {
            for (int k = 0; k < 10; ++k) {
                float t = k / 9.0f;
                float bw = (2.4f - t * 1.1f) * s;
                paintDisc(lx + (5.0f + t * 34.0f) * s, ty + (9.0f - t * 5.0f - sinf(t * 3.14f) * 2.5f) * s, bw, 240, 88, 52, 58);
                paintDisc(rx - (5.0f + t * 34.0f) * s, by - (9.0f - t * 5.0f - sinf(t * 3.14f) * 2.5f) * s, bw, 240, 88, 52, 58);
            }
            float bPts[6][2] = {
                {lx + 13*s, ty + 4*s}, {lx + 24*s, ty + 9*s}, {lx + 36*s, ty + 3.5f*s},
                {rx - 13*s, by - 4*s}, {rx - 24*s, by - 9*s}, {rx - 36*s, by - 3.5f*s}
            };
            for (int i = 0; i < 6; ++i) {
                float fx = bPts[i][0], fy = bPts[i][1];
                for (int p = 0; p < 5; ++p) {
                    float ang = p * 1.2566f + i * 0.4f;
                    paintDisc(fx + cosf(ang) * 3.2f * s, fy + sinf(ang) * 3.2f * s, 2.5f * s, 238, 255, 178, 214);
                }
                paintDisc(fx, fy, 1.9f * s, 245, 255, 128, 178);
                paintDisc(fx, fy, 1.0f * s, 255, 255, 242, 168);
            }
        } else if (effTex == IslandTheme::SummerSunflower) {
            for (int side = 0; side < 2; ++side) {
                float fx = side == 0 ? (lx + 17.0f * s) : (rx - 17.0f * s);
                float fy = by - 5.5f * s;
                float dir = side == 0 ? 1.0f : -1.0f;
                paintDisc(fx + dir * 10.5f * s, fy + 2.5f * s, 5.4f * s, 235, 48, 158, 72);
                paintDisc(fx + dir * 13.0f * s, fy + 1.2f * s, 3.6f * s, 225, 84, 198, 96);
                for (int p = 0; p < 10; ++p) {
                    float a = p * 0.6283f;
                    paintDisc(fx + cosf(a) * 5.6f * s, fy + sinf(a) * 5.6f * s, 2.4f * s, 245, 255, 186, 36);
                    paintDisc(fx + cosf(a + 0.31f) * 4.8f * s, fy + sinf(a + 0.31f) * 4.8f * s, 2.0f * s, 250, 255, 228, 66);
                }
                paintDisc(fx, fy, 3.5f * s, 255, 88, 48, 20);
                paintDisc(fx - 1.0f * s, fy - 0.8f * s, 1.1f * s, 210, 148, 92, 42);
            }
        } else if (effTex == IslandTheme::AutumnPumpkin) {
            for (int side = 0; side < 2; ++side) {
                float pxC = side == 0 ? (lx + 18.0f * s) : (rx - 18.0f * s);
                float pyC = by - 6.0f * s;
                float dir = side == 0 ? 1.0f : -1.0f;
                paintDisc(pxC, pyC, 11.5f * s, 44, 255, 168, 52); // warm lantern aura
                paintDisc(pxC + dir * 12.0f * s, pyC + 2.0f * s, 3.8f * s, 228, 208, 68, 36);
                paintDisc(pxC - 3.2f * s, pyC, 4.8f * s, 248, 232, 108, 22);
                paintDisc(pxC + 3.2f * s, pyC, 4.8f * s, 248, 232, 108, 22);
                paintDisc(pxC, pyC, 5.0f * s, 252, 255, 148, 36);
                paintDisc(pxC - 0.6f * s, pyC - 1.5f * s, 2.6f * s, 95, 255, 206, 98);
                paintDisc(pxC, pyC - 5.6f * s, 1.7f * s, 248, 78, 128, 46);
                paintDisc(pxC - 2.0f * s, pyC - 0.7f * s, 1.15f * s, 255, 246, 134, 48);
                paintDisc(pxC + 2.0f * s, pyC - 0.7f * s, 1.15f * s, 255, 246, 134, 48);
                paintDisc(pxC, pyC + 2.0f * s, 1.3f * s, 255, 242, 120, 48);
            }
        }
    }
}

void DynamicIsland::FillInnerTile(float x0, float y0, float x1, float y1, float rad, uint8_t bgAlpha, bool highlight) {
    int ix0 = ClampInt(static_cast<int>(floorf(x0)), 0, m_canvasW);
    int iy0 = ClampInt(static_cast<int>(floorf(y0)), 0, m_canvasH);
    int ix1 = ClampInt(static_cast<int>(ceilf(x1)), 0, m_canvasW);
    int iy1 = ClampInt(static_cast<int>(ceilf(y1)), 0, m_canvasH);
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    float hw = (x1 - x0) * 0.5f, hh = (y1 - y0) * 0.5f;
    float rimW = 1.15f * m_dpiScale;
    bool hasFastCore = (hw > rad + 2.0f && hh > rimW + 2.0f);
    int coreX0 = hasFastCore ? ClampInt(static_cast<int>(ceilf(cx - (hw - rad) + 0.5f)), ix0, ix1) : ix1;
    int coreX1 = hasFastCore ? ClampInt(static_cast<int>(floorf(cx + (hw - rad) - 0.5f)), ix0, ix1) : ix0;
    uint8_t tbR, tbG, tbB, taR, taG, taB, tlR, tlG, tlB, trR, trG, trB;
    GetEffectiveThemeColors(tbR, tbG, tbB, taR, taG, taB, tlR, tlG, tlB, trR, trG, trB);
    bool isDekStyle = (m_theme == IslandTheme::Obsidian);
    float invH = (hh > 0.5f) ? 1.0f / (hh * 2.0f) : 0.0f;

    for (int y = iy0; y < iy1; ++y) {
        float py = (y + 0.5f) - cy;
        float ny = ClampFloat((y + 0.5f - y0) * invH, 0.0f, 1.0f); // 0=top, 1=bottom
        // Authentic DekStyle obsidian dark card fill vs translucent sculpted glass sheen
        uint8_t rowBgA = isDekStyle
            ? static_cast<uint8_t>(highlight ? 242 : (bgAlpha > 0 ? ClampInt(195 + (bgAlpha >> 2), 185, 240) : 0))
            : static_cast<uint8_t>(ClampFloat(bgAlpha * (1.28f - ny * 0.48f), 0.0f, 255.0f));
        uint8_t fillR = isDekStyle ? (highlight ? 38 : 19)
                      : (highlight ? static_cast<uint8_t>(ClampInt((255 + taR * 2) / 3, 0, 255)) : 244);
        uint8_t fillG = isDekStyle ? (highlight ? 42 : 21)
                      : (highlight ? static_cast<uint8_t>(ClampInt((255 + taG * 2) / 3, 0, 255)) : 249);
        uint8_t fillB = isDekStyle ? (highlight ? 52 : 27)
                      : (highlight ? static_cast<uint8_t>(ClampInt((255 + taB * 2) / 3, 0, 255)) : 255);
        uint32_t rowPremul = PackPremulARGB(rowBgA, fillR, fillG, fillB);

        uint32_t* row = m_pixels + static_cast<size_t>(y) * m_canvasW;
        bool coreY = hasFastCore && (fabsf(py) < hh - rimW - 0.6f) && (coreX1 > coreX0);
        if (coreY && rowBgA > 0) {
            for (int x = coreX0; x < coreX1; ++x) row[x] = BlendSrcOver(row[x], rowPremul);
        }
        for (int x = ix0; x < ix1; ++x) {
            if (coreY && x >= coreX0 && x < coreX1) continue;
            float d = RoundedBoxSdf((x + 0.5f) - cx, py, hw, hh, rad);
            if (d > 0.5f) continue;
            float cov = ClampFloat(0.5f - d, 0.0f, 1.0f);
            if (d > -rimW) {
                float rimA = isDekStyle
                    ? ((highlight ? 165.0f : (py < 0.0f ? 92.0f : 56.0f)) * cov)
                    : ((highlight ? (175.0f - ny * 60.0f) : (py < 0.0f ? 88.0f : 26.0f)) * cov);
                uint8_t rr = isDekStyle ? (highlight ? 205 : 64) : (highlight ? taR : trR);
                uint8_t rg = isDekStyle ? (highlight ? 212 : 70) : (highlight ? taG : trG);
                uint8_t rb = isDekStyle ? (highlight ? 228 : 86) : (highlight ? taB : trB);
                row[x] = BlendSrcOver(row[x], PackPremulARGB(static_cast<uint8_t>(rimA), rr, rg, rb));
            } else if (rowBgA > 0) {
                uint8_t pa = static_cast<uint8_t>(rowBgA * cov);
                if (pa > 0) row[x] = BlendSrcOver(row[x], PackPremulARGB(pa, fillR, fillG, fillB));
            }
        }
    }
}

void DynamicIsland::FillProgressBar(float x0, float y0, float x1, float y1, float pct,
                                    uint8_t r0, uint8_t g0, uint8_t b0,
                                    uint8_t r1, uint8_t g1, uint8_t b1) {
    float fullW = x1 - x0;
    float fillX1 = x0 + fullW * ClampFloat(pct / 100.0f, 0.0f, 1.0f);
    float rad = (y1 - y0) * 0.5f;
    int ix0 = ClampInt(static_cast<int>(floorf(x0)), 0, m_canvasW);
    int iy0 = ClampInt(static_cast<int>(floorf(y0)), 0, m_canvasH);
    int ix1 = ClampInt(static_cast<int>(ceilf(x1)), 0, m_canvasW);
    int iy1 = ClampInt(static_cast<int>(ceilf(y1)), 0, m_canvasH);
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    float hw = fullW * 0.5f, hh = (y1 - y0) * 0.5f;

    for (int y = iy0; y < iy1; ++y) {
        float py = (y + 0.5f) - cy;
        for (int x = ix0; x < ix1; ++x) {
            float d = RoundedBoxSdf((x + 0.5f) - cx, py, hw, hh, rad);
            if (d > 0.5f) continue;
            float cov = ClampFloat(0.5f - d, 0.0f, 1.0f);
            BlendPixel(x, y, PackPremulARGB(static_cast<uint8_t>(48.0f * cov), 255, 255, 255));
            if (x + 0.5f <= fillX1) {
                float t = ClampFloat((x - x0) / (fullW > 1.0f ? fullW : 1.0f), 0.0f, 1.0f);
                uint8_t rr = static_cast<uint8_t>(r0 + (r1 - r0) * t);
                uint8_t gg = static_cast<uint8_t>(g0 + (g1 - g0) * t);
                uint8_t bb = static_cast<uint8_t>(b0 + (b1 - b0) * t);
                BlendPixel(x, y, PackPremulARGB(static_cast<uint8_t>(235.0f * cov), rr, gg, bb));
            }
        }
    }
}

void DynamicIsland::AddHit(float x0, float y0, float x1, float y1, int kind) {
    if (m_hitCount >= 48) return;
    HitRect& hr = m_hits[m_hitCount++];
    hr.rc = { static_cast<LONG>(x0), static_cast<LONG>(y0), static_cast<LONG>(x1), static_cast<LONG>(y1) };
    hr.kind = kind;
}

void DynamicIsland::RenderAndPresent(const AudioTelemetry& audio, const HardwareTelemetry& hw) {
    if (!m_pixels || !m_hwnd) return;
    memset(m_pixels, 0, static_cast<size_t>(m_canvasW) * m_canvasH * 4);
    m_hitCount = 0;

    float s = m_dpiScale;
    float cx = m_canvasW * 0.5f + m_shiftX;
    float topY = (m_notchMode ? 0.0f : 10.0f * s) + (m_notchMode ? 0.0f : m_shiftY);
    float cy = topY + m_curH * 0.5f;
    float hwPill = m_curW * 0.5f;
    float hhPill = m_curH * 0.5f;

    FillRoundedGlass(cx, cy, hwPill, hhPill, m_curRad, audio, m_animTime, m_hoverT);

    SYSTEMTIME st = {};
    GetLocalTime(&st);
    wchar_t timeBuf[24] = {};
    if (m_notchShowSeconds && m_expandT < 0.35f) {
        swprintf_s(timeBuf, L"%02d:%02d:%02d", st.wHour, st.wMinute, st.wSecond);
    } else {
        swprintf_s(timeBuf, L"%02d:%02d", st.wHour, st.wMinute);
    }

    float leftX = cx - hwPill;
    float rightX = cx + hwPill;

    uint64_t nowMs = GetTickCount64();
    int64_t livePosMs = m_posMs;
    if (m_isPlaying && nowMs > m_tlStampMs) livePosMs += static_cast<int64_t>(nowMs - m_tlStampMs);
    if (m_durMs > 0 && livePosMs > m_durMs) livePosMs = m_durMs;

    int activeLyricIdx = -1;
    if (m_lyricCount > 0) {
        int64_t syncPos = livePosMs + m_lyricOffsetMs;
        for (int i = 0; i < m_lyricCount; ++i) {
            if (m_lyrics[i].timeMs <= syncPos + 35) activeLyricIdx = i;
            else break;
        }
    }
    if (activeLyricIdx != m_prevLyricIdx) {
        m_lyricSwapDir = (activeLyricIdx >= m_prevLyricIdx) ? 1 : -1;
        m_prevLyricIdx = activeLyricIdx;
        m_lyricLineTime = 0.0f;
        m_lineTransT = 0.0f;
    }

    const wchar_t* curDisplayLine = (activeLyricIdx >= 0 && m_lyrics[activeLyricIdx].text[0])
        ? m_lyrics[activeLyricIdx].text
        : (m_trackTitle[0] ? m_trackTitle : L"\u041c\u0443\u0437\u044b\u043a\u0430");
    if (lstrcmpW(curDisplayLine, m_curPillText) != 0) {
        if (m_curPillText[0] != 0) {
            lstrcpynW(m_prevPillText, m_curPillText, 128);
            m_lineTransT = 0.0f;
        }
        lstrcpynW(m_curPillText, curDisplayLine, 128);
    }

    float glowX = 1e5f, activeW0 = 0.0f, activeW1 = 0.0f;
    if (activeLyricIdx >= 0) {
        ComputeLineWordSpans(activeLyricIdx, 1);
        ComputeGlowState(activeLyricIdx, livePosMs, &glowX, &activeW0, &activeW1);
    }

    ChibiCanvas chibiCanvas = { m_pixels, m_canvasW, m_canvasH, s };

    if (m_expandT < 0.35f) {
        // --- COLLAPSED PILL ---
        uint8_t uiAlpha = static_cast<uint8_t>(255.0f * ClampFloat(1.0f - m_expandT / 0.35f, 0.0f, 1.0f));
        bool pillMusicMode = m_hasMedia && m_isPlaying && m_showLyricsOnPill;

        float chibiX = rightX - 24.0f * s;
        float chibiY = cy + 0.5f * s;
        m_chibiHitRect = {
            static_cast<LONG>(chibiX - 16.0f * s), static_cast<LONG>(cy - 16.0f * s),
            static_cast<LONG>(chibiX + 16.0f * s), static_cast<LONG>(cy + 16.0f * s)
        };
        if (!m_perched && !m_retActive) {
            if (m_guestActive) {
                m_chibiEngine.DrawDuo(chibiCanvas, m_chibi, m_guestType, chibiX, chibiX - 23.0f * s,
                                      chibiY, s * 0.96f, uiAlpha, m_lookX, m_lookY, audio.bass);
            } else {
                m_chibiEngine.Draw(chibiCanvas, m_chibi, chibiX, chibiY, s * 0.96f, uiAlpha, m_lookX, m_lookY, audio.bass);
            }
        } else {
            FillAACircle(chibiX, chibiY, 5.0f * s, static_cast<uint8_t>(uiAlpha * 0.35f), 115, 225, 255);
            FillAACircle(chibiX, chibiY, 2.2f * s, static_cast<uint8_t>(uiAlpha * 0.75f), 195, 245, 255);
        }
        if (m_timerRunning || m_timerFinishTimer > 0.0f) {
            float frac = (m_timerTotalSec > 0) ? ClampFloat(m_timerRemainSec / static_cast<float>(m_timerTotalSec), 0.0f, 1.0f) : 0.0f;
            DrawTimerArc(chibiX, chibiY, 15.5f * s, frac, uiAlpha);
        }

        if (pillMusicMode) {
            // Album art cover + time/track + animated word-glow karaoke line!
            float covSz = 26.0f * s;
            float covX = leftX + 10.0f * s;
            float covY = cy - covSz * 0.5f;
            if (m_vinylMode) {
                DrawVinylCover(m_hasCover ? m_coverPixels : nullptr, covX + covSz * 0.5f, covY + covSz * 0.5f,
                               covSz * 0.5f, m_vinylAngle, uiAlpha);
            } else if (m_hasCover) {
                DrawRoundedCover(m_coverPixels, covX, covY, covSz, 6.0f * s, uiAlpha);
            } else {
                FillInnerTile(covX, covY, covX + covSz, covY + covSz, 6.0f * s, 45, true);
                DrawTextStr(2, covX + 7.5f * s, covY + 5.0f * s, L"\u266B", 160, 230, 255, uiAlpha);
            }

            float textX = covX + covSz + 9.0f * s;
            int maxTextW = static_cast<int>((chibiX - 16.0f * s) - textX);
            if (maxTextW > 40) {
                wchar_t topLine[120] = {};
                if (m_trackArtist[0]) swprintf_s(topLine, L"%s \u00B7 %s", timeBuf, m_trackArtist);
                else lstrcpynW(topLine, timeBuf, 120);
                DrawTextStr(2, textX, cy - 13.5f * s, topLine, 190, 215, 240, uiAlpha, maxTextW);

                int bandTop = static_cast<int>(floorf(cy - 2.0f * s));
                int bandBot = static_cast<int>(ceilf(cy + 18.5f * s));
                int minScrX = static_cast<int>(floorf(textX));

                float tSwap = ClampFloat(m_lineTransT, 0.0f, 1.0f);
                float invSwap = 1.0f - tSwap;
                float easeSwap = 1.0f - invSwap * invSwap * invSwap;

                // Outgoing old line glides up & fades out cleanly
                if (tSwap < 1.0f && m_prevPillText[0] != 0) {
                    float outY = (cy - 0.5f * s) - m_lyricSwapDir * (9.5f * s * easeSwap);
                    uint8_t outA = static_cast<uint8_t>(static_cast<float>(uiAlpha) * (invSwap * invSwap));
                    if (outA > 5) {
                        DrawTextStr(1, textX, outY, m_prevPillText, 215, 232, 252, outA,
                                    maxTextW, minScrX, bandTop, bandBot);
                    }
                }

                // Incoming line glides from below & illuminates word-by-word with glow!
                int lineW = MeasureTextWidth(1, curDisplayLine);
                float drawX = textX;
                if (lineW > maxTextW) {
                    float over = static_cast<float>(lineW - maxTextW);
                    if (activeLyricIdx >= 0 && glowX < 1e4f) {
                        float followPan = ClampFloat(glowX - static_cast<float>(maxTextW) * 0.48f, 0.0f, over);
                        drawX -= followPan;
                    } else {
                        float activeT = m_lyricLineTime > 0.55f ? (m_lyricLineTime - 0.55f) : 0.0f;
                        drawX -= over * (0.5f - 0.5f * cosf(activeT * 1.15f));
                    }
                }

                float inY = (cy - 0.5f * s) + (tSwap < 1.0f ? m_lyricSwapDir * (10.5f * s * (1.0f - easeSwap)) : 0.0f);
                uint8_t inA = static_cast<uint8_t>(static_cast<float>(uiAlpha) * ClampFloat(tSwap * 1.45f, 0.0f, 1.0f));
                int clipW = static_cast<int>(ceilf((textX + static_cast<float>(maxTextW)) - drawX));
                if (activeLyricIdx >= 0 && m_lyrics[activeLyricIdx].text[0]) {
                    DrawKaraokeGlowLine(1, drawX, inY, curDisplayLine, glowX, activeW0, activeW1,
                                        inA, clipW, minScrX, bandTop, bandBot);
                } else {
                    DrawTextStr(1, drawX, inY, curDisplayLine, 245, 252, 255, inA,
                                clipW, minScrX, bandTop, bandBot);
                }
            }
        } else {
            // Clean minimalist Time + optional seconds / date / CPU% / weather / DND / CapsLock dot + sleek Language pill!
            float padX = 18.0f * s;
            const TextCacheEntry* clk = GetOrRenderText(0, timeBuf);
            float clkH = clk ? static_cast<float>(clk->height) : 22.0f * s;
            float clkW = static_cast<float>(MeasureTextWidth(0, timeBuf));
            DrawTextStr(0, leftX + padX, cy - clkH * 0.5f - 1.0f * s, timeBuf, 255, 255, 255, uiAlpha);
            if (m_pinnedTop) {
                uint8_t tbR, tbG, tbB, taR, taG, taB, tlR, tlG, tlB, trR, trG, trB;
                GetEffectiveThemeColors(tbR, tbG, tbB, taR, taG, taB, tlR, tlG, tlB, trR, trG, trB);
                FillAACircle(leftX + 10.5f * s, cy, 2.2f * s, uiAlpha, taR, taG, taB);
            } else if (m_notchChargeGlow && hw.hasBattery && hw.acOnline && hw.batteryPct < 100) {
                float cp = 0.55f + 0.45f * FastSin(m_animTime * 3.0f);
                FillAACircle(leftX + 10.5f * s, cy, 2.2f * s, static_cast<uint8_t>(uiAlpha * cp), 48, 214, 96);
            }
            float curInfoX = leftX + padX + clkW + 7.0f * s;
            float maxInfoX = chibiX - 20.0f * s;
            if (m_notchShowDate && curInfoX + 36.0f * s < maxInfoX) {
                static const wchar_t* kMon[12] = { L"\u044f\u043d\u0432", L"\u0444\u0435\u0432", L"\u043c\u0430\u0440", L"\u0430\u043f\u0440", L"\u043c\u0430\u0439", L"\u0438\u044e\u043d", L"\u0438\u044e\u043b", L"\u0430\u0432\u0433", L"\u0441\u0435\u043d", L"\u043e\u043a\u0442", L"\u043d\u043e\u044f", L"\u0434\u0435\u043a" };
                wchar_t dStr[16] = {};
                swprintf_s(dStr, L"%d %s", st.wDay, kMon[(st.wMonth >= 1 && st.wMonth <= 12) ? (st.wMonth - 1) : 0]);
                DrawTextStr(2, curInfoX, cy - 6.0f * s, dStr, 148, 152, 166, uiAlpha);
                curInfoX += static_cast<float>(MeasureTextWidth(2, dStr)) + 7.0f * s;
            }
            if (m_notchShowWeatherMini && m_weather.hasData && curInfoX + 26.0f * s < maxInfoX) {
                wchar_t wStr[16] = {};
                swprintf_s(wStr, L"%.0f\u00B0", m_weather.tempC);
                DrawTextStr(2, curInfoX, cy - 6.0f * s, wStr, 180, 212, 248, uiAlpha);
                curInfoX += static_cast<float>(MeasureTextWidth(2, wStr)) + 7.0f * s;
            }
            if (m_notchShowSysMini && curInfoX + 34.0f * s < maxInfoX) {
                wchar_t cStr[16] = {};
                swprintf_s(cStr, L"%.0f%%", hw.cpuLoadPct);
                uint8_t cr = hw.cpuLoadPct >= 80.0f ? 255 : (hw.cpuLoadPct >= 50.0f ? 255 : 148);
                uint8_t cg = hw.cpuLoadPct >= 80.0f ? 105 : (hw.cpuLoadPct >= 50.0f ? 204 : 156);
                uint8_t cb = hw.cpuLoadPct >= 80.0f ? 97  : (hw.cpuLoadPct >= 50.0f ? 84  : 170);
                DrawTextStr(2, curInfoX, cy - 6.0f * s, cStr, cr, cg, cb, uiAlpha);
                curInfoX += static_cast<float>(MeasureTextWidth(2, cStr)) + 7.0f * s;
            }
            if (m_notchShowDndBadge && IsDndActive() && curInfoX + 14.0f * s < maxInfoX) {
                FillAACircle(curInfoX + 6.0f * s, cy, 6.2f * s, static_cast<uint8_t>(uiAlpha * 0.90f), 94, 92, 230);
                DrawTextStr(2, curInfoX + 2.0f * s, cy - 6.8f * s, L"\u263E", 255, 255, 255, uiAlpha);
                curInfoX += 16.0f * s;
            }
            if (m_notchShowCapsDot && (GetKeyState(VK_CAPITAL) & 1) != 0) {
                FillAACircle(leftX + 10.5f * s, cy + (m_pinnedTop ? 6.5f : 0.0f) * s, 2.0f * s, uiAlpha, 255, 184, 48);
            }
            // Sleek monochrome-dark Language / CAPS switch badge (NO harsh blue background!)
            if (m_showLayoutCapsInd && m_indBadgeTimer > 0.0f && m_indBadgeText[0]) {
                float pIn = ClampFloat(m_indBadgeTimer * 3.0f, 0.0f, 1.0f);
                uint8_t ba = static_cast<uint8_t>(uiAlpha * pIn);
                bool isCaps = (lstrcmpW(m_indBadgeText, L"CAPS") == 0);
                bool isRu = (lstrcmpW(m_indBadgeText, L"RU") == 0);
                uint8_t bgR = isCaps ? 34 : 24, bgG = isCaps ? 26 : 25, bgB = isCaps ? 18 : 30;
                uint8_t brR = isCaps ? 245 : 74, brG = isCaps ? 174 : 78, brB = isCaps ? 56 : 92;
                uint8_t dotR = isCaps ? 255 : (isRu ? 255 : 96);
                uint8_t dotG = isCaps ? 184 : (isRu ? 108 : 222);
                uint8_t dotB = isCaps ? 48  : (isRu ? 116 : 168);
                float bxW = 42.0f * s, bxH = 19.0f * s;
                float bx0 = leftX + padX + clkW + 6.0f * s;
                if (bx0 + bxW > maxInfoX) bx0 = maxInfoX - bxW;
                float by0 = cy - bxH * 0.5f;
                FillAARoundRect(bx0, by0, bx0 + bxW, by0 + bxH, bxH * 0.5f, static_cast<uint8_t>(ba * 0.96f), brR, brG, brB);
                FillAARoundRect(bx0 + 1.0f * s, by0 + 1.0f * s, bx0 + bxW - 1.0f * s, by0 + bxH - 1.0f * s, (bxH - 2.0f * s) * 0.5f, ba, bgR, bgG, bgB);
                FillAACircle(bx0 + 8.5f * s, cy, 2.3f * s, ba, dotR, dotG, dotB);
                int bw = MeasureTextWidth(2, m_indBadgeText);
                DrawTextStr(2, bx0 + 12.0f * s + ((bxW - 15.0f * s) - bw) * 0.5f, by0 + 2.8f * s, m_indBadgeText, 245, 246, 250, ba);
            }
        }
        // Ultra-thin crisp AA song progress bar along the bottom edge of collapsed pill / notch!
        if (m_notchShowMusicBar && m_hasMedia && m_durMs > 0) {
            float pFrac = ClampFloat(static_cast<float>(livePosMs) / static_cast<float>(m_durMs), 0.0f, 1.0f);
            float barPad = 18.0f * s;
            float bx0 = leftX + barPad, bx1 = rightX - barPad;
            float by = topY + m_curH - 3.0f * s;
            if (bx1 > bx0 + 20.0f * s) {
                FillAARoundRect(bx0, by, bx1, by + 1.8f * s, 0.9f * s, static_cast<uint8_t>(uiAlpha * 0.22f), 255, 255, 255);
                float fillX = bx0 + (bx1 - bx0) * pFrac;
                if (fillX > bx0 + 2.0f * s) {
                    FillAARoundRect(bx0, by, fillX, by + 1.8f * s, 0.9f * s, static_cast<uint8_t>(uiAlpha * 0.88f),
                                    m_coverAccRGB[0], m_coverAccRGB[1], m_coverAccRGB[2]);
                }
            }
        }
        // Idea 6: Soft amber pulsing border dot when a wireless device is < 20%
        if (m_lowBatPulseTimer > 0.0f) {
            float p = 0.5f + 0.5f * sinf(m_animTime * 7.0f);
            FillAACircle(leftX + 12.0f * s, topY + m_curH - 8.0f * s, (2.6f + 1.2f * p) * s,
                         static_cast<uint8_t>(uiAlpha * (0.55f + 0.45f * p)), 255, 168, 48);
        }
        // Idea 10: New Year twinkling garland bulbs along top rim (skipped in pure DekStyle Notch mode for crisp readability)
        if (m_holidayEasterEggs && !m_notchMode) {
            SYSTEMTIME stG = {};
            GetLocalTime(&stG);
            bool isNY = (stG.wMonth == 12 && stG.wDay >= 20) || (stG.wMonth == 1 && stG.wDay <= 10);
            if (isNY) {
                static const uint8_t kBulb[4][3] = { {255,96,108}, {255,214,88}, {96,238,148}, {112,196,255} };
                int nBulbs = 7;
                for (int bi = 0; bi < nBulbs; ++bi) {
                    float t = (bi + 0.5f) / nBulbs;
                    float gx = leftX + 16.0f * s + t * (m_curW - 32.0f * s);
                    float gy = topY + 2.5f * s + sinf(t * 3.14159f) * 2.2f * s;
                    float tw = 0.55f + 0.45f * sinf(m_animTime * 3.4f + bi * 1.4f);
                    FillAACircle(gx, gy, (2.0f + tw * 0.8f) * s, static_cast<uint8_t>(uiAlpha * tw),
                                 kBulb[bi & 3][0], kBulb[bi & 3][1], kBulb[bi & 3][2]);
                }
            }
        }
    }

    if (m_expandT > 0.35f) {
        // --- EXPANDED 4-TAB LIQUID GLASS PANEL ---
        uint8_t uiAlpha = static_cast<uint8_t>(255.0f * ClampFloat((m_expandT - 0.35f) / 0.65f, 0.0f, 1.0f));
        float pad = 16.0f * s;
        uint8_t tbR, tbG, tbB, taR, taG, taB, tlR, tlG, tlB, trR, trG, trB;
        GetEffectiveThemeColors(tbR, tbG, tbB, taR, taG, taB, tlR, tlG, tlB, trR, trG, trB);

        // Top Header: Clock + Tabs (hidden in Notch mode so icon toolbar stays crystal clear!)
        if (!m_notchMode) {
            DrawTextStr(0, leftX + pad, topY + 7.0f * s, timeBuf, 255, 255, 255, uiAlpha);
        }

        // Top Header: Standard pill tabs (+ Home!) OR sleek DekStyle Notch icon toolbar
        float tabY = topY + (m_notchMode ? 9.0f * s : 11.0f * s);
        float tabH = 22.0f * s;
        if (m_notchMode) {
            const wchar_t* nIcons[6] = { L"\u2302", L"\u25A3", L"\u266B", L"\u2600", L"\u25F4", L"\u2630" };
            const int nHits[6] = { HIT_TAB_HOME, HIT_TAB_SYSTEM, HIT_TAB_MUSIC, HIT_TAB_WEATHER, HIT_TAB_TIMER, HIT_TAB_NOTES };
            const IslandTab nTabs[6] = { IslandTab::Home, IslandTab::Telemetry, IslandTab::Music, IslandTab::Weather, IslandTab::Timer, IslandTab::Notes };
            float nx = leftX + pad;
            for (int ti = 0; ti < 6; ++ti) {
                bool active = (m_activeTab == nTabs[ti]);
                if (active) FillInnerTile(nx, tabY, nx + 24.0f * s, tabY + tabH, 7.0f * s, 42, true);
                int iw = MeasureTextWidth(1, nIcons[ti]);
                DrawTextStr(1, nx + (24.0f * s - iw) * 0.5f, tabY + 2.0f * s, nIcons[ti],
                            active ? 255 : 148, active ? 255 : 152, active ? 255 : 162, uiAlpha);
                AddHit(nx, tabY, nx + 24.0f * s, tabY + tabH, nHits[ti]);
                nx += 27.0f * s;
            }
            // Right utility icons + green battery pill (individually toggleable in DekStyle Notch tab!)
            float rx = rightX - pad;
            if (m_notchShowBattery && hw.hasBattery) {
                float bpW = 42.0f * s;
                float bx0 = rx - bpW;
                FillAARoundRect(bx0, tabY + 2.0f * s, rx, tabY + tabH - 2.0f * s, 5.0f * s, uiAlpha, 48, 198, 86);
                wchar_t bStr[12] = {};
                swprintf_s(bStr, L"%d%%", hw.batteryPct);
                int bw = MeasureTextWidth(2, bStr);
                DrawTextStr(2, bx0 + (bpW - bw) * 0.5f, tabY + 4.0f * s, bStr, 10, 20, 12, uiAlpha);
                rx = bx0 - 6.0f * s;
            }
            // Settings gear
            if (m_notchShowGearBtn) {
                FillInnerTile(rx - 22.0f * s, tabY, rx, tabY + tabH, 7.0f * s, 26);
                int gw = MeasureTextWidth(2, L"\u2699");
                DrawTextStr(2, rx - 22.0f * s + (22.0f * s - gw) * 0.5f, tabY + 3.5f * s, L"\u2699", 210, 214, 224, uiAlpha);
                AddHit(rx - 22.0f * s, tabY, rx, tabY + tabH, HIT_NOTCH_SETTINGS);
                rx -= 26.0f * s;
            }
            // Color picker quick button (crisp vector eyedropper)
            if (m_notchShowColorBtn) {
                FillInnerTile(rx - 22.0f * s, tabY, rx, tabY + tabH, 7.0f * s, 26);
                {
                    float ex = rx - 11.0f * s, ey = tabY + tabH * 0.5f;
                    DrawAACapsule(ex - 3.6f * s, ey + 3.6f * s, ex + 1.8f * s, ey - 1.8f * s, 1.2f * s, uiAlpha, 255, 132, 168);
                    FillAACircle(ex + 2.8f * s, ey - 2.8f * s, 1.9f * s, uiAlpha, 255, 132, 168);
                    FillAACircle(ex - 4.0f * s, ey + 4.0f * s, 0.85f * s, uiAlpha, 255, 188, 208);
                }
                AddHit(rx - 22.0f * s, tabY, rx, tabY + tabH, HIT_HOME_COLOR);
                rx -= 26.0f * s;
            }
            // Pin top button
            if (m_notchShowPinBtn) {
                FillInnerTile(rx - 22.0f * s, tabY, rx, tabY + tabH, 7.0f * s, m_pinnedTop ? 60 : 26, m_pinnedTop);
                float pCx = rx - 11.0f * s, pCy = tabY + tabH * 0.5f - 1.0f * s;
                FillAACircle(pCx, pCy - 2.0f * s, 2.5f * s, uiAlpha, m_pinnedTop ? 48 : 185, m_pinnedTop ? 209 : 190, m_pinnedTop ? 88 : 204);
                DrawAACapsule(pCx, pCy + 0.5f * s, pCx, pCy + 5.0f * s, 0.85f * s, uiAlpha, m_pinnedTop ? 48 : 185, m_pinnedTop ? 209 : 190, m_pinnedTop ? 88 : 204);
                AddHit(rx - 22.0f * s, tabY, rx, tabY + tabH, HIT_PIN_TOP);
            }
        } else {
        const wchar_t* tabLabels[6] = {
            L"\u2302",
            L"\u0421\u0438\u0441\u0442.", L"\u041f\u043b\u0435\u0435\u0440",
            L"\u041f\u043e\u0433\u043e\u0434\u0430", L"\u0410\u043d\u0437\u0430\u0439\u043c\u0435\u0440",
            L"\u0417\u0430\u043c\u0435\u0442\u043a\u0438"
        };
        const float tabWidths[6] = { 22.0f * s, 35.0f * s, 39.0f * s, 42.0f * s, 52.0f * s, 47.0f * s };
        const int tabHits[6] = { HIT_TAB_HOME, HIT_TAB_SYSTEM, HIT_TAB_MUSIC, HIT_TAB_WEATHER, HIT_TAB_TIMER, HIT_TAB_NOTES };
        const IslandTab tabEnums[6] = { IslandTab::Home, IslandTab::Telemetry, IslandTab::Music, IslandTab::Weather, IslandTab::Timer, IslandTab::Notes };
        float tabGap = 2.0f * s;
        float tx0 = leftX + pad + 48.0f * s;

        for (int ti = 0; ti < 6; ++ti) {
            float tw = tabWidths[ti];
            bool active = (m_activeTab == tabEnums[ti]);
            FillInnerTile(tx0, tabY, tx0 + tw, tabY + tabH, 10.0f * s,
                          static_cast<uint8_t>((active ? 68.0f : 22.0f) * (uiAlpha / 255.0f)), active);
            int lw = MeasureTextWidth(2, tabLabels[ti]);
            DrawTextStr(2, tx0 + (tw - lw) * 0.5f, tabY + 3.5f * s, tabLabels[ti],
                        active ? 255 : 190, active ? 255 : 210, active ? 255 : 235, uiAlpha);
            AddHit(tx0, tabY, tx0 + tw, tabY + tabH, tabHits[ti]);
            tx0 += tw + tabGap;
        }

        // Quick Utility Cluster: [⇄ Next Chibi] [⚡ Duo] [◈ Theme] [📌 Pin Above All Windows]
        float actBtnW = 19.0f * s;
        float actGap = 2.0f * s;
        float nextBx = tx0 + 2.5f * s;
        FillInnerTile(nextBx, tabY, nextBx + actBtnW, tabY + tabH, 8.0f * s,
                      static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)));
        int nSw = MeasureTextWidth(2, L"\u21C4");
        DrawTextStr(2, nextBx + (actBtnW - nSw) * 0.5f, tabY + 3.5f * s, L"\u21C4", trR, trG, trB, uiAlpha);
        AddHit(nextBx, tabY, nextBx + actBtnW, tabY + tabH, HIT_CHIBI_NEXT);

        float duoBx = nextBx + actBtnW + actGap;
        FillInnerTile(duoBx, tabY, duoBx + actBtnW, tabY + tabH, 8.0f * s,
                      static_cast<uint8_t>((m_guestActive ? 56.0f : 24.0f) * (uiAlpha / 255.0f)), m_guestActive);
        int dSw = MeasureTextWidth(2, L"\u26A1");
        DrawTextStr(2, duoBx + (actBtnW - dSw) * 0.5f, tabY + 3.5f * s, L"\u26A1",
                    m_guestActive ? taR : 235, m_guestActive ? taG : 238, m_guestActive ? taB : 175, uiAlpha);
        AddHit(duoBx, tabY, duoBx + actBtnW, tabY + tabH, HIT_CHIBI_DUO);

        float thmBx = duoBx + actBtnW + actGap;
        FillInnerTile(thmBx, tabY, thmBx + actBtnW, tabY + tabH, 8.0f * s,
                      static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)));
        float thmCx = thmBx + actBtnW * 0.5f, thmCy = tabY + tabH * 0.5f;
        FillAACircle(thmCx - 2.0f * s, thmCy - 1.5f * s, 2.3f * s, uiAlpha, taR, taG, taB);
        FillAACircle(thmCx + 2.2f * s, thmCy + 1.5f * s, 2.0f * s, uiAlpha, tlR, tlG, tlB);
        AddHit(thmBx, tabY, thmBx + actBtnW, tabY + tabH, HIT_THEME_NEXT);

        float pinBx = thmBx + actBtnW + actGap;
        FillInnerTile(pinBx, tabY, pinBx + actBtnW, tabY + tabH, 8.0f * s,
                      static_cast<uint8_t>((m_pinnedTop ? 62.0f : 24.0f) * (uiAlpha / 255.0f)), m_pinnedTop);
        float pCx = pinBx + actBtnW * 0.5f, pCy = tabY + tabH * 0.5f - 1.0f * s;
        uint8_t prR = m_pinnedTop ? taR : 185, prG = m_pinnedTop ? taG : 210, prB = m_pinnedTop ? taB : 235;
        FillAACircle(pCx, pCy - 2.0f * s, 2.8f * s, uiAlpha, prR, prG, prB);
        DrawAACapsule(pCx, pCy + 0.5f * s, pCx, pCy + 5.2f * s, 0.9f * s, uiAlpha, prR, prG, prB);
        AddHit(pinBx, tabY, pinBx + actBtnW, tabY + tabH, HIT_PIN_TOP);
        }

        float chibiX = rightX - 24.0f * s;
        float chibiY = topY + 21.0f * s;
        if (!m_notchMode) {
            m_chibiHitRect = {
                static_cast<LONG>(chibiX - 15.0f * s), static_cast<LONG>(chibiY - 15.0f * s),
                static_cast<LONG>(chibiX + 15.0f * s), static_cast<LONG>(chibiY + 15.0f * s)
            };
            AddHit(chibiX - 15.0f * s, chibiY - 15.0f * s, chibiX + 15.0f * s, chibiY + 15.0f * s, HIT_CHIBI);
            if (!m_perched && !m_retActive) {
                if (m_guestActive) {
                    float gx = chibiX - 24.0f * s;
                    m_guestHitRect = {
                        static_cast<LONG>(gx - 12.0f * s), static_cast<LONG>(chibiY - 13.0f * s),
                        static_cast<LONG>(gx + 12.0f * s), static_cast<LONG>(chibiY + 13.0f * s)
                    };
                    AddHit(gx - 12.0f * s, chibiY - 13.0f * s, gx + 12.0f * s, chibiY + 13.0f * s, HIT_GUEST_CHIBI);
                    m_chibiEngine.DrawDuo(chibiCanvas, m_chibi, m_guestType, chibiX, gx,
                                          chibiY, s * 0.86f, uiAlpha, m_lookX, m_lookY, audio.bass);
                } else {
                    m_guestHitRect = {};
                    m_chibiEngine.Draw(chibiCanvas, m_chibi, chibiX, chibiY, s * 0.86f, uiAlpha, m_lookX, m_lookY, audio.bass);
                }
            } else {
                FillAACircle(chibiX, chibiY, 5.0f * s, static_cast<uint8_t>(uiAlpha * 0.35f), 115, 225, 255);
                FillAACircle(chibiX, chibiY, 2.2f * s, static_cast<uint8_t>(uiAlpha * 0.75f), 195, 245, 255);
            }
            if (m_timerRunning || m_timerFinishTimer > 0.0f) {
                float frac = m_stopwatchMode
                    ? ClampFloat(fmodf(m_stopwatchSec, 60.0f) / 60.0f, 0.05f, 1.0f)
                    : ((m_timerTotalSec > 0) ? ClampFloat(m_timerRemainSec / static_cast<float>(m_timerTotalSec), 0.0f, 1.0f) : 0.0f);
                DrawTimerArc(chibiX, chibiY, 14.5f * s, frac, uiAlpha);
            }
        } else {
            m_chibiHitRect = {};
            m_guestHitRect = {};
        }

        float contentTop = topY + 42.0f * s;
        float contentW = m_curW - pad * 2.0f;
        float contentH = m_curH - 42.0f * s - pad;

        if (m_activeTab == IslandTab::Home && contentW > 60.0f && contentH > 40.0f) {
            // === HOME TAB (Screenshot 1 top half: 3 screenshot actions + 5 quick tools + crisp custom vector icons!) ===
            float gap = 8.0f * s;
            float topBtnH = 46.0f * s;
            float topBtnW = (contentW - gap * 2.0f) / 3.0f;
            struct TopAct { const wchar_t* lbl; uint8_t r, g, b; int hit; };
            static const TopAct kTop[3] = {
                { L"\u041e\u0431\u043b\u0430\u0441\u0442\u044c", 10, 132, 255, HIT_HOME_REGION },
                { L"\u0412\u0435\u0441\u044c \u044d\u043a\u0440\u0430\u043d", 94, 92, 230, HIT_HOME_FULLSCREEN },
                { L"\u0422\u0435\u043a\u0441\u0442 \u0441 \u044d\u043a\u0440\u0430\u043d\u0430", 255, 159, 10, HIT_HOME_OCR }
            };
            for (int i = 0; i < 3; ++i) {
                float x0 = leftX + pad + i * (topBtnW + gap);
                FillInnerTile(x0, contentTop, x0 + topBtnW, contentTop + topBtnH, topBtnH * 0.5f, 22);
                float icCx = x0 + 23.0f * s, icCy = contentTop + topBtnH * 0.5f;
                FillAACircle(icCx, icCy, 14.5f * s, uiAlpha, kTop[i].r, kTop[i].g, kTop[i].b);
                if (i == 0) {
                    // Crisp crop frame icon
                    DrawAACapsule(icCx - 4.2f * s, icCy - 6.0f * s, icCx - 4.2f * s, icCy + 4.2f * s, 0.9f * s, uiAlpha, 255, 255, 255);
                    DrawAACapsule(icCx - 6.0f * s, icCy - 4.0f * s, icCx + 4.2f * s, icCy - 4.0f * s, 0.9f * s, uiAlpha, 255, 255, 255);
                    DrawAACapsule(icCx - 4.2f * s, icCy + 4.2f * s, icCx + 6.0f * s, icCy + 4.2f * s, 0.9f * s, uiAlpha, 255, 255, 255);
                    DrawAACapsule(icCx + 4.2f * s, icCy - 4.0f * s, icCx + 4.2f * s, icCy + 6.0f * s, 0.9f * s, uiAlpha, 255, 255, 255);
                } else if (i == 1) {
                    // Crisp diagonal fullscreen expand arrows
                    DrawAACapsule(icCx - 4.5f * s, icCy + 4.5f * s, icCx + 4.5f * s, icCy - 4.5f * s, 0.95f * s, uiAlpha, 255, 255, 255);
                    DrawAACapsule(icCx + 0.8f * s, icCy - 4.5f * s, icCx + 4.5f * s, icCy - 4.5f * s, 0.95f * s, uiAlpha, 255, 255, 255);
                    DrawAACapsule(icCx + 4.5f * s, icCy - 4.5f * s, icCx + 4.5f * s, icCy - 0.8f * s, 0.95f * s, uiAlpha, 255, 255, 255);
                    DrawAACapsule(icCx - 4.5f * s, icCy + 0.8f * s, icCx - 4.5f * s, icCy + 4.5f * s, 0.95f * s, uiAlpha, 255, 255, 255);
                    DrawAACapsule(icCx - 4.5f * s, icCy + 4.5f * s, icCx - 0.8f * s, icCy + 4.5f * s, 0.95f * s, uiAlpha, 255, 255, 255);
                } else {
                    int iw = MeasureTextWidth(2, L"AA");
                    DrawTextStr(2, icCx - iw * 0.5f, icCy - 6.5f * s, L"AA", 255, 255, 255, uiAlpha);
                }
                DrawTextStr(2, x0 + 44.0f * s, icCy - 6.5f * s, kTop[i].lbl, 245, 245, 247, uiAlpha, static_cast<int>(topBtnW - 50.0f * s));
                AddHit(x0, contentTop, x0 + topBtnW, contentTop + topBtnH, kTop[i].hit);
            }

            // Middle row: 5 colored circular quick-tools with crisp custom anti-aliased vector icons!
            struct ToolBtn { const wchar_t* lbl; uint8_t br, bg, bb, fr, fg, fb; int hit; };
            static const ToolBtn kTools[5] = {
                { L"QR-\u043a\u043e\u0434", 16, 42, 24, 52, 214, 102, HIT_HOME_QR },
                { L"\u041f\u0438\u043f\u0435\u0442\u043a\u0430", 54, 18, 28, 255, 92, 134, HIT_HOME_COLOR },
                { L"\u0427\u0438\u0441\u0442\u044b\u0439 \u0442\u0435\u043a\u0441\u0442", 14, 42, 52, 76, 208, 242, HIT_HOME_PLAIN },
                { L"\u0417\u0430\u043f\u0438\u0441\u044c", 52, 22, 22, 255, 105, 97, HIT_HOME_REC },
                { L"\u041a\u043e\u043c\u0430\u043d\u0434\u0430", 30, 32, 36, 220, 224, 232, HIT_HOME_CMD }
            };
            float toolY = contentTop + topBtnH + 14.0f * s;
            float colW = contentW / 5.0f;
            for (int i = 0; i < 5; ++i) {
                float cxT = leftX + pad + colW * (i + 0.5f);
                float cyT = toolY + 20.0f * s;
                uint8_t fr = kTools[i].fr, fg = kTools[i].fg, fb = kTools[i].fb;
                FillAACircle(cxT, cyT, 20.0f * s, uiAlpha, kTools[i].br, kTools[i].bg, kTools[i].bb);
                if (i == 0) {
                    // Crisp 2x2 QR finder squares
                    FillAARoundRect(cxT - 7.0f * s, cyT - 7.0f * s, cxT - 1.5f * s, cyT - 1.5f * s, 1.2f * s, uiAlpha, fr, fg, fb);
                    FillAARoundRect(cxT - 5.2f * s, cyT - 5.2f * s, cxT - 3.3f * s, cyT - 3.3f * s, 0.5f * s, uiAlpha, kTools[i].br, kTools[i].bg, kTools[i].bb);
                    FillAARoundRect(cxT + 1.5f * s, cyT - 7.0f * s, cxT + 7.0f * s, cyT - 1.5f * s, 1.2f * s, uiAlpha, fr, fg, fb);
                    FillAARoundRect(cxT + 3.3f * s, cyT - 5.2f * s, cxT + 5.2f * s, cyT - 3.3f * s, 0.5f * s, uiAlpha, kTools[i].br, kTools[i].bg, kTools[i].bb);
                    FillAARoundRect(cxT - 7.0f * s, cyT + 1.5f * s, cxT - 1.5f * s, cyT + 7.0f * s, 1.2f * s, uiAlpha, fr, fg, fb);
                    FillAARoundRect(cxT - 5.2f * s, cyT + 3.3f * s, cxT - 3.3f * s, cyT + 5.2f * s, 0.5f * s, uiAlpha, kTools[i].br, kTools[i].bg, kTools[i].bb);
                    FillAARoundRect(cxT + 1.8f * s, cyT + 1.8f * s, cxT + 4.3f * s, cyT + 4.3f * s, 0.6f * s, uiAlpha, fr, fg, fb);
                    FillAARoundRect(cxT + 4.8f * s, cyT + 4.8f * s, cxT + 7.0f * s, cyT + 7.0f * s, 0.6f * s, uiAlpha, fr, fg, fb);
                } else if (i == 1) {
                    // Crisp eyedropper pipette
                    DrawAACapsule(cxT - 5.8f * s, cyT + 5.8f * s, cxT + 2.8f * s, cyT - 2.8f * s, 2.0f * s, uiAlpha, fr, fg, fb);
                    DrawAACapsule(cxT - 0.2f * s, cyT - 5.5f * s, cxT + 5.5f * s, cyT + 0.2f * s, 1.15f * s, uiAlpha, fr, fg, fb);
                    FillAACircle(cxT + 4.6f * s, cyT - 4.6f * s, 3.0f * s, uiAlpha, fr, fg, fb);
                    FillAACircle(cxT - 6.6f * s, cyT + 6.6f * s, 1.2f * s, uiAlpha, fr, fg, fb);
                } else if (i == 2) {
                    // Crisp angled eraser / clean text icon
                    DrawAACapsule(cxT - 4.8f * s, cyT + 2.0f * s, cxT + 3.2f * s, cyT - 5.5f * s, 4.0f * s, uiAlpha, fr, fg, fb);
                    DrawAACapsule(cxT - 4.2f * s, cyT + 2.0f * s, cxT - 0.6f * s, cyT + 5.4f * s, 1.5f * s, uiAlpha, kTools[i].br, kTools[i].bg, kTools[i].bb);
                    DrawAACapsule(cxT - 1.5f * s, cyT + 6.0f * s, cxT + 6.5f * s, cyT + 6.0f * s, 1.0f * s, uiAlpha, fr, fg, fb);
                } else if (i == 3) {
                    // Crisp video camera icon
                    FillAARoundRect(cxT - 7.5f * s, cyT - 5.0f * s, cxT + 3.0f * s, cyT + 5.0f * s, 2.2f * s, uiAlpha, fr, fg, fb);
                    FillTriangle(cxT + 2.8f * s, cyT - 0.8f * s, cxT + 7.8f * s, cyT - 4.4f * s, cxT + 7.8f * s, cyT + 4.4f * s, uiAlpha, fr, fg, fb);
                    FillAACircle(cxT - 3.8f * s, cyT - 1.4f * s, 1.4f * s, uiAlpha, kTools[i].br, kTools[i].bg, kTools[i].bb);
                } else {
                    // Crisp terminal prompt box ">_"
                    FillAARoundRect(cxT - 8.2f * s, cyT - 6.2f * s, cxT + 8.2f * s, cyT + 6.2f * s, 2.4f * s, uiAlpha, 22, 24, 28);
                    DrawAACapsule(cxT - 8.2f * s, cyT - 6.2f * s, cxT + 8.2f * s, cyT - 6.2f * s, 0.8f * s, uiAlpha, fr, fg, fb);
                    DrawAACapsule(cxT - 8.2f * s, cyT + 6.2f * s, cxT + 8.2f * s, cyT + 6.2f * s, 0.8f * s, uiAlpha, fr, fg, fb);
                    DrawAACapsule(cxT - 8.2f * s, cyT - 6.2f * s, cxT - 8.2f * s, cyT + 6.2f * s, 0.8f * s, uiAlpha, fr, fg, fb);
                    DrawAACapsule(cxT + 8.2f * s, cyT - 6.2f * s, cxT + 8.2f * s, cyT + 6.2f * s, 0.8f * s, uiAlpha, fr, fg, fb);
                    DrawAACapsule(cxT - 4.8f * s, cyT - 2.6f * s, cxT - 1.4f * s, cyT, 0.9f * s, uiAlpha, fr, fg, fb);
                    DrawAACapsule(cxT - 4.8f * s, cyT + 2.6f * s, cxT - 1.4f * s, cyT, 0.9f * s, uiAlpha, fr, fg, fb);
                    DrawAACapsule(cxT + 0.2f * s, cyT + 2.8f * s, cxT + 4.8f * s, cyT + 2.8f * s, 0.9f * s, uiAlpha, fr, fg, fb);
                }
                int lw = MeasureTextWidth(2, kTools[i].lbl);
                DrawTextStr(2, cxT - lw * 0.5f, cyT + 25.0f * s, kTools[i].lbl, 168, 170, 178, uiAlpha);
                AddHit(cxT - 26.0f * s, cyT - 22.0f * s, cxT + 26.0f * s, cyT + 38.0f * s, kTools[i].hit);
            }

            // Bottom row: Compact Music pill (64%) + Compact Weather pill (36%) with safe text clip margin!
            float botH = 54.0f * s;
            float botY = (topY + m_curH - pad) - botH;
            float musW = (contentW - gap) * 0.64f;
            float wxX0 = leftX + pad + musW + gap;
            FillInnerTile(leftX + pad, botY, leftX + pad + musW, botY + botH, 16.0f * s, 26);
            if (m_hasCover) DrawRoundedCover(m_coverPixels, leftX + pad + 9.0f * s, botY + 9.0f * s, 36.0f * s, 8.0f * s, uiAlpha);
            else FillAARoundRect(leftX + pad + 9.0f * s, botY + 9.0f * s, leftX + pad + 45.0f * s, botY + 45.0f * s, 8.0f * s, uiAlpha, 66, 52, 128);
            DrawTextStr(2, leftX + pad + 54.0f * s, botY + 12.0f * s, m_hasMedia ? m_trackTitle : L"\u041d\u0435\u0442 \u043c\u0443\u0437\u044b\u043a\u0438", 245, 245, 247, uiAlpha, static_cast<int>(musW - 150.0f * s));
            DrawTextStr(2, leftX + pad + 54.0f * s, botY + 28.0f * s, m_hasMedia ? m_trackArtist : L"Spotify / \u043f\u043b\u0435\u0435\u0440", 148, 150, 158, uiAlpha, static_cast<int>(musW - 150.0f * s));
            float mcX = leftX + pad + musW - 74.0f * s;
            DrawTextStr(1, mcX, botY + 18.0f * s, L"\u23EE", 220, 224, 232, uiAlpha);
            AddHit(mcX - 4.0f * s, botY + 12.0f * s, mcX + 20.0f * s, botY + 42.0f * s, HIT_MEDIA_PREV);
            DrawTextStr(1, mcX + 24.0f * s, botY + 18.0f * s, m_isPlaying ? L"\u23F8" : L"\u25B6", 255, 255, 255, uiAlpha);
            AddHit(mcX + 20.0f * s, botY + 12.0f * s, mcX + 44.0f * s, botY + 42.0f * s, HIT_MEDIA_PLAYPAUSE);
            DrawTextStr(1, mcX + 48.0f * s, botY + 18.0f * s, L"\u23ED", 220, 224, 232, uiAlpha);
            AddHit(mcX + 44.0f * s, botY + 12.0f * s, mcX + 68.0f * s, botY + 42.0f * s, HIT_MEDIA_NEXT);

            FillInnerTile(wxX0, botY, rightX - pad, botY + botH, 16.0f * s, 26);
            DrawWeatherIcon(m_weather.weatherCode, wxX0 + 24.0f * s, botY + botH * 0.5f, 24.0f * s, uiAlpha);
            wchar_t ht[16] = {};
            if (m_weather.hasData) swprintf_s(ht, L"%.0f\u00B0", m_weather.tempC);
            else wcscpy_s(ht, L"--\u00B0");
            DrawTextStr(3, wxX0 + 42.0f * s, botY + 8.0f * s, ht, 245, 245, 247, uiAlpha);
            DrawTextStr(2, wxX0 + 42.0f * s, botY + 30.0f * s, m_weather.cityName, 148, 150, 158, uiAlpha, static_cast<int>((rightX - pad) - wxX0 - 48.0f * s));
            AddHit(wxX0, botY, rightX - pad, botY + botH, HIT_TAB_WEATHER);
        } else if (m_activeTab == IslandTab::Telemetry && contentW > 60.0f && contentH > 40.0f) {
            // === ENHANCED SYSTEM TAB (User #5: CPU/GPU/RAM + Discord mic/deafen + DND 30/60/120 + Mic/Cam privacy + Device Battery) ===
            float gap = 7.0f * s;
            float tileH = 56.0f * s;
            float cardW = (contentW - gap * 2.0f) / 3.0f;
            float tx = leftX + pad;

            // CPU (#0A84FF bar)
            {
                FillInnerTile(tx, contentTop, tx + cardW, contentTop + tileH, 12.0f * s, 24);
                DrawTextStr(2, tx + 10.0f * s, contentTop + 6.0f * s, L"CPU", 150, 154, 162, uiAlpha);
                if (hw.cpuTempC >= 0.0f) {
                    wchar_t tb[12] = {}; swprintf_s(tb, L"%.0f\u00B0", hw.cpuTempC);
                    int tw = MeasureTextWidth(2, tb);
                    uint8_t tr, tg, tbC; GetTempColor(hw.cpuTempC, tr, tg, tbC);
                    DrawTextStr(2, tx + cardW - 10.0f * s - tw, contentTop + 6.0f * s, tb, tr, tg, tbC, uiAlpha);
                }
                wchar_t lb[16] = {}; swprintf_s(lb, L"%.0f%%", hw.cpuLoadPct);
                DrawTextStr(3, tx + 10.0f * s, contentTop + 21.0f * s, lb, 248, 248, 250, uiAlpha);
                FillProgressBar(tx + 10.0f * s, contentTop + tileH - 10.0f * s, tx + cardW - 10.0f * s, contentTop + tileH - 6.0f * s,
                                hw.cpuLoadPct, 10, 132, 255, 64, 168, 255);
                tx += cardW + gap;
            }
            // GPU (#30D158 bar)
            {
                FillInnerTile(tx, contentTop, tx + cardW, contentTop + tileH, 12.0f * s, 24);
                DrawTextStr(2, tx + 10.0f * s, contentTop + 6.0f * s, L"GPU", 150, 154, 162, uiAlpha);
                if (hw.gpuTempC >= 0.0f) {
                    wchar_t tb[12] = {}; swprintf_s(tb, L"%.0f\u00B0", hw.gpuTempC);
                    int tw = MeasureTextWidth(2, tb);
                    uint8_t tr, tg, tbC; GetTempColor(hw.gpuTempC, tr, tg, tbC);
                    DrawTextStr(2, tx + cardW - 10.0f * s - tw, contentTop + 6.0f * s, tb, tr, tg, tbC, uiAlpha);
                }
                float gLoad = hw.gpuLoadPct >= 0.0f ? hw.gpuLoadPct : 0.0f;
                wchar_t lb[16] = {};
                if (hw.gpuLoadPct >= 0.0f) swprintf_s(lb, L"%.0f%%", gLoad); else wcscpy_s(lb, L"--%");
                DrawTextStr(3, tx + 10.0f * s, contentTop + 21.0f * s, lb, 248, 248, 250, uiAlpha);
                FillProgressBar(tx + 10.0f * s, contentTop + tileH - 10.0f * s, tx + cardW - 10.0f * s, contentTop + tileH - 6.0f * s,
                                gLoad, 48, 209, 88, 92, 232, 130);
                tx += cardW + gap;
            }
            // RAM (#BF5AF2 bar)
            {
                FillInnerTile(tx, contentTop, tx + cardW, contentTop + tileH, 12.0f * s, 24);
                DrawTextStr(2, tx + 10.0f * s, contentTop + 6.0f * s, L"MEMORY", 150, 154, 162, uiAlpha);
                wchar_t lb[24] = {}; swprintf_s(lb, L"%.1f/%.0f GB", hw.ramUsedGb, hw.ramTotalGb);
                DrawTextStr(3, tx + 10.0f * s, contentTop + 21.0f * s, lb, 248, 248, 250, uiAlpha);
                FillProgressBar(tx + 10.0f * s, contentTop + tileH - 10.0f * s, tx + cardW - 10.0f * s, contentTop + tileH - 6.0f * s,
                                hw.ramLoadPct, 191, 90, 242, 218, 128, 255);
            }

            // Row 2: 100% Real-Synced Mic & Discord Audio card + Do Not Disturb (30m / 1h / 2h / Off) card
            float r2Y = contentTop + tileH + gap;
            float r2H = 74.0f * s;
            float halfW = (contentW - gap) * 0.5f;
            float dX0 = leftX + pad;
            FillInnerTile(dX0, r2Y, dX0 + halfW, r2Y + r2H, 13.0f * s, 22);
            FillAACircle(dX0 + 24.0f * s, r2Y + 24.0f * s, 14.0f * s, uiAlpha, m_micMuted ? 255 : 88, m_micMuted ? 69 : 101, m_micMuted ? 58 : 242);
            DrawTextStr(2, dX0 + 19.0f * s, r2Y + 17.5f * s, m_micMuted ? L"\u2715" : L"M", 255, 255, 255, uiAlpha);
            DrawTextStr(2, dX0 + 44.0f * s, r2Y + 12.0f * s, L"\u0410\u0443\u0434\u0438\u043e / Discord", 245, 245, 247, uiAlpha);
            const wchar_t* dSt = m_discordAudioFound ? L"\u0421\u0438\u043d\u0445\u0440\u043e\u043d. \u0441 Windows"
                               : (m_discordRunning ? L"Discord: \u043d\u0435\u0442 \u0437\u0432\u0443\u043a\u0430" : L"Discord \u043d\u0435 \u0437\u0430\u043f\u0443\u0449\u0435\u043d");
            DrawTextStr(2, dX0 + 44.0f * s, r2Y + 26.0f * s, dSt,
                        m_discordAudioFound ? 98 : 136, m_discordAudioFound ? 228 : 138, m_discordAudioFound ? 142 : 148, uiAlpha);
            float dbW = (halfW - 26.0f * s) * 0.5f;
            float dbY = r2Y + 46.0f * s;
            FillInnerTile(dX0 + 10.0f * s, dbY, dX0 + 10.0f * s + dbW, dbY + 20.0f * s, 10.0f * s, m_micMuted ? 60 : 26, m_micMuted);
            const wchar_t* micLbl = !m_micAvailable ? L"\u041c\u0438\u043a: \u2014"
                                  : (m_micMuted ? L"\u041c\u0438\u043a: \u0432\u044b\u043a\u043b" : L"\u041c\u0438\u043a: \u0432\u043a\u043b");
            int mlw = MeasureTextWidth(2, micLbl);
            DrawTextStr(2, dX0 + 10.0f * s + (dbW - mlw) * 0.5f, dbY + 3.0f * s, micLbl, m_micMuted ? 255 : 230, m_micMuted ? 110 : 232, m_micMuted ? 102 : 240, uiAlpha);
            AddHit(dX0 + 10.0f * s, dbY, dX0 + 10.0f * s + dbW, dbY + 20.0f * s, HIT_SYS_DISCORD_MIC);

            float dfX = dX0 + 16.0f * s + dbW;
            FillInnerTile(dfX, dbY, dfX + dbW, dbY + 20.0f * s, 10.0f * s, m_discordMuted ? 60 : 26, m_discordMuted);
            const wchar_t* dfLbl = !m_discordAudioFound ? L"DS: \u2014"
                                 : (m_discordMuted ? L"DS: \u0432\u044b\u043a\u043b" : L"DS: \u0432\u043a\u043b");
            int dlw = MeasureTextWidth(2, dfLbl);
            DrawTextStr(2, dfX + (dbW - dlw) * 0.5f, dbY + 3.0f * s, dfLbl, m_discordMuted ? 255 : 230, m_discordMuted ? 110 : 232, m_discordMuted ? 102 : 240, uiAlpha);
            AddHit(dfX, dbY, dfX + dbW, dbY + 20.0f * s, HIT_SYS_DISCORD_DEAF);

            // Do Not Disturb card (highlights actual active duration!)
            float dndX0 = dX0 + halfW + gap;
            bool dndOn = IsDndActive();
            FillInnerTile(dndX0, r2Y, rightX - pad, r2Y + r2H, 13.0f * s, 22);
            FillAACircle(dndX0 + 24.0f * s, r2Y + 24.0f * s, 14.0f * s, uiAlpha, dndOn ? 94 : 68, dndOn ? 92 : 70, dndOn ? 230 : 120);
            DrawTextStr(2, dndX0 + 19.0f * s, r2Y + 17.5f * s, L"\u263E", 255, 255, 255, uiAlpha);
            DrawTextStr(2, dndX0 + 44.0f * s, r2Y + 12.0f * s, L"\u041d\u0435 \u0431\u0435\u0441\u043f\u043e\u043a\u043e\u0438\u0442\u044c", 245, 245, 247, uiAlpha);
            wchar_t dndSt[32] = L"\u0412\u044b\u043a\u043b";
            if (dndOn) {
                uint64_t remSec = (m_dndUntilMs - GetTickCount64()) / 1000ULL;
                swprintf_s(dndSt, L"%llu:%02llu", remSec / 60, remSec % 60);
            }
            DrawTextStr(2, dndX0 + 44.0f * s, r2Y + 26.0f * s, dndSt, dndOn ? 158 : 136, dndOn ? 162 : 138, dndOn ? 255 : 148, uiAlpha);
            const wchar_t* dBtns[4] = { L"30\u043c", L"1\u0447", L"2\u0447", L"\u0412\u044b\u043a\u043b" };
            const int dVals[4] = { 30, 60, 120, 0 };
            const int dHits[4] = { HIT_SYS_DND_30, HIT_SYS_DND_60, HIT_SYS_DND_120, HIT_SYS_DND_OFF };
            float dBw = (halfW - 29.0f * s) / 4.0f;
            for (int k = 0; k < 4; ++k) {
                float bx0 = dndX0 + 10.0f * s + k * (dBw + 3.0f * s);
                bool hi = dndOn ? (m_dndSelectedMin == dVals[k]) : (k == 3);
                FillInnerTile(bx0, dbY, bx0 + dBw, dbY + 20.0f * s, 10.0f * s, hi ? 48 : 24, hi);
                int kw = MeasureTextWidth(2, dBtns[k]);
                DrawTextStr(2, bx0 + (dBw - kw) * 0.5f, dbY + 3.0f * s, dBtns[k], hi ? 255 : 210, hi ? 255 : 214, hi ? 255 : 224, uiAlpha);
                AddHit(bx0, dbY, bx0 + dBw, dbY + 20.0f * s, dHits[k]);
            }

            // Row 3: Clickable Mic & Camera privacy indicator + Clickable Device Batteries!
            float r3Y = r2Y + r2H + gap;
            float r3H = (topY + m_curH - pad) - r3Y;
            if (r3H < 44.0f * s) r3H = 44.0f * s;
            FillInnerTile(dX0, r3Y, dX0 + halfW, r3Y + r3H, 12.0f * s, 20);
            DrawTextStr(2, dX0 + 10.0f * s, r3Y + 7.0f * s, L"\u041c\u0418\u041a\u0420\u041e\u0424\u041e\u041d \u0418 \u041a\u0410\u041c\u0415\u0420\u0410", 136, 138, 146, uiAlpha);
            DrawTextStr(2, dX0 + 10.0f * s, r3Y + 24.0f * s, m_privacyStatus,
                        m_privacyActive ? 255 : 220, m_privacyActive ? 159 : 222, m_privacyActive ? 10 : 230, uiAlpha, static_cast<int>(halfW - 20.0f * s));
            AddHit(dX0, r3Y, dX0 + halfW, r3Y + r3H, HIT_SYS_PRIVACY_OPEN);

            FillInnerTile(dndX0, r3Y, rightX - pad, r3Y + r3H, 12.0f * s, 20);
            DrawTextStr(2, dndX0 + 10.0f * s, r3Y + 7.0f * s, L"\u0417\u0410\u0420\u042f\u0414 \u0423\u0421\u0422\u0420\u041e\u0419\u0421\u0422\u0412", 136, 138, 146, uiAlpha);
            if (m_wireless.count > 0) {
                wchar_t dStr[96] = {};
                if (m_wireless.count >= 2) {
                    swprintf_s(dStr, L"%s %d%% \u00B7 %s %d%%", m_wireless.items[0].name, m_wireless.items[0].pct, m_wireless.items[1].name, m_wireless.items[1].pct);
                } else {
                    swprintf_s(dStr, L"%s %d%%", m_wireless.items[0].name, m_wireless.items[0].pct);
                }
                uint8_t br, bg, bb; GetBatteryColor(m_wireless.items[0].pct, br, bg, bb);
                DrawTextStr(2, dndX0 + 10.0f * s, r3Y + 24.0f * s, dStr, br, bg, bb, uiAlpha, static_cast<int>(halfW - 20.0f * s));
            } else if (hw.hasBattery) {
                wchar_t bStr[48] = {};
                swprintf_s(bStr, L"\u041d\u043e\u0443\u0442\u0431\u0443\u043a: %d%%%s", hw.batteryPct, hw.acOnline ? L" \u26A1" : L"");
                uint8_t br, bg, bb; GetBatteryColor(hw.batteryPct, br, bg, bb);
                DrawTextStr(2, dndX0 + 10.0f * s, r3Y + 24.0f * s, bStr, br, bg, bb, uiAlpha, static_cast<int>(halfW - 20.0f * s));
            } else {
                DrawTextStr(2, dndX0 + 10.0f * s, r3Y + 24.0f * s, L"\u041d\u0435\u0442 \u0443\u0441\u0442\u0440\u043e\u0439\u0441\u0442\u0432 (\u043a\u043b\u0438\u043a \u2014 \u043e\u0431\u043d.)", 162, 164, 174, uiAlpha, static_cast<int>(halfW - 20.0f * s));
            }
            AddHit(dndX0, r3Y, rightX - pad, r3Y + r3H, HIT_SYS_BATTERY_REFRESH);
        } else if (m_activeTab == IslandTab::Music && contentW > 60.0f && contentH > 40.0f) {
            // === TAB 2: STUDIO MUSIC PLAYER + ADAPTIVE COVER GLOW + KARAOKE / 16EQ ===
            float covSz = 62.0f * s;
            float covX = leftX + pad;
            float covY = contentTop + 1.0f * s;

            uint8_t c0R = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAccRGB[0] : taR;
            uint8_t c0G = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAccRGB[1] : taG;
            uint8_t c0B = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAccRGB[2] : taB;
            uint8_t c1R = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAltRGB[0] : tlR;
            uint8_t c1G = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAltRGB[1] : tlG;
            uint8_t c1B = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAltRGB[2] : tlB;

            // Soft adaptive ambient halo behind album cover / vinyl!
            FillAACircle(covX + covSz * 0.5f, covY + covSz * 0.5f, covSz * (0.58f + audio.bass * 0.08f),
                         static_cast<uint8_t>(uiAlpha * (m_isPlaying ? 0.24f : 0.11f)), c0R, c0G, c0B);
            FillAACircle(covX + covSz * 0.5f, covY + covSz * 0.5f, covSz * 0.50f,
                         static_cast<uint8_t>(uiAlpha * 0.18f), c1R, c1G, c1B);

            if (m_vinylMode) {
                DrawVinylCover(m_hasCover ? m_coverPixels : nullptr, covX + covSz * 0.5f, covY + covSz * 0.5f,
                               covSz * 0.49f, m_vinylAngle, uiAlpha);
            } else if (m_hasCover) {
                DrawRoundedCover(m_coverPixels, covX, covY, covSz, 13.0f * s, uiAlpha);
                FillInnerTile(covX, covY, covX + covSz, covY + covSz, 13.0f * s, 0, true);
            } else {
                FillInnerTile(covX, covY, covX + covSz, covY + covSz, 13.0f * s, 34, true);
                DrawTextStr(0, covX + 22.0f * s, covY + 15.0f * s, L"\u266B", c0R, c0G, c0B, uiAlpha);
            }
            AddHit(covX, covY, covX + covSz, covY + covSz, HIT_MEDIA_COVER);

            float infoX = covX + covSz + 12.0f * s;
            float eqW = 68.0f * s;
            float eqX0 = rightX - pad - eqW;
            int infoMaxW = static_cast<int>((eqX0 - 8.0f * s) - infoX);
            if (m_hasMedia) {
                DrawTextStr(1, infoX, covY + 1.0f * s, m_trackTitle[0] ? m_trackTitle : L"\u0411\u0435\u0437 \u043d\u0430\u0437\u0432\u0430\u043d\u0438\u044f", 252, 254, 255, uiAlpha, infoMaxW);
                DrawTextStr(2, infoX, covY + 19.5f * s, m_trackArtist[0] ? m_trackArtist : L"\u041d\u0435\u0438\u0437\u0432\u0435\u0441\u0442\u043d\u044b\u0439 \u0438\u0441\u043f\u043e\u043b\u043d\u0438\u0442\u0435\u043b\u044c", 184, 208, 238, uiAlpha, infoMaxW);
            } else {
                DrawTextStr(1, infoX, covY + 5.0f * s, L"\u041c\u0443\u0437\u044b\u043a\u0430 \u043d\u0435 \u0438\u0433\u0440\u0430\u0435\u0442", 224, 238, 255, uiAlpha, infoMaxW);
                DrawTextStr(2, infoX, covY + 23.0f * s, L"\u0412\u043a\u043b\u044e\u0447\u0438\u0442\u0435 \u0442\u0440\u0435\u043a \u0432 \u043f\u043b\u0435\u0435\u0440\u0435", 158, 184, 214, uiAlpha, infoMaxW);
            }

            // Live 8-band WASAPI Spectrum Visualizer mini-card
            float eqH = 33.0f * s;
            FillInnerTile(eqX0, covY, rightX - pad, covY + eqH, 9.0f * s,
                          static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)));
            for (int bi = 0; bi < 8; ++bi) {
                float lvl = ClampFloat(m_eqSmooth[bi], 0.08f, 1.0f);
                float bx = eqX0 + (7.5f + bi * 7.5f) * s;
                float barMaxH = 22.0f * s;
                float barH = barMaxH * lvl;
                float botY = covY + eqH - 5.5f * s;
                float t = static_cast<float>(bi) / 7.0f;
                uint8_t br = static_cast<uint8_t>(c0R + (c1R - c0R) * t);
                uint8_t bg = static_cast<uint8_t>(c0G + (c1G - c0G) * t);
                uint8_t bb = static_cast<uint8_t>(c0B + (c1B - c0B) * t);
                DrawAACapsule(bx, botY - barH, bx, botY, 1.95f * s,
                              static_cast<uint8_t>(uiAlpha * (audio.active ? 0.96f : 0.40f)), br, bg, bb);
            }

            // Elevated Transport Controls: [Prev] (Play/Pause) [Next] + Tactile Volume Roller!
            float btnW = 28.0f * s, playW = 34.0f * s, btnH = 24.0f * s, btnGap = 5.0f * s;
            float btnY = covY + 38.0f * s;
            {
                // Prev
                float bx0 = infoX;
                FillInnerTile(bx0, btnY, bx0 + btnW, btnY + btnH, 9.0f * s,
                              static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)));
                int sw = MeasureTextWidth(2, L"\u23EE");
                DrawTextStr(2, bx0 + (btnW - sw) * 0.5f, btnY + 4.5f * s, L"\u23EE", 240, 248, 255, uiAlpha);
                AddHit(bx0, btnY, bx0 + btnW, btnY + btnH, HIT_MEDIA_PREV);

                // Luminous Play / Pause centerpiece
                float px0 = bx0 + btnW + btnGap;
                FillAACircle(px0 + playW * 0.5f, btnY + btnH * 0.5f, 15.5f * s,
                             static_cast<uint8_t>(uiAlpha * (m_isPlaying ? 0.30f : 0.16f)), c0R, c0G, c0B);
                FillInnerTile(px0, btnY - 1.0f * s, px0 + playW, btnY + btnH + 1.0f * s, 12.0f * s,
                              static_cast<uint8_t>(74.0f * (uiAlpha / 255.0f)), true);
                const wchar_t* pp = m_isPlaying ? L"\u23F8" : L"\u25B6";
                int pw = MeasureTextWidth(2, pp);
                DrawTextStr(2, px0 + (playW - pw) * 0.5f, btnY + 4.5f * s, pp, 255, 255, 255, uiAlpha);
                AddHit(px0, btnY - 1.0f * s, px0 + playW, btnY + btnH + 1.0f * s, HIT_MEDIA_PLAYPAUSE);

                // Next
                float nx0 = px0 + playW + btnGap;
                FillInnerTile(nx0, btnY, nx0 + btnW, btnY + btnH, 9.0f * s,
                              static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)));
                int nw = MeasureTextWidth(2, L"\u23ED");
                DrawTextStr(2, nx0 + (btnW - nw) * 0.5f, btnY + 4.5f * s, L"\u23ED", 240, 248, 255, uiAlpha);
                AddHit(nx0, btnY, nx0 + btnW, btnY + btnH, HIT_MEDIA_NEXT);
            }

            // Volume Mute + Rolling Knurled Volume Wheel ("роллер")
            float muteW = 24.0f * s;
            float muteX0 = infoX + btnW * 2.0f + playW + btnGap * 2.0f + 8.0f * s;
            bool muted = audio.muted || audio.volume01 <= 0.005f;
            FillInnerTile(muteX0, btnY, muteX0 + muteW, btnY + btnH, 8.0f * s,
                          static_cast<uint8_t>((muted ? 54.0f : 26.0f) * (uiAlpha / 255.0f)), muted);
            const wchar_t* mSym = muted ? L"\u2715" : L"\u266A";
            int mw = MeasureTextWidth(2, mSym);
            DrawTextStr(2, muteX0 + (muteW - mw) * 0.5f, btnY + 3.5f * s, mSym,
                        muted ? 255 : 195, muted ? 130 : 238, muted ? 140 : 255, uiAlpha);
            AddHit(muteX0, btnY, muteX0 + muteW, btnY + btnH, HIT_MEDIA_VOL_MUTE);

            float rollX0 = muteX0 + muteW + 5.0f * s;
            float rollX1 = rightX - pad;
            float rollW = rollX1 - rollX0;
            if (rollW > 40.0f * s) {
                FillInnerTile(rollX0, btnY, rollX1, btnY + btnH, 9.0f * s,
                              static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)), m_volDragging);
                float fillV = ClampFloat((audio.muted || !audio.hasMusicSession) ? 0.0f : audio.volume01, 0.0f, 1.0f);
                uint8_t vr0 = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAccRGB[0] : taR;
                uint8_t vg0 = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAccRGB[1] : taG;
                uint8_t vb0 = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAccRGB[2] : taB;
                uint8_t vr1 = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAltRGB[0] : tlR;
                uint8_t vg1 = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAltRGB[1] : tlG;
                uint8_t vb1 = (m_adaptiveCoverGlass && m_hasCover) ? m_coverAltRGB[2] : tlB;
                FillProgressBar(rollX0 + 4.0f * s, btnY + 4.0f * s, rollX1 - 4.0f * s, btnY + btnH - 4.0f * s,
                                fillV * 100.0f, vr0, vg0, vb0, vr1, vg1, vb1);

                // Tactile rolling cylinder notches inside the roller track!
                float notchStep = 5.5f * s;
                float phase = fmodf(m_volRollerPhase * s, notchStep);
                if (phase < 0.0f) phase += notchStep;
                for (float nx = rollX0 + 6.0f * s + phase; nx < rollX1 - 6.0f * s; nx += notchStep) {
                    bool isLit = nx <= rollX0 + 4.0f * s + (rollW - 8.0f * s) * fillV;
                    DrawAACapsule(nx, btnY + 6.5f * s, nx, btnY + btnH - 6.5f * s, 0.55f * s,
                                  static_cast<uint8_t>((isLit ? 150.0f : 70.0f) * (uiAlpha / 255.0f)), 255, 255, 255);
                }

                // Glowing thumb + Music-only % indicator
                float thumbX = rollX0 + 6.0f * s + (rollW - 12.0f * s) * fillV;
                FillAACircle(thumbX, btnY + btnH * 0.5f, 4.2f * s, uiAlpha, 245, 250, 255);
                wchar_t volTxt[16] = {};
                if (!audio.hasMusicSession) swprintf_s(volTxt, L"--%%");
                else if (muted) swprintf_s(volTxt, L"\u0412\u044b\u043a\u043b");
                else swprintf_s(volTxt, L"%d%%", static_cast<int>(audio.volume01 * 100.0f + 0.5f));
                int vtw = MeasureTextWidth(2, volTxt);
                DrawTextStr(2, (thumbX > rollX0 + rollW * 0.55f) ? (rollX0 + 8.0f * s) : (rollX1 - 6.0f * s - vtw),
                            btnY + 3.5f * s, volTxt, 255, 255, 255, static_cast<uint8_t>(uiAlpha * 0.92f));

                m_volHitRect = { static_cast<LONG>(rollX0), static_cast<LONG>(btnY),
                                 static_cast<LONG>(rollX1), static_cast<LONG>(btnY + btnH) };
                AddHit(rollX0, btnY, rollX1, btnY + btnH, HIT_MEDIA_VOL_ROLLER);
            }

            // Seek progress bar + time labels (leave room for micro sync trim if lyrics loaded!)
            float barY0 = covY + covSz + 10.0f * s;
            float syncBoxW = (m_lyricCount > 0) ? 58.0f * s : 0.0f;
            wchar_t posStr[16] = {}, durStr[16] = {};
            FormatTimeMmSs(livePosMs, posStr, 16);
            FormatTimeMmSs(m_durMs, durStr, 16);
            int pw = MeasureTextWidth(2, posStr);
            int dw = MeasureTextWidth(2, durStr);
            float barX0 = leftX + pad + static_cast<float>(pw) + 6.0f * s;
            float durX = rightX - pad - syncBoxW - static_cast<float>(dw);
            float barX1 = durX - 6.0f * s;
            if (barX1 < barX0 + 16.0f * s) barX1 = barX0 + 16.0f * s;
            DrawTextStr(2, leftX + pad, barY0 - 4.0f * s, posStr, 185, 210, 238, uiAlpha);
            DrawTextStr(2, durX, barY0 - 4.0f * s, durStr, 185, 210, 238, uiAlpha);

            if (m_lyricCount > 0) {
                float sx0 = rightX - pad - syncBoxW + 6.0f * s;
                float swBtn = 24.0f * s;
                FillInnerTile(sx0, barY0 - 4.0f * s, sx0 + swBtn, barY0 + 11.0f * s, 5.0f * s,
                              static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)));
                DrawTextStr(2, sx0 + 6.0f * s, barY0 - 4.5f * s, L"-", 190, 230, 255, uiAlpha);
                AddHit(sx0, barY0 - 4.0f * s, sx0 + swBtn, barY0 + 11.0f * s, HIT_MEDIA_SYNC_MINUS);

                FillInnerTile(sx0 + swBtn + 3.0f * s, barY0 - 4.0f * s, rightX - pad, barY0 + 11.0f * s, 5.0f * s,
                              static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)));
                DrawTextStr(2, sx0 + swBtn + 8.0f * s, barY0 - 4.5f * s, L"+", 190, 230, 255, uiAlpha);
                AddHit(sx0 + swBtn + 3.0f * s, barY0 - 4.0f * s, rightX - pad, barY0 + 11.0f * s, HIT_MEDIA_SYNC_PLUS);
            }

            float pct = (m_durMs > 0) ? (static_cast<float>(livePosMs) * 100.0f / static_cast<float>(m_durMs)) : 0.0f;
            FillProgressBar(barX0, barY0 + 1.0f * s, barX1, barY0 + 6.0f * s, pct, c0R, c0G, c0B, c1R, c1G, c1B);
            if (m_durMs > 0) {
                float skX = barX0 + (barX1 - barX0) * ClampFloat(pct * 0.01f, 0.0f, 1.0f);
                FillAACircle(skX, barY0 + 3.5f * s, 6.2f * s, static_cast<uint8_t>(uiAlpha * 0.28f), c0R, c0G, c0B);
                FillAACircle(skX, barY0 + 3.5f * s, 3.6f * s, uiAlpha, 255, 255, 255);
            }
            m_seekHitRect = { static_cast<LONG>(barX0), static_cast<LONG>(barY0 - 5.0f * s),
                              static_cast<LONG>(barX1), static_cast<LONG>(barY0 + 12.0f * s) };
            AddHit(barX0, barY0 - 5.0f * s, barX1, barY0 + 12.0f * s, HIT_MEDIA_SEEK);

            // Live Scrolling Karaoke Lyrics + Optional Music Visualizer + 16-Band Extended Equalizer!
            float lyrTop = barY0 + 14.0f * s;
            float lyrBot = topY + m_curH - pad;
            if (lyrBot > lyrTop + 28.0f * s) {
                FillInnerTile(leftX + pad, lyrTop, rightX - pad, lyrBot, 12.0f * s,
                              static_cast<uint8_t>(24.0f * (uiAlpha / 255.0f)));

                float fxBtnY = lyrTop + 4.0f * s, fxBtnH = 17.0f * s;
                float eqBtnX = rightX - pad - 44.0f * s;
                float vzBtnX = eqBtnX - 38.0f * s;
                float vnBtnX = vzBtnX - 46.0f * s;
                FillInnerTile(vnBtnX, fxBtnY, vnBtnX + 43.0f * s, fxBtnY + fxBtnH, 5.5f * s,
                              static_cast<uint8_t>((m_vinylMode ? 60.0f : 18.0f) * (uiAlpha / 255.0f)), m_vinylMode);
                DrawTextStr(2, vnBtnX + 5.5f * s, fxBtnY + 1.5f * s, L"\u0412\u0438\u043d\u0438\u043b", m_vinylMode ? 255 : 170, m_vinylMode ? 228 : 196, m_vinylMode ? 156 : 220, uiAlpha);
                AddHit(vnBtnX, fxBtnY, vnBtnX + 43.0f * s, fxBtnY + fxBtnH, HIT_MEDIA_COVER);

                FillInnerTile(vzBtnX, fxBtnY, vzBtnX + 35.0f * s, fxBtnY + fxBtnH, 5.5f * s,
                              static_cast<uint8_t>((m_musicVisualizerEnabled ? 60.0f : 18.0f) * (uiAlpha / 255.0f)), m_musicVisualizerEnabled);
                DrawTextStr(2, vzBtnX + 8.0f * s, fxBtnY + 1.5f * s, L"Viz", m_musicVisualizerEnabled ? 140 : 170, 232, 255, uiAlpha);
                AddHit(vzBtnX, fxBtnY, vzBtnX + 35.0f * s, fxBtnY + fxBtnH, HIT_MEDIA_VIZ_TOGGLE);

                FillInnerTile(eqBtnX, fxBtnY, rightX - pad - 4.0f * s, fxBtnY + fxBtnH, 5.0f * s,
                              static_cast<uint8_t>((m_extendedEqEnabled ? 60.0f : 18.0f) * (uiAlpha / 255.0f)), m_extendedEqEnabled);
                DrawTextStr(2, eqBtnX + 4.0f * s, fxBtnY + 1.5f * s, L"16EQ", m_extendedEqEnabled ? 255 : 170, m_extendedEqEnabled ? 222 : 196, 128, uiAlpha);
                AddHit(eqBtnX, fxBtnY, rightX - pad - 4.0f * s, fxBtnY + fxBtnH, HIT_MEDIA_EQ_TOGGLE);

                if (m_musicVisualizerEnabled && audio.active) {
                    float vw = contentW - 20.0f * s;
                    float vh = (lyrBot - lyrTop) - 18.0f * s;
                    float vMidY = (lyrTop + lyrBot) * 0.5f + 4.0f * s;
                    int segs = 28;
                    for (int si = 0; si < segs; ++si) {
                        float u = static_cast<float>(si) / (segs - 1);
                        int bIdx = ClampInt(static_cast<int>(u * 15.0f), 0, 15);
                        float amp = ClampFloat(m_eq16Smooth[bIdx], 0.05f, 1.0f) * vh * 0.36f;
                        float sx = leftX + pad + 10.0f * s + u * vw;
                        DrawAACapsule(sx, vMidY - amp, sx, vMidY + amp, 1.6f * s,
                                      static_cast<uint8_t>(uiAlpha * 0.24f),
                                      static_cast<uint8_t>(85 + 155 * u),
                                      static_cast<uint8_t>(224 - 65 * u), 255);
                    }
                }

                if (m_extendedEqEnabled) {
                    // Interactive 16-Band Parametric/Graphic EQ (presets + draggable sliders + per-app VB-Cable status!)
                    float prY = lyrTop + 3.0f * s;
                    float prH = 16.5f * s;
                    float prX = leftX + pad + 8.0f * s;
                    float prW = 36.0f * s;
                    int actP = m_eqEngine.ActivePreset();
                    for (int pi = 0; pi < kEqPresetCount; ++pi) {
                        bool isAct = (pi == actP);
                        FillInnerTile(prX, prY, prX + prW, prY + prH, 4.5f * s,
                                      static_cast<uint8_t>((isAct ? 64.0f : 18.0f) * (uiAlpha / 255.0f)), isAct);
                        const wchar_t* pn = GetEqPresetName(pi);
                        int ptw = MeasureTextWidth(2, pn);
                        DrawTextStr(2, prX + (prW - ptw) * 0.5f, prY + 1.0f * s, pn,
                                    isAct ? 255 : 178, isAct ? 232 : 202, isAct ? 140 : 228, uiAlpha);
                        AddHit(prX, prY, prX + prW, prY + prH, HIT_MEDIA_EQ_PRESET_0 + pi);
                        prX += prW + 3.5f * s;
                    }

                    float eqPadX = leftX + pad + 12.0f * s;
                    float eqTotalW = contentW - 24.0f * s;
                    float eqStep = eqTotalW / static_cast<float>(kEqBandCount);
                    float eqTopY = lyrTop + 24.0f * s;
                    float eqBotY = lyrBot - 22.0f * s;
                    float eqAreaH = eqBotY - eqTopY;
                    if (eqAreaH < 26.0f * s) eqAreaH = 26.0f * s;
                    float eqMidY = eqTopY + eqAreaH * 0.5f;

                    m_eqAreaRect = {
                        static_cast<LONG>(eqPadX), static_cast<LONG>(eqTopY),
                        static_cast<LONG>(eqPadX + eqTotalW), static_cast<LONG>(eqBotY)
                    };

                    // Subtle 0 dB center line
                    DrawAACapsule(eqPadX, eqMidY, eqPadX + eqTotalW, eqMidY, 0.6f * s,
                                  static_cast<uint8_t>(uiAlpha * 0.28f), 190, 215, 240);

                    for (int b = 0; b < kEqBandCount; ++b) {
                        float bx = eqPadX + b * eqStep + eqStep * 0.5f;
                        float db = m_eqEngine.GetBandGainDb(b);
                        float gainLin = m_eqEngine.GetLinearGainForBand(b);
                        float lvl = ClampFloat(m_eq16Smooth[b] * ClampFloat(gainLin, 0.25f, 1.55f), 0.04f, 1.0f);
                        float t = b / 15.0f;
                        uint8_t br = static_cast<uint8_t>(88 + 162 * t);
                        uint8_t bg = static_cast<uint8_t>(232 - 86 * t);
                        uint8_t bb = static_cast<uint8_t>(255 - 40 * t);

                        DrawAACapsule(bx, eqBotY - eqAreaH * lvl * 0.85f, bx, eqBotY, eqStep * 0.20f,
                                      static_cast<uint8_t>(uiAlpha * (audio.active ? 0.24f : 0.09f)), br, bg, bb);

                        DrawAACapsule(bx, eqTopY + 2.0f * s, bx, eqBotY - 2.0f * s, 0.85f * s,
                                      static_cast<uint8_t>(uiAlpha * 0.30f), 170, 196, 224);

                        float norm = ClampFloat((db + 12.0f) / 24.0f, 0.0f, 1.0f);
                        float knobY = eqBotY - norm * eqAreaH;
                        DrawAACapsule(bx, eqMidY, bx, knobY, 1.8f * s,
                                      static_cast<uint8_t>(uiAlpha * 0.90f), br, bg, bb);

                        bool hot = (m_eqActiveBand == b);
                        FillAACircle(bx, knobY, (hot ? 4.2f : 3.2f) * s, uiAlpha, 255, 255, 255);
                        FillAACircle(bx, knobY, (hot ? 2.6f : 1.9f) * s, uiAlpha, br, bg, bb);

                        if (b % 2 == 0 || b == 15) {
                            const wchar_t* fl = GetEqBandLabel(b);
                            int fw = MeasureTextWidth(2, fl);
                            DrawTextStr(2, bx - fw * 0.5f, eqBotY + 2.0f * s, fl, 152, 182, 212, static_cast<uint8_t>(uiAlpha * 0.82f));
                        }
                    }

                    wchar_t eqSt[64] = {};
                    m_eqEngine.GetStatusText(eqSt, 64);
                    int stW = MeasureTextWidth(2, eqSt);
                    bool dspOk = m_eqEngine.IsDspRunning();
                    bool cabOk = m_eqEngine.IsVirtualCableDetected();
                    DrawTextStr(2, cx - stW * 0.5f, lyrBot - 13.0f * s, eqSt,
                                dspOk ? 48 : (cabOk ? 186 : 148),
                                dspOk ? 209 : (cabOk ? 214 : 154),
                                dspOk ? 88 : (cabOk ? 236 : 168), uiAlpha);
                    AddHit(cx - stW * 0.5f - 6.0f * s, lyrBot - 15.0f * s, cx + stW * 0.5f + 6.0f * s, lyrBot, HIT_MEDIA_EQ_STATUS);
                } else {
                int lyrMaxW = static_cast<int>(contentW - 22.0f * s);
                if (m_lyricCount > 0) {
                    int centerIdx = activeLyricIdx >= 0 ? activeLyricIdx : 0;
                    float rowH = (lyrBot - lyrTop - 10.0f * s) / 3.0f;
                    int boxMinY = static_cast<int>(floorf(lyrTop + 3.0f * s));
                    int boxMaxY = static_cast<int>(ceilf(lyrBot - 2.0f * s));

                    float tSwap = ClampFloat(m_lineTransT, 0.0f, 1.0f);
                    float invSwap = 1.0f - tSwap;
                    float easeSwap = 1.0f - invSwap * invSwap * invSwap;
                    float slideOffsetY = (activeLyricIdx > 0 || m_lyricSwapDir < 0)
                        ? static_cast<float>(m_lyricSwapDir) * rowH * (1.0f - easeSwap)
                        : 0.0f;

                    float dotY = lyrTop + 5.0f * s + rowH + 8.0f * s + slideOffsetY * 0.25f;
                    if (activeLyricIdx >= 0 && dotY > boxMinY && dotY < boxMaxY) {
                        FillAACircle(leftX + pad + 9.0f * s, dotY, 2.2f * s, uiAlpha, 105, 232, 255);
                    }

                    for (int r = -1; r <= 3; ++r) {
                        int idx = centerIdx - 1 + r;
                        if (idx < 0 || idx >= m_lyricCount) continue;
                        bool isCur = (idx == activeLyricIdx);
                        float ry = lyrTop + 5.0f * s + r * rowH + slideOffsetY;
                        if (ry > lyrBot || ry + rowH < lyrTop) continue;

                        float baseRowX = leftX + pad + 16.0f * s;
                        float rowDrawX = baseRowX;
                        if (isCur) {
                            int lw = MeasureTextWidth(1, m_lyrics[idx].text);
                            if (lw > lyrMaxW) {
                                float over = static_cast<float>(lw - lyrMaxW);
                                if (glowX < 1e4f) {
                                    rowDrawX -= ClampFloat(glowX - static_cast<float>(lyrMaxW) * 0.48f, 0.0f, over);
                                } else {
                                    float activeT = m_lyricLineTime > 0.55f ? (m_lyricLineTime - 0.55f) : 0.0f;
                                    rowDrawX -= over * (0.5f - 0.5f * cosf(activeT * 1.15f));
                                }
                            }
                            int rClipW = static_cast<int>(ceilf((baseRowX + static_cast<float>(lyrMaxW)) - rowDrawX));
                            DrawKaraokeGlowLine(1, rowDrawX, ry, m_lyrics[idx].text,
                                                glowX, activeW0, activeW1, uiAlpha,
                                                rClipW, static_cast<int>(floorf(baseRowX)), boxMinY, boxMaxY);
                        } else {
                            // Crossfade previous center row cleanly down from bright -> muted
                            float distFromMid = fabsf((ry - (lyrTop + 5.0f * s + rowH)) / (rowH > 1.0f ? rowH : 1.0f));
                            float edgeA = ClampFloat(1.15f - distFromMid * 0.45f, 0.25f, 0.72f);
                            uint8_t mutA = static_cast<uint8_t>(static_cast<float>(uiAlpha) * edgeA);
                            int rClipW = static_cast<int>(ceilf((baseRowX + static_cast<float>(lyrMaxW)) - rowDrawX));
                            DrawTextStr(2, rowDrawX, ry, m_lyrics[idx].text, 175, 198, 226, mutA,
                                        rClipW, static_cast<int>(floorf(baseRowX)), boxMinY, boxMaxY);
                        }
                    }
                } else {
                    const wchar_t* msg = m_hasMedia
                        ? L"\u0421\u0438\u043d\u0445\u0440\u043e\u043d\u043d\u044b\u0439 \u0442\u0435\u043a\u0441\u0442 (\u043a\u0430\u0440\u0430\u043e\u043a\u0435) \u043d\u0435 \u043d\u0430\u0439\u0434\u0435\u043d"
                        : L"\u0417\u0434\u0435\u0441\u044c \u043f\u043e\u044f\u0432\u0438\u0442\u0441\u044f \u0442\u0435\u043a\u0441\u0442 \u043f\u0435\u0441\u043d\u0438 (\u043a\u0430\u0440\u0430\u043e\u043a\u0435)";
                    DrawTextStr(2, leftX + pad + 14.0f * s, lyrTop + (lyrBot - lyrTop) * 0.38f, msg, 165, 190, 220, uiAlpha, lyrMaxW);
                }
                }
            }
        } else if (m_activeTab == IslandTab::Weather && contentW > 60.0f && contentH > 40.0f) {
            // === TAB 3: WEATHER + CITY SEARCH + LIVE WEATHER SYNC + 7-DAY FORECAST ===
            float boxH = 24.0f * s;
            float liveBtnW = 84.0f * s;
            float refBtnW = 26.0f * s;
            float boxX0 = leftX + pad;
            float boxX1 = rightX - pad - refBtnW - liveBtnW - 12.0f * s;
            FillInnerTile(boxX0, contentTop, boxX1, contentTop + boxH, 9.0f * s,
                          static_cast<uint8_t>((m_citySearchMode ? 48.0f : 26.0f) * (uiAlpha / 255.0f)), m_citySearchMode);
            AddHit(boxX0, contentTop, boxX1, contentTop + boxH, HIT_WEATHER_SEARCH_BOX);

            if (m_citySearchMode) {
                wchar_t sBuf[64] = {};
                if (m_searchQuery[0]) {
                    bool blink = ((m_animTime * 2.0f) - floorf(m_animTime * 2.0f)) < 0.55f;
                    swprintf_s(sBuf, L"\u041f\u043e\u0438\u0441\u043a: %s%s", m_searchQuery, blink ? L"|" : L"");
                    DrawTextStr(2, boxX0 + 10.0f * s, contentTop + 5.0f * s, sBuf, 255, 255, 255, uiAlpha, static_cast<int>(boxX1 - boxX0 - 16.0f * s));
                } else {
                    DrawTextStr(2, boxX0 + 10.0f * s, contentTop + 5.0f * s, L"\u0412\u0432\u0435\u0434\u0438\u0442\u0435 \u0433\u043e\u0440\u043e\u0434...", 180, 205, 232, uiAlpha, static_cast<int>(boxX1 - boxX0 - 16.0f * s));
                }
            } else {
                wchar_t cLabel[80] = {};
                swprintf_s(cLabel, L"%s (\u0438\u0437\u043c.)", m_weather.cityName);
                DrawTextStr(2, boxX0 + 10.0f * s, contentTop + 5.0f * s, cLabel, 240, 248, 255, uiAlpha, static_cast<int>(boxX1 - boxX0 - 16.0f * s));
            }

            // Live weather sync toggle button + Refresh button
            float liveX0 = boxX1 + 6.0f * s;
            float liveX1 = liveX0 + liveBtnW;
            FillInnerTile(liveX0, contentTop, liveX1, contentTop + boxH, 9.0f * s,
                          static_cast<uint8_t>((m_liveWeatherSync ? 62.0f : 22.0f) * (uiAlpha / 255.0f)), m_liveWeatherSync);
            const wchar_t* liveLbl = m_liveWeatherSync ? L"\u2726 \u0416\u0438\u0432\u0430\u044f: \u0412\u041a\u041b" : L"\u0416\u0438\u0432\u0430\u044f: \u0412\u042b\u041a\u041b";
            int llw = MeasureTextWidth(2, liveLbl);
            DrawTextStr(2, liveX0 + (liveBtnW - llw) * 0.5f, contentTop + 5.0f * s, liveLbl,
                        m_liveWeatherSync ? 130 : 180, m_liveWeatherSync ? 245 : 205, 255, uiAlpha);
            AddHit(liveX0, contentTop, liveX1, contentTop + boxH, HIT_WEATHER_LIVE_TOGGLE);

            float refX0 = liveX1 + 6.0f * s;
            FillInnerTile(refX0, contentTop, rightX - pad, contentTop + boxH, 9.0f * s,
                          static_cast<uint8_t>(28.0f * (uiAlpha / 255.0f)));
            DrawTextStr(2, refX0 + 8.0f * s, contentTop + 4.5f * s, L"\u21BB", 210, 235, 255, uiAlpha);
            AddHit(refX0, contentTop, rightX - pad, contentTop + boxH, HIT_WEATHER_REFRESH);

            float bodyTop = contentTop + boxH + 8.0f * s;
            float bodyBot = topY + m_curH - pad;

            if (m_citySearchMode) {
                // Quick-city preset chips + search dropdown results
                float chipW = (contentW - 3.0f * 6.0f * s) * 0.25f;
                float chipH = 21.0f * s;
                for (int q = 0; q < 4; ++q) {
                    float qx0 = leftX + pad + q * (chipW + 6.0f * s);
                    FillInnerTile(qx0, bodyTop, qx0 + chipW, bodyTop + chipH, 8.0f * s, static_cast<uint8_t>(30.0f * (uiAlpha / 255.0f)));
                    int lw = MeasureTextWidth(2, kQuickCities[q].label);
                    DrawTextStr(2, qx0 + (chipW - lw) * 0.5f, bodyTop + 3.0f * s, kQuickCities[q].label, 235, 245, 255, uiAlpha);
                    AddHit(qx0, bodyTop, qx0 + chipW, bodyTop + chipH, HIT_WEATHER_PRESET_0 + q);
                }

                float listTop = bodyTop + chipH + 8.0f * s;
                if (m_citySearch.searching) {
                    DrawTextStr(2, leftX + pad + 4.0f * s, listTop + 6.0f * s, L"\u041f\u043e\u0438\u0441\u043a \u0433\u043e\u0440\u043e\u0434\u0430...", 190, 215, 245, uiAlpha);
                } else if (m_citySearch.count > 0) {
                    float rowH = 22.0f * s;
                    for (int i = 0; i < m_citySearch.count && listTop + (i + 1) * rowH <= bodyBot + 4.0f * s; ++i) {
                        float ry0 = listTop + i * (rowH + 3.0f * s);
                        FillInnerTile(leftX + pad, ry0, rightX - pad, ry0 + rowH, 8.0f * s, static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)));
                        wchar_t line[100] = {};
                        if (m_citySearch.items[i].region[0]) swprintf_s(line, L"%s \u2014 %s", m_citySearch.items[i].name, m_citySearch.items[i].region);
                        else lstrcpynW(line, m_citySearch.items[i].name, 100);
                        DrawTextStr(2, leftX + pad + 8.0f * s, ry0 + 3.5f * s, line, 245, 250, 255, uiAlpha, static_cast<int>(contentW - 16.0f * s));
                        AddHit(leftX + pad, ry0, rightX - pad, ry0 + rowH, HIT_WEATHER_RESULT_0 + i);
                    }
                } else if (lstrlenW(m_searchQuery) >= 2) {
                    const wchar_t* errTxt = m_citySearch.error
                        ? L"\u041e\u0448\u0438\u0431\u043a\u0430 \u0441\u0435\u0442\u0438 \u2014 \u043f\u0440\u043e\u0432\u0435\u0440\u044c\u0442\u0435 \u0438\u043d\u0442\u0435\u0440\u043d\u0435\u0442"
                        : L"\u041d\u0438\u0447\u0435\u0433\u043e \u043d\u0435 \u043d\u0430\u0439\u0434\u0435\u043d\u043e";
                    DrawTextStr(2, leftX + pad + 4.0f * s, listTop + 6.0f * s, errTxt, 210, 200, 225, uiAlpha);
                }
            } else {
                // === 2x4 WEATHER BENTO DASHBOARD (Exact match to Screenshot 1 bottom half!) ===
                float g = 6.5f * s;
                float cellW = (contentW - g * 3.0f) * 0.25f;
                float cellH = ((bodyBot - bodyTop) - g) * 0.5f;
                if (cellH < 68.0f * s) cellH = 68.0f * s;

                // Row 0 Col 0: Current City + Temp + Hi/Lo
                {
                    float cx0 = leftX + pad, cy0 = bodyTop;
                    FillInnerTile(cx0, cy0, cx0 + cellW, cy0 + cellH, 12.0f * s, 24);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + 6.0f * s, m_weather.cityName, 148, 150, 158, uiAlpha, static_cast<int>(cellW - 18.0f * s));
                    DrawWeatherIcon(m_weather.weatherCode, cx0 + 21.0f * s, cy0 + 34.0f * s, 20.0f * s, uiAlpha);
                    wchar_t tS[16] = {};
                    if (m_weather.hasData) swprintf_s(tS, L"%.0f\u00B0", m_weather.tempC); else wcscpy_s(tS, L"--\u00B0");
                    DrawTextStr(0, cx0 + 36.0f * s, cy0 + 18.0f * s, tS, 250, 250, 252, uiAlpha);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + cellH - 29.0f * s, m_weather.hasData ? m_weather.conditionText : L"\u0417\u0430\u0433\u0440\u0443\u0437\u043a\u0430...", 216, 218, 226, uiAlpha, static_cast<int>(cellW - 16.0f * s));
                    if (m_weather.hasData && m_weather.dayCount > 0) {
                        wchar_t fl[40] = {};
                        swprintf_s(fl, L"\u041e\u0449. %.0f\u00B0 \u2191%.0f\u00B0 \u2193%.0f\u00B0", m_weather.feelsLikeC, m_weather.days[0].maxC, m_weather.days[0].minC);
                        DrawTextStr(2, cx0 + 9.0f * s, cy0 + cellH - 16.0f * s, fl, 140, 142, 150, uiAlpha, static_cast<int>(cellW - 14.0f * s));
                    }
                }
                // Row 0 Col 1: Wind Compass Rose
                {
                    float cx0 = leftX + pad + (cellW + g), cy0 = bodyTop;
                    FillInnerTile(cx0, cy0, cx0 + cellW, cy0 + cellH, 12.0f * s, 24);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + 6.0f * s, L"\u0412\u0415\u0422\u0415\u0420", 148, 150, 158, uiAlpha);
                    float compCx = cx0 + 30.0f * s, compCy = cy0 + cellH * 0.5f + 8.0f * s, compR = 18.0f * s;
                    for (int k = 0; k < 24; ++k) {
                        float a = k * 0.2618f;
                        FillAACircle(compCx + cosf(a) * compR, compCy + sinf(a) * compR, 0.8f * s, static_cast<uint8_t>(uiAlpha * 0.35f), 160, 164, 174);
                    }
                    float ang = (static_cast<float>(m_weather.windDirDeg) - 90.0f) * 0.017453f;
                    DrawAACapsule(compCx - cosf(ang) * compR * 0.65f, compCy - sinf(ang) * compR * 0.65f,
                                  compCx + cosf(ang) * compR * 0.68f, compCy + sinf(ang) * compR * 0.68f,
                                  1.2f * s, uiAlpha, 245, 245, 248);
                    FillAACircle(compCx + cosf(ang) * compR * 0.68f, compCy + sinf(ang) * compR * 0.68f, 2.2f * s, uiAlpha, 255, 255, 255);
                    float ms = m_weather.windKmh * (1.0f / 3.6f);
                    wchar_t ws[16] = {}; swprintf_s(ws, L"%.1f \u043c/\u0441", ms);
                    DrawTextStr(2, cx0 + 54.0f * s, compCy - 11.0f * s, ws, 245, 245, 247, uiAlpha);
                    static const wchar_t* kDir[8] = { L"\u0421", L"\u0421\u0412", L"\u0412", L"\u042e\u0412", L"\u042e", L"\u042e\u0417", L"\u0417", L"\u0421\u0417" };
                    int dIdx = ((m_weather.windDirDeg + 22) / 45) & 7;
                    DrawTextStr(2, cx0 + 54.0f * s, compCy + 3.0f * s, kDir[dIdx], 148, 150, 158, uiAlpha);
                }
                // Row 0 Col 2: Humidity % + Progress Bar
                {
                    float cx0 = leftX + pad + (cellW + g) * 2.0f, cy0 = bodyTop;
                    FillInnerTile(cx0, cy0, cx0 + cellW, cy0 + cellH, 12.0f * s, 24);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + 6.0f * s, L"\u0412\u041b\u0410\u0416\u041d\u041e\u0421\u0422\u042c", 148, 150, 158, uiAlpha);
                    wchar_t hs[12] = {}; swprintf_s(hs, L"%d%%", m_weather.humidityPct);
                    DrawTextStr(3, cx0 + 9.0f * s, cy0 + 23.0f * s, hs, 248, 248, 250, uiAlpha);
                    FillProgressBar(cx0 + 9.0f * s, cy0 + cellH - 26.0f * s, cx0 + cellW - 9.0f * s, cy0 + cellH - 22.0f * s,
                                    static_cast<float>(m_weather.humidityPct), 76, 198, 255, 118, 224, 255);
                    const wchar_t* hLbl = m_weather.humidityPct < 35 ? L"\u0421\u0443\u0445\u043e" : (m_weather.humidityPct > 70 ? L"\u0412\u043b\u0430\u0436\u043d\u043e" : L"\u041a\u043e\u043c\u0444\u043e\u0440\u0442\u043d\u043e");
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + cellH - 17.0f * s, hLbl, 148, 150, 158, uiAlpha);
                }
                // Row 0 Col 3: Pressure Radial Arc Gauge (mmHg)
                {
                    float cx0 = leftX + pad + (cellW + g) * 3.0f, cy0 = bodyTop;
                    FillInnerTile(cx0, cy0, cx0 + cellW, cy0 + cellH, 12.0f * s, 24);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + 6.0f * s, L"\u0414\u0410\u0412\u041b\u0415\u041d\u0418\u0415", 148, 150, 158, uiAlpha);
                    float gCx = cx0 + cellW * 0.5f, gCy = cy0 + cellH * 0.5f + 10.0f * s, gR = 19.0f * s;
                    float frac = ClampFloat((m_weather.pressureMmHg - 710.0f) / 80.0f, 0.08f, 1.0f);
                    for (int k = 0; k <= 26; ++k) {
                        float u = k / 26.0f;
                        float a = 2.356f + u * 4.712f;
                        uint8_t colV = (u <= frac) ? 248 : 66;
                        FillAACircle(gCx + cosf(a) * gR, gCy + sinf(a) * gR, 1.4f * s, uiAlpha, colV, colV, colV);
                    }
                    wchar_t ps[12] = {}; swprintf_s(ps, L"%d", m_weather.pressureMmHg);
                    int pw = MeasureTextWidth(2, ps);
                    DrawTextStr(2, gCx - pw * 0.5f, gCy - 6.0f * s, ps, 248, 248, 250, uiAlpha);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + cellH - 16.0f * s, L"\u043c\u043c \u0440\u0442. \u0441\u0442.", 140, 142, 150, uiAlpha);
                }

                // Row 1 Col 0: Sun Arc + Sunrise / Sunset
                float r1Y = bodyTop + cellH + g;
                {
                    float cx0 = leftX + pad, cy0 = r1Y;
                    FillInnerTile(cx0, cy0, cx0 + cellW, cy0 + cellH, 12.0f * s, 24);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + 6.0f * s, L"\u0421\u041e\u041b\u041d\u0426\u0415", 148, 150, 158, uiAlpha);
                    float ax0 = cx0 + 12.0f * s, ax1 = cx0 + cellW - 12.0f * s, baseY = cy0 + cellH - 22.0f * s;
                    for (int k = 0; k <= 16; ++k) {
                        float u = k / 16.0f;
                        float sx = ax0 + (ax1 - ax0) * u;
                        float sy = baseY - sinf(u * 3.14159f) * 24.0f * s;
                        FillAACircle(sx, sy, 1.0f * s, static_cast<uint8_t>(uiAlpha * 0.45f), 190, 192, 200);
                    }
                    SYSTEMTIME stL = {}; GetLocalTime(&stL);
                    float dayU = ClampFloat(((stL.wHour + stL.wMinute / 60.0f) - 7.0f) / 12.0f, 0.0f, 1.0f);
                    float dotX = ax0 + (ax1 - ax0) * dayU;
                    float dotY = baseY - sinf(dayU * 3.14159f) * 24.0f * s;
                    FillAACircle(dotX, dotY, 4.2f * s, static_cast<uint8_t>(uiAlpha * 0.4f), 255, 208, 48);
                    FillAACircle(dotX, dotY, 2.5f * s, uiAlpha, 255, 218, 64);
                    wchar_t sr[16] = {}, ss[16] = {};
                    swprintf_s(sr, L"\u2191%s", m_weather.sunrise);
                    swprintf_s(ss, L"\u2193%s", m_weather.sunset);
                    int ssw = MeasureTextWidth(2, ss);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + cellH - 16.0f * s, sr, 152, 154, 162, uiAlpha);
                    DrawTextStr(2, cx0 + cellW - 9.0f * s - ssw, cy0 + cellH - 16.0f * s, ss, 152, 154, 162, uiAlpha);
                }
                // Row 1 Col 1: UV Index Rainbow Bar
                {
                    float cx0 = leftX + pad + (cellW + g), cy0 = r1Y;
                    FillInnerTile(cx0, cy0, cx0 + cellW, cy0 + cellH, 12.0f * s, 24);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + 6.0f * s, L"\u0423\u0424-\u0418\u041d\u0414\u0415\u041a\u0421", 148, 150, 158, uiAlpha);
                    wchar_t uvS[12] = {}; swprintf_s(uvS, L"%.0f", m_weather.uvIndex);
                    DrawTextStr(3, cx0 + 9.0f * s, cy0 + 23.0f * s, uvS, 248, 248, 250, uiAlpha);
                    const wchar_t* uLbl = m_weather.uvIndex < 3 ? L"\u041d\u0438\u0437\u043a\u0438\u0439" : (m_weather.uvIndex < 6 ? L"\u0421\u0440\u0435\u0434\u043d\u0438\u0439" : L"\u0412\u044b\u0441\u043e\u043a\u0438\u0439");
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + cellH - 27.0f * s, uLbl, 148, 150, 158, uiAlpha);
                    float bx0 = cx0 + 9.0f * s, bx1 = cx0 + cellW - 9.0f * s, by = cy0 + cellH - 12.0f * s;
                    for (int k = 0; k < 20; ++k) {
                        float u = k / 19.0f;
                        uint8_t rC = u < 0.5f ? static_cast<uint8_t>(92 + u * 320) : 255;
                        uint8_t gC = u < 0.5f ? 218 : static_cast<uint8_t>(218 - (u - 0.5f) * 320);
                        uint8_t bC = u > 0.72f ? static_cast<uint8_t>((u - 0.72f) * 800) : 64;
                        float sx = bx0 + (bx1 - bx0) * u;
                        FillAACircle(sx, by, 1.8f * s, uiAlpha, rC, gC, bC);
                    }
                    float uPos = ClampFloat(m_weather.uvIndex / 11.0f, 0.0f, 1.0f);
                    FillAACircle(bx0 + (bx1 - bx0) * uPos, by, 3.0f * s, uiAlpha, 255, 255, 255);
                }
                // Row 1 Col 2: Precipitation mm + %
                {
                    float cx0 = leftX + pad + (cellW + g) * 2.0f, cy0 = r1Y;
                    FillInnerTile(cx0, cy0, cx0 + cellW, cy0 + cellH, 12.0f * s, 24);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + 6.0f * s, L"\u041e\u0421\u0410\u0414\u041a\u0418", 148, 150, 158, uiAlpha);
                    wchar_t pm[16] = {}; swprintf_s(pm, L"%.1f \u043c\u043c", m_weather.precipMm);
                    DrawTextStr(3, cx0 + 9.0f * s, cy0 + 23.0f * s, pm, 248, 248, 250, uiAlpha);
                    wchar_t pp[32] = {}; swprintf_s(pp, L"\u0428\u0430\u043d\u0441 %d%%", m_weather.precipProbPct);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + cellH - 18.0f * s, pp, 148, 150, 158, uiAlpha);
                }
                // Row 1 Col 3: Hourly Forecast (4 slots)
                {
                    float cx0 = leftX + pad + (cellW + g) * 3.0f, cy0 = r1Y;
                    FillInnerTile(cx0, cy0, cx0 + cellW, cy0 + cellH, 12.0f * s, 24);
                    DrawTextStr(2, cx0 + 9.0f * s, cy0 + 6.0f * s, L"\u041f\u041e \u0427\u0410\u0421\u0410\u041c", 148, 150, 158, uiAlpha);
                    int nh = m_weather.hourlyCount > 0 ? m_weather.hourlyCount : 4;
                    float hrW = (cellW - 10.0f * s) / 4.0f;
                    for (int k = 0; k < nh && k < 4; ++k) {
                        float hx = cx0 + 5.0f * s + k * hrW + hrW * 0.5f;
                        wchar_t hh[8] = {}, ht[8] = {};
                        if (m_weather.hourlyCount > 0) {
                            swprintf_s(hh, L"%02d", m_weather.hourly[k].hour);
                            swprintf_s(ht, L"%.0f\u00B0", m_weather.hourly[k].tempC);
                        } else {
                            SYSTEMTIME stH = {}; GetLocalTime(&stH);
                            swprintf_s(hh, L"%02d", (stH.wHour + k) % 24);
                            swprintf_s(ht, L"%.0f\u00B0", m_weather.tempC);
                        }
                        int hhw = MeasureTextWidth(2, hh), htw = MeasureTextWidth(2, ht);
                        DrawTextStr(2, hx - hhw * 0.5f, cy0 + 21.0f * s, hh, 148, 150, 158, uiAlpha);
                        DrawWeatherIcon(m_weather.hourlyCount > 0 ? m_weather.hourly[k].weatherCode : m_weather.weatherCode, hx, cy0 + 44.0f * s, 14.0f * s, uiAlpha);
                        DrawTextStr(2, hx - htw * 0.5f, cy0 + cellH - 18.0f * s, ht, 245, 245, 247, uiAlpha);
                    }
                }
            }
        } else if (m_activeTab == IslandTab::Timer && contentW > 60.0f && contentH > 40.0f) {
            // === TAB 4: АНЗАЙМЕР (Помодоро + Секундомер) ===
            float cardH = 88.0f * s;
            FillInnerTile(leftX + pad, contentTop, rightX - pad, contentTop + cardH, 12.0f * s,
                          static_cast<uint8_t>(28.0f * (uiAlpha / 255.0f)));

            // Mode switch chip (Таймер / Секундомер)
            float mW = 84.0f * s, mH = 20.0f * s;
            float mX0 = rightX - pad - mW - 8.0f * s, mY0 = contentTop + 8.0f * s;
            FillInnerTile(mX0, mY0, mX0 + mW, mY0 + mH, 7.0f * s,
                          static_cast<uint8_t>((m_stopwatchMode ? 54.0f : 24.0f) * (uiAlpha / 255.0f)), m_stopwatchMode);
            const wchar_t* mTxt = m_stopwatchMode ? L"\u23F1 \u0421\u0435\u043a\u0443\u043d\u0434." : L"\u23F3 \u0422\u0430\u0439\u043c\u0435\u0440";
            int mwTxt = MeasureTextWidth(2, mTxt);
            DrawTextStr(2, mX0 + (mW - mwTxt) * 0.5f, mY0 + 3.0f * s, mTxt,
                        m_stopwatchMode ? 140 : 210, 235, 255, uiAlpha);
            AddHit(mX0, mY0, mX0 + mW, mY0 + mH, HIT_TIMER_MODE);

            int rem = m_stopwatchMode ? static_cast<int>(m_stopwatchSec) : static_cast<int>(ceilf(m_timerRemainSec));
            if (rem < 0) rem = 0;
            int mm = rem / 60;
            int ss = rem % 60;
            wchar_t tStr[16] = {};
            swprintf_s(tStr, L"%02d:%02d", mm, ss);
            int tw = MeasureTextWidth(0, tStr);
            DrawTextStr(0, cx - tw * 0.5f, contentTop + 10.0f * s, tStr, 255, 255, 255, uiAlpha);

            const wchar_t* stLbl = m_stopwatchMode
                ? (m_timerRunning ? L"\u0421\u0435\u043a\u0443\u043d\u0434\u043e\u043c\u0435\u0440 \u0438\u0434\u0451\u0442..." : L"\u0410\u043d\u0437\u0430\u0439\u043c\u0435\u0440 \u00B7 \u0421\u0435\u043a\u0443\u043d\u0434\u043e\u043c\u0435\u0440")
                : ((m_timerFinishTimer > 0.0f)
                    ? L"\u0410\u043d\u0437\u0430\u0439\u043c\u0435\u0440 \u0437\u0430\u0432\u0435\u0440\u0448\u0451\u043d!"
                    : (m_timerRunning ? L"\u0410\u043d\u0437\u0430\u0439\u043c\u0435\u0440 \u0438\u0434\u0451\u0442..." : L"\u0410\u043d\u0437\u0430\u0439\u043c\u0435\u0440"));
            int swLbl = MeasureTextWidth(2, stLbl);
            DrawTextStr(2, cx - swLbl * 0.5f, contentTop + 42.0f * s, stLbl,
                        m_timerFinishTimer > 0.0f ? 140 : 185, 228, 255, uiAlpha);
            if (m_focusTodayCycles > 0 || m_focusTodayMinutes > 0) {
                wchar_t fsBuf[64] = {};
                swprintf_s(fsBuf, L"\u0421\u0435\u0433\u043e\u0434\u043d\u044f: %d \u0446\u0438\u043a\u043b. (%d \u043c\u0438\u043d)", m_focusTodayCycles, m_focusTodayMinutes);
                int fsw = MeasureTextWidth(2, fsBuf);
                DrawTextStr(2, cx - fsw * 0.5f, contentTop + 58.0f * s, fsBuf, 255, 218, 118, uiAlpha);
            }

            float pct = m_stopwatchMode
                ? ClampFloat((fmodf(m_stopwatchSec, 60.0f) / 60.0f) * 100.0f, 0.0f, 100.0f)
                : ((m_timerTotalSec > 0)
                    ? ClampFloat((1.0f - m_timerRemainSec / static_cast<float>(m_timerTotalSec)) * 100.0f, 0.0f, 100.0f)
                    : 0.0f);
            FillProgressBar(leftX + pad + 14.0f * s, contentTop + cardH - 15.0f * s,
                            rightX - pad - 14.0f * s, contentTop + cardH - 9.0f * s,
                            pct, 75, 215, 255, 165, 110, 255);

            // Action row: [-1m] [Start/Pause] [Reset] [+1m]
            float actY = contentTop + cardH + 10.0f * s;
            float actH = 26.0f * s;
            float gap = 8.0f * s;
            float smallW = 54.0f * s;
            float mainW = (contentW - gap * 3.0f - smallW * 2.0f) * 0.5f;
            struct TimerBtn { float w; const wchar_t* txt; int hit; bool hi; } btns[4] = {
                { smallW, L"-1\u043c", HIT_TIMER_MINUS1, false },
                { mainW,  m_timerRunning ? L"\u041f\u0430\u0443\u0437\u0430" : L"\u0421\u0442\u0430\u0440\u0442", HIT_TIMER_START_PAUSE, true },
                { mainW,  L"\u0421\u0431\u0440\u043e\u0441", HIT_TIMER_RESET, false },
                { smallW, L"+1\u043c", HIT_TIMER_PLUS1, false }
            };
            float bx = leftX + pad;
            for (int i = 0; i < 4; ++i) {
                FillInnerTile(bx, actY, bx + btns[i].w, actY + actH, 9.0f * s,
                              static_cast<uint8_t>((btns[i].hi ? 58.0f : 26.0f) * (uiAlpha / 255.0f)), btns[i].hi);
                int bw = MeasureTextWidth(2, btns[i].txt);
                DrawTextStr(2, bx + (btns[i].w - bw) * 0.5f, actY + 5.5f * s, btns[i].txt, 255, 255, 255, uiAlpha);
                AddHit(bx, actY, bx + btns[i].w, actY + actH, btns[i].hit);
                bx += btns[i].w + gap;
            }

            // Preset duration chips: 5m / 15m / 25m / 45m
            float preY = actY + actH + 10.0f * s;
            float preH = 22.0f * s;
            float chipW = (contentW - 3.0f * gap) * 0.25f;
            for (int i = 0; i < 4; ++i) {
                float px0 = leftX + pad + i * (chipW + gap);
                bool activePre = (m_pomodoroMinutes == kTimerPresetsMin[i]);
                FillInnerTile(px0, preY, px0 + chipW, preY + preH, 8.0f * s,
                              static_cast<uint8_t>((activePre ? 52.0f : 22.0f) * (uiAlpha / 255.0f)), activePre);
                wchar_t pBuf[12] = {};
                swprintf_s(pBuf, L"%d \u043c\u0438\u043d", kTimerPresetsMin[i]);
                int pw = MeasureTextWidth(2, pBuf);
                DrawTextStr(2, px0 + (chipW - pw) * 0.5f, preY + 4.0f * s, pBuf,
                            activePre ? 255 : 200, activePre ? 255 : 220, 255, uiAlpha);
                AddHit(px0, preY, px0 + chipW, preY + preH, HIT_TIMER_PRESET_0 + i);
            }
        } else if (m_activeTab == IslandTab::Notes && contentW > 60.0f && contentH > 40.0f) {
            // === TAB 5: ЗАМЕТКИ (Checklists + Pin + Clipboard History + T9!) ===
            float topBarH = 24.0f * s;
            float chipGap = 3.5f * s;
            float bx = leftX + pad;
            float rightControlsW = 212.0f * s;
            float maxChipX = rightX - pad - rightControlsW;
            for (int i = 0; i < m_noteCount; ++i) {
                float cw = 28.0f * s;
                if (bx + cw > maxChipX) break;
                bool active = (i == m_activeNoteIdx);
                FillInnerTile(bx, contentTop, bx + cw, contentTop + topBarH, 8.0f * s,
                              static_cast<uint8_t>((active ? 68.0f : 24.0f) * (uiAlpha / 255.0f)), active);
                int nw = MeasureTextWidth(2, m_notes[i].title);
                DrawTextStr(2, bx + (cw - nw) * 0.5f, contentTop + 5.0f * s, m_notes[i].title,
                            m_notes[i].pinned ? 255 : (active ? 255 : 190),
                            m_notes[i].pinned ? 222 : (active ? 255 : 212),
                            m_notes[i].pinned ? 96 : 255, uiAlpha);
                AddHit(bx, contentTop, bx + cw, contentTop + topBarH, HIT_NOTE_TAB_0 + i);
                bx += cw + chipGap;
            }
            float npinBx = rightX - pad - 208.0f * s;
            float clpBx = rightX - pad - 182.0f * s;
            float t9Bx  = rightX - pad - 150.0f * s;
            float addBx = rightX - pad - 92.0f * s;
            float cpyBx = rightX - pad - 62.0f * s;
            float delBx = rightX - pad - 28.0f * s;

            bool curPin = m_notes[m_activeNoteIdx].pinned;
            FillInnerTile(npinBx, contentTop, npinBx + 23.0f * s, contentTop + topBarH, 8.0f * s,
                          static_cast<uint8_t>((curPin ? 60.0f : 22.0f) * (uiAlpha / 255.0f)), curPin);
            DrawTextStr(2, npinBx + 6.5f * s, contentTop + 4.5f * s, L"\u2605", curPin ? 255 : 170, curPin ? 218 : 190, curPin ? 82 : 218, uiAlpha);
            AddHit(npinBx, contentTop, npinBx + 23.0f * s, contentTop + topBarH, HIT_NOTE_PIN);

            FillInnerTile(clpBx, contentTop, clpBx + 29.0f * s, contentTop + topBarH, 8.0f * s,
                          static_cast<uint8_t>((m_clipViewMode ? 64.0f : 22.0f) * (uiAlpha / 255.0f)), m_clipViewMode);
            DrawTextStr(2, clpBx + 6.0f * s, contentTop + 5.0f * s, L"\u0411\u0444", m_clipViewMode ? 140 : 192, 232, 255, uiAlpha);
            AddHit(clpBx, contentTop, clpBx + 29.0f * s, contentTop + topBarH, HIT_NOTE_CLIP);

            FillInnerTile(t9Bx, contentTop, t9Bx + 55.0f * s, contentTop + topBarH, 8.0f * s,
                          static_cast<uint8_t>((m_t9Enabled ? 64.0f : 22.0f) * (uiAlpha / 255.0f)), m_t9Enabled);
            const wchar_t* t9Lbl = m_t9Enabled ? L"\u04229: \u0412\u041a\u041b" : L"\u04229: \u0412\u042b\u041a\u041b";
            int t9W = MeasureTextWidth(2, t9Lbl);
            DrawTextStr(2, t9Bx + (55.0f * s - t9W) * 0.5f, contentTop + 5.0f * s, t9Lbl,
                        m_t9Enabled ? 132 : 178, m_t9Enabled ? 248 : 200, 255, uiAlpha);
            AddHit(t9Bx, contentTop, t9Bx + 55.0f * s, contentTop + topBarH, HIT_T9_TOGGLE);

            FillInnerTile(addBx, contentTop, addBx + 27.0f * s, contentTop + topBarH, 8.0f * s,
                          static_cast<uint8_t>(32.0f * (uiAlpha / 255.0f)), true);
            DrawTextStr(2, addBx + 9.5f * s, contentTop + 4.5f * s, L"+", 248, 252, 255, uiAlpha);
            AddHit(addBx, contentTop, addBx + 27.0f * s, contentTop + topBarH, HIT_NOTE_ADD);

            FillInnerTile(cpyBx, contentTop, cpyBx + 31.0f * s, contentTop + topBarH, 8.0f * s,
                          static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)));
            DrawTextStr(2, cpyBx + 4.5f * s, contentTop + 5.0f * s, L"\u041a\u043e\u043f.", 200, 226, 250, uiAlpha);
            AddHit(cpyBx, contentTop, cpyBx + 31.0f * s, contentTop + topBarH, HIT_NOTE_COPY);

            FillInnerTile(delBx, contentTop, rightX - pad, contentTop + topBarH, 8.0f * s,
                          static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)));
            DrawTextStr(2, delBx + 10.0f * s, contentTop + 4.5f * s, L"\u00D7", 255, 138, 146, uiAlpha);
            AddHit(delBx, contentTop, rightX - pad, contentTop + topBarH, HIT_NOTE_DEL);

            float sugBarH = (!m_clipViewMode && m_t9Enabled && m_t9Sugs.count > 0) ? 26.0f * s : 0.0f;
            float edY = contentTop + topBarH + 8.0f * s;
            float edH = (topY + m_curH - pad) - edY - (sugBarH > 0.0f ? (sugBarH + 5.0f * s) : 0.0f);
            FillInnerTile(leftX + pad, edY, rightX - pad, edY + edH, 11.0f * s,
                          static_cast<uint8_t>((m_noteEditMode ? 42.0f : 24.0f) * (uiAlpha / 255.0f)), m_noteEditMode);

            if (m_clipViewMode) {
                DrawTextStr(2, leftX + pad + 12.0f * s, edY + 8.0f * s,
                            L"\u0418\u0441\u0442\u043e\u0440\u0438\u044f \u0431\u0443\u0444\u0435\u0440\u0430 (\u043a\u043b\u0438\u043a \u2014 \u0432\u0441\u0442\u0430\u0432\u0438\u0442\u044c \u0432 \u0437\u0430\u043c\u0435\u0442\u043a\u0443):", 162, 206, 240, uiAlpha);
                if (m_clipCount == 0) {
                    DrawTextStr(2, leftX + pad + 12.0f * s, edY + 34.0f * s,
                                L"\u041f\u043e\u043a\u0430 \u043f\u0443\u0441\u0442\u043e \u2014 \u0441\u043a\u043e\u043f\u0438\u0440\u0443\u0439\u0442\u0435 \u043b\u044e\u0431\u043e\u0439 \u0442\u0435\u043a\u0441\u0442 (Ctrl+C).", 150, 174, 204, uiAlpha);
                } else {
                    int maxRows = 7;
                    float ry = edY + 28.0f * s;
                    float rh = 20.5f * s;
                    for (int ci = 0; ci < m_clipCount && ci < maxRows; ++ci) {
                        if (ry + rh > edY + edH - 4.0f * s) break;
                        FillInnerTile(leftX + pad + 8.0f * s, ry, rightX - pad - 8.0f * s, ry + rh - 2.0f * s, 6.0f * s,
                                      static_cast<uint8_t>(26.0f * (uiAlpha / 255.0f)));
                        DrawTextStr(2, leftX + pad + 15.0f * s, ry + 2.5f * s, m_clips[ci], 235, 244, 255, uiAlpha,
                                    static_cast<int>(contentW - 32.0f * s));
                        AddHit(leftX + pad + 8.0f * s, ry, rightX - pad - 8.0f * s, ry + rh - 2.0f * s, HIT_CLIP_ITEM_0 + ci);
                        ry += rh;
                    }
                }
            } else {
                // Interactive checklist clickable badges when NOT actively typing, or always on left margin!
                m_checklistCount = 0;
                const wchar_t* body = m_notes[m_activeNoteIdx].body;
                int blen = lstrlenW(body);
                if (!m_noteEditMode) {
                    float ly = edY + 10.0f * s;
                    int pos = 0;
                    while (pos < blen && m_checklistCount < 8 && ly + 16.0f * s <= edY + edH - 8.0f * s) {
                        if (pos + 3 <= blen && body[pos] == L'[' && (body[pos + 1] == L' ' || body[pos + 1] == L'x' || body[pos + 1] == L'X') && body[pos + 2] == L']') {
                            bool done = (body[pos + 1] != L' ');
                            float cx0 = leftX + pad + 10.0f * s;
                            FillAARoundRect(cx0, ly + 1.0f * s, cx0 + 14.0f * s, ly + 14.0f * s, 3.0f * s,
                                            static_cast<uint8_t>(done ? 180 : 60), done ? 72 : 120, done ? 204 : 168, done ? 142 : 210);
                            if (done) {
                                DrawTextStr(2, cx0 + 2.5f * s, ly - 0.5f * s, L"\u2713", 255, 255, 255, uiAlpha);
                            }
                            m_checklistLineIdx[m_checklistCount] = pos;
                            AddHit(cx0 - 4.0f * s, ly - 1.0f * s, cx0 + 24.0f * s, ly + 16.0f * s, HIT_NOTE_CHECK_0 + m_checklistCount);
                            m_checklistCount++;
                        }
                        while (pos < blen && body[pos] != L'\n') ++pos;
                        if (pos < blen) ++pos;
                        ly += 16.5f * s;
                    }
                }
                AddHit(leftX + pad, edY, rightX - pad, edY + edH, HIT_NOTE_EDITOR);

                if (body[0] || m_noteEditMode) {
                    DrawMultilineText(leftX + pad + 12.0f * s, edY + 10.0f * s, contentW - 24.0f * s, edH - 22.0f * s,
                                      body, 246, 250, 255, uiAlpha, m_noteEditMode);
                } else {
                    DrawTextStr(2, leftX + pad + 12.0f * s, edY + 12.0f * s,
                                L"\u041d\u0430\u0436\u043c\u0438\u0442\u0435 \u0434\u043b\u044f \u0437\u0430\u043c\u0435\u0442\u043a\u0438 (\u0447\u0435\u043a-\u043b\u0438\u0441\u0442: [ ] \u043a\u0443\u043f\u0438\u0442\u044c \u043c\u043e\u043b\u043e\u043a\u043e)",
                                162, 186, 214, uiAlpha, static_cast<int>(contentW - 24.0f * s));
                }
                if (m_noteEditMode) {
                    const wchar_t* hint = m_t9Enabled
                        ? L"\u04229 \u0430\u043a\u0442\u0438\u0432\u0435\u043d \u00B7 \u2190\u2192 / Ctrl+\u2190\u2192 \u00B7 Ctrl+A \u00B7 Tab \u2014 \u043f\u043e\u0434\u0441\u0442\u0430\u0432\u0438\u0442\u044c \u00B7 Esc \u2014 \u0433\u043e\u0442\u043e\u0432\u043e"
                        : L"\u2190\u2192 / Ctrl+\u2190\u2192 \u00B7 Ctrl+A/C/X/V \u00B7 Esc \u2014 \u0433\u043e\u0442\u043e\u0432\u043e";
                    DrawTextStr(2, leftX + pad + 12.0f * s, edY + edH - 18.0f * s, hint,
                                148, 178, 210, static_cast<uint8_t>(uiAlpha * 0.85f), static_cast<int>(contentW - 24.0f * s));
                }
            }
            if (sugBarH > 0.0f) {
                float sy = edY + edH + 5.0f * s;
                float sgGap = 5.0f * s;
                float sgW = (contentW - sgGap * (m_t9Sugs.count - 1)) / m_t9Sugs.count;
                for (int i = 0; i < m_t9Sugs.count; ++i) {
                    float sx = leftX + pad + i * (sgW + sgGap);
                    bool hi = (i == 0 || m_t9Sugs.isLayoutFix[i]);
                    FillInnerTile(sx, sy, sx + sgW, sy + sugBarH, 8.0f * s,
                                  static_cast<uint8_t>((hi ? 52.0f : 26.0f) * (uiAlpha / 255.0f)), hi);
                    wchar_t lbl[48] = {};
                    if (m_t9Sugs.isLayoutFix[i]) swprintf_s(lbl, L"\u21C4 %s", m_t9Sugs.items[i]);
                    else if (i == 0) swprintf_s(lbl, L"\u2726 %s", m_t9Sugs.items[i]);
                    else lstrcpynW(lbl, m_t9Sugs.items[i], 48);
                    int lw = MeasureTextWidth(2, lbl);
                    DrawTextStr(2, sx + (sgW - lw) * 0.5f, sy + 5.5f * s, lbl,
                                hi ? 255 : 220, hi ? 255 : 235, 255, uiAlpha, static_cast<int>(sgW - 8.0f * s));
                    AddHit(sx, sy, sx + sgW, sy + sugBarH, HIT_T9_SUG_0 + i);
                }
            }
        }

        // Fallback click-anywhere-else on expanded header/empty space to collapse
        AddHit(leftX, topY, rightX, topY + m_curH, HIT_CLOSE_AREA);

        if (m_chibiSpeechBubbles && m_speechTimer > 0.0f && m_speechText[0]) {
            uint8_t sa = static_cast<uint8_t>(uiAlpha * ClampFloat(m_speechTimer * 1.8f, 0.0f, 1.0f));
            int sw = MeasureTextWidth(2, m_speechText) + static_cast<int>(18.0f * s);
            float sx0 = rightX - pad - sw - 26.0f * s;
            float sy0 = topY + 38.0f * s;
            FillAARoundRect(sx0, sy0, sx0 + sw, sy0 + 21.0f * s, 9.0f * s, static_cast<uint8_t>(sa * 0.90f), 26, 36, 56);
            DrawTextStr(2, sx0 + 9.0f * s, sy0 + 3.5f * s, m_speechText, 246, 252, 255, sa);
        } else if (m_chibiBannerTimer > 0.0f && m_chibiBannerText[0]) {
            uint8_t ba = static_cast<uint8_t>(uiAlpha * ClampFloat(m_chibiBannerTimer * 2.0f, 0.0f, 1.0f));
            int bw = MeasureTextWidth(2, m_chibiBannerText) + static_cast<int>(16.0f * s);
            float bx0 = rightX - pad - bw;
            float by0 = topY + 38.0f * s;
            FillAARoundRect(bx0, by0, rightX - pad, by0 + 18.0f * s, 7.0f * s, static_cast<uint8_t>(ba * 0.78f), 14, 20, 34);
            DrawTextStr(2, bx0 + 8.0f * s, by0 + 2.5f * s, m_chibiBannerText, 210, 242, 255, ba);
        }
    }

    bool hasPullNow = m_pullAmt > 0.01f;
    float padDirty = 32.0f * s;
    float dMinX = cx - hwPill, dMaxX = cx + hwPill;
    float dMinY = topY, dMaxY = topY + m_curH;
    if (hasPullNow) {
        float dp = 32.0f * s * m_pullAmt;
        if (m_dropX - dp < dMinX) dMinX = m_dropX - dp;
        if (m_dropX + dp > dMaxX) dMaxX = m_dropX + dp;
        if (m_dropY - dp < dMinY) dMinY = m_dropY - dp;
        if (m_dropY + dp > dMaxY) dMaxY = m_dropY + dp;
    }
    RECT curDirty = {
        ClampInt(static_cast<int>(floorf(dMinX - padDirty)), 0, m_canvasW),
        ClampInt(static_cast<int>(floorf(dMinY - 14.0f * s)), 0, m_canvasH),
        ClampInt(static_cast<int>(ceilf(dMaxX + padDirty)), 0, m_canvasW),
        ClampInt(static_cast<int>(ceilf(dMaxY + padDirty)), 0, m_canvasH)
    };
    RECT unionDirty = {};
    UnionRect(&unionDirty, &m_prevDirty, &curDirty);

    bool geomChanged = fabsf(m_curW - m_prevCurW) > 0.4f || fabsf(m_curH - m_prevCurH) > 0.4f ||
                       (hasPullNow != m_prevHadPull) || (m_expanded != m_wasExpanded) ||
                       (m_expandT > 0.001f && m_expandT < 0.999f);

    POINT ptDst = { m_wndLeft, m_wndTop };
    SIZE szWnd = { m_canvasW, m_canvasH };
    POINT ptSrc = { 0, 0 };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };

    UPDATELAYEREDWINDOWINFO ulwi = {};
    ulwi.cbSize = sizeof(ulwi);
    ulwi.pptDst = &ptDst;
    ulwi.psize = &szWnd;
    ulwi.hdcSrc = m_hdcMem;
    ulwi.pptSrc = &ptSrc;
    ulwi.pblend = &blend;
    ulwi.dwFlags = ULW_ALPHA;
    ulwi.prcDirty = (m_forceRedraw || geomChanged) ? nullptr : &unionDirty;

    UpdateLayeredWindowIndirect(m_hwnd, &ulwi);
    m_prevDirty = (m_forceRedraw || geomChanged) ? RECT{ 0, 0, m_canvasW, m_canvasH } : curDirty;
    m_prevCurW = m_curW;
    m_prevCurH = m_curH;
    m_prevHadPull = hasPullNow;
    m_wasExpanded = m_expanded;
    m_forceRedraw = false;
}

void DynamicIsland::Update(float dt, const AudioTelemetry& audio, const HardwareTelemetry& hw,
                           MediaSessionMonitor& media, WeatherService& weather,
                           bool hiddenByFullscreen, IslandUiCommand* outCmd,
                           AudioMonitor* audioCtrl, DeviceBatteryMonitor* batteryCtrl) {
    m_mediaPtr = &media;
    m_weatherPtr = &weather;
    m_audioPtr = audioCtrl;
    m_batteryPtr = batteryCtrl;
    if (batteryCtrl && ((m_expanded && m_activeTab == IslandTab::Telemetry) || m_lowBatteryAlert)) {
        batteryCtrl->CopySnapshot(&m_wireless);
    }

    if (outCmd && (m_pendingCmd.saveCity || m_pendingCmd.saveLiveWeatherSync ||
                   m_pendingCmd.saveVinyl || m_pendingCmd.savePomodoro ||
                   m_pendingCmd.saveChibi || m_pendingCmd.saveLyricOffset ||
                   m_pendingCmd.saveTheme || m_pendingCmd.savePinnedTop ||
                   m_pendingCmd.saveT9 || m_pendingCmd.saveXp ||
                   m_pendingCmd.triggerHolidayBurst || m_pendingCmd.saveFocus ||
                   m_pendingCmd.saveAudioFx || m_pendingCmd.openSettings)) {
        *outCmd = m_pendingCmd;
        m_pendingCmd = {};
    }

    if (audioCtrl) {
        wchar_t srcApp[96] = {};
        media.CopySourceAppId(srcApp, 96);
        audioCtrl->SetTargetMediaApp(srcApp);
    }

    if (m_lastVolVal < 0.0f) m_lastVolVal = audio.volume01;
    m_volRollerPhase += (audio.volume01 - m_lastVolVal) * 260.0f;
    m_lastVolVal = audio.volume01;

    if (m_pinnedTop) {
        hiddenByFullscreen = false;
        uint64_t nowTopMs = GetTickCount64();
        if (m_enabled && m_hwnd && (nowTopMs - m_lastTopReassertMs) >= 450ULL) {
            m_lastTopReassertMs = nowTopMs;
            SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            if (m_perched && m_hwndPerch) {
                SetWindowPos(m_hwndPerch, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
        }
    }

    if (hiddenByFullscreen != m_hiddenFullscreen) {
        m_hiddenFullscreen = hiddenByFullscreen;
        if (m_hwnd) ShowWindow(m_hwnd, (m_enabled && !m_hiddenFullscreen) ? SW_SHOWNA : SW_HIDE);
        if (m_hwndPerch) ShowWindow(m_hwndPerch, (m_enabled && m_perched && !m_hiddenFullscreen) ? SW_SHOWNA : SW_HIDE);
        if (m_hiddenFullscreen) {
            return;
        }
        m_forceRedraw = true;
    }

    if (!m_enabled || m_hiddenFullscreen) return;

    if (m_colorPickerArmed) {
        bool lb = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
            m_colorPickerArmed = false;
            m_colorPickerWaitRelease = false;
            ShowSpeechBubble(L"\u041f\u0438\u043f\u0435\u0442\u043a\u0430 \u043e\u0442\u043c\u0435\u043d\u0435\u043d\u0430", 2.0f);
        } else if (m_colorPickerWaitRelease) {
            if (!lb) m_colorPickerWaitRelease = false;
        } else if (lb) {
            m_colorPickerArmed = false;
            wchar_t hx[16] = {};
            if (SampleCursorHexToClipboard(m_hwnd, hx)) {
                wchar_t msgB[48] = {};
                swprintf_s(msgB, L"%s \u0441\u043a\u043e\u043f\u0438\u0440\u043e\u0432\u0430\u043d!", hx);
                ShowSpeechBubble(msgB, 4.0f);
            }
            m_prevOutsideLBtn = true;
            m_forceRedraw = true;
            return;
        }
    }

    // Hover-to-expand option (real smooth 260ms dwell trigger when enabled in Notch settings)
    if (m_hoverExpandEnabled && !m_expanded && m_hovered && !m_colorPickerArmed) {
        m_hoverExpandAccum += dt;
        if (m_hoverExpandAccum >= 0.26f) {
            m_hoverExpandAccum = 0.0f;
            m_expanded = true;
            m_expandJustTriggered = true;
            m_forceRedraw = true;
        }
    } else if (!m_hovered || m_expanded) {
        m_hoverExpandAccum = 0.0f;
    }

    // Auto-collapse timer when mouse leaves expanded island!
    if (m_autoCollapseSec > 0 && m_expanded && !m_hovered && !m_eqDragging && !m_volDragging && !m_citySearchMode && !m_noteEditMode) {
        m_autoCollapseAccum += dt;
        if (m_autoCollapseAccum >= static_cast<float>(m_autoCollapseSec)) {
            m_autoCollapseAccum = 0.0f;
            m_expanded = false;
            m_forceRedraw = true;
        }
    } else {
        m_autoCollapseAccum = 0.0f;
    }

    // Collapse cleanly when user clicks anywhere outside the Island (desktop, taskbar, or other apps)
    // Necessary because WS_EX_NOACTIVATE prevents WM_KILLFOCUS / WM_ACTIVATE from firing.
    bool curL = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    bool curR = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    if (m_expanded && !m_eqDragging && !m_volDragging && !m_expandJustTriggered) {
        if ((curL && !m_prevOutsideLBtn) || (curR && !m_prevOutsideRBtn)) {
            POINT gPt = {};
            if (GetCursorPos(&gPt)) {
                int padOut = static_cast<int>(6.0f * m_dpiScale);
                float icx = static_cast<float>(m_wndLeft) + m_canvasW * 0.5f + m_shiftX;
                float itop = static_cast<float>(m_wndTop) + (m_notchMode ? 0.0f : 10.0f * m_dpiScale) + m_shiftY;
                RECT islandScreenRc = {
                    static_cast<LONG>(icx - m_curW * 0.5f) - padOut,
                    static_cast<LONG>(itop) - padOut,
                    static_cast<LONG>(icx + m_curW * 0.5f) + padOut,
                    static_cast<LONG>(itop + m_curH) + padOut
                };
                if (!PtInRect(&islandScreenRc, gPt)) {
                    m_expanded = false;
                    m_citySearchMode = false;
                    m_noteEditMode = false;
                    ClearNoteSelection();
                    SetSearchInputFocus(false);
                    m_forceRedraw = true;
                }
            }
        }
    }
    m_prevOutsideLBtn = curL;
    m_prevOutsideRBtn = curR;

    // Periodic lightweight real-state sync: Mic endpoint mute, Discord WASAPI audio session mute, Privacy ConsentStore (every 1.2s when System open)
    if (m_expanded && m_activeTab == IslandTab::Telemetry) {
        uint64_t nowPr = GetTickCount64();
        if (nowPr - m_lastPrivacyScanMs >= 1200ULL) {
            m_lastPrivacyScanMs = nowPr;
            m_discordRunning = IsProcessRunningW(L"Discord.exe");
            if (m_audioPtr) {
                m_micAvailable = m_audioPtr->GetMicState(&m_micMuted);
                m_audioPtr->GetDiscordAudioState(&m_discordAudioFound, &m_discordMuted);
            }
            wchar_t micApp[32] = {}, camApp[32] = {};
            int micN = 0, camN = 0;
            bool micOn = CheckConsentStoreActive(L"microphone", micApp, 32, &micN);
            bool camOn = CheckConsentStoreActive(L"webcam", camApp, 32, &camN);
            m_privacyActive = (micOn || camOn);
            m_privacyCamActive = camOn;
            if (micOn && camOn) swprintf_s(m_privacyStatus, L"\u041c\u0438\u043a: %s \u00B7 \u041a\u0430\u043c: %s", micApp, camApp);
            else if (micOn) swprintf_s(m_privacyStatus, micN > 1 ? L"\u041c\u0438\u043a: %s (+%d)" : L"\u041c\u0438\u043a\u0440\u043e\u0444\u043e\u043d: %s", micApp, micN - 1);
            else if (camOn) swprintf_s(m_privacyStatus, camN > 1 ? L"\u041a\u0430\u043c: %s (+%d)" : L"\u041a\u0430\u043c\u0435\u0440\u0430: %s", camApp, camN - 1);
            else lstrcpynW(m_privacyStatus, L"\u041d\u0435 \u0438\u0441\u043f\u043e\u043b\u044c\u0437\u0443\u044e\u0442\u0441\u044f", 64);
            m_forceRedraw = true;
        }
    }

    // Silently auto-detect newly installed VB-Cable when EQ panel is open
    if (m_expanded && m_activeTab == IslandTab::Music && m_extendedEqEnabled && !m_eqEngine.IsDspRunning()) {
        uint64_t nowEqMs = GetTickCount64();
        if (nowEqMs - m_lastEqRescanMs >= 3500ULL) {
            m_lastEqRescanMs = nowEqMs;
            m_eqEngine.RescanVirtualCable();
            if (m_eqEngine.IsVirtualCableDetected()) {
                m_eqEngine.SetEnabled(true);
                m_forceRedraw = true;
            }
        }
    }

    // Poll lightweight media metadata & weather snapshot (always update lyrics & weather when playing!)
    media.SetFastPoll(m_expanded && m_activeTab == IslandTab::Music || m_isPlaying);
    uint32_t newCovVer = m_coverVer, newLyrVer = m_lyricsVer;
    media.CopyLiveState(&m_hasMedia, &m_isPlaying, m_trackTitle, 96, m_trackArtist, 64,
                        &m_posMs, &m_durMs, &m_tlStampMs, &newCovVer, &newLyrVer);
    if (newCovVer != m_coverVer) {
        media.CopyCoverIfNewer(&m_coverVer, &m_hasCover, m_coverPixels, m_coverAccRGB, m_coverAltRGB);
        m_forceRedraw = true;
    }
    if (newLyrVer != m_lyricsVer) {
        media.CopyLyricsIfNewer(&m_lyricsVer, &m_lyricCount, m_lyrics);
        m_forceRedraw = true;
    }

    if (m_expanded && m_activeTab == IslandTab::Weather) {
        weather.CopyWeather(&m_weather);
        weather.CopySearch(&m_citySearch);
        if (m_searchPendingSend && (GetTickCount64() - m_lastSearchInputMs) >= 350ULL) {
            m_searchPendingSend = false;
            if (lstrlenW(m_searchQuery) >= 2) weather.RequestCitySearch(m_searchQuery);
        }
    } else if (m_liveWeatherSync) {
        weather.CopyWeather(&m_weather);
    }

    m_animTime += dt;
    m_lyricLineTime += dt;
    if (m_lineTransT < 1.0f) {
        m_lineTransT += dt / 0.36f;
        if (m_lineTransT > 1.0f) m_lineTransT = 1.0f;
    }
    if (m_vinylMode && m_hasMedia && m_isPlaying) {
        m_vinylAngle += dt * 1.45f;
        if (m_vinylAngle > kTwoPi) m_vinylAngle -= kTwoPi;
    }

    // Smooth 8-band equalizer bars + 16-band Extended EQ + Chibi name toast countdown
    float eqFollow = 1.0f - expf(-dt * 24.0f);
    for (int bi = 0; bi < 16; ++bi) {
        m_eq16Smooth[bi] += (audio.bands16[bi] - m_eq16Smooth[bi]) * eqFollow;
        m_eq16Peak[bi] = audio.peaks16[bi];
    }
    for (int i = 0; i < 8; ++i) {
        float targetB = audio.active ? audio.bands[i] : (0.10f + 0.05f * sinf(m_animTime * 2.1f + i * 0.6f));
        m_eqSmooth[i] += (targetB - m_eqSmooth[i]) * eqFollow;
    }
    if (m_chibiBannerTimer > 0.0f) {
        m_chibiBannerTimer -= dt;
        if (m_chibiBannerTimer < 0.0f) m_chibiBannerTimer = 0.0f;
    }

    // Анзаймер: Pomodoro countdown OR Stopwatch count-up tick
    if (m_timerFinishTimer > 0.0f) {
        m_timerFinishTimer -= dt;
        if (m_timerFinishTimer < 0.0f) m_timerFinishTimer = 0.0f;
    }
    if (m_timerRunning) {
        if (m_stopwatchMode) {
            m_stopwatchSec += dt;
        } else {
            m_timerRemainSec -= dt;
            if (m_timerRemainSec <= 0.0f) {
                m_timerRemainSec = 0.0f;
                m_timerRunning = false;
                m_timerFinishTimer = 6.0f;
                m_focusTodayCycles++;
                m_focusTodayMinutes += m_pomodoroMinutes;
                m_pendingCmd.saveFocus = true;
                m_pendingCmd.focusCyclesDelta += 1;
                m_pendingCmd.focusMinutesDelta += m_pomodoroMinutes;
                AddFriendshipXp(3);
                m_chibiEngine.OnTimerFinished();
                if (!IsDndActive()) PlayTimerChime();
                m_forceRedraw = true;
            }
        }
    }

    // Smooth return flight animation from window perch back to Island!
    UpdateCursorHug(dt);
    if (m_retActive) {
        AdvanceReturnAnimation(dt);
        RenderAndPresentPerch(audio);
    } else if (m_hugActive) {
        RenderAndPresentPerch(audio);
    }

    // Perched Chibi window patrol + gentle footstep snow brush!
    if (m_perched && !m_retActive && !m_perchDragging && !m_guestActive && m_perchedHwnd && m_latestWins) {
        const TrackedWindow* pw = nullptr;
        for (int i = 0; i < m_latestWinCount; ++i) {
            if (m_latestWins[i].hwnd == m_perchedHwnd) { pw = &m_latestWins[i]; break; }
        }
        if (pw && (pw->rect.right - pw->rect.left) > static_cast<LONG>(145.0f * m_dpiScale)) {
            float winW = static_cast<float>(pw->rect.right - pw->rect.left);
            if (!m_perchWalking) {
                m_perchWaitTimer -= dt;
                if (m_perchWaitTimer <= 0.0f) {
                    float stepDelta = (m_perchRelX > 0.5f) ? -0.18f : 0.18f;
                    m_perchWalkTargetRel = ClampFloat(m_perchRelX + stepDelta, 0.14f, 0.86f);
                    m_perchWalkDir = (m_perchWalkTargetRel >= m_perchRelX) ? 1.0f : -1.0f;
                    m_perchWalking = true;
                    m_perchBrushAccum = 0.25f;
                }
            } else {
                float speedRel = (38.0f * m_dpiScale) / (winW > 1.0f ? winW : 1.0f);
                m_perchRelX += m_perchWalkDir * speedRel * dt;
                m_perchWalkPhase += dt * 9.5f;
                m_perchBrushAccum += dt;
                if (m_perchBrushAccum >= 0.22f) {
                    m_perchBrushAccum = 0.0f;
                    m_perchBrushPending = true;
                    m_perchBrushHwnd = m_perchedHwnd;
                    m_perchBrushScreenX = static_cast<int>(m_perchCurScreenX);
                }
                if ((m_perchWalkDir > 0.0f && m_perchRelX >= m_perchWalkTargetRel) ||
                    (m_perchWalkDir < 0.0f && m_perchRelX <= m_perchWalkTargetRel)) {
                    m_perchRelX = m_perchWalkTargetRel;
                    m_perchWalking = false;
                    m_perchWaitTimer = 11.0f + static_cast<float>(GetTickCount64() % 7ULL);
                }
                UpdatePerchTarget(m_latestWins, m_latestWinCount);
            }
        } else {
            m_perchWalking = false;
        }
    } else {
        m_perchWalking = false;
    }

    // Track real vocal/beat-paced karaoke progress tightly locked within active line duration
    if (m_hasMedia && m_isPlaying && m_lyricCount > 0) {
        uint64_t nowMs = GetTickCount64();
        int64_t curPos = m_posMs + (nowMs > m_tlStampMs ? static_cast<int64_t>(nowMs - m_tlStampMs) : 0) + m_lyricOffsetMs;
        int curLine = -1;
        for (int i = 0; i < m_lyricCount; ++i) {
            if (m_lyrics[i].timeMs <= curPos + 35) curLine = i;
            else break;
        }
        if (curLine >= 0) {
            int64_t tLine = m_lyrics[curLine].timeMs;
            int64_t nextT = (curLine + 1 < m_lyricCount) ? m_lyrics[curLine + 1].timeMs
                                                         : (m_durMs > tLine ? m_durMs : tLine + 4200);
            int64_t gapMs = nextT - tLine;
            int nonSpace = 0;
            for (int i = 0; m_lyrics[curLine].text[i]; ++i) {
                if (m_lyrics[curLine].text[i] != L' ' && m_lyrics[curLine].text[i] != L'\t') ++nonSpace;
            }
            int64_t estMs = ClampInt(260 + nonSpace * 66, 700, 6200);
            int64_t singMs = (gapMs <= 3400)
                ? ((gapMs * 88) / 100)
                : ClampInt(static_cast<int>(estMs), static_cast<int>((gapMs * 72) / 100), static_cast<int>((gapMs * 90) / 100));
            if (singMs < 550) singMs = 550;

            float targetNorm = ClampFloat(static_cast<float>(curPos - tLine) / static_cast<float>(singMs), 0.0f, 1.0f);
            if (m_vocalLineIdx != curLine) {
                m_vocalLineIdx = curLine;
                m_vocalLineNorm = targetNorm;
            } else {
                float beatMod = audio.active
                    ? ClampFloat(0.62f + audio.mid * 0.72f + audio.high * 0.25f + audio.bass * 0.22f, 0.55f, 1.38f)
                    : 1.0f;
                m_vocalLineNorm += (dt * 1000.0f / static_cast<float>(singMs)) * beatMod;
                m_vocalLineNorm = ClampFloat(m_vocalLineNorm, targetNorm - 0.06f, targetNorm + 0.06f);
                m_vocalLineNorm = ClampFloat(m_vocalLineNorm, 0.0f, 1.0f);
            }
        } else {
            m_vocalLineIdx = -99;
            m_vocalLineNorm = 0.0f;
        }
    } else {
        m_vocalLineIdx = -99;
    }

    // Timed partner guest Chibi cameo / mini-duel on Island & Perch
    if (m_speechTimer > 0.0f) {
        m_speechTimer -= dt;
        if (m_speechTimer < 0.0f) m_speechTimer = 0.0f;
    }
    if (m_indBadgeTimer > 0.0f) {
        m_indBadgeTimer -= dt;
        if (m_indBadgeTimer < 0.0f) m_indBadgeTimer = 0.0f;
    }
    if (m_lowBatPulseTimer > 0.0f) {
        m_lowBatPulseTimer -= dt;
        if (m_lowBatPulseTimer < 0.0f) m_lowBatPulseTimer = 0.0f;
    }
    if (m_hotCpuCooldown > 0.0f) m_hotCpuCooldown -= dt;

    // Idea 5: Detect foreground keyboard layout (RU/EN) or CapsLock change
    if (m_showLayoutCapsInd) {
        HWND fg = GetForegroundWindow();
        if (fg) {
            DWORD tid = GetWindowThreadProcessId(fg, nullptr);
            WORD langId = LOWORD(reinterpret_cast<uintptr_t>(GetKeyboardLayout(tid)));
            bool caps = (GetKeyState(VK_CAPITAL) & 1) != 0;
            if (m_lastLangId != 0 && langId != m_lastLangId) {
                wcscpy_s(m_indBadgeText, (langId == 0x0419) ? L"RU" : L"EN");
                m_indBadgeTimer = 1.6f;
                m_forceRedraw = true;
            } else if (m_lastLangId != 0 && caps != m_lastCaps) {
                wcscpy_s(m_indBadgeText, caps ? L"CAPS" : L"abc");
                m_indBadgeTimer = 1.5f;
                m_forceRedraw = true;
            }
            m_lastLangId = langId;
            m_lastCaps = caps;
        }
    }

    // Idea 6: Low wireless device battery alert (< 20%) — suppressed during DND
    if (m_lowBatteryAlert && !IsDndActive() && m_wireless.count > 0) {
        for (int i = 0; i < m_wireless.count && i < 4; ++i) {
            int pct = m_wireless.items[i].pct;
            if (pct > 0 && pct <= 20) {
                if (!m_lowBatNotified[i]) {
                    m_lowBatNotified[i] = true;
                    m_lowBatPulseTimer = 12.0f;
                    wchar_t bmsg[64] = {};
                    swprintf_s(bmsg, L"%s %d%%!", m_wireless.items[i].name, pct);
                    ShowSpeechBubble(bmsg, 5.5f);
                    m_chibiEngine.OnWindowChanged(true, false);
                }
            } else if (pct > 25) {
                m_lowBatNotified[i] = false;
            }
        }
    }

    // Idea 7: Gentle Break Reminder ("Пора размяться и попить воды!") — suppressed during DND
    if (m_breakReminderEnabled && !IsDndActive() && m_breakReminderMin >= 15) {
        m_breakElapsedSec += dt;
        if (m_breakElapsedSec >= static_cast<float>(m_breakReminderMin * 60)) {
            m_breakElapsedSec = 0.0f;
            ShowSpeechBubble(L"\u041f\u043e\u0440\u0430 \u0440\u0430\u0437\u043c\u044f\u0442\u044c\u0441\u044f \u0438 \u043f\u043e\u043f\u0438\u0442\u044c \u0432\u043e\u0434\u044b!", 6.5f);
            m_chibiEngine.OnTimerFinished();
            m_forceRedraw = true;
        }
    }

    // Idea 12: Spontaneous Chibi speech bubble when CPU runs hot — suppressed during DND
    if (m_chibiSpeechBubbles && !IsDndActive() && m_hotCpuCooldown <= 0.0f && hw.cpuTempC >= 78.0f) {
        m_hotCpuCooldown = 90.0f;
        ShowSpeechBubble(L"\u041e\u0433\u043e, CPU \u0433\u043e\u0440\u044f\u0447\u0438\u0439!", 4.5f);
    }

    // Idea 10: Midnight New Year firework burst trigger
    if (m_holidayEasterEggs) {
        SYSTEMTIME stM = {};
        GetLocalTime(&stM);
        int dayStamp = stM.wYear * 400 + stM.wMonth * 32 + stM.wDay;
        if (stM.wMonth == 1 && stM.wDay == 1 && stM.wHour == 0 && stM.wMinute == 0 && m_lastMidnightBurstDay != dayStamp) {
            m_lastMidnightBurstDay = dayStamp;
            m_pendingCmd.triggerHolidayBurst = true;
            ShowSpeechBubble(L"\u0421 \u041d\u043e\u0432\u044b\u043c \u0433\u043e\u0434\u043e\u043c! \u2728", 8.0f);
        }
    }

    if (m_guestActive) {
        m_guestTimer -= dt;
        if (m_guestTimer <= 0.0f) {
            m_guestActive = false;
            m_forceRedraw = true;
        }
    } else {
        m_guestCooldown -= dt;
        if (m_guestCooldown <= 0.0f) {
            m_guestCooldown = 68.0f + static_cast<float>(GetTickCount64() % 45ULL);
            m_guestSeed++;
            m_guestType = ChibiEngine::GetGuestPartner(m_chibi, m_guestSeed);
            m_guestActive = true;
            m_guestTimer = 11.5f;
            m_forceRedraw = true;
        }
    }

    float iridSpeed = audio.active ? (2.2f + audio.bass * 3.8f + audio.high * 2.0f) : 0.45f;
    m_iridPhase += dt * iridSpeed;

    // Spring-damped expansion animation
    float target = m_expanded ? 1.0f : 0.0f;
    float force = (target - m_expandT) * 250.0f - m_expandVel * 22.0f;
    m_expandVel += force * dt;
    m_expandT = ClampFloat(m_expandT + m_expandVel * dt, -0.04f, 1.06f);
    if (fabsf(target - m_expandT) < 0.002f && fabsf(m_expandVel) < 0.01f) {
        m_expandT = target;
        m_expandVel = 0.0f;
    }

    float hoverTarget = m_hovered ? 1.0f : 0.0f;
    m_hoverT += (hoverTarget - m_hoverT) * ClampFloat(dt * 14.0f, 0.0f, 1.0f);

    // Sleek slim collapsed sizing (compact DekStyle notch with 3 heights & 3 widths, smooth 60 FPS animations!)
    float notchHBase = (m_notchSize == 0) ? 26.0f : (m_notchSize == 2 ? 36.0f : 30.0f);
    float notchHMus  = (m_notchSize == 0) ? 34.0f : (m_notchSize == 2 ? 44.0f : 38.0f);
    float wDelta = (m_notchWidthPreset == 0) ? -28.0f : (m_notchWidthPreset == 2 ? 48.0f : 0.0f);
    float extraInfoW = (m_notchShowSeconds ? 24.0f : 0.0f) + (m_notchShowDate ? 42.0f : 0.0f) +
                       (m_notchShowWeatherMini && m_weather.hasData ? 28.0f : 0.0f) +
                       (m_notchShowSysMini ? 32.0f : 0.0f);
    float collapsedW = m_notchMode
        ? ((m_hasMedia && m_isPlaying && m_showLyricsOnPill) ? (324.0f + wDelta) : (208.0f + wDelta + extraInfoW))
        : ((m_hasMedia && m_isPlaying && m_showLyricsOnPill) ? (312.0f + wDelta) : (184.0f + wDelta + extraInfoW));
    float collapsedH = m_notchMode
        ? ((m_hasMedia && m_isPlaying && m_showLyricsOnPill) ? notchHMus : notchHBase)
        : ((m_hasMedia && m_isPlaying && m_showLyricsOnPill) ? 44.0f : 38.0f);
    float expH = 264.0f;
    switch (m_activeTab) {
    case IslandTab::Home:      expH = 248.0f; break;
    case IslandTab::Telemetry: expH = 270.0f; break;
    case IslandTab::Music:     expH = 288.0f; break;
    case IslandTab::Weather:   expH = m_citySearchMode ? 258.0f : 272.0f; break;
    case IslandTab::Timer:     expH = 222.0f; break;
    case IslandTab::Notes:     expH = 296.0f; break;
    }
    float targetW = m_expanded ? (m_activeTab == IslandTab::Timer ? 468.0f : (m_activeTab == IslandTab::Weather ? 512.0f : 498.0f)) : collapsedW;
    float targetH = m_expanded ? expH : collapsedH;
    IslandTheme effShape = m_theme;
    if (effShape == IslandTheme::AutoSeason) {
        effShape = (m_season == Season::Winter) ? IslandTheme::FrostBreeze
                 : (m_season == Season::Spring) ? IslandTheme::SakuraGlow
                 : (m_season == Season::Summer) ? IslandTheme::EmeraldSun
                                                : IslandTheme::AutumnAmber;
    }
    float targetRad = m_expanded ? 28.0f : (collapsedH * 0.5f);
    switch (effShape) {
    case IslandTheme::Obsidian:        targetRad = m_expanded ? 22.0f : (collapsedH * 0.5f); break;
    case IslandTheme::AutumnAmber:     targetRad = m_expanded ? 10.0f : 7.0f;  break;
    case IslandTheme::EmeraldSun:      targetRad = m_expanded ? 16.0f : 11.0f; break;
    case IslandTheme::SakuraGlow:      targetRad = m_expanded ? 32.0f : (collapsedH * 0.5f); break;
    case IslandTheme::WinterSnowFrame: targetRad = m_expanded ? 13.0f : 9.0f;  break;
    case IslandTheme::SpringBonsai:    targetRad = m_expanded ? 22.0f : 14.0f; break;
    case IslandTheme::SummerSunflower: targetRad = m_expanded ? 15.0f : 10.0f; break;
    case IslandTheme::AutumnPumpkin:   targetRad = m_expanded ? 12.0f : 8.0f;  break;
    case IslandTheme::FrostBreeze:
    case IslandTheme::CyberNeon:       targetRad = m_expanded ? 5.0f  : 3.0f;  break;
    default: break;
    }

    // Smooth width/height follow for both expand & music-mode widening (tracked in NeedsFastFrame for locked 60 FPS!)
    m_targetW = targetW;
    m_targetH = targetH;
    m_targetRad = targetRad;
    float sizeFollow = 1.0f - expf(-dt * 18.0f);
    m_curW += (targetW * m_dpiScale - m_curW) * sizeFollow;
    m_curH += (targetH * m_dpiScale - m_curH) * sizeFollow;
    m_curRad += (targetRad * m_dpiScale - m_curRad) * sizeFollow;
    if (fabsf(targetW * m_dpiScale - m_curW) < 0.2f) m_curW = targetW * m_dpiScale;
    if (fabsf(targetH * m_dpiScale - m_curH) < 0.2f) m_curH = targetH * m_dpiScale;
    if (fabsf(targetRad * m_dpiScale - m_curRad) < 0.15f) m_curRad = targetRad * m_dpiScale;

    float baseCx = m_canvasW * 0.5f;
    float baseCy = (m_notchMode ? 0.0f : 10.0f * m_dpiScale) + m_curH * 0.5f;
    UpdateCursorPull(dt, baseCx, baseCy, m_curW * 0.5f, m_curH * 0.5f, m_curRad);

    float peakTemp = hw.cpuTempC > hw.gpuTempC ? hw.cpuTempC : hw.gpuTempC;
    m_chibiEngine.Update(dt, m_nearCursor, m_hoveringChibi, audio.active, audio.bass, peakTemp);

    SYSTEMTIME stNow = {};
    GetLocalTime(&stNow);
    WORD curMin = static_cast<WORD>(stNow.wHour * 60 + stNow.wMinute);
    m_calmRedrawAccum += dt;
    bool perchDrawNow = m_perched && (NeedsFastFrame(audio) || m_calmRedrawAccum >= 0.055f);
    if (m_forceRedraw || NeedsFastFrame(audio) || curMin != m_lastClockMin || m_calmRedrawAccum >= 0.45f) {
        m_lastClockMin = curMin;
        m_calmRedrawAccum = 0.0f;
        RenderAndPresent(audio, hw);
    }
    if (perchDrawNow) {
        RenderAndPresentPerch(audio);
    }
}

} // namespace ds
