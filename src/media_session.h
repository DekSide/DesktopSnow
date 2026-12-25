#pragma once
#include "types.h"
#include "net_json.h"

namespace ds {

constexpr int kCoverSize = 56;

struct MediaSnapshot {
    bool hasMedia = false;
    bool isPlaying = false;
    wchar_t title[96] = {};
    wchar_t artist[64] = {};
    wchar_t album[64] = {};
    wchar_t sourceAppId[96] = {};

    int64_t positionMs = 0;
    int64_t durationMs = 0;
    uint64_t timelineStampMs = 0;

    bool hasCover = false;
    uint32_t coverVersion = 0;
    uint32_t coverPixels[kCoverSize * kCoverSize] = {};
    uint8_t accentR = 95, accentG = 224, accentB = 255;
    uint8_t altR = 175, altG = 148, altB = 255;

    int lyricCount = 0;
    LrcLine lyrics[kMaxLrcLines] = {};
    uint32_t lyricsVersion = 0;

    int64_t LivePositionMs(uint64_t nowMs) const {
        if (!hasMedia) return 0;
        int64_t p = positionMs;
        if (isPlaying && nowMs > timelineStampMs) {
            p += static_cast<int64_t>(nowMs - timelineStampMs);
        }
        if (durationMs > 0 && p > durationMs) p = durationMs;
        if (p < 0) p = 0;
        return p;
    }

    int FindActiveLyricIndex(int64_t posMs) const {
        if (lyricCount <= 0) return -1;
        int active = -1;
        for (int i = 0; i < lyricCount; ++i) {
            if (lyrics[i].timeMs <= posMs + 120) active = i;
            else break;
        }
        return active;
    }
};

class MediaSessionMonitor {
public:
    void Init();
    void Shutdown();

    void CopySnapshot(MediaSnapshot* outSnap) const;
    // Fast per-frame poll: copies lightweight metadata + current/next lyrics; only copies cover/all-lyrics on version change
    void CopyLiveState(bool* outHasMedia, bool* outIsPlaying, wchar_t* outTitle, int titleCap,
                       wchar_t* outArtist, int artistCap, int64_t* outPosMs, int64_t* outDurMs,
                       uint64_t* outStampMs, uint32_t* outCoverVer, uint32_t* outLyricsVer) const;
    void CopySourceAppId(wchar_t* outApp, int appCap) const;
    void CopyCoverIfNewer(uint32_t* ioKnownVer, bool* outHasCover, uint32_t* outPixels56x56,
                          uint8_t* outAccRGB = nullptr, uint8_t* outAltRGB = nullptr) const;
    static void ExtractCoverColors(const uint32_t* pixels56x56, uint8_t* outAccRGB, uint8_t* outAltRGB);
    void CopyLyricsIfNewer(uint32_t* ioKnownVer, int* outCount, LrcLine* outLines) const;

    void TogglePlayPause();
    void SkipNext();
    void SkipPrevious();
    void SeekToMs(int64_t posMs);
    void SetFastPoll(bool fast); // True when Music tab is visible or media playing

    // Advances or re-anchors a virtual timeline clock when SMTC Position stays frozen between polls
    static int64_t ResolveVirtualPosMs(bool hasAnchor, bool trackChanged, bool prevPlaying, bool nowPlaying,
                                       int64_t prevVirtPosMs, uint64_t prevVirtStampMs,
                                       int64_t prevRawPosMs, int64_t prevRawDurMs, int64_t prevRawUpd,
                                       int64_t rawPosMs, int64_t rawDurMs, int64_t rawUpd,
                                       int64_t validAgeMs, uint64_t sampleMs);

private:
    static DWORD WINAPI WorkerThreadProc(LPVOID param);
    static DWORD WINAPI LyricsThreadProc(LPVOID param);
    void WorkerLoop();
    void LyricsLoop();

    mutable CRITICAL_SECTION m_lock = {};
    MediaSnapshot m_snap = {};

    HANDLE m_hThread = nullptr;
    HANDLE m_hWake = nullptr;
    HANDLE m_hLyricsThread = nullptr;
    HANDLE m_hLyricsWake = nullptr;
    volatile LONG m_stopFlag = 0;
    volatile LONG m_cmdFlags = 0;
    volatile LONG64 m_seekTargetMs = 0;
    volatile LONG m_fastPoll = 0;

    // Async lyrics request state protected by m_lock
    uint32_t m_lyricsReqSeq = 0;
    bool m_lyricsPending = false;
    wchar_t m_reqArtist[64] = {};
    wchar_t m_reqTitle[96] = {};

    wchar_t m_lastTrackKey[168] = {};
    bool m_lastHasThumb = false;

    bool m_hasTimelineAnchor = false;
    int64_t m_prevRawPosMs = 0;
    int64_t m_prevRawDurMs = 0;
    int64_t m_prevRawUpd = 0;
    bool m_prevIsPlaying = false;
    int64_t m_virtualPosMs = 0;
    uint64_t m_virtualStampMs = 0;
};

} // namespace ds
