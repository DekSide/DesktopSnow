#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>

namespace ds {

constexpr int kEqBandCount = 16;

constexpr float kEqCenterFreqs[kEqBandCount] = {
    32.0f, 48.0f, 64.0f, 96.0f, 125.0f, 180.0f, 250.0f, 355.0f,
    500.0f, 710.0f, 1000.0f, 1400.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f
};

const wchar_t* GetEqBandLabel(int idx);
const wchar_t* GetEqPresetName(int presetIdx);
void GetEqPresetGains(int presetIdx, float outDb[kEqBandCount]);
constexpr int kEqPresetCount = 5; // Flat, Bass, Vocal, Rock, EDM

struct BiquadCoeffs {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
    float a1 = 0.0f, a2 = 0.0f;
};

struct BiquadState {
    float z1 = 0.0f, z2 = 0.0f;
};

// Real-time stereo 16-band RBJ peaking biquad EQ DSP engine.
// Per-app-only guarantee: only processes audio routed through a detected virtual cable
// (e.g. VB-Audio Virtual Cable: "CABLE Output" -> EQ -> default real speakers).
// NEVER modifies global Windows system audio or unrelated apps/games.
class AudioEqEngine {
public:
    void Init();
    void Shutdown();

    void SetEnabled(bool enabled);
    bool IsEnabled() const { return m_enabled; }

    void SetBandGainDb(int idx, float db);
    void SetAllGainsDb(const float gainsDb[kEqBandCount]);
    float GetBandGainDb(int idx) const;
    void CopyGainsDb(float outDb[kEqBandCount]) const;
    void ApplyPreset(int presetIdx);
    int ActivePreset() const { return m_activePreset; }

    // For real-time DSP verification and visualization weighting
    void ProcessStereoInPlace(float* interleavedLR, uint32_t frames, float sampleRate);
    float GetLinearGainForBand(int idx) const;

    bool IsVirtualCableDetected() const { return m_cableFound; }
    bool IsDspRunning() const { return m_dspRunning; }
    void RescanVirtualCable();
    void GetStatusText(wchar_t* out, int cap) const;

    void LoadFromRegistry();
    void SaveToRegistry() const;

private:
    static DWORD WINAPI WorkerThreadProc(LPVOID param);
    void WorkerLoop();
    void RebuildCoeffs(float sampleRate);

    volatile LONG m_running = 0;
    volatile LONG m_dirtyCoeffs = 1;
    bool m_enabled = false;
    bool m_cableFound = false;
    bool m_dspRunning = false;
    wchar_t m_cableCapId[256] = {};
    wchar_t m_cableRenName[128] = {};
    HANDLE m_thread = nullptr;
    CRITICAL_SECTION m_cs = {};
    bool m_csInit = false;

    float m_gainsDb[kEqBandCount] = {};
    int m_activePreset = 0;
    float m_lastSampleRate = 48000.0f;
    BiquadCoeffs m_coeffs[kEqBandCount] = {};
    BiquadState m_stateL[kEqBandCount] = {};
    BiquadState m_stateR[kEqBandCount] = {};
};

} // namespace ds
