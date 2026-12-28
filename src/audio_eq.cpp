#include "audio_eq.h"
#include "types.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <math.h>
#include <string.h>

namespace ds {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr wchar_t kEqRegKey[] = L"Software\\DesktopSnow";
constexpr wchar_t kEqRegVal[] = L"EqBands16";

const wchar_t* kBandLabels[kEqBandCount] = {
    L"32", L"48", L"64", L"96", L"125", L"180", L"250", L"355",
    L"500", L"710", L"1k", L"1.4", L"2k", L"4k", L"8k", L"16k"
};

const wchar_t* kPresetNames[kEqPresetCount] = {
    L"Flat", L"Bass", L"Vocal", L"Rock", L"EDM"
};

const float kPresetTables[kEqPresetCount][kEqBandCount] = {
    // Flat
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    // Bass Boost
    { 6.5f, 6.0f, 5.5f, 4.5f, 3.0f, 1.5f, 0.5f, 0, 0, 0, 0, 0.5f, 0.5f, 1.0f, 1.0f, 0.5f },
    // Vocal
    { -2.0f, -1.5f, -1.0f, -0.5f, 0, 1.0f, 2.0f, 3.0f, 3.5f, 3.5f, 3.0f, 2.0f, 1.0f, 0.5f, 0, -0.5f },
    // Rock
    { 4.0f, 3.5f, 2.5f, 1.5f, 0, -1.0f, -1.5f, -1.0f, 0, 1.0f, 2.0f, 3.0f, 3.5f, 4.0f, 3.0f, 2.0f },
    // EDM / Club
    { 6.0f, 5.5f, 4.5f, 3.0f, 1.0f, -0.5f, -1.5f, -1.5f, -0.5f, 0.5f, 1.5f, 2.5f, 3.5f, 4.5f, 5.0f, 4.0f }
};

void ToLowerW(const wchar_t* src, wchar_t* dst, int cap) {
    if (!dst || cap <= 0) return;
    int i = 0;
    if (src) {
        for (; src[i] && i < cap - 1; ++i) {
            wchar_t c = src[i];
            if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + (L'a' - L'A'));
            dst[i] = c;
        }
    }
    dst[i] = 0;
}

BiquadCoeffs ComputePeakingBiquad(float freq, float sampleRate, float q, float gainDb) {
    BiquadCoeffs c;
    if (sampleRate < 8000.0f || freq >= sampleRate * 0.48f || fabsf(gainDb) < 0.05f) {
        return c; // Unity passthrough
    }
    float A = powf(10.0f, gainDb / 40.0f);
    float w0 = 2.0f * kPi * freq / sampleRate;
    float cosw = cosf(w0);
    float sinw = sinf(w0);
    float alpha = sinw / (2.0f * q);

    float b0 = 1.0f + alpha * A;
    float b1 = -2.0f * cosw;
    float b2 = 1.0f - alpha * A;
    float a0 = 1.0f + alpha / A;
    float a1 = -2.0f * cosw;
    float a2 = 1.0f - alpha / A;

    float invA0 = 1.0f / a0;
    c.b0 = b0 * invA0;
    c.b1 = b1 * invA0;
    c.b2 = b2 * invA0;
    c.a1 = a1 * invA0;
    c.a2 = a2 * invA0;
    return c;
}
} // namespace

const wchar_t* GetEqBandLabel(int idx) {
    return (idx >= 0 && idx < kEqBandCount) ? kBandLabels[idx] : L"";
}

const wchar_t* GetEqPresetName(int presetIdx) {
    return (presetIdx >= 0 && presetIdx < kEqPresetCount) ? kPresetNames[presetIdx] : L"Custom";
}

void GetEqPresetGains(int presetIdx, float outDb[kEqBandCount]) {
    int p = ClampInt(presetIdx, 0, kEqPresetCount - 1);
    for (int i = 0; i < kEqBandCount; ++i) outDb[i] = kPresetTables[p][i];
}

void AudioEqEngine::Init() {
    if (!m_csInit) {
        InitializeCriticalSection(&m_cs);
        m_csInit = true;
    }
    LoadFromRegistry();
    RebuildCoeffs(48000.0f);
    RescanVirtualCable();
}

void AudioEqEngine::Shutdown() {
    SetEnabled(false);
    if (m_csInit) {
        DeleteCriticalSection(&m_cs);
        m_csInit = false;
    }
}

void AudioEqEngine::LoadFromRegistry() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kEqRegKey, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        int32_t raw[kEqBandCount] = {};
        DWORD sz = sizeof(raw);
        DWORD type = 0;
        if (RegQueryValueExW(hKey, kEqRegVal, nullptr, &type, reinterpret_cast<BYTE*>(raw), &sz) == ERROR_SUCCESS &&
            type == REG_BINARY && sz == sizeof(raw)) {
            for (int i = 0; i < kEqBandCount; ++i) {
                m_gainsDb[i] = ClampFloat(static_cast<float>(raw[i]) * 0.1f, -12.0f, 12.0f);
            }
        }
        RegCloseKey(hKey);
    }
    m_activePreset = -1;
    for (int p = 0; p < kEqPresetCount; ++p) {
        bool match = true;
        for (int i = 0; i < kEqBandCount; ++i) {
            if (fabsf(m_gainsDb[i] - kPresetTables[p][i]) > 0.15f) { match = false; break; }
        }
        if (match) { m_activePreset = p; break; }
    }
    InterlockedExchange(&m_dirtyCoeffs, 1);
}

void AudioEqEngine::SaveToRegistry() const {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kEqRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        int32_t raw[kEqBandCount] = {};
        for (int i = 0; i < kEqBandCount; ++i) {
            raw[i] = static_cast<int32_t>(m_gainsDb[i] * 10.0f);
        }
        RegSetValueExW(hKey, kEqRegVal, 0, REG_BINARY, reinterpret_cast<const BYTE*>(raw), sizeof(raw));
        RegCloseKey(hKey);
    }
}

void AudioEqEngine::SetBandGainDb(int idx, float db) {
    if (idx < 0 || idx >= kEqBandCount) return;
    m_gainsDb[idx] = ClampFloat(db, -12.0f, 12.0f);
    m_activePreset = -1;
    InterlockedExchange(&m_dirtyCoeffs, 1);
}

void AudioEqEngine::SetAllGainsDb(const float gainsDb[kEqBandCount]) {
    for (int i = 0; i < kEqBandCount; ++i) {
        m_gainsDb[i] = ClampFloat(gainsDb[i], -12.0f, 12.0f);
    }
    InterlockedExchange(&m_dirtyCoeffs, 1);
}

float AudioEqEngine::GetBandGainDb(int idx) const {
    return (idx >= 0 && idx < kEqBandCount) ? m_gainsDb[idx] : 0.0f;
}

void AudioEqEngine::CopyGainsDb(float outDb[kEqBandCount]) const {
    for (int i = 0; i < kEqBandCount; ++i) outDb[i] = m_gainsDb[i];
}

void AudioEqEngine::ApplyPreset(int presetIdx) {
    int p = ClampInt(presetIdx, 0, kEqPresetCount - 1);
    for (int i = 0; i < kEqBandCount; ++i) m_gainsDb[i] = kPresetTables[p][i];
    m_activePreset = p;
    InterlockedExchange(&m_dirtyCoeffs, 1);
}

float AudioEqEngine::GetLinearGainForBand(int idx) const {
    if (idx < 0 || idx >= kEqBandCount) return 1.0f;
    return powf(10.0f, m_gainsDb[idx] / 20.0f);
}

void AudioEqEngine::RebuildCoeffs(float sampleRate) {
    if (!m_csInit) return;
    EnterCriticalSection(&m_cs);
    m_lastSampleRate = sampleRate;
    for (int i = 0; i < kEqBandCount; ++i) {
        m_coeffs[i] = ComputePeakingBiquad(kEqCenterFreqs[i], sampleRate, 2.3f, m_gainsDb[i]);
    }
    LeaveCriticalSection(&m_cs);
    InterlockedExchange(&m_dirtyCoeffs, 0);
}

void AudioEqEngine::ProcessStereoInPlace(float* interleavedLR, uint32_t frames, float sampleRate) {
    if (!interleavedLR || frames == 0) return;
    if (InterlockedCompareExchange(&m_dirtyCoeffs, 0, 0) != 0 || fabsf(sampleRate - m_lastSampleRate) > 1.0f) {
        RebuildCoeffs(sampleRate);
    }

    BiquadCoeffs localC[kEqBandCount];
    if (m_csInit) EnterCriticalSection(&m_cs);
    memcpy(localC, m_coeffs, sizeof(localC));
    if (m_csInit) LeaveCriticalSection(&m_cs);

    for (uint32_t f = 0; f < frames; ++f) {
        float l = interleavedLR[f * 2 + 0];
        float r = interleavedLR[f * 2 + 1];

        for (int b = 0; b < kEqBandCount; ++b) {
            const BiquadCoeffs& c = localC[b];
            if (fabsf(c.b0 - 1.0f) < 1e-6f && fabsf(c.b1) < 1e-6f && fabsf(c.a1) < 1e-6f) continue;

            BiquadState& sl = m_stateL[b];
            float yl = c.b0 * l + sl.z1;
            sl.z1 = c.b1 * l - c.a1 * yl + sl.z2;
            sl.z2 = c.b2 * l - c.a2 * yl;
            l = yl;

            BiquadState& sr = m_stateR[b];
            float yr = c.b0 * r + sr.z1;
            sr.z1 = c.b1 * r - c.a1 * yr + sr.z2;
            sr.z2 = c.b2 * r - c.a2 * yr;
            r = yr;
        }

        // Gentle soft limiter to avoid clipping on strong +12 dB boosts
        if (l > 0.98f) l = 0.98f + 0.02f * tanhf((l - 0.98f) * 8.0f);
        else if (l < -0.98f) l = -0.98f + 0.02f * tanhf((l + 0.98f) * 8.0f);
        if (r > 0.98f) r = 0.98f + 0.02f * tanhf((r - 0.98f) * 8.0f);
        else if (r < -0.98f) r = -0.98f + 0.02f * tanhf((r + 0.98f) * 8.0f);

        interleavedLR[f * 2 + 0] = l;
        interleavedLR[f * 2 + 1] = r;
    }
}

void AudioEqEngine::RescanVirtualCable() {
    m_cableFound = false;
    m_cableCapId[0] = 0;
    m_cableRenName[0] = 0;

    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IMMDeviceEnumerator* pEnum = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&pEnum))) && pEnum) {
        IMMDeviceCollection* pCol = nullptr;
        if (SUCCEEDED(pEnum->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &pCol)) && pCol) {
            UINT count = 0;
            pCol->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* pDev = nullptr;
                if (FAILED(pCol->Item(i, &pDev)) || !pDev) continue;
                IPropertyStore* pStore = nullptr;
                if (SUCCEEDED(pDev->OpenPropertyStore(STGM_READ, &pStore)) && pStore) {
                    PROPVARIANT pv;
                    PropVariantInit(&pv);
                    if (SUCCEEDED(pStore->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
                        wchar_t low[160] = {};
                        ToLowerW(pv.pwszVal, low, 160);
                        if (wcsstr(low, L"cable output") || wcsstr(low, L"vb-audio") || wcsstr(low, L"virtual audio cable")) {
                            LPWSTR idStr = nullptr;
                            if (SUCCEEDED(pDev->GetId(&idStr)) && idStr) {
                                lstrcpynW(m_cableCapId, idStr, 256);
                                lstrcpynW(m_cableRenName, pv.pwszVal, 128);
                                m_cableFound = true;
                                CoTaskMemFree(idStr);
                            }
                        }
                    }
                    PropVariantClear(&pv);
                    pStore->Release();
                }
                pDev->Release();
                if (m_cableFound) break;
            }
            pCol->Release();
        }
        pEnum->Release();
    }
    if (SUCCEEDED(hrCo)) CoUninitialize();
}

void AudioEqEngine::SetEnabled(bool enabled) {
    m_enabled = enabled;
    if (m_enabled && !m_thread) {
        RescanVirtualCable();
        if (m_cableFound) {
            InterlockedExchange(&m_running, 1);
            m_thread = CreateThread(nullptr, 0, WorkerThreadProc, this, 0, nullptr);
        }
    } else if (!m_enabled && m_thread) {
        InterlockedExchange(&m_running, 0);
        WaitForSingleObject(m_thread, 800);
        CloseHandle(m_thread);
        m_thread = nullptr;
        m_dspRunning = false;
    }
}

void AudioEqEngine::GetStatusText(wchar_t* out, int cap) const {
    if (!out || cap <= 0) return;
    if (m_dspRunning) {
        lstrcpynW(out, L"DSP \u0430\u043a\u0442\u0438\u0432\u0435\u043d (VB-Cable)", cap);
    } else if (m_cableFound) {
        lstrcpynW(out, L"VB-Cable \u043d\u0430\u0439\u0434\u0435\u043d", cap);
    } else {
        lstrcpynW(out, L"\u0422\u043e\u043b\u044c\u043a\u043e \u043c\u0443\u0437\u044b\u043a\u0430: \u043d\u0443\u0436\u0435\u043d VB-Cable", cap);
    }
}

DWORD WINAPI AudioEqEngine::WorkerThreadProc(LPVOID param) {
    static_cast<AudioEqEngine*>(param)->WorkerLoop();
    return 0;
}

void AudioEqEngine::WorkerLoop() {
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* pEnum = nullptr;
    IMMDevice* pCapDev = nullptr;
    IMMDevice* pRenDev = nullptr;
    IAudioClient* pCapCli = nullptr;
    IAudioClient* pRenCli = nullptr;
    IAudioCaptureClient* pCap = nullptr;
    IAudioRenderClient* pRen = nullptr;
    WAVEFORMATEX* capFmt = nullptr;
    WAVEFORMATEX* renFmt = nullptr;

    do {
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&pEnum))) || !pEnum) break;
        if (FAILED(pEnum->GetDevice(m_cableCapId, &pCapDev)) || !pCapDev) break;
        if (FAILED(pEnum->GetDefaultAudioEndpoint(eRender, eMultimedia, &pRenDev)) || !pRenDev) break;

        if (FAILED(pCapDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&pCapCli)))) break;
        if (FAILED(pRenDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&pRenCli)))) break;

        if (FAILED(pCapCli->GetMixFormat(&capFmt)) || FAILED(pRenCli->GetMixFormat(&renFmt))) break;
        if (capFmt->nChannels < 2 || renFmt->nChannels < 2) break;

        REFERENCE_TIME bufDur = 400000; // 40ms low latency
        if (FAILED(pCapCli->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, bufDur, 0, capFmt, nullptr))) break;
        if (FAILED(pRenCli->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, bufDur, 0, renFmt, nullptr))) break;

        UINT32 renBufFrames = 0;
        pRenCli->GetBufferSize(&renBufFrames);
        if (FAILED(pCapCli->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&pCap)))) break;
        if (FAILED(pRenCli->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&pRen)))) break;

        pCapCli->Start();
        pRenCli->Start();
        m_dspRunning = true;

        float workBuf[2048 * 2];
        float sr = static_cast<float>(capFmt->nSamplesPerSec);

        while (InterlockedCompareExchange(&m_running, 0, 0) != 0) {
            UINT32 packetLen = 0;
            if (FAILED(pCap->GetNextPacketSize(&packetLen))) break;
            if (packetLen == 0) {
                Sleep(4);
                continue;
            }
            while (packetLen > 0 && InterlockedCompareExchange(&m_running, 0, 0) != 0) {
                BYTE* pData = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                if (FAILED(pCap->GetBuffer(&pData, &frames, &flags, nullptr, nullptr))) break;
                UINT32 chunk = frames > 2048 ? 2048 : frames;

                if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                    memset(workBuf, 0, chunk * 2 * sizeof(float));
                } else {
                    const float* inF = reinterpret_cast<const float*>(pData);
                    int inCh = capFmt->nChannels;
                    for (UINT32 i = 0; i < chunk; ++i) {
                        workBuf[i * 2 + 0] = inF[i * inCh + 0];
                        workBuf[i * 2 + 1] = inF[i * inCh + 1];
                    }
                    ProcessStereoInPlace(workBuf, chunk, sr);
                }
                pCap->ReleaseBuffer(frames);

                UINT32 pad = 0;
                if (SUCCEEDED(pRenCli->GetCurrentPadding(&pad))) {
                    UINT32 avail = (renBufFrames > pad) ? (renBufFrames - pad) : 0;
                    UINT32 writeN = chunk < avail ? chunk : avail;
                    if (writeN > 0) {
                        BYTE* pOut = nullptr;
                        if (SUCCEEDED(pRen->GetBuffer(writeN, &pOut)) && pOut) {
                            float* outF = reinterpret_cast<float*>(pOut);
                            int outCh = renFmt->nChannels;
                            for (UINT32 i = 0; i < writeN; ++i) {
                                outF[i * outCh + 0] = workBuf[i * 2 + 0];
                                outF[i * outCh + 1] = workBuf[i * 2 + 1];
                                for (int ch = 2; ch < outCh; ++ch) outF[i * outCh + ch] = 0.0f;
                            }
                            pRen->ReleaseBuffer(writeN, 0);
                        }
                    }
                }
                if (FAILED(pCap->GetNextPacketSize(&packetLen))) break;
            }
        }
    } while (false);

    m_dspRunning = false;
    if (pCapCli) pCapCli->Stop();
    if (pRenCli) pRenCli->Stop();
    if (capFmt) CoTaskMemFree(capFmt);
    if (renFmt) CoTaskMemFree(renFmt);
    if (pCap) pCap->Release();
    if (pRen) pRen->Release();
    if (pCapCli) pCapCli->Release();
    if (pRenCli) pRenCli->Release();
    if (pCapDev) pCapDev->Release();
    if (pRenDev) pRenDev->Release();
    if (pEnum) pEnum->Release();
    if (SUCCEEDED(hrCo)) CoUninitialize();
}

} // namespace ds
