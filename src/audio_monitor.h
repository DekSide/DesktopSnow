#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>

struct IMMDeviceEnumerator;
struct IMMDevice;
struct IAudioClient;
struct IAudioCaptureClient;
struct IAudioSessionManager2;

namespace ds {

struct AudioTelemetry {
    float bands[8] = {};    // 8 smoothed spectrum bands [0..1]
    float bands16[16] = {}; // 16 log-spaced bands for Extended Equalizer [0..1]
    float peaks16[16] = {}; // Peak-hold caps for Extended Equalizer [0..1]
    float bass = 0.0f;      // Low frequency beat [0..1]
    float mid = 0.0f;      // Mid vocal energy [0..1]
    float high = 0.0f;     // High sparkle [0..1]
    float level = 0.0f;    // Overall RMS [0..1]
    float volume01 = 0.8f; // Active music session volume [0..1]
    bool muted = false;
    bool hasMusicSession = false;
    bool active = false;   // True when audible audio is playing
};

class AudioMonitor {
public:
    bool Init();
    void Shutdown();

    // Drains pending loopback audio packets on the render tick (no extra thread!)
    void Update(float dt);
    void SetTargetMediaApp(const wchar_t* appHint);
    void SetVolume01(float vol01);
    void AdjustVolumePct(int deltaPct);
    void ToggleMute();
    // 100% real two-way synced Windows Microphone & Discord audio session controls
    bool GetMicState(bool* outMuted);
    bool ToggleMicMute();
    bool GetDiscordAudioState(bool* outFound, bool* outMuted);
    bool ToggleDiscordMute();
    const AudioTelemetry& Telemetry() const { return m_telemetry; }

private:
    bool OpenDefaultLoopback();
    void CloseLoopback();
    void ProcessSamples(const uint8_t* data, uint32_t frames);
    void HandleMusicSessions(bool applyVol, float targetVol, bool applyMute, bool targetMute);

    bool m_comInit = false;
    bool m_ready = false;
    IMMDeviceEnumerator* m_enumerator = nullptr;
    IMMDevice* m_device = nullptr;
    IAudioClient* m_client = nullptr;
    IAudioCaptureClient* m_capture = nullptr;
    IAudioSessionManager2* m_sessionMgr = nullptr;
    wchar_t m_targetAppHint[96] = {};
    uint64_t m_lastVolPollMs = 0;

    uint32_t m_sampleRate = 48000;
    uint16_t m_channels = 2;
    uint16_t m_bitsPerSample = 32;
    bool m_isFloat = true;

    // Lightweight 1-pole filter states for low-cost frequency band separation
    float m_lpLow = 0.0f;
    float m_lpMid = 0.0f;
    float m_envBass = 0.0f;
    float m_envMid = 0.0f;
    float m_envHigh = 0.0f;
    float m_silenceTimer = 10.0f;
    float m_peakAutoGain = 0.12f;
    uint64_t m_lastRetryMs = 0;

    // 128-point ring buffer for 8-band Goertzel/DFT visualization
    static constexpr int kWindowSize = 128;
    float m_ring[kWindowSize] = {};
    int m_ringPos = 0;
    int m_ringSubsample = 0;

    AudioTelemetry m_telemetry = {};
};

} // namespace ds
