#include "audio_monitor.h"
#include <endpointvolume.h>
#include "types.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <ksmedia.h>
#include <math.h>
#include <string.h>

#pragma comment(lib, "ole32.lib")

namespace ds {

namespace {
constexpr float kPi = 3.14159265f;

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

void ExtractExeStemFromPid(DWORD pid, wchar_t* outStem, int cap) {
    outStem[0] = 0;
    if (pid == 0) return;
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return;
    wchar_t path[MAX_PATH] = {};
    DWORD sz = MAX_PATH;
    if (QueryFullProcessImageNameW(hProc, 0, path, &sz)) {
        const wchar_t* slash = wcsrchr(path, L'\\');
        const wchar_t* file = slash ? (slash + 1) : path;
        wchar_t lower[128] = {};
        ToLowerW(file, lower, 128);
        wchar_t* dot = wcsstr(lower, L".exe");
        if (dot) *dot = 0;
        lstrcpynW(outStem, lower, cap);
    }
    CloseHandle(hProc);
}

void ExtractSmtcTokens(const wchar_t* appId, wchar_t* outTok1, wchar_t* outTok2, int cap) {
    outTok1[0] = 0;
    outTok2[0] = 0;
    if (!appId || !appId[0]) return;
    wchar_t low[128] = {};
    ToLowerW(appId, low, 128);

    // Strip path if any
    const wchar_t* slash = wcsrchr(low, L'\\');
    const wchar_t* base = slash ? (slash + 1) : low;
    lstrcpynW(outTok1, base, cap);
    wchar_t* dotExe = wcsstr(outTok1, L".exe");
    if (dotExe) *dotExe = 0;
    wchar_t* bang = wcschr(outTok1, L'!');
    if (bang) {
        lstrcpynW(outTok2, bang + 1, cap);
        *bang = 0;
    }
    wchar_t* under = wcschr(outTok1, L'_');
    if (under) *under = 0;
    wchar_t* dotPkg = wcschr(outTok1, L'.');
    if (dotPkg && dotPkg > outTok1 + 2 && !outTok2[0]) {
        lstrcpynW(outTok2, dotPkg + 1, cap);
    }
    if (lstrcmpW(outTok1, L"chrome") == 0 || wcsstr(low, L"chrome")) lstrcpynW(outTok1, L"chrome", cap);
    else if (wcsstr(low, L"msedge") || wcsstr(low, L"edge")) lstrcpynW(outTok1, L"msedge", cap);
    else if (wcsstr(low, L"spotify")) lstrcpynW(outTok1, L"spotify", cap);
    else if (wcsstr(low, L"yandex")) lstrcpynW(outTok1, L"yandex", cap);
    else if (wcsstr(low, L"firefox")) lstrcpynW(outTok1, L"firefox", cap);
}

int DedicatedPlayerRank(const wchar_t* exeStem) {
    static const wchar_t* kMusicApps[] = {
        L"spotify", L"yandexmusic", L"yandex", L"aimp", L"foobar2000", L"musicbee",
        L"vlc", L"applemusic", L"itunes", L"microsoft.media.player", L"wmplayer", L"tidal", L"deezer"
    };
    for (int i = 0; i < static_cast<int>(sizeof(kMusicApps) / sizeof(kMusicApps[0])); ++i) {
        if (wcsstr(exeStem, kMusicApps[i]) != nullptr) return 2;
    }
    static const wchar_t* kBrowsers[] = {
        L"chrome", L"msedge", L"brave", L"opera", L"firefox", L"vivaldi", L"browser"
    };
    for (int i = 0; i < static_cast<int>(sizeof(kBrowsers) / sizeof(kBrowsers[0])); ++i) {
        if (wcsstr(exeStem, kBrowsers[i]) != nullptr) return 1;
    }
    return 0;
}
}

bool AudioMonitor::Init() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    m_comInit = SUCCEEDED(hr);
    m_ready = OpenDefaultLoopback();
    m_lastRetryMs = GetTickCount64();
    return true; // Non-fatal if no audio device is present
}

void AudioMonitor::Shutdown() {
    CloseLoopback();
    if (m_enumerator) {
        m_enumerator->Release();
        m_enumerator = nullptr;
    }
    if (m_comInit) {
        CoUninitialize();
        m_comInit = false;
    }
}

bool AudioMonitor::OpenDefaultLoopback() {
    CloseLoopback();

    if (!m_enumerator) {
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                      __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&m_enumerator));
        if (FAILED(hr) || !m_enumerator) return false;
    }

    HRESULT hr = m_enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &m_device);
    if (FAILED(hr) || !m_device) return false;

    m_device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                       reinterpret_cast<void**>(&m_sessionMgr));
    HandleMusicSessions(false, 0.0f, false, false);

    hr = m_device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&m_client));
    if (FAILED(hr) || !m_client) {
        CloseLoopback();
        return false;
    }

    WAVEFORMATEX* pwfx = nullptr;
    hr = m_client->GetMixFormat(&pwfx);
    if (FAILED(hr) || !pwfx) {
        CloseLoopback();
        return false;
    }

    m_sampleRate = pwfx->nSamplesPerSec > 0 ? pwfx->nSamplesPerSec : 48000;
    m_channels = pwfx->nChannels > 0 ? pwfx->nChannels : 2;
    m_bitsPerSample = pwfx->wBitsPerSample;
    m_isFloat = false;

    if (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        m_isFloat = true;
    } else if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(pwfx);
        if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) {
            m_isFloat = true;
        }
    }

    // 100ms shared loopback buffer -> never overflows at 24..60 FPS without extra threads
    REFERENCE_TIME hnsBuf = 1000000; // 100ms in 100-ns units
    hr = m_client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
                              hnsBuf, 0, pwfx, nullptr);
    CoTaskMemFree(pwfx);
    if (FAILED(hr)) {
        CloseLoopback();
        return false;
    }

    hr = m_client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&m_capture));
    if (FAILED(hr) || !m_capture) {
        CloseLoopback();
        return false;
    }

    hr = m_client->Start();
    if (FAILED(hr)) {
        CloseLoopback();
        return false;
    }
    return true;
}

void AudioMonitor::CloseLoopback() {
    if (m_client) m_client->Stop();
    if (m_capture) { m_capture->Release(); m_capture = nullptr; }
    if (m_client) { m_client->Release(); m_client = nullptr; }
    if (m_sessionMgr) { m_sessionMgr->Release(); m_sessionMgr = nullptr; }
    if (m_device) { m_device->Release(); m_device = nullptr; }
    m_ready = false;
}

void AudioMonitor::SetTargetMediaApp(const wchar_t* appHint) {
    if (!appHint) {
        m_targetAppHint[0] = 0;
        return;
    }
    lstrcpynW(m_targetAppHint, appHint, 96);
}

void AudioMonitor::HandleMusicSessions(bool applyVol, float targetVol, bool applyMute, bool targetMute) {
    if (!m_sessionMgr) {
        m_telemetry.hasMusicSession = false;
        return;
    }
    IAudioSessionEnumerator* pEnum = nullptr;
    if (FAILED(m_sessionMgr->GetSessionEnumerator(&pEnum)) || !pEnum) {
        m_telemetry.hasMusicSession = false;
        return;
    }
    int count = 0;
    if (FAILED(pEnum->GetCount(&count)) || count <= 0) {
        pEnum->Release();
        m_telemetry.hasMusicSession = false;
        return;
    }
    if (count > 48) count = 48;

    struct SessCand {
        ISimpleAudioVolume* volIf = nullptr;
        wchar_t exe[64] = {};
        wchar_t sessId[128] = {};
        bool active = false;
        float peak = 0.0f;
        int playerRank = 0;
        bool smtcMatch = false;
    };
    SessCand cands[48] = {};
    int candCount = 0;

    wchar_t tok1[64] = {}, tok2[64] = {};
    ExtractSmtcTokens(m_targetAppHint, tok1, tok2, 64);
    DWORD selfPid = GetCurrentProcessId();

    for (int i = 0; i < count; ++i) {
        IAudioSessionControl* ctrl = nullptr;
        if (FAILED(pEnum->GetSession(i, &ctrl)) || !ctrl) continue;

        IAudioSessionControl2* ctrl2 = nullptr;
        ISimpleAudioVolume* sav = nullptr;
        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) &&
            SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&sav))) &&
            ctrl2 && sav) {
            if (ctrl2->IsSystemSoundsSession() != S_OK) {
                DWORD pid = 0;
                ctrl2->GetProcessId(&pid);
                if (pid != 0 && pid != selfPid) {
                    AudioSessionState st = AudioSessionStateExpired;
                    ctrl->GetState(&st);
                    if (st != AudioSessionStateExpired) {
                        SessCand& c = cands[candCount++];
                        c.volIf = sav;
                        sav = nullptr; // ownership transferred
                        c.active = (st == AudioSessionStateActive);
                        ExtractExeStemFromPid(pid, c.exe, 64);

                        LPWSTR sidRaw = nullptr;
                        if (SUCCEEDED(ctrl2->GetSessionIdentifier(&sidRaw)) && sidRaw) {
                            ToLowerW(sidRaw, c.sessId, 128);
                            CoTaskMemFree(sidRaw);
                        }
                        IAudioMeterInformation* meter = nullptr;
                        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioMeterInformation), reinterpret_cast<void**>(&meter))) && meter) {
                            meter->GetPeakValue(&c.peak);
                            meter->Release();
                        }
                        c.playerRank = DedicatedPlayerRank(c.exe);
                        if (tok1[0]) {
                            c.smtcMatch = (wcsstr(c.exe, tok1) != nullptr) || (wcsstr(c.sessId, tok1) != nullptr) ||
                                          (tok2[0] && (wcsstr(c.exe, tok2) != nullptr || wcsstr(c.sessId, tok2) != nullptr));
                        }
                    }
                }
            }
        }
        if (sav) sav->Release();
        if (ctrl2) ctrl2->Release();
        ctrl->Release();
    }
    pEnum->Release();

    // Pick matched group: 1) SMTC app match, 2) Active dedicated music player, 3) Active browser/audio session
    bool useSmtc = false;
    for (int i = 0; i < candCount; ++i) {
        if (cands[i].smtcMatch) { useSmtc = true; break; }
    }

    wchar_t chosenExe[64] = {};
    int bestIdx = -1;
    int bestScore = -1;
    for (int i = 0; i < candCount; ++i) {
        const SessCand& c = cands[i];
        if (useSmtc && !c.smtcMatch) continue;
        if (!useSmtc && !c.active && c.playerRank < 2) continue;
        int sc = (c.smtcMatch ? 1000 : 0) + c.playerRank * 100 + (c.active ? 50 : 0) + (c.peak > 0.0008f ? 25 : 0);
        if (sc > bestScore) {
            bestScore = sc;
            bestIdx = i;
        }
    }
    if (bestIdx >= 0) {
        lstrcpynW(chosenExe, cands[bestIdx].exe, 64);
    }

    if (bestIdx >= 0) {
        m_telemetry.hasMusicSession = true;
        float v = m_telemetry.volume01;
        BOOL mut = FALSE;
        if (!applyVol && SUCCEEDED(cands[bestIdx].volIf->GetMasterVolume(&v))) {
            m_telemetry.volume01 = ClampFloat(v, 0.0f, 1.0f);
        }
        if (!applyMute && SUCCEEDED(cands[bestIdx].volIf->GetMute(&mut))) {
            m_telemetry.muted = (mut != FALSE);
        }
        if (applyVol || applyMute) {
            for (int i = 0; i < candCount; ++i) {
                bool sameApp = (i == bestIdx) ||
                               (chosenExe[0] && lstrcmpW(cands[i].exe, chosenExe) == 0) ||
                               (useSmtc && cands[i].smtcMatch);
                if (!sameApp) continue;
                if (applyVol) {
                    cands[i].volIf->SetMasterVolume(targetVol, nullptr);
                    if (targetVol > 0.01f && m_telemetry.muted) {
                        cands[i].volIf->SetMute(FALSE, nullptr);
                    }
                }
                if (applyMute) {
                    cands[i].volIf->SetMute(targetMute ? TRUE : FALSE, nullptr);
                }
            }
            if (applyVol) {
                m_telemetry.volume01 = targetVol;
                if (targetVol > 0.01f) m_telemetry.muted = false;
            }
            if (applyMute) {
                m_telemetry.muted = targetMute;
            }
        }
    } else {
        m_telemetry.hasMusicSession = false;
    }

    for (int i = 0; i < candCount; ++i) {
        if (cands[i].volIf) cands[i].volIf->Release();
    }
}

void AudioMonitor::SetVolume01(float vol01) {
    float v = ClampFloat(vol01, 0.0f, 1.0f);
    HandleMusicSessions(true, v, false, false);
}

void AudioMonitor::AdjustVolumePct(int deltaPct) {
    int cur = static_cast<int>(m_telemetry.volume01 * 100.0f + 0.5f);
    int next = ClampInt(cur + deltaPct, 0, 100);
    SetVolume01(static_cast<float>(next) / 100.0f);
}

void AudioMonitor::ToggleMute() {
    bool nextMute = !m_telemetry.muted;
    HandleMusicSessions(false, 0.0f, true, nextMute);
}

void AudioMonitor::ProcessSamples(const uint8_t* data, uint32_t frames) {
    if (!data || frames == 0) return;

    // Stride subsampling so even 192kHz surround streams stay microsecond-cheap
    uint32_t step = frames > 1024 ? (frames / 512) : 1;
    if (step < 1) step = 1;

    float sumSq = 0.0f;
    float sumBass = 0.0f;
    float sumMid = 0.0f;
    float sumHigh = 0.0f;
    int count = 0;

    for (uint32_t i = 0; i < frames; i += step) {
        float mono = 0.0f;
        if (m_isFloat && m_bitsPerSample == 32) {
            const float* fptr = reinterpret_cast<const float*>(data) + static_cast<size_t>(i) * m_channels;
            if (m_channels >= 2) mono = 0.5f * (fptr[0] + fptr[1]);
            else mono = fptr[0];
        } else if (!m_isFloat && m_bitsPerSample == 16) {
            const int16_t* iptr = reinterpret_cast<const int16_t*>(data) + static_cast<size_t>(i) * m_channels;
            if (m_channels >= 2) mono = (iptr[0] + iptr[1]) * (0.5f / 32768.0f);
            else mono = iptr[0] * (1.0f / 32768.0f);
        }

        m_lpLow += 0.045f * (mono - m_lpLow);
        m_lpMid += 0.24f * (mono - m_lpMid);
        float bass = m_lpLow;
        float mid = m_lpMid - m_lpLow;
        float high = mono - m_lpMid;

        sumSq += mono * mono;
        sumBass += bass * bass;
        sumMid += mid * mid;
        sumHigh += high * high;
        ++count;

        if ((++m_ringSubsample & 3) == 0) {
            m_ring[m_ringPos] = mono;
            m_ringPos = (m_ringPos + 1) & (kWindowSize - 1);
        }
    }

    if (count == 0) return;
    float rms = sqrtf(sumSq / count);
    float rmsB = sqrtf(sumBass / count);
    float rmsM = sqrtf(sumMid / count);
    float rmsH = sqrtf(sumHigh / count);

    if (rms > 0.0025f) {
        m_silenceTimer = 0.0f;
        // Gentle AGC so quiet & loud songs both animate beautifully
        if (rms > m_peakAutoGain) m_peakAutoGain += (rms - m_peakAutoGain) * 0.25f;
        else m_peakAutoGain += (rms - m_peakAutoGain) * 0.012f;
        if (m_peakAutoGain < 0.04f) m_peakAutoGain = 0.04f;
    }

    float norm = 1.0f / (m_peakAutoGain * 1.45f);
    m_envBass = ClampFloat(rmsB * norm * 1.55f, 0.0f, 1.0f);
    m_envMid  = ClampFloat(rmsM * norm * 1.95f, 0.0f, 1.0f);
    m_envHigh = ClampFloat(rmsH * norm * 2.45f, 0.0f, 1.0f);
    m_telemetry.level = ClampFloat(rms * norm, 0.0f, 1.0f);
}

void AudioMonitor::Update(float dt) {
    uint64_t nowMs = GetTickCount64();
    if (m_ready && m_sessionMgr && (nowMs - m_lastVolPollMs) >= 240ULL) {
        m_lastVolPollMs = nowMs;
        HandleMusicSessions(false, 0.0f, false, false);
    }

    if (!m_ready) {
        if (nowMs - m_lastRetryMs > 2500) {
            m_lastRetryMs = nowMs;
            m_ready = OpenDefaultLoopback();
        }
        m_silenceTimer += dt;
    } else {
        bool gotAudio = false;
        UINT32 packetLength = 0;
        HRESULT hr = m_capture->GetNextPacketSize(&packetLength);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
            CloseLoopback();
            m_lastRetryMs = nowMs;
            packetLength = 0;
        }

        int safety = 0;
        while (SUCCEEDED(hr) && packetLength > 0 && safety++ < 12) {
            BYTE* pData = nullptr;
            UINT32 numFrames = 0;
            DWORD flags = 0;
            hr = m_capture->GetBuffer(&pData, &numFrames, &flags, nullptr, nullptr);
            if (FAILED(hr)) {
                if (hr == AUDCLNT_E_DEVICE_INVALIDATED) CloseLoopback();
                break;
            }
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && numFrames > 0) {
                ProcessSamples(pData, numFrames);
                gotAudio = true;
            }
            m_capture->ReleaseBuffer(numFrames);
            hr = m_capture->GetNextPacketSize(&packetLength);
        }

        if (!gotAudio) {
            m_silenceTimer += dt;
            m_envBass *= expf(-dt * 8.0f);
            m_envMid  *= expf(-dt * 8.0f);
            m_envHigh *= expf(-dt * 8.0f);
            m_telemetry.level *= expf(-dt * 7.0f);
        }
    }

    m_telemetry.active = (m_silenceTimer < 0.55f);

    float atk = ClampFloat(dt * 18.0f, 0.0f, 1.0f);
    float rel = ClampFloat(dt * 7.5f, 0.0f, 1.0f);
    auto smooth = [&](float& dst, float target) {
        dst += (target - dst) * (target > dst ? atk : rel);
    };
    smooth(m_telemetry.bass, m_envBass);
    smooth(m_telemetry.mid, m_envMid);
    smooth(m_telemetry.high, m_envHigh);

    if (m_telemetry.active) {
        // Precomputed 2*cos(2*pi*k/128) for 16 log-spaced Goertzel bins (zero trig calls per frame)
        static const float kGoertzel16[16] = {
            1.9975924f, // 1.0
            1.9945808f, // 1.5
            1.9881762f, // 2.2
            1.9783496f, // 3.0
            1.9615706f, // 4.0
            1.9277564f, // 5.5
            1.8749862f, // 7.2
            1.8077879f, // 9.0
            1.6939543f, // 11.5
            1.5450850f, // 14.0
            1.3097214f, // 17.5
            0.9415441f, // 22.0
            0.4090328f, // 28.0
           -0.1950903f, // 34.0
           -0.9415441f, // 42.0
           -1.5450850f  // 50.0
        };
        float gain = 1.0f / (m_peakAutoGain * 36.0f);
        for (int b = 0; b < 16; ++b) {
            float coeff = kGoertzel16[b];
            float q1 = 0.0f, q2 = 0.0f;
            for (int n = 0; n < kWindowSize; ++n) {
                float s = m_ring[(m_ringPos + n) & (kWindowSize - 1)];
                float q0 = coeff * q1 - q2 + s;
                q2 = q1;
                q1 = q0;
            }
            float mag = sqrtf(fabsf(q1 * q1 + q2 * q2 - q1 * q2 * coeff));
            float val = ClampFloat(mag * gain * (1.0f + b * 0.085f), 0.04f, 1.0f);
            smooth(m_telemetry.bands16[b], val);
            if (val > m_telemetry.peaks16[b]) {
                m_telemetry.peaks16[b] = val;
            } else {
                m_telemetry.peaks16[b] -= dt * 0.36f;
                if (m_telemetry.peaks16[b] < m_telemetry.bands16[b]) m_telemetry.peaks16[b] = m_telemetry.bands16[b];
            }
        }
        for (int b = 0; b < 8; ++b) {
            m_telemetry.bands[b] = (m_telemetry.bands16[b * 2] + m_telemetry.bands16[b * 2 + 1]) * 0.5f;
        }
    } else {
        float decay = expf(-dt * 7.0f);
        for (int b = 0; b < 16; ++b) {
            m_telemetry.bands16[b] *= decay;
            if (m_telemetry.bands16[b] < 0.01f) m_telemetry.bands16[b] = 0.0f;
            m_telemetry.peaks16[b] -= dt * 0.45f;
            if (m_telemetry.peaks16[b] < 0.0f) m_telemetry.peaks16[b] = 0.0f;
        }
        for (int b = 0; b < 8; ++b) {
            m_telemetry.bands[b] = (m_telemetry.bands16[b * 2] + m_telemetry.bands16[b * 2 + 1]) * 0.5f;
        }
    }
}

bool AudioMonitor::GetMicState(bool* outMuted) {
    if (!m_enumerator) return false;
    IMMDevice* pMic = nullptr;
    if (FAILED(m_enumerator->GetDefaultAudioEndpoint(eCapture, eCommunications, &pMic)) || !pMic) {
        if (FAILED(m_enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &pMic)) || !pMic) return false;
    }
    IAudioEndpointVolume* pVol = nullptr;
    bool ok = false;
    if (SUCCEEDED(pMic->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&pVol))) && pVol) {
        BOOL m = FALSE;
        if (SUCCEEDED(pVol->GetMute(&m))) {
            if (outMuted) *outMuted = (m != FALSE);
            ok = true;
        }
        pVol->Release();
    }
    pMic->Release();
    return ok;
}

bool AudioMonitor::ToggleMicMute() {
    if (!m_enumerator) return false;
    IMMDevice* pMic = nullptr;
    if (FAILED(m_enumerator->GetDefaultAudioEndpoint(eCapture, eCommunications, &pMic)) || !pMic) {
        if (FAILED(m_enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &pMic)) || !pMic) return false;
    }
    IAudioEndpointVolume* pVol = nullptr;
    bool ok = false;
    if (SUCCEEDED(pMic->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&pVol))) && pVol) {
        BOOL m = FALSE;
        if (SUCCEEDED(pVol->GetMute(&m))) {
            ok = SUCCEEDED(pVol->SetMute(m ? FALSE : TRUE, nullptr));
        }
        pVol->Release();
    }
    pMic->Release();
    return ok;
}

bool AudioMonitor::GetDiscordAudioState(bool* outFound, bool* outMuted) {
    if (outFound) *outFound = false;
    if (outMuted) *outMuted = false;
    if (!m_sessionMgr) return false;
    IAudioSessionEnumerator* pEnum = nullptr;
    if (FAILED(m_sessionMgr->GetSessionEnumerator(&pEnum)) || !pEnum) return false;
    int count = 0;
    pEnum->GetCount(&count);
    if (count > 48) count = 48;
    bool foundAny = false, anyUnmuted = false;
    for (int i = 0; i < count; ++i) {
        IAudioSessionControl* ctrl = nullptr;
        if (FAILED(pEnum->GetSession(i, &ctrl)) || !ctrl) continue;
        IAudioSessionControl2* ctrl2 = nullptr;
        ISimpleAudioVolume* sav = nullptr;
        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) &&
            SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&sav))) &&
            ctrl2 && sav) {
            DWORD pid = 0;
            ctrl2->GetProcessId(&pid);
            if (pid != 0) {
                wchar_t exe[64] = {};
                ExtractExeStemFromPid(pid, exe, 64);
                if (wcsstr(exe, L"discord")) {
                    foundAny = true;
                    BOOL m = FALSE;
                    if (SUCCEEDED(sav->GetMute(&m)) && !m) anyUnmuted = true;
                }
            }
        }
        if (sav) sav->Release();
        if (ctrl2) ctrl2->Release();
        ctrl->Release();
    }
    pEnum->Release();
    if (outFound) *outFound = foundAny;
    if (outMuted) *outMuted = (foundAny && !anyUnmuted);
    return foundAny;
}

bool AudioMonitor::ToggleDiscordMute() {
    if (!m_sessionMgr) return false;
    bool found = false, curMuted = false;
    GetDiscordAudioState(&found, &curMuted);
    if (!found) return false;
    BOOL newMute = curMuted ? FALSE : TRUE;
    IAudioSessionEnumerator* pEnum = nullptr;
    if (FAILED(m_sessionMgr->GetSessionEnumerator(&pEnum)) || !pEnum) return false;
    int count = 0;
    pEnum->GetCount(&count);
    if (count > 48) count = 48;
    bool anySet = false;
    for (int i = 0; i < count; ++i) {
        IAudioSessionControl* ctrl = nullptr;
        if (FAILED(pEnum->GetSession(i, &ctrl)) || !ctrl) continue;
        IAudioSessionControl2* ctrl2 = nullptr;
        ISimpleAudioVolume* sav = nullptr;
        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) &&
            SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&sav))) &&
            ctrl2 && sav) {
            DWORD pid = 0;
            ctrl2->GetProcessId(&pid);
            if (pid != 0) {
                wchar_t exe[64] = {};
                ExtractExeStemFromPid(pid, exe, 64);
                if (wcsstr(exe, L"discord")) {
                    if (SUCCEEDED(sav->SetMute(newMute, nullptr))) anySet = true;
                }
            }
        }
        if (sav) sav->Release();
        if (ctrl2) ctrl2->Release();
        ctrl->Release();
    }
    pEnum->Release();
    return anySet;
}

} // namespace ds
