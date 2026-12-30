#include "media_session.h"
#include <roapi.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <wrl/wrappers/corewrappers.h>
#include <windows.media.control.h>
#include <windows.foundation.collections.h>
#include <windows.storage.streams.h>
#include <shcore.h>
#include <wincodec.h>
#include <stdio.h>
#include <string.h>

#pragma comment(lib, "runtimeobject.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "windowscodecs.lib")

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HStringReference;
using namespace ABI::Windows::Foundation;
using namespace ABI::Windows::Foundation::Collections;
using namespace ABI::Windows::Media::Control;
using namespace ABI::Windows::Storage::Streams;

namespace ds {

namespace {

enum CmdBits : LONG {
    CMD_PLAY_PAUSE = 1 << 0,
    CMD_NEXT       = 1 << 1,
    CMD_PREV       = 1 << 2,
    CMD_SEEK       = 1 << 3
};

template <typename THandler, typename TOut, typename TOp>
bool AwaitAsyncOp(TOp* op, TOut* outResult, DWORD timeoutMs = 2000) {
    if (!op) return false;
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) return false;

    class Handler final : public Microsoft::WRL::RuntimeClass<
                              Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                              THandler> {
    public:
        explicit Handler(HANDLE h) : m_ev(h) {}
        HRESULT STDMETHODCALLTYPE Invoke(TOp*, AsyncStatus) override {
            SetEvent(m_ev);
            return S_OK;
        }
    private:
        HANDLE m_ev;
    };

    ComPtr<THandler> cb = Microsoft::WRL::Make<Handler>(ev);
    if (FAILED(op->put_Completed(cb.Get()))) {
        CloseHandle(ev);
        return false;
    }

    DWORD w = WaitForSingleObject(ev, timeoutMs);
    CloseHandle(ev);
    if (w != WAIT_OBJECT_0) return false;

    HRESULT hr = op->GetResults(outResult);
    return SUCCEEDED(hr);
}

template <typename THandler, typename TSender, typename TArgs>
class WakeHandler final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
    THandler> {
public:
    explicit WakeHandler(HANDLE hEv, volatile LONG* dirtyFlag = nullptr) : m_ev(hEv), m_dirty(dirtyFlag) {}
    HRESULT STDMETHODCALLTYPE Invoke(TSender, TArgs) override {
        if (m_dirty) InterlockedExchange(m_dirty, 1);
        if (m_ev) SetEvent(m_ev);
        return S_OK;
    }
private:
    HANDLE m_ev;
    volatile LONG* m_dirty;
};

void CopyHString(HSTRING hs, wchar_t* dst, int dstCap) {
    if (!dst || dstCap < 1) return;
    dst[0] = 0;
    if (!hs) return;
    UINT32 len = 0;
    const wchar_t* raw = WindowsGetStringRawBuffer(hs, &len);
    if (raw && len > 0) {
        int n = static_cast<int>(len) < (dstCap - 1) ? static_cast<int>(len) : (dstCap - 1);
        memcpy(dst, raw, sizeof(wchar_t) * n);
        dst[n] = 0;
    }
}

bool DecodeCoverFromStreamRef(IRandomAccessStreamReference* thumbRef, IWICImagingFactory* wic,
                              uint32_t* outPixels, int size) {
    if (!thumbRef || !wic || !outPixels) return false;

    ComPtr<IAsyncOperation<IRandomAccessStreamWithContentType*>> op;
    if (FAILED(thumbRef->OpenReadAsync(&op)) || !op) return false;

    ComPtr<IRandomAccessStreamWithContentType> streamWinrt;
    if (!AwaitAsyncOp<IAsyncOperationCompletedHandler<IRandomAccessStreamWithContentType*>>(
            op.Get(), streamWinrt.GetAddressOf(), 1500) || streamWinrt.Get() == nullptr) {
        return false;
    }

    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOverRandomAccessStream(streamWinrt.Get(), IID_PPV_ARGS(&stream))) || !stream) {
        return false;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) {
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(&scaler)) || !scaler) return false;
    if (FAILED(scaler->Initialize(frame.Get(), static_cast<UINT>(size), static_cast<UINT>(size),
                                  WICBitmapInterpolationModeFant))) {
        return false;
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    return SUCCEEDED(conv->CopyPixels(nullptr, static_cast<UINT>(size * 4),
                                      static_cast<UINT>(size * size * 4),
                                      reinterpret_cast<BYTE*>(outPixels)));
}

void CleanTrackToken(const wchar_t* src, wchar_t* dst, int dstCap) {
    if (!src || !dst || dstCap < 2) return;
    int out = 0;
    int parenDepth = 0;
    int brackDepth = 0;
    for (int i = 0; src[i] && out < dstCap - 1; ++i) {
        wchar_t ch = src[i];
        if (ch == L'(') { parenDepth++; continue; }
        if (ch == L')' && parenDepth > 0) { parenDepth--; continue; }
        if (ch == L'[') { brackDepth++; continue; }
        if (ch == L']' && brackDepth > 0) { brackDepth--; continue; }
        if (parenDepth == 0 && brackDepth == 0) {
            if (wcsncmp(src + i, L" - Topic", 8) == 0 ||
                wcsncmp(src + i, L" | ", 3) == 0 ||
                wcsncmp(src + i, L" feat.", 6) == 0 ||
                wcsncmp(src + i, L" ft.", 4) == 0 ||
                wcsncmp(src + i, L" prod.", 6) == 0 ||
                wcsncmp(src + i, L" - Single", 9) == 0) {
                break;
            }
            dst[out++] = ch;
        }
    }
    while (out > 0 && (dst[out - 1] == L' ' || dst[out - 1] == L'-' || dst[out - 1] == L'\u2013' || dst[out - 1] == L'\u2014')) --out;
    dst[out] = 0;
}

bool SplitArtistDashTitle(const wchar_t* rawTitle, wchar_t* outA, int aCap, wchar_t* outT, int tCap) {
    if (!rawTitle || !outA || !outT) return false;
    static const wchar_t* const kSeps[] = { L" - ", L" \u2014 ", L" \u2013 " };
    for (const wchar_t* sep : kSeps) {
        const wchar_t* p = wcsstr(rawTitle, sep);
        if (p && p > rawTitle + 1) {
            int al = static_cast<int>(p - rawTitle);
            if (al >= aCap) al = aCap - 1;
            memcpy(outA, rawTitle, static_cast<size_t>(al) * sizeof(wchar_t));
            outA[al] = 0;
            lstrcpynW(outT, p + wcslen(sep), tCap);
            return outA[0] && outT[0];
        }
    }
    return false;
}

int BuildTimedLinesFromPlain(const char* plainUtf8, int64_t durMs, LrcLine* outLines, int maxLines) {
    if (!plainUtf8 || !plainUtf8[0] || !outLines || maxLines <= 0) return 0;
    // Collect non-empty lines first
    int count = 0;
    const char* p = plainUtf8;
    while (*p && count < maxLines) {
        while (*p == '\r' || *p == '\n' || *p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        const char* e = p;
        while (*e && *e != '\n' && *e != '\r') ++e;
        int len = static_cast<int>(e - p);
        while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) --len;
        if (len > 0) {
            char tmp[256] = {};
            if (len > 250) len = 250;
            memcpy(tmp, p, static_cast<size_t>(len));
            MultiByteToWideChar(CP_UTF8, 0, tmp, -1, outLines[count].text, 128);
            outLines[count].wordTagCount = 0;
            ++count;
        }
        p = e;
    }
    if (count == 0) return 0;
    int64_t totalMs = (durMs > 15000 && durMs < 900000) ? (durMs - 6000) : static_cast<int64_t>(count) * 3200LL;
    int64_t stepMs = totalMs / count;
    if (stepMs < 1400) stepMs = 1400;
    for (int i = 0; i < count; ++i) {
        outLines[i].timeMs = 2000 + static_cast<int64_t>(i) * stepMs;
    }
    return count;
}

void BuildLrcCachePath(const wchar_t* artist, const wchar_t* title, wchar_t* outPath, int capChars) {
    if (!outPath || capChars < 16) return;
    outPath[0] = 0;
    wchar_t base[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH - 48);
    if (n == 0 || n >= MAX_PATH - 48) return;

    wchar_t dir1[MAX_PATH] = {}, dir2[MAX_PATH] = {};
    swprintf_s(dir1, L"%s\\DesktopSnow", base);
    swprintf_s(dir2, L"%s\\lrc", dir1);
    CreateDirectoryW(dir1, nullptr);
    CreateDirectoryW(dir2, nullptr);

    uint64_t h = 14695981039346656037ull;
    auto mix = [&](const wchar_t* s) {
        if (!s) return;
        for (int i = 0; s[i]; ++i) {
            wchar_t c = s[i];
            if (c >= L'A' && c <= L'Z') c += (L'a' - L'A');
            h ^= static_cast<uint64_t>(c);
            h *= 1099511628211ull;
        }
    };
    mix(artist);
    h ^= L'|'; h *= 1099511628211ull;
    mix(title);
    swprintf_s(outPath, static_cast<size_t>(capChars), L"%s\\%016llx.lrc", dir2, static_cast<unsigned long long>(h));
}

bool TryLoadCachedLrc(const wchar_t* path, LrcLine* outLines, int* outCount) {
    if (!path || !path[0]) return false;
    HANDLE hf = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD sz = GetFileSize(hf, nullptr);
    bool ok = false;
    if (sz > 8 && sz < 65000) {
        char* buf = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sz + 1));
        if (buf) {
            DWORD got = 0;
            if (ReadFile(hf, buf, sz, &got, nullptr) && got > 0) {
                buf[got] = 0;
                *outCount = ParseLrcLyrics(buf, outLines, kMaxLrcLines);
                ok = (*outCount > 0);
            }
            HeapFree(GetProcessHeap(), 0, buf);
        }
    }
    CloseHandle(hf);
    return ok;
}

void SaveCachedLrc(const wchar_t* path, const char* utf8Lrc) {
    if (!path || !path[0] || !utf8Lrc || !utf8Lrc[0]) return;
    size_t len = strlen(utf8Lrc);
    if (len < 8 || len > 65000) return;
    HANDLE hf = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(hf, utf8Lrc, static_cast<DWORD>(len), &wr, nullptr);
        CloseHandle(hf);
    }
}

bool SearchLrclibSynced(const wchar_t* queryRaw, int64_t durMs, char* respBuf, int respCap, LrcLine* outLines, int* outCount, const wchar_t* cachePath) {
    if (!queryRaw || !queryRaw[0] || !respBuf || !outLines || !outCount) return false;
    wchar_t encQ[400] = {};
    UrlEncodeUtf8W(queryRaw, encQ, 400);
    wchar_t path[520] = {};
    swprintf_s(path, L"/api/search?q=%s", encQ);
    if (!HttpGetUtf8(L"lrclib.net", path, respBuf, respCap)) return false;

    char* lrcBuf = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 65536));
    if (!lrcBuf) return false;
    bool ok = false;
    const char* scan = respBuf;
    while (scan && *scan) {
        const char* hit = strstr(scan, "\"syncedLyrics\"");
        if (!hit) break;
        if (JsonFindStringFieldUtf8(hit, "syncedLyrics", lrcBuf, 65536) && lrcBuf[0]) {
            *outCount = ParseLrcLyrics(lrcBuf, outLines, kMaxLrcLines);
            if (*outCount > 0) {
                SaveCachedLrc(cachePath, lrcBuf);
                ok = true;
                break;
            }
        }
        scan = hit + 14;
    }
    // Fallback to plainLyrics -> evenly timed scrolling lines when syncedLyrics is null!
    if (!ok) {
        scan = respBuf;
        while (scan && *scan) {
            const char* hit = strstr(scan, "\"plainLyrics\"");
            if (!hit) break;
            if (JsonFindStringFieldUtf8(hit, "plainLyrics", lrcBuf, 65536) && lrcBuf[0]) {
                *outCount = BuildTimedLinesFromPlain(lrcBuf, durMs, outLines, kMaxLrcLines);
                if (*outCount > 0) {
                    ok = true;
                    break;
                }
            }
            scan = hit + 13;
        }
    }
    HeapFree(GetProcessHeap(), 0, lrcBuf);
    return ok;
}

void FetchLyricsForTrack(const wchar_t* artist, const wchar_t* title, int64_t durMs, LrcLine* outLines, int* outCount) {
    *outCount = 0;
    if (!title || !title[0]) return;

    wchar_t cachePath[MAX_PATH] = {};
    BuildLrcCachePath(artist, title, cachePath, MAX_PATH);
    if (TryLoadCachedLrc(cachePath, outLines, outCount)) {
        return; // Instant zero-network cache hit!
    }

    wchar_t cleanA[64] = {}, cleanT[96] = {};
    if (artist && artist[0]) CleanTrackToken(artist, cleanA, 64);
    CleanTrackToken(title, cleanT, 96);

    // Handle YouTube/browser titles like "Artist - Song Title"
    wchar_t splitA[64] = {}, splitT[96] = {};
    bool hasSplit = SplitArtistDashTitle(cleanT[0] ? cleanT : title, splitA, 64, splitT, 96);

    wchar_t encArtist[256] = {};
    wchar_t encTitle[256] = {};
    if (cleanA[0]) UrlEncodeUtf8W(cleanA, encArtist, 256);
    else if (artist && artist[0]) UrlEncodeUtf8W(artist, encArtist, 256);
    UrlEncodeUtf8W(cleanT[0] ? cleanT : title, encTitle, 256);

    char* resp = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 131072));
    if (!resp) return;

    bool gotLrc = false;
    wchar_t path[700] = {};
    auto tryExactGet = [&](const wchar_t* eA, const wchar_t* eT) -> bool {
        if (!eA[0] || !eT[0]) return false;
        if (durMs > 15000 && durMs < 900000) {
            swprintf_s(path, L"/api/get?artist_name=%s&track_name=%s&duration=%lld", eA, eT, durMs / 1000LL);
        } else {
            swprintf_s(path, L"/api/get?artist_name=%s&track_name=%s", eA, eT);
        }
        if (!HttpGetUtf8(L"lrclib.net", path, resp, 131072)) return false;
        char* lrcBuf = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 65536));
        if (!lrcBuf) return false;
        bool ok = false;
        if (JsonFindStringFieldUtf8(resp, "syncedLyrics", lrcBuf, 65536) && lrcBuf[0]) {
            *outCount = ParseLrcLyrics(lrcBuf, outLines, kMaxLrcLines);
            if (*outCount > 0) { SaveCachedLrc(cachePath, lrcBuf); ok = true; }
        }
        if (!ok && JsonFindStringFieldUtf8(resp, "plainLyrics", lrcBuf, 65536) && lrcBuf[0]) {
            *outCount = BuildTimedLinesFromPlain(lrcBuf, durMs, outLines, kMaxLrcLines);
            ok = (*outCount > 0);
        }
        HeapFree(GetProcessHeap(), 0, lrcBuf);
        return ok;
    };

    gotLrc = tryExactGet(encArtist, encTitle);
    if (!gotLrc && hasSplit) {
        wchar_t ea2[256] = {}, et2[256] = {};
        UrlEncodeUtf8W(splitA, ea2, 256);
        UrlEncodeUtf8W(splitT, et2, 256);
        gotLrc = tryExactGet(ea2, et2);
    }

    // Fallback search queries: raw -> cleaned -> split "Artist - Title" -> title only
    if (!gotLrc) {
        wchar_t qRaw[200] = {};
        if (artist && artist[0]) swprintf_s(qRaw, L"%s %s", artist, title);
        else lstrcpynW(qRaw, title, 200);
        gotLrc = SearchLrclibSynced(qRaw, durMs, resp, 131072, outLines, outCount, cachePath);
    }
    if (!gotLrc && cleanT[0]) {
        wchar_t qClean[200] = {};
        if (cleanA[0]) swprintf_s(qClean, L"%s %s", cleanA, cleanT);
        else lstrcpynW(qClean, cleanT, 200);
        gotLrc = SearchLrclibSynced(qClean, durMs, resp, 131072, outLines, outCount, cachePath);
    }
    if (!gotLrc && hasSplit) {
        wchar_t qSp[200] = {};
        swprintf_s(qSp, L"%s %s", splitA, splitT);
        gotLrc = SearchLrclibSynced(qSp, durMs, resp, 131072, outLines, outCount, cachePath);
        if (!gotLrc) gotLrc = SearchLrclibSynced(splitT, durMs, resp, 131072, outLines, outCount, cachePath);
    }
    if (!gotLrc && cleanT[0] && cleanA[0]) {
        gotLrc = SearchLrclibSynced(cleanT, durMs, resp, 131072, outLines, outCount, cachePath);
    }

    HeapFree(GetProcessHeap(), 0, resp);
}

} // namespace

void MediaSessionMonitor::Init() {
    InitializeCriticalSection(&m_lock);
    m_stopFlag = 0;
    m_lyricsReqSeq = 0;
    m_lyricsPending = false;
    m_hWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_hLyricsWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_hLyricsThread = CreateThread(nullptr, 0, LyricsThreadProc, this, 0, nullptr);
    m_hThread = CreateThread(nullptr, 0, WorkerThreadProc, this, 0, nullptr);
}

void MediaSessionMonitor::Shutdown() {
    InterlockedExchange(&m_stopFlag, 1);
    if (m_hWake) SetEvent(m_hWake);
    if (m_hLyricsWake) SetEvent(m_hLyricsWake);
    if (m_hThread) {
        WaitForSingleObject(m_hThread, 2500);
        CloseHandle(m_hThread);
        m_hThread = nullptr;
    }
    if (m_hLyricsThread) {
        WaitForSingleObject(m_hLyricsThread, 2500);
        CloseHandle(m_hLyricsThread);
        m_hLyricsThread = nullptr;
    }
    if (m_hWake) {
        CloseHandle(m_hWake);
        m_hWake = nullptr;
    }
    if (m_hLyricsWake) {
        CloseHandle(m_hLyricsWake);
        m_hLyricsWake = nullptr;
    }
    DeleteCriticalSection(&m_lock);
}

void MediaSessionMonitor::CopySnapshot(MediaSnapshot* outSnap) const {
    if (!outSnap) return;
    EnterCriticalSection(&m_lock);
    *outSnap = m_snap;
    LeaveCriticalSection(&m_lock);
}

void MediaSessionMonitor::CopyLiveState(bool* outHasMedia, bool* outIsPlaying, wchar_t* outTitle, int titleCap,
                                        wchar_t* outArtist, int artistCap, int64_t* outPosMs, int64_t* outDurMs,
                                        uint64_t* outStampMs, uint32_t* outCoverVer, uint32_t* outLyricsVer) const {
    EnterCriticalSection(&m_lock);
    if (outHasMedia)  *outHasMedia  = m_snap.hasMedia;
    if (outIsPlaying) *outIsPlaying = m_snap.isPlaying;
    if (outTitle && titleCap > 0)   lstrcpynW(outTitle, m_snap.title, titleCap);
    if (outArtist && artistCap > 0) lstrcpynW(outArtist, m_snap.artist, artistCap);
    if (outPosMs)     *outPosMs     = m_snap.positionMs;
    if (outDurMs)     *outDurMs     = m_snap.durationMs;
    if (outStampMs)   *outStampMs   = m_snap.timelineStampMs;
    if (outCoverVer)  *outCoverVer  = m_snap.coverVersion;
    if (outLyricsVer) *outLyricsVer = m_snap.lyricsVersion;
    LeaveCriticalSection(&m_lock);
}

void MediaSessionMonitor::CopySourceAppId(wchar_t* outApp, int appCap) const {
    if (!outApp || appCap <= 0) return;
    EnterCriticalSection(&m_lock);
    lstrcpynW(outApp, m_snap.sourceAppId, appCap);
    LeaveCriticalSection(&m_lock);
}

void MediaSessionMonitor::ExtractCoverColors(const uint32_t* px, uint8_t* outAccRGB, uint8_t* outAltRGB) {
    uint8_t defAcc[3] = { 95, 224, 255 };
    uint8_t defAlt[3] = { 175, 148, 255 };
    if (!px) {
        if (outAccRGB) memcpy(outAccRGB, defAcc, 3);
        if (outAltRGB) memcpy(outAltRGB, defAlt, 3);
        return;
    }

    double bScore[12] = {};
    double bSumR[12] = {}, bSumG[12] = {}, bSumB[12] = {}, bSumW[12] = {};

    for (int y = 2; y < kCoverSize - 2; y += 2) {
        for (int x = 2; x < kCoverSize - 2; x += 2) {
            uint32_t p = px[y * kCoverSize + x];
            uint32_t a = (p >> 24) & 0xFFu;
            if (a < 180) continue;
            // Unpremultiply safely when a < 255
            uint32_t r = (p >> 16) & 0xFFu;
            uint32_t g = (p >>  8) & 0xFFu;
            uint32_t b =  p        & 0xFFu;
            if (a < 255 && a > 0) {
                r = (r * 255u) / a; if (r > 255) r = 255;
                g = (g * 255u) / a; if (g > 255) g = 255;
                b = (b * 255u) / a; if (b > 255) b = 255;
            }
            uint32_t mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
            uint32_t mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
            uint32_t sat = mx - mn;
            uint32_t lum = (r + g + b) / 3u;
            if (lum < 34 || lum > 236 || sat < 22) continue;

            // Coarse 12-bucket hue index
            double hIdx = 0.0;
            if (mx == r) hIdx = static_cast<double>(static_cast<int>(g) - static_cast<int>(b)) / static_cast<double>(sat);
            else if (mx == g) hIdx = 2.0 + static_cast<double>(static_cast<int>(b) - static_cast<int>(r)) / static_cast<double>(sat);
            else hIdx = 4.0 + static_cast<double>(static_cast<int>(r) - static_cast<int>(g)) / static_cast<double>(sat);
            if (hIdx < 0.0) hIdx += 6.0;
            int bucket = static_cast<int>(hIdx * 2.0) % 12;
            if (bucket < 0) bucket += 12;

            double w = static_cast<double>(sat) * (0.5 + static_cast<double>(mx) / 255.0);
            bScore[bucket] += w;
            bSumR[bucket] += r * w;
            bSumG[bucket] += g * w;
            bSumB[bucket] += b * w;
            bSumW[bucket] += w;
        }
    }

    int best = -1, alt = -1;
    double bestS = 0.0, altS = 0.0;
    for (int i = 0; i < 12; ++i) {
        if (bScore[i] > bestS) { bestS = bScore[i]; best = i; }
    }
    if (best >= 0) {
        for (int i = 0; i < 12; ++i) {
            int diff = abs(i - best);
            if (diff > 6) diff = 12 - diff;
            if (diff >= 2 && bScore[i] > altS) { altS = bScore[i]; alt = i; }
        }
    }

    auto writeBrightColor = [](double sr, double sg, double sb, double sw, uint8_t* dst) {
        if (!dst) return;
        double r = sr / sw, g = sg / sw, b = sb / sw;
        // Lift dark saturated colors slightly so Liquid Glass stays radiant & luminous
        double mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
        if (mx < 185.0 && mx > 1.0) {
            double mul = 205.0 / mx;
            r *= mul; g *= mul; b *= mul;
        }
        dst[0] = static_cast<uint8_t>(r > 255.0 ? 255.0 : (r < 45.0 ? 45.0 : r));
        dst[1] = static_cast<uint8_t>(g > 255.0 ? 255.0 : (g < 45.0 ? 45.0 : g));
        dst[2] = static_cast<uint8_t>(b > 255.0 ? 255.0 : (b < 45.0 ? 45.0 : b));
    };

    if (best >= 0 && bSumW[best] > 1.0) {
        writeBrightColor(bSumR[best], bSumG[best], bSumB[best], bSumW[best], outAccRGB);
        if (alt >= 0 && bSumW[alt] > 1.0) {
            writeBrightColor(bSumR[alt], bSumG[alt], bSumB[alt], bSumW[alt], outAltRGB);
        } else if (outAltRGB && outAccRGB) {
            outAltRGB[0] = static_cast<uint8_t>((outAccRGB[0] + 180) / 2);
            outAltRGB[1] = static_cast<uint8_t>((outAccRGB[1] + 205) / 2);
            outAltRGB[2] = 255;
        }
    } else {
        if (outAccRGB) memcpy(outAccRGB, defAcc, 3);
        if (outAltRGB) memcpy(outAltRGB, defAlt, 3);
    }
}

void MediaSessionMonitor::CopyCoverIfNewer(uint32_t* ioKnownVer, bool* outHasCover, uint32_t* outPixels56x56,
                                           uint8_t* outAccRGB, uint8_t* outAltRGB) const {
    if (!ioKnownVer) return;
    EnterCriticalSection(&m_lock);
    if (*ioKnownVer != m_snap.coverVersion) {
        *ioKnownVer = m_snap.coverVersion;
        if (outHasCover) *outHasCover = m_snap.hasCover;
        if (m_snap.hasCover) {
            if (outPixels56x56) memcpy(outPixels56x56, m_snap.coverPixels, sizeof(m_snap.coverPixels));
            if (outAccRGB) { outAccRGB[0] = m_snap.accentR; outAccRGB[1] = m_snap.accentG; outAccRGB[2] = m_snap.accentB; }
            if (outAltRGB) { outAltRGB[0] = m_snap.altR; outAltRGB[1] = m_snap.altG; outAltRGB[2] = m_snap.altB; }
        }
    }
    LeaveCriticalSection(&m_lock);
}

void MediaSessionMonitor::CopyLyricsIfNewer(uint32_t* ioKnownVer, int* outCount, LrcLine* outLines) const {
    if (!ioKnownVer) return;
    EnterCriticalSection(&m_lock);
    if (*ioKnownVer != m_snap.lyricsVersion) {
        *ioKnownVer = m_snap.lyricsVersion;
        if (outCount) *outCount = m_snap.lyricCount;
        if (outLines && m_snap.lyricCount > 0) {
            memcpy(outLines, m_snap.lyrics, sizeof(LrcLine) * m_snap.lyricCount);
        }
    }
    LeaveCriticalSection(&m_lock);
}

void MediaSessionMonitor::TogglePlayPause() {
    InterlockedOr(&m_cmdFlags, CMD_PLAY_PAUSE);
    if (m_hWake) SetEvent(m_hWake);
}

void MediaSessionMonitor::SkipNext() {
    InterlockedOr(&m_cmdFlags, CMD_NEXT);
    if (m_hWake) SetEvent(m_hWake);
}

void MediaSessionMonitor::SkipPrevious() {
    InterlockedOr(&m_cmdFlags, CMD_PREV);
    if (m_hWake) SetEvent(m_hWake);
}

void MediaSessionMonitor::SeekToMs(int64_t posMs) {
    InterlockedExchange64(&m_seekTargetMs, posMs);
    InterlockedOr(&m_cmdFlags, CMD_SEEK);
    if (m_hWake) SetEvent(m_hWake);
}

void MediaSessionMonitor::SetFastPoll(bool fast) {
    InterlockedExchange(&m_fastPoll, fast ? 1 : 0);
}

int64_t MediaSessionMonitor::ResolveVirtualPosMs(
    bool hasAnchor, bool trackChanged, bool prevPlaying, bool nowPlaying,
    int64_t prevVirtPosMs, uint64_t prevVirtStampMs,
    int64_t prevRawPosMs, int64_t prevRawDurMs, int64_t prevRawUpd,
    int64_t rawPosMs, int64_t rawDurMs, int64_t rawUpd,
    int64_t validAgeMs, uint64_t sampleMs)
{
    int64_t est = prevVirtPosMs;
    if (hasAnchor && !trackChanged && prevPlaying && sampleMs > prevVirtStampMs) {
        est += static_cast<int64_t>(sampleMs - prevVirtStampMs);
    }

    bool timelineUpdated = (rawPosMs != prevRawPosMs) || (rawDurMs != prevRawDurMs) || (rawUpd != prevRawUpd);

    if (!hasAnchor || trackChanged) {
        est = rawPosMs;
        if (nowPlaying && validAgeMs > 0) {
            int64_t ageLimit = !hasAnchor ? 600000LL : 12000LL;
            if (validAgeMs <= ageLimit && (rawDurMs <= 0 || rawPosMs + validAgeMs <= rawDurMs)) {
                est = rawPosMs + validAgeMs;
            }
        }
    } else if (timelineUpdated) {
        int64_t reported = rawPosMs;
        bool freshTimestamp = (rawUpd != prevRawUpd) && (validAgeMs >= 0) && (validAgeMs <= 600000LL);
        if (nowPlaying && freshTimestamp && validAgeMs > 0 &&
            (rawDurMs <= 0 || rawPosMs + validAgeMs <= rawDurMs)) {
            reported = rawPosMs + validAgeMs;
        }

        if (!nowPlaying) {
            if (rawPosMs != prevRawPosMs || rawUpd != prevRawUpd) {
                est = rawPosMs;
            }
        } else if (rawPosMs == 0 && prevRawPosMs == 0 && rawUpd == prevRawUpd) {
            // Only duration populated late after track start — keep smooth clock!
        } else if (!prevPlaying) {
            // Resumed from pause: accept new SMTC timestamp if it moved or updated, else keep paused position
            if (rawPosMs > 0 || rawUpd != prevRawUpd) {
                est = (reported + 800LL >= est || reported == rawPosMs) ? reported : est;
            }
        } else {
            // Asymmetric clock filter: catch forward seeks/advances promptly, resist small browser buffer lag
            int64_t delta = reported - est;
            if (delta >= 750LL) {
                est = reported;
            } else if (delta > 0) {
                est = est + (delta * 3) / 4;
            } else {
                int64_t behind = -delta;
                bool explicitJumpBack = (rawPosMs + 1600LL < prevRawPosMs) || (behind >= 3200LL);
                if (explicitJumpBack && (freshTimestamp || rawPosMs < prevRawPosMs)) {
                    est = reported;
                } else if (freshTimestamp && validAgeMs <= 4500LL && behind < 3200LL) {
                    est = est + delta / 5;
                }
            }
        }
    }

    if (est < 0) est = 0;
    if (rawDurMs > 0 && est > rawDurMs) est = rawDurMs;
    return est;
}

DWORD WINAPI MediaSessionMonitor::WorkerThreadProc(LPVOID param) {
    reinterpret_cast<MediaSessionMonitor*>(param)->WorkerLoop();
    return 0;
}

DWORD WINAPI MediaSessionMonitor::LyricsThreadProc(LPVOID param) {
    reinterpret_cast<MediaSessionMonitor*>(param)->LyricsLoop();
    return 0;
}

void MediaSessionMonitor::LyricsLoop() {
    while (InterlockedCompareExchange(&m_stopFlag, 0, 0) == 0) {
        uint32_t seq = 0;
        wchar_t artist[64] = {}, title[96] = {};
        bool hasJob = false;

        EnterCriticalSection(&m_lock);
        if (m_lyricsPending) {
            seq = m_lyricsReqSeq;
            lstrcpynW(artist, m_reqArtist, 64);
            lstrcpynW(title, m_reqTitle, 96);
            m_lyricsPending = false;
            hasJob = (title[0] != 0);
        }
        LeaveCriticalSection(&m_lock);

        if (!hasJob) {
            WaitForSingleObject(m_hLyricsWake, 2000);
            continue;
        }

        LrcLine* lrcTmp = static_cast<LrcLine*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(LrcLine) * kMaxLrcLines));
        if (lrcTmp) {
            int lrcCnt = 0;
            int64_t durMs = 0;
            EnterCriticalSection(&m_lock);
            durMs = m_snap.durationMs;
            LeaveCriticalSection(&m_lock);
            FetchLyricsForTrack(artist, title, durMs, lrcTmp, &lrcCnt);
            EnterCriticalSection(&m_lock);
            if (seq == m_lyricsReqSeq && lstrcmpW(m_snap.title, title) == 0) {
                m_snap.lyricCount = lrcCnt;
                if (lrcCnt > 0) memcpy(m_snap.lyrics, lrcTmp, sizeof(LrcLine) * lrcCnt);
                m_snap.lyricsVersion++;
            }
            LeaveCriticalSection(&m_lock);
            HeapFree(GetProcessHeap(), 0, lrcTmp);
        }
    }
}

void MediaSessionMonitor::WorkerLoop() {
    HRESULT hrRo = RoInitialize(RO_INIT_MULTITHREADED);

    ComPtr<IWICImagingFactory> wic;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));

    volatile LONG propsDirty = 1;
    volatile LONG sessionDirty = 1;
    EventRegistrationToken tokCurrSess = {};
    bool hasCurrSessTok = false;

    ComPtr<IGlobalSystemMediaTransportControlsSessionManager> manager;
    {
        ComPtr<IGlobalSystemMediaTransportControlsSessionManagerStatics> statics;
        HStringReference clsName(RuntimeClass_Windows_Media_Control_GlobalSystemMediaTransportControlsSessionManager);
        if (SUCCEEDED(RoGetActivationFactory(clsName.Get(), IID_PPV_ARGS(&statics))) && statics.Get() != nullptr) {
            ComPtr<IAsyncOperation<GlobalSystemMediaTransportControlsSessionManager*>> op;
            if (SUCCEEDED(statics->RequestAsync(&op)) && op.Get() != nullptr) {
                AwaitAsyncOp<IAsyncOperationCompletedHandler<GlobalSystemMediaTransportControlsSessionManager*>>(
                    op.Get(), manager.GetAddressOf(), 2500);
            }
        }
    }
    if (manager) {
        using MgrHandlerT = ITypedEventHandler<GlobalSystemMediaTransportControlsSessionManager*, CurrentSessionChangedEventArgs*>;
        auto hSess = Microsoft::WRL::Make<WakeHandler<MgrHandlerT,
            IGlobalSystemMediaTransportControlsSessionManager*, ICurrentSessionChangedEventArgs*>>(m_hWake, &sessionDirty);
        if (SUCCEEDED(manager->add_CurrentSessionChanged(hSess.Get(), &tokCurrSess))) {
            hasCurrSessTok = true;
        }
    }

    ComPtr<IGlobalSystemMediaTransportControlsSession> hookedSession;
    EventRegistrationToken tokTl = {}, tokPb = {}, tokMedia = {};
    bool hasSessToks = false;
    auto unhookSession = [&]() {
        if (hookedSession && hasSessToks) {
            hookedSession->remove_TimelinePropertiesChanged(tokTl);
            hookedSession->remove_PlaybackInfoChanged(tokPb);
            hookedSession->remove_MediaPropertiesChanged(tokMedia);
        }
        hasSessToks = false;
        hookedSession.Reset();
    };

    wchar_t cachedTitle[96] = {}, cachedArtist[64] = {}, cachedAlbum[64] = {};
    int propRefreshTick = 0;
    uint64_t lyricsRetryAtMs = 0;
    int lyricsRetryCount = 0;

    auto pickBestSession = [&](ComPtr<IGlobalSystemMediaTransportControlsSession>& outSess) {
        outSess.Reset();
        if (!manager) return;
        // Prefer any ACTIVELY PLAYING session (especially dedicated apps like Spotify, YandexMusic, AppleMusic!)
        ComPtr<IVectorView<GlobalSystemMediaTransportControlsSession*>> list;
        if (SUCCEEDED(manager->GetSessions(&list)) && list.Get() != nullptr) {
            UINT32 count = 0;
            list->get_Size(&count);
            if (count > 16) count = 16;
            int bestScore = -1;
            ComPtr<IGlobalSystemMediaTransportControlsSession> best;
            for (UINT32 i = 0; i < count; ++i) {
                ComPtr<IGlobalSystemMediaTransportControlsSession> cand;
                if (FAILED(list->GetAt(i, &cand)) || !cand) continue;
                bool playing = false;
                ComPtr<IGlobalSystemMediaTransportControlsSessionPlaybackInfo> pbi;
                if (SUCCEEDED(cand->GetPlaybackInfo(&pbi)) && pbi) {
                    GlobalSystemMediaTransportControlsSessionPlaybackStatus st =
                        GlobalSystemMediaTransportControlsSessionPlaybackStatus_Closed;
                    if (SUCCEEDED(pbi->get_PlaybackStatus(&st))) {
                        playing = (st == GlobalSystemMediaTransportControlsSessionPlaybackStatus_Playing);
                    }
                }
                int score = playing ? 100 : 10;
                HSTRING hsId = nullptr;
                if (SUCCEEDED(cand->get_SourceAppUserModelId(&hsId)) && hsId) {
                    wchar_t idBuf[96] = {};
                    CopyHString(hsId, idBuf, 96);
                    WindowsDeleteString(hsId);
                    wchar_t low[96] = {};
                    int k = 0;
                    for (; idBuf[k] && k < 95; ++k) {
                        wchar_t c = idBuf[k];
                        low[k] = (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + 32) : c;
                    }
                    low[k] = 0;
                    if (wcsstr(low, L"spotify") || wcsstr(low, L"yandex") || wcsstr(low, L"applemusic") ||
                        wcsstr(low, L"aimp") || wcsstr(low, L"foobar") || wcsstr(low, L"tidal") || wcsstr(low, L"deezer")) {
                        score += 25;
                    }
                }
                if (score > bestScore) {
                    bestScore = score;
                    best = cand;
                }
            }
            if (best && bestScore >= 100) {
                outSess = best;
                return;
            }
            manager->GetCurrentSession(&outSess);
            if (!outSess && best) outSess = best;
            return;
        }
        manager->GetCurrentSession(&outSess);
    };

    while (InterlockedCompareExchange(&m_stopFlag, 0, 0) == 0) {
        ComPtr<IGlobalSystemMediaTransportControlsSession> session;
        pickBestSession(session);

        if (session.Get() != hookedSession.Get()) {
            unhookSession();
            hookedSession = session;
            cachedTitle[0] = 0;
            cachedArtist[0] = 0;
            cachedAlbum[0] = 0;
            m_lastHasThumb = false;
            m_hasTimelineAnchor = false;
            lyricsRetryAtMs = 0;
            lyricsRetryCount = 0;
            InterlockedExchange(&propsDirty, 1);
            if (hookedSession) {
                using TlHandlerT = ITypedEventHandler<GlobalSystemMediaTransportControlsSession*, TimelinePropertiesChangedEventArgs*>;
                using PbHandlerT = ITypedEventHandler<GlobalSystemMediaTransportControlsSession*, PlaybackInfoChangedEventArgs*>;
                using MpHandlerT = ITypedEventHandler<GlobalSystemMediaTransportControlsSession*, MediaPropertiesChangedEventArgs*>;
                auto hTl = Microsoft::WRL::Make<WakeHandler<TlHandlerT,
                    IGlobalSystemMediaTransportControlsSession*, ITimelinePropertiesChangedEventArgs*>>(m_hWake);
                auto hPb = Microsoft::WRL::Make<WakeHandler<PbHandlerT,
                    IGlobalSystemMediaTransportControlsSession*, IPlaybackInfoChangedEventArgs*>>(m_hWake);
                auto hMp = Microsoft::WRL::Make<WakeHandler<MpHandlerT,
                    IGlobalSystemMediaTransportControlsSession*, IMediaPropertiesChangedEventArgs*>>(m_hWake, &propsDirty);
                bool ok1 = SUCCEEDED(hookedSession->add_TimelinePropertiesChanged(hTl.Get(), &tokTl));
                bool ok2 = SUCCEEDED(hookedSession->add_PlaybackInfoChanged(hPb.Get(), &tokPb));
                bool ok3 = SUCCEEDED(hookedSession->add_MediaPropertiesChanged(hMp.Get(), &tokMedia));
                hasSessToks = ok1 && ok2 && ok3;
            }
        }

        // Handle pending media commands first
        LONG cmds = InterlockedExchange(&m_cmdFlags, 0);
        if (session.Get() != nullptr && cmds != 0) {
            if (cmds & CMD_PLAY_PAUSE) {
                ComPtr<IAsyncOperation<bool>> op;
                if (SUCCEEDED(session->TryTogglePlayPauseAsync(&op)) && op.Get() != nullptr) {
                    boolean res = FALSE;
                    AwaitAsyncOp<IAsyncOperationCompletedHandler<bool>>(op.Get(), &res, 800);
                }
            }
            if (cmds & CMD_NEXT) {
                ComPtr<IAsyncOperation<bool>> op;
                if (SUCCEEDED(session->TrySkipNextAsync(&op)) && op.Get() != nullptr) {
                    boolean res = FALSE;
                    AwaitAsyncOp<IAsyncOperationCompletedHandler<bool>>(op.Get(), &res, 800);
                }
                InterlockedExchange(&propsDirty, 1);
            }
            if (cmds & CMD_PREV) {
                ComPtr<IAsyncOperation<bool>> op;
                if (SUCCEEDED(session->TrySkipPreviousAsync(&op)) && op.Get() != nullptr) {
                    boolean res = FALSE;
                    AwaitAsyncOp<IAsyncOperationCompletedHandler<bool>>(op.Get(), &res, 800);
                }
                InterlockedExchange(&propsDirty, 1);
            }
            if (cmds & CMD_SEEK) {
                int64_t seekMs = InterlockedCompareExchange64(&m_seekTargetMs, 0, 0);
                INT64 ticks100ns = seekMs * 10000LL;
                ComPtr<IAsyncOperation<bool>> op;
                if (SUCCEEDED(session->TryChangePlaybackPositionAsync(ticks100ns, &op)) && op.Get() != nullptr) {
                    boolean res = FALSE;
                    AwaitAsyncOp<IAsyncOperationCompletedHandler<bool>>(op.Get(), &res, 800);
                }
                m_virtualPosMs = seekMs;
                m_virtualStampMs = GetTickCount64();
                m_hasTimelineAnchor = true;
            }
        }

        if (!session) {
            cachedTitle[0] = 0; cachedArtist[0] = 0; cachedAlbum[0] = 0;
            m_hasTimelineAnchor = false;
            m_virtualPosMs = 0;
            m_prevIsPlaying = false;
            EnterCriticalSection(&m_lock);
            m_lyricsReqSeq++;
            m_lyricsPending = false;
            if (m_snap.hasMedia) {
                m_snap.hasMedia = false;
                m_snap.isPlaying = false;
                m_snap.hasCover = false;
                m_snap.lyricCount = 0;
                m_snap.title[0] = 0;
                m_snap.artist[0] = 0;
                m_snap.sourceAppId[0] = 0;
                m_lastTrackKey[0] = 0;
            }
            LeaveCriticalSection(&m_lock);
        } else {
            wchar_t cachedAppId[96] = {};
            {
                HSTRING hsApp = nullptr;
                if (SUCCEEDED(session->get_SourceAppUserModelId(&hsApp)) && hsApp) {
                    CopyHString(hsApp, cachedAppId, 96);
                    WindowsDeleteString(hsApp);
                }
            }
            bool isPlaying = false;
            ComPtr<IGlobalSystemMediaTransportControlsSessionPlaybackInfo> pbInfo;
            if (SUCCEEDED(session->GetPlaybackInfo(&pbInfo)) && pbInfo.Get() != nullptr) {
                GlobalSystemMediaTransportControlsSessionPlaybackStatus st =
                    GlobalSystemMediaTransportControlsSessionPlaybackStatus_Closed;
                if (SUCCEEDED(pbInfo->get_PlaybackStatus(&st))) {
                    isPlaying = (st == GlobalSystemMediaTransportControlsSessionPlaybackStatus_Playing);
                }
            }

            bool fetchProps = (InterlockedExchange(&propsDirty, 0) != 0) ||
                              (InterlockedExchange(&sessionDirty, 0) != 0) ||
                              ((++propRefreshTick % 6) == 0);

            ComPtr<IRandomAccessStreamReference> thumbRef;
            if (fetchProps || !m_lastHasThumb) {
                ComPtr<IAsyncOperation<GlobalSystemMediaTransportControlsSessionMediaProperties*>> opProps;
                if (SUCCEEDED(session->TryGetMediaPropertiesAsync(&opProps)) && opProps.Get() != nullptr) {
                    ComPtr<IGlobalSystemMediaTransportControlsSessionMediaProperties> props;
                    if (AwaitAsyncOp<IAsyncOperationCompletedHandler<GlobalSystemMediaTransportControlsSessionMediaProperties*>>(
                            opProps.Get(), props.GetAddressOf(), 900) && props.Get() != nullptr) {
                        HSTRING hsT = nullptr, hsA = nullptr, hsAlb = nullptr;
                        if (SUCCEEDED(props->get_Title(&hsT))) { CopyHString(hsT, cachedTitle, 96); WindowsDeleteString(hsT); }
                        if (SUCCEEDED(props->get_Artist(&hsA))) { CopyHString(hsA, cachedArtist, 64); WindowsDeleteString(hsA); }
                        if (SUCCEEDED(props->get_AlbumTitle(&hsAlb))) { CopyHString(hsAlb, cachedAlbum, 64); WindowsDeleteString(hsAlb); }
                        props->get_Thumbnail(&thumbRef);
                    }
                }
            }

            wchar_t trackKey[168] = {};
            swprintf_s(trackKey, L"%s|%s", cachedArtist, cachedTitle);
            bool trackChanged = (lstrcmpW(trackKey, m_lastTrackKey) != 0);
            bool needCover = trackChanged || (!m_lastHasThumb && thumbRef != nullptr);

            uint32_t tmpCover[kCoverSize * kCoverSize] = {};
            uint8_t tmpAcc[3] = { 95, 224, 255 }, tmpAlt[3] = { 175, 148, 255 };
            bool decodedCover = false;
            if (needCover && thumbRef) {
                decodedCover = DecodeCoverFromStreamRef(thumbRef.Get(), wic.Get(), tmpCover, kCoverSize);
                if (decodedCover) ExtractCoverColors(tmpCover, tmpAcc, tmpAlt);
                m_lastHasThumb = decodedCover;
            } else if (fetchProps && !thumbRef) {
                m_lastHasThumb = false;
            }

            // Sample SMTC timeline AFTER any COM/WIC metadata decoding so m_virtualStampMs matches current wall clock
            int64_t posMs = 0, durMs = 0, rawUpd = 0;
            ComPtr<IGlobalSystemMediaTransportControlsSessionTimelineProperties> tl;
            if (SUCCEEDED(session->GetTimelineProperties(&tl)) && tl.Get() != nullptr) {
                TimeSpan tsPos = {}, tsEnd = {};
                DateTime dtUpd = {};
                if (SUCCEEDED(tl->get_Position(&tsPos))) posMs = tsPos.Duration / 10000LL;
                if (SUCCEEDED(tl->get_EndTime(&tsEnd))) durMs = tsEnd.Duration / 10000LL;
                if (SUCCEEDED(tl->get_LastUpdatedTime(&dtUpd))) rawUpd = dtUpd.UniversalTime;
            }
            uint64_t tlSampleMs = GetTickCount64();
            FILETIME ftNow = {};
            GetSystemTimeAsFileTime(&ftNow);
            int64_t now100ns = (static_cast<int64_t>(ftNow.dwHighDateTime) << 32) |
                               static_cast<int64_t>(ftNow.dwLowDateTime);
            int64_t validAgeMs = -1;
            if (rawUpd > 116444736000000000LL && rawUpd <= now100ns) {
                int64_t age = (now100ns - rawUpd) / 10000LL;
                if (age >= 0 && age < 3600000LL) validAgeMs = age;
            }

            int64_t virtPos = ResolveVirtualPosMs(
                m_hasTimelineAnchor, trackChanged, m_prevIsPlaying, isPlaying,
                m_virtualPosMs, m_virtualStampMs,
                m_prevRawPosMs, m_prevRawDurMs, m_prevRawUpd,
                posMs, durMs, rawUpd, validAgeMs, tlSampleMs);
            m_hasTimelineAnchor = true;
            m_prevRawPosMs = posMs;
            m_prevRawDurMs = durMs;
            m_prevRawUpd = rawUpd;
            m_prevIsPlaying = isPlaying;
            m_virtualPosMs = virtPos;
            m_virtualStampMs = tlSampleMs;

            EnterCriticalSection(&m_lock);
            m_snap.hasMedia = (cachedTitle[0] != 0 || cachedArtist[0] != 0);
            m_snap.isPlaying = isPlaying;
            lstrcpynW(m_snap.title, cachedTitle, 96);
            lstrcpynW(m_snap.artist, cachedArtist, 64);
            lstrcpynW(m_snap.album, cachedAlbum, 64);
            lstrcpynW(m_snap.sourceAppId, cachedAppId, 96);
            m_snap.positionMs = m_virtualPosMs;
            m_snap.durationMs = durMs;
            m_snap.timelineStampMs = m_virtualStampMs;
            if (decodedCover) {
                memcpy(m_snap.coverPixels, tmpCover, sizeof(tmpCover));
                m_snap.accentR = tmpAcc[0]; m_snap.accentG = tmpAcc[1]; m_snap.accentB = tmpAcc[2];
                m_snap.altR = tmpAlt[0]; m_snap.altG = tmpAlt[1]; m_snap.altB = tmpAlt[2];
                m_snap.hasCover = true;
                m_snap.coverVersion++;
            } else if (trackChanged && !thumbRef) {
                m_snap.hasCover = false;
                m_snap.coverVersion++;
            }
            if (trackChanged) {
                m_snap.lyricCount = 0;
                m_snap.lyricsVersion++;
                lstrcpynW(m_lastTrackKey, trackKey, 168);
                m_lyricsReqSeq++;
                lyricsRetryCount = 0;
                if (cachedTitle[0] != 0) {
                    lstrcpynW(m_reqArtist, cachedArtist, 64);
                    lstrcpynW(m_reqTitle, cachedTitle, 96);
                    m_lyricsPending = true;
                    lyricsRetryAtMs = tlSampleMs + 4500ULL;
                    if (m_hLyricsWake) SetEvent(m_hLyricsWake);
                } else {
                    m_lyricsPending = false;
                    lyricsRetryAtMs = 0;
                }
            } else if (m_snap.lyricCount == 0 && !m_lyricsPending && cachedTitle[0] != 0 &&
                       lyricsRetryCount < 1 && lyricsRetryAtMs > 0 && tlSampleMs >= lyricsRetryAtMs) {
                // One-shot retry in case the first lrclib.net call failed transiently
                lyricsRetryCount = 1;
                lyricsRetryAtMs = 0;
                lstrcpynW(m_reqArtist, cachedArtist, 64);
                lstrcpynW(m_reqTitle, cachedTitle, 96);
                m_lyricsPending = true;
                if (m_hLyricsWake) SetEvent(m_hLyricsWake);
            }
            LeaveCriticalSection(&m_lock);
        }

        DWORD waitMs = InterlockedCompareExchange(&m_fastPoll, 0, 0) ? 200 : 1000;
        WaitForSingleObject(m_hWake, waitMs);
    }

    unhookSession();
    if (manager && hasCurrSessTok) {
        manager->remove_CurrentSessionChanged(tokCurrSess);
    }
    if (SUCCEEDED(hrRo)) RoUninitialize();
}

} // namespace ds
