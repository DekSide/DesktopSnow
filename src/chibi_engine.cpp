#include "chibi_engine.h"
#include <math.h>
#include <wincodec.h>
#include <objbase.h>
#include <string.h>

#pragma comment(lib, "windowscodecs.lib")

namespace ds {

namespace {
constexpr int kSpriteResBase = 200;
constexpr int kSpriteSize = 128;

struct ChibiSpriteSlot {
    bool tried = false;
    bool ok = false;
    uint32_t* premul = nullptr; // kSpriteSize * kSpriteSize premultiplied ARGB
};

ChibiSpriteSlot g_chibiSprites[kChibiCount] = {};

bool DecodeResourcePng(int resId, uint32_t* dst, int dstW, int dstH) {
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
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&pFac))) || !pFac) break;
        if (FAILED(pFac->CreateStream(&pStream)) || !pStream) break;
        if (FAILED(pStream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<void*>(pBytes)), sz))) break;
        if (FAILED(pFac->CreateDecoderFromStream(pStream, nullptr, WICDecodeMetadataCacheOnLoad, &pDec)) || !pDec) break;
        if (FAILED(pDec->GetFrame(0, &pFrame)) || !pFrame) break;
        if (FAILED(pFac->CreateFormatConverter(&pConv)) || !pConv) break;
        if (FAILED(pConv->Initialize(pFrame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0f, WICBitmapPaletteTypeCustom))) break;

        UINT srcW = 0, srcH = 0;
        pConv->GetSize(&srcW, &srcH);
        if (srcW == static_cast<UINT>(dstW) && srcH == static_cast<UINT>(dstH)) {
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

const uint32_t* EnsureChibiSprite(int idx) {
    if (idx < 0 || idx >= kChibiCount) return nullptr;
    ChibiSpriteSlot& slot = g_chibiSprites[idx];
    if (slot.tried) return slot.ok ? slot.premul : nullptr;
    slot.tried = true;
    uint32_t* buf = new uint32_t[kSpriteSize * kSpriteSize];
    int resId = (idx < kHeroCount) ? (kSpriteResBase + idx) : (250 + (idx - kHeroCount));
    if (DecodeResourcePng(resId, buf, kSpriteSize, kSpriteSize)) {
        slot.premul = buf;
        slot.ok = true;
        return buf;
    }
    delete[] buf;
    slot.ok = false;
    return nullptr;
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

inline void WritePremulPx(uint32_t* row, int x, uint8_t a, uint32_t premul) {
    if (a == 255) row[x] = premul;
    else if (a > 0) row[x] = BlendSrcOver(row[x], premul);
}

inline uint8_t LerpU8(uint8_t a, uint8_t b, float t) {
    return static_cast<uint8_t>(static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * t);
}
} // namespace

void ChibiEngine::Reset() {
    m_emotion = ChibiEmotion::Calm;
    m_emotionTimer = 0.0f;
    m_animTime = 0.0f;
    m_blinkTimer = 2.6f;
    m_idleSec = 0.0f;
    m_petSec = 0.0f;
    m_dodgeTimer = 0.0f;
    m_pokeTimer = 0.0f;
    m_recentClicks = 0;
}

void ChibiEngine::SetEmotion(ChibiEmotion em, float durationSec) {
    m_emotion = em;
    m_emotionTimer = durationSec;
}

void ChibiEngine::NotifyUserActivity() {
    if (m_idleSec > 16.0f && m_emotion == ChibiEmotion::Sleepy) {
        SetEmotion(ChibiEmotion::Surprised, 1.4f);
    }
    m_idleSec = 0.0f;
}

void ChibiEngine::OnWindowChanged(bool closedOrOpened, bool violentShake) {
    NotifyUserActivity();
    if (violentShake) {
        SetEmotion(ChibiEmotion::Angry, 3.0f);
    } else if (closedOrOpened && m_emotion == ChibiEmotion::Calm) {
        SetEmotion(ChibiEmotion::Curious, 2.2f);
    }
}

void ChibiEngine::OnPlowEvent(bool isGiant, bool exploded) {
    m_idleSec = 0.0f;
    if (exploded) {
        SetEmotion(ChibiEmotion::Surprised, 4.2f);
    } else if (isGiant) {
        SetEmotion(ChibiEmotion::Surprised, 3.0f);
    } else if (m_emotion != ChibiEmotion::Angry) {
        SetEmotion(ChibiEmotion::Happy, 2.8f);
    }
}

void ChibiEngine::OnSnowmanSpawned() {
    m_idleSec = 0.0f;
    SetEmotion(ChibiEmotion::Affection, 3.2f);
}

void ChibiEngine::OnChibiClicked() {
    m_idleSec = 0.0f;
    m_pokeTimer = 1.15f;
    m_recentClicks++;
    m_clickDecayTimer = 2.8f;
    if (m_recentClicks >= 4) {
        SetEmotion(ChibiEmotion::Angry, 3.6f);
    } else {
        SetEmotion(ChibiEmotion::Happy, 2.2f);
    }
}

void ChibiEngine::OnDuoSpark() {
    m_idleSec = 0.0f;
    m_pokeTimer = 1.45f;
    m_dodgeTimer = 0.55f;
    SetEmotion(ChibiEmotion::Happy, 2.4f);
}

void ChibiEngine::OnTimerFinished() {
    m_idleSec = 0.0f;
    SetEmotion(ChibiEmotion::Happy, 4.0f);
    m_dodgeTimer = 1.2f;
}

void ChibiEngine::OnLightning() {
    m_idleSec = 0.0f;
    SetEmotion(ChibiEmotion::Surprised, 2.0f);
}

void ChibiEngine::OnProjectileReact(ChibiType type) {
    m_idleSec = 0.0f;
    m_dodgeTimer = 0.85f;
    m_pokeTimer = 0.95f;
    if (type == ChibiType::Homelander || type == ChibiType::Scorpion ||
        type == ChibiType::Venom || type == ChibiType::Batman) {
        SetEmotion(ChibiEmotion::Angry, 2.2f);
    } else if (type == ChibiType::SpiderMan || type == ChibiType::Omen ||
               type == ChibiType::NoobSaibot || type == ChibiType::Jett) {
        SetEmotion(ChibiEmotion::Surprised, 1.4f);
    } else {
        SetEmotion(ChibiEmotion::Happy, 2.0f);
    }
}

const wchar_t* ChibiEngine::GetChibiDisplayName(ChibiType type) {
    switch (type) {
    case ChibiType::SpiderMan:  return L"\u0427\u0435\u043b\u043e\u0432\u0435\u043a-\u041f\u0430\u0443\u043a";
    case ChibiType::Deadpool:   return L"\u0414\u044d\u0434\u043f\u0443\u043b";
    case ChibiType::MoonKnight: return L"\u041b\u0443\u043d\u043d\u044b\u0439 \u0420\u044b\u0446\u0430\u0440\u044c";
    case ChibiType::Homelander: return L"\u0425\u043e\u0443\u043c\u043b\u0435\u043d\u0434\u0435\u0440";
    case ChibiType::Scorpion:   return L"\u0421\u043a\u043e\u0440\u043f\u0438\u043e\u043d";
    case ChibiType::SubZero:    return L"\u0421\u0430\u0431-\u0417\u0438\u0440\u043e";
    case ChibiType::Omen:       return L"\u041e\u043c\u0435\u043d";
    case ChibiType::Gekko:      return L"\u0413\u0435\u043a\u043a\u043e";
    case ChibiType::Batman:     return L"\u0411\u044d\u0442\u043c\u0435\u043d";
    case ChibiType::IronMan:    return L"\u0416\u0435\u043b\u0435\u0437\u043d\u044b\u0439 \u0427\u0435\u043b\u043e\u0432\u0435\u043a";
    case ChibiType::Venom:      return L"\u0412\u0435\u043d\u043e\u043c";
    case ChibiType::Gojo:       return L"\u0413\u043e\u0434\u0437\u0451 \u0421\u0430\u0442\u043e\u0440\u0443";
    case ChibiType::Naruto:     return L"\u041d\u0430\u0440\u0443\u0442\u043e";
    case ChibiType::Jett:       return L"\u0414\u0436\u0435\u0442\u0442";
    case ChibiType::NoobSaibot: return L"\u041d\u0443\u0431 \u0421\u0430\u0439\u0431\u043e\u0442";
    case ChibiType::Pikachu:    return L"\u041f\u0438\u043a\u0430\u0447\u0443";
    case ChibiType::Claude:     return L"\u041c\u0438\u043d\u0438-\u041a\u043b\u043e\u0434";
    case ChibiType::Gpt:        return L"\u041c\u0438\u043d\u0438-\u0414\u0436\u0438\u043f\u0438\u0442\u0438";
    case ChibiType::Gemini:     return L"\u041c\u0438\u043d\u0438-\u0413\u0435\u043c\u0438\u043d\u0438";
    case ChibiType::Pudge:      return L"\u041f\u0443\u0434\u0436 (Dota)";
    case ChibiType::Invoker:    return L"\u0418\u043d\u0432\u043e\u043a\u0435\u0440 (Dota)";
    case ChibiType::AntiMage:   return L"\u0410\u043d\u0442\u0438-\u041c\u0430\u0433 (Dota)";
    case ChibiType::Juggernaut: return L"\u0414\u0436\u0430\u0433\u0433\u0435\u0440 (Dota)";
    case ChibiType::ShadowFiend: return L"\u0421\u0424 (Dota)";
    case ChibiType::CrystalMaiden: return L"\u0426\u041c (Dota)";
    case ChibiType::PetShiba:      return L"\u0421\u0438\u0431\u0430-\u0438\u043d\u0443";
    case ChibiType::PetGingerCat:  return L"\u0420\u044b\u0436\u0438\u0439 \u043a\u043e\u0442";
    case ChibiType::PetCorgi:      return L"\u041a\u043e\u0440\u0433\u0438";
    case ChibiType::PetBlackCat:   return L"\u0427\u0451\u0440\u043d\u044b\u0439 \u043a\u043e\u0442";
    case ChibiType::PetRedPanda:   return L"\u041a\u0440\u0430\u0441\u043d\u0430\u044f \u043f\u0430\u043d\u0434\u0430";
    case ChibiType::PetCapybara:   return L"\u041a\u0430\u043f\u0438\u0431\u0430\u0440\u0430";
    case ChibiType::PetAxolotl:    return L"\u0410\u043a\u0441\u043e\u043b\u043e\u0442\u043b\u044c";
    case ChibiType::PetHedgehog:   return L"\u0415\u0436\u043e\u043d\u043e\u043a";
    case ChibiType::PetPenguin:    return L"\u041f\u0438\u043d\u0433\u0432\u0438\u043d\u0451\u043d\u043e\u043a";
    case ChibiType::PetOwl:        return L"\u0421\u043e\u0432\u0451\u043d\u043e\u043a";
    case ChibiType::PetBunny:      return L"\u041a\u0440\u043e\u043b\u0438\u043a";
    case ChibiType::PetHamster:    return L"\u0425\u043e\u043c\u044f\u0447\u043e\u043a";
    case ChibiType::PetDragon:     return L"\u0414\u0440\u0430\u043a\u043e\u043d\u0447\u0438\u043a";
    case ChibiType::PetFox:        return L"\u041b\u0438\u0441\u0451\u043d\u043e\u043a";
    case ChibiType::PetFrog:       return L"\u0424\u0440\u043e\u0433\u0433\u0438";
    case ChibiType::PetPanda:      return L"\u041f\u0430\u043d\u0434\u0430";
    default:                       return L"\u041a\u043e\u043c\u043f\u0430\u043d\u044c\u043e\u043d";
    }
}

ReturnAnimKind GetReturnAnimFor(ChibiType type) {
    switch (type) {
    case ChibiType::SpiderMan:
    case ChibiType::Venom:      return ReturnAnimKind::WebSwing;
    case ChibiType::IronMan:
    case ChibiType::Homelander: return ReturnAnimKind::JetFlight;
    case ChibiType::Omen:
    case ChibiType::NoobSaibot:
    case ChibiType::ShadowFiend:
    case ChibiType::Gpt:        return ReturnAnimKind::ShadowPortal;
    case ChibiType::Naruto:
    case ChibiType::Juggernaut: return ReturnAnimKind::SmokeDash;
    case ChibiType::Jett:       return ReturnAnimKind::WindUpdraft;
    case ChibiType::Pikachu:
    case ChibiType::AntiMage:   return ReturnAnimKind::LightningZip;
    case ChibiType::MoonKnight:
    case ChibiType::CrystalMaiden:
    case ChibiType::Gemini:     return ReturnAnimKind::CrescentGlide;
    case ChibiType::Batman:
    case ChibiType::Pudge:      return ReturnAnimKind::GrappleZip;
    case ChibiType::Invoker:
    case ChibiType::PetDragon:  return ReturnAnimKind::JetFlight;
    case ChibiType::PetOwl:     return ReturnAnimKind::WindUpdraft;
    case ChibiType::PetBlackCat: return ReturnAnimKind::ShadowPortal;
    default:                    return ReturnAnimKind::ArcLeap;
    }
}

ChibiType ChibiEngine::GetGuestPartner(ChibiType host, int altSeed) {
    bool alt = (altSeed & 1) != 0;
    switch (host) {
    case ChibiType::SpiderMan:  return alt ? ChibiType::Venom : ChibiType::Deadpool;
    case ChibiType::Deadpool:   return alt ? ChibiType::IronMan : ChibiType::SpiderMan;
    case ChibiType::MoonKnight: return alt ? ChibiType::Omen : ChibiType::Homelander;
    case ChibiType::Homelander: return alt ? ChibiType::Batman : ChibiType::MoonKnight;
    case ChibiType::Scorpion:   return alt ? ChibiType::NoobSaibot : ChibiType::SubZero;
    case ChibiType::SubZero:    return alt ? ChibiType::NoobSaibot : ChibiType::Scorpion;
    case ChibiType::Omen:       return alt ? ChibiType::Jett : ChibiType::Gekko;
    case ChibiType::Gekko:      return alt ? ChibiType::Jett : ChibiType::Omen;
    case ChibiType::Batman:     return alt ? ChibiType::SpiderMan : ChibiType::IronMan;
    case ChibiType::IronMan:    return alt ? ChibiType::Pikachu : ChibiType::SpiderMan;
    case ChibiType::Venom:      return ChibiType::SpiderMan;
    case ChibiType::Gojo:       return ChibiType::Naruto;
    case ChibiType::Naruto:     return ChibiType::Gojo;
    case ChibiType::Jett:       return alt ? ChibiType::Omen : ChibiType::Gekko;
    case ChibiType::NoobSaibot: return alt ? ChibiType::Scorpion : ChibiType::SubZero;
    case ChibiType::Pikachu:    return alt ? ChibiType::Naruto : ChibiType::IronMan;
    case ChibiType::Claude:     return alt ? ChibiType::Gemini : ChibiType::Gpt;
    case ChibiType::Gpt:        return alt ? ChibiType::Claude : ChibiType::Gemini;
    case ChibiType::Gemini:     return alt ? ChibiType::Claude : ChibiType::Gpt;
    case ChibiType::Pudge:      return alt ? ChibiType::CrystalMaiden : ChibiType::ShadowFiend;
    case ChibiType::Invoker:    return alt ? ChibiType::ShadowFiend : ChibiType::AntiMage;
    case ChibiType::AntiMage:   return alt ? ChibiType::Invoker : ChibiType::Juggernaut;
    case ChibiType::Juggernaut: return alt ? ChibiType::CrystalMaiden : ChibiType::AntiMage;
    case ChibiType::ShadowFiend: return alt ? ChibiType::Invoker : ChibiType::Pudge;
    case ChibiType::CrystalMaiden: return alt ? ChibiType::Juggernaut : ChibiType::Pudge;
    case ChibiType::PetShiba:      return alt ? ChibiType::PetCorgi : ChibiType::PetFox;
    case ChibiType::PetGingerCat:  return alt ? ChibiType::PetBlackCat : ChibiType::PetHamster;
    case ChibiType::PetCorgi:      return alt ? ChibiType::PetShiba : ChibiType::PetBunny;
    case ChibiType::PetBlackCat:   return alt ? ChibiType::PetOwl : ChibiType::PetGingerCat;
    case ChibiType::PetRedPanda:   return alt ? ChibiType::PetPanda : ChibiType::PetFox;
    case ChibiType::PetCapybara:   return alt ? ChibiType::PetFrog : ChibiType::PetPenguin;
    case ChibiType::PetAxolotl:    return alt ? ChibiType::PetFrog : ChibiType::PetDragon;
    case ChibiType::PetHedgehog:   return alt ? ChibiType::PetHamster : ChibiType::PetBunny;
    case ChibiType::PetPenguin:    return alt ? ChibiType::PetOwl : ChibiType::PetCapybara;
    case ChibiType::PetOwl:        return alt ? ChibiType::PetBlackCat : ChibiType::PetDragon;
    case ChibiType::PetBunny:      return alt ? ChibiType::PetHamster : ChibiType::PetCorgi;
    case ChibiType::PetHamster:    return alt ? ChibiType::PetBunny : ChibiType::PetHedgehog;
    case ChibiType::PetDragon:     return alt ? ChibiType::PetAxolotl : ChibiType::PetOwl;
    case ChibiType::PetFox:        return alt ? ChibiType::PetRedPanda : ChibiType::PetShiba;
    case ChibiType::PetFrog:       return alt ? ChibiType::PetCapybara : ChibiType::PetAxolotl;
    case ChibiType::PetPanda:      return alt ? ChibiType::PetRedPanda : ChibiType::PetCapybara;
    default:                       return ChibiType::Deadpool;
    }
}

DuoRelation ChibiEngine::GetDuoRelation(ChibiType a, ChibiType b) {
    auto pairIs = [&](ChibiType x, ChibiType y) {
        return (a == x && b == y) || (a == y && b == x);
    };
    if (pairIs(ChibiType::SpiderMan, ChibiType::Venom) ||
        pairIs(ChibiType::Scorpion, ChibiType::SubZero) ||
        pairIs(ChibiType::SubZero, ChibiType::NoobSaibot) ||
        pairIs(ChibiType::Scorpion, ChibiType::NoobSaibot) ||
        pairIs(ChibiType::Homelander, ChibiType::Batman) ||
        pairIs(ChibiType::Invoker, ChibiType::AntiMage) ||
        pairIs(ChibiType::Invoker, ChibiType::ShadowFiend)) {
        return DuoRelation::Rivals;
    }
    if (pairIs(ChibiType::Pikachu, ChibiType::IronMan) ||
        pairIs(ChibiType::SpiderMan, ChibiType::IronMan) ||
        pairIs(ChibiType::Gojo, ChibiType::Naruto) ||
        pairIs(ChibiType::MoonKnight, ChibiType::Omen) ||
        pairIs(ChibiType::Jett, ChibiType::Gekko) ||
        pairIs(ChibiType::Claude, ChibiType::Gemini) ||
        pairIs(ChibiType::Claude, ChibiType::Gpt) ||
        pairIs(ChibiType::Gpt, ChibiType::Gemini) ||
        pairIs(ChibiType::IronMan, ChibiType::Gpt) ||
        pairIs(ChibiType::Gojo, ChibiType::Gemini) ||
        pairIs(ChibiType::Pudge, ChibiType::ShadowFiend) ||
        pairIs(ChibiType::Juggernaut, ChibiType::CrystalMaiden)) {
        return DuoRelation::PowerCombo;
    }
    return DuoRelation::Friends;
}

void ChibiEngine::Update(float dt, bool cursorNear, bool hoveringChibi,
                         bool audioActive, float audioBass, float highTempC) {
    m_animTime += dt;
    if (m_dodgeTimer > 0.0f) {
        m_dodgeTimer -= dt;
        if (m_dodgeTimer < 0.0f) m_dodgeTimer = 0.0f;
    }
    if (m_pokeTimer > 0.0f) {
        m_pokeTimer -= dt;
        if (m_pokeTimer < 0.0f) m_pokeTimer = 0.0f;
    }
    m_blinkTimer -= dt;
    if (m_blinkTimer <= 0.0f) {
        m_blinkTimer = (m_emotion == ChibiEmotion::Sleepy) ? 1.8f : (3.1f + fmodf(m_animTime * 1.37f, 1.4f));
    }

    if (m_clickDecayTimer > 0.0f) {
        m_clickDecayTimer -= dt;
        if (m_clickDecayTimer <= 0.0f) m_recentClicks = 0;
    }

    if (cursorNear || hoveringChibi || audioActive) {
        m_idleSec = 0.0f;
    } else {
        m_idleSec += dt;
    }

    if (hoveringChibi) {
        m_petSec += dt;
        if (m_petSec >= 1.15f && m_emotion != ChibiEmotion::Angry) {
            SetEmotion(ChibiEmotion::Affection, 2.2f);
        }
    } else {
        m_petSec = 0.0f;
    }

    if (m_emotionTimer > 0.0f) {
        m_emotionTimer -= dt;
        if (m_emotionTimer <= 0.0f) {
            m_emotion = ChibiEmotion::Calm;
        }
    }

    if (m_emotion == ChibiEmotion::Calm || m_emotion == ChibiEmotion::Sleepy ||
        m_emotion == ChibiEmotion::Vibing || m_emotion == ChibiEmotion::Curious) {
        if (audioActive && (audioBass > 0.06f || m_emotion == ChibiEmotion::Vibing)) {
            m_emotion = ChibiEmotion::Vibing;
        } else if (highTempC >= 80.0f) {
            SetEmotion(ChibiEmotion::Angry, 2.5f);
        } else if (m_idleSec >= 18.0f) {
            m_emotion = ChibiEmotion::Sleepy;
            m_idleActionPhase += dt;
        } else if (cursorNear && !hoveringChibi) {
            m_emotion = ChibiEmotion::Curious;
        } else if (m_emotion != ChibiEmotion::Calm && m_emotionTimer <= 0.0f) {
            m_emotion = ChibiEmotion::Calm;
        }
    }
}

void ChibiEngine::BlendPx(const ChibiCanvas& c, int x, int y, uint32_t premul) const {
    if (x < 0 || x >= c.width || y < 0 || y >= c.height) return;
    uint32_t& dst = c.pixels[static_cast<size_t>(y) * c.width + x];
    dst = BlendSrcOver(dst, premul);
}

void ChibiEngine::FillCircle(const ChibiCanvas& c, float cx, float cy, float r,
                               uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const {
    if (r <= 0.05f || a == 0) return;
    int x0 = ClampInt(static_cast<int>(floorf(cx - r - 1.0f)), 0, c.width);
    int y0 = ClampInt(static_cast<int>(floorf(cy - r - 1.0f)), 0, c.height);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + r + 1.0f)), 0, c.width);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + r + 1.0f)), 0, c.height);
    float rOut2 = (r + 0.55f) * (r + 0.55f);
    float rIn = r - 0.55f;
    float rIn2 = rIn > 0.0f ? rIn * rIn : -1.0f;
    uint32_t solid = PackPremulARGB(a, rC, gC, bC);

    for (int y = y0; y < y1; ++y) {
        float dy = (y + 0.5f) - cy;
        float dy2 = dy * dy;
        uint32_t* row = c.pixels + static_cast<size_t>(y) * c.width;
        for (int x = x0; x < x1; ++x) {
            float dx = (x + 0.5f) - cx;
            float d2 = dx * dx + dy2;
            if (d2 >= rOut2) continue;
            if (d2 <= rIn2) {
                WritePremulPx(row, x, a, solid);
            } else {
                float cov = ClampFloat(r + 0.55f - sqrtf(d2), 0.0f, 1.0f);
                if (cov > 0.01f) {
                    uint8_t pa = static_cast<uint8_t>(Div255(static_cast<uint32_t>(a) * static_cast<uint8_t>(cov * 255.0f)));
                    WritePremulPx(row, x, pa, PackPremulARGB(pa, rC, gC, bC));
                }
            }
        }
    }
}

void ChibiEngine::FillShadedSphere(const ChibiCanvas& c, float cx, float cy, float r, uint8_t alpha,
                                     uint8_t rT, uint8_t gT, uint8_t bT, uint8_t rB, uint8_t gB, uint8_t bB,
                                     uint8_t outR, uint8_t outG, uint8_t outB) const {
    if (r <= 0.2f || alpha == 0) return;
    float outlineW = ClampFloat(r * 0.11f, 0.75f, 1.35f);
    float rTot = r + outlineW;
    int x0 = ClampInt(static_cast<int>(floorf(cx - rTot - 1.0f)), 0, c.width);
    int y0 = ClampInt(static_cast<int>(floorf(cy - rTot - 1.0f)), 0, c.height);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + rTot + 1.0f)), 0, c.width);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + rTot + 1.0f)), 0, c.height);
    float rOut2 = (rTot + 0.55f) * (rTot + 0.55f);
    float rInCore = r - 0.55f;
    float rInCore2 = rInCore > 0.0f ? rInCore * rInCore : -1.0f;
    float inv2R = 0.5f / r;
    uint32_t outSolid = PackPremulARGB(alpha, outR, outG, outB);

    for (int y = y0; y < y1; ++y) {
        float dy = (y + 0.5f) - cy;
        float dy2 = dy * dy;
        float gradT = ClampFloat(dy * inv2R + 0.5f, 0.0f, 1.0f);
        uint8_t rowR = LerpU8(rT, rB, gradT);
        uint8_t rowG = LerpU8(gT, gB, gradT);
        uint8_t rowB = LerpU8(bT, bB, gradT);
        uint32_t rowSolid = PackPremulARGB(alpha, rowR, rowG, rowB);
        uint32_t* row = c.pixels + static_cast<size_t>(y) * c.width;

        for (int x = x0; x < x1; ++x) {
            float dx = (x + 0.5f) - cx;
            float d2 = dx * dx + dy2;
            if (d2 >= rOut2) continue;
            if (d2 <= rInCore2) {
                // Subtle soft top-left specular gleam
                if (dy < -r * 0.28f && dx < r * 0.15f && dx > -r * 0.65f) {
                    uint8_t hr = static_cast<uint8_t>(rowR + (255 - rowR) / 4);
                    uint8_t hg = static_cast<uint8_t>(rowG + (255 - rowG) / 4);
                    uint8_t hb = static_cast<uint8_t>(rowB + (255 - rowB) / 4);
                    WritePremulPx(row, x, alpha, PackPremulARGB(alpha, hr, hg, hb));
                } else {
                    WritePremulPx(row, x, alpha, rowSolid);
                }
            } else {
                float d = sqrtf(d2);
                float covOuter = ClampFloat(rTot + 0.55f - d, 0.0f, 1.0f);
                if (d <= r) {
                    float rimMix = ClampFloat((d - (r - 0.55f)) / 0.9f, 0.0f, 1.0f);
                    uint8_t mr = LerpU8(rowR, outR, rimMix * 0.65f);
                    uint8_t mg = LerpU8(rowG, outG, rimMix * 0.65f);
                    uint8_t mb = LerpU8(rowB, outB, rimMix * 0.65f);
                    WritePremulPx(row, x, alpha, PackPremulARGB(alpha, mr, mg, mb));
                } else if (covOuter >= 0.99f) {
                    WritePremulPx(row, x, alpha, outSolid);
                } else if (covOuter > 0.01f) {
                    uint8_t pa = static_cast<uint8_t>(Div255(static_cast<uint32_t>(alpha) * static_cast<uint8_t>(covOuter * 255.0f)));
                    WritePremulPx(row, x, pa, PackPremulARGB(pa, outR, outG, outB));
                }
            }
        }
    }
}

void ChibiEngine::FillEllipse(const ChibiCanvas& c, float cx, float cy, float rx, float ry,
                                uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const {
    if (rx <= 0.1f || ry <= 0.1f || a == 0) return;
    int x0 = ClampInt(static_cast<int>(floorf(cx - rx - 1.0f)), 0, c.width);
    int y0 = ClampInt(static_cast<int>(floorf(cy - ry - 1.0f)), 0, c.height);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + rx + 1.0f)), 0, c.width);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + ry + 1.0f)), 0, c.height);
    float invRx = 1.0f / rx, invRy = 1.0f / ry;
    float minR = rx < ry ? rx : ry;
    float rIn = minR - 0.65f;
    float rInNorm2 = (rIn > 0.0f) ? (rIn / minR) * (rIn / minR) : -1.0f;
    float rOutNorm2 = ((minR + 0.65f) / minR) * ((minR + 0.65f) / minR);
    uint32_t solid = PackPremulARGB(a, rC, gC, bC);

    for (int y = y0; y < y1; ++y) {
        float ny = ((y + 0.5f) - cy) * invRy;
        float ny2 = ny * ny;
        uint32_t* row = c.pixels + static_cast<size_t>(y) * c.width;
        for (int x = x0; x < x1; ++x) {
            float nx = ((x + 0.5f) - cx) * invRx;
            float n2 = nx * nx + ny2;
            if (n2 >= rOutNorm2) continue;
            if (n2 <= rInNorm2) {
                WritePremulPx(row, x, a, solid);
            } else {
                float d = (sqrtf(n2) - 1.0f) * minR;
                if (d > 0.6f) continue;
                float cov = ClampFloat(0.6f - d, 0.0f, 1.0f);
                uint8_t pa = static_cast<uint8_t>(Div255(static_cast<uint32_t>(a) * static_cast<uint8_t>(cov * 255.0f)));
                WritePremulPx(row, x, pa, PackPremulARGB(pa, rC, gC, bC));
            }
        }
    }
}

void ChibiEngine::FillShadedEllipse(const ChibiCanvas& c, float cx, float cy, float rx, float ry, uint8_t alpha,
                                      uint8_t rT, uint8_t gT, uint8_t bT, uint8_t rB, uint8_t gB, uint8_t bB,
                                      uint8_t outR, uint8_t outG, uint8_t outB) const {
    if (rx <= 0.1f || ry <= 0.1f || alpha == 0) return;
    float minR = rx < ry ? rx : ry;
    float outlineW = ClampFloat(minR * 0.12f, 0.7f, 1.15f);
    float rxT = rx + outlineW, ryT = ry + outlineW;
    int x0 = ClampInt(static_cast<int>(floorf(cx - rxT - 1.0f)), 0, c.width);
    int y0 = ClampInt(static_cast<int>(floorf(cy - ryT - 1.0f)), 0, c.height);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + rxT + 1.0f)), 0, c.width);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + ryT + 1.0f)), 0, c.height);
    float invRx = 1.0f / rx, invRy = 1.0f / ry;
    float rInNorm = (minR - 0.6f) / minR;
    float rInNorm2 = rInNorm > 0.0f ? rInNorm * rInNorm : -1.0f;
    float rOutNorm2 = ((minR + outlineW + 0.6f) / minR) * ((minR + outlineW + 0.6f) / minR);
    uint32_t outSolid = PackPremulARGB(alpha, outR, outG, outB);

    for (int y = y0; y < y1; ++y) {
        float ny = ((y + 0.5f) - cy) * invRy;
        float ny2 = ny * ny;
        float gradT = ClampFloat(ny * 0.5f + 0.5f, 0.0f, 1.0f);
        uint8_t rR = LerpU8(rT, rB, gradT);
        uint8_t rG = LerpU8(gT, gB, gradT);
        uint8_t rBl = LerpU8(bT, bB, gradT);
        uint32_t rowSolid = PackPremulARGB(alpha, rR, rG, rBl);
        uint32_t* row = c.pixels + static_cast<size_t>(y) * c.width;

        for (int x = x0; x < x1; ++x) {
            float nx = ((x + 0.5f) - cx) * invRx;
            float n2 = nx * nx + ny2;
            if (n2 >= rOutNorm2) continue;
            if (n2 <= rInNorm2) {
                WritePremulPx(row, x, alpha, rowSolid);
            } else {
                float d = (sqrtf(n2) - 1.0f) * minR;
                if (d > outlineW + 0.55f) continue;
                if (d <= 0.0f) {
                    float rimMix = ClampFloat((d + 0.55f) / 0.85f, 0.0f, 1.0f);
                    WritePremulPx(row, x, alpha, PackPremulARGB(alpha, LerpU8(rR, outR, rimMix * 0.6f), LerpU8(rG, outG, rimMix * 0.6f), LerpU8(rBl, outB, rimMix * 0.6f)));
                } else {
                    float cov = ClampFloat((outlineW + 0.55f) - d, 0.0f, 1.0f);
                    if (cov >= 0.99f) WritePremulPx(row, x, alpha, outSolid);
                    else if (cov > 0.01f) {
                        uint8_t pa = static_cast<uint8_t>(Div255(static_cast<uint32_t>(alpha) * static_cast<uint8_t>(cov * 255.0f)));
                        WritePremulPx(row, x, pa, PackPremulARGB(pa, outR, outG, outB));
                    }
                }
            }
        }
    }
}

void ChibiEngine::DrawRingArc(const ChibiCanvas& c, float cx, float cy, float r, float halfT,
                              uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const {
    if (r <= 0.1f || a == 0) return;
    float outer = r + halfT + 0.7f;
    float inner = r - halfT - 0.7f;
    int x0 = ClampInt(static_cast<int>(floorf(cx - outer)), 0, c.width);
    int y0 = ClampInt(static_cast<int>(floorf(cy - outer)), 0, c.height);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + outer)), 0, c.width);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + outer)), 0, c.height);
    float outer2 = outer * outer;
    float inner2 = inner > 0.0f ? inner * inner : -1.0f;

    for (int y = y0; y < y1; ++y) {
        float dy = (y + 0.5f) - cy;
        float dy2 = dy * dy;
        uint32_t* row = c.pixels + static_cast<size_t>(y) * c.width;
        for (int x = x0; x < x1; ++x) {
            float dx = (x + 0.5f) - cx;
            float d2 = dx * dx + dy2;
            if (d2 >= outer2 || d2 <= inner2) continue;
            float cov = ClampFloat(halfT + 0.55f - fabsf(sqrtf(d2) - r), 0.0f, 1.0f);
            if (cov > 0.01f) {
                uint8_t pa = static_cast<uint8_t>(Div255(static_cast<uint32_t>(a) * static_cast<uint8_t>(cov * 255.0f)));
                WritePremulPx(row, x, pa, PackPremulARGB(pa, rC, gC, bC));
            }
        }
    }
}

void ChibiEngine::DrawCapsule(const ChibiCanvas& c, float x0, float y0, float x1, float y1, float halfT,
                                uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const {
    if (a == 0) return;
    float minX = (x0 < x1 ? x0 : x1) - halfT - 1.0f;
    float maxX = (x0 > x1 ? x0 : x1) + halfT + 1.0f;
    float minY = (y0 < y1 ? y0 : y1) - halfT - 1.0f;
    float maxY = (y0 > y1 ? y0 : y1) + halfT + 1.0f;
    int ix0 = ClampInt(static_cast<int>(floorf(minX)), 0, c.width);
    int iy0 = ClampInt(static_cast<int>(floorf(minY)), 0, c.height);
    int ix1 = ClampInt(static_cast<int>(ceilf(maxX)), 0, c.width);
    int iy1 = ClampInt(static_cast<int>(ceilf(maxY)), 0, c.height);
    float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    float invLen2 = len2 > 1e-5f ? (1.0f / len2) : 0.0f;
    float rOut2 = (halfT + 0.55f) * (halfT + 0.55f);
    float rIn = halfT - 0.55f;
    float rIn2 = rIn > 0.0f ? rIn * rIn : -1.0f;
    uint32_t solid = PackPremulARGB(a, rC, gC, bC);

    for (int y = iy0; y < iy1; ++y) {
        float py = y + 0.5f;
        uint32_t* row = c.pixels + static_cast<size_t>(y) * c.width;
        for (int x = ix0; x < ix1; ++x) {
            float px = x + 0.5f;
            float t = invLen2 > 0.0f ? ClampFloat(((px - x0) * dx + (py - y0) * dy) * invLen2, 0.0f, 1.0f) : 0.0f;
            float ex = px - (x0 + dx * t), ey = py - (y0 + dy * t);
            float d2 = ex * ex + ey * ey;
            if (d2 >= rOut2) continue;
            if (d2 <= rIn2) {
                WritePremulPx(row, x, a, solid);
            } else {
                float cov = ClampFloat(halfT + 0.55f - sqrtf(d2), 0.0f, 1.0f);
                if (cov > 0.01f) {
                    uint8_t pa = static_cast<uint8_t>(Div255(static_cast<uint32_t>(a) * static_cast<uint8_t>(cov * 255.0f)));
                    WritePremulPx(row, x, pa, PackPremulARGB(pa, rC, gC, bC));
                }
            }
        }
    }
}

void ChibiEngine::FillRoundRect(const ChibiCanvas& c, float x0, float y0, float x1, float y1, float rad,
                                  uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const {
    if (a == 0) return;
    int ix0 = ClampInt(static_cast<int>(floorf(x0 - 1.0f)), 0, c.width);
    int iy0 = ClampInt(static_cast<int>(floorf(y0 - 1.0f)), 0, c.height);
    int ix1 = ClampInt(static_cast<int>(ceilf(x1 + 1.0f)), 0, c.width);
    int iy1 = ClampInt(static_cast<int>(ceilf(y1 + 1.0f)), 0, c.height);
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    float hw = (x1 - x0) * 0.5f, hh = (y1 - y0) * 0.5f;
    float bhx = hw - rad > 0.0f ? hw - rad : 0.0f;
    float bhy = hh - rad > 0.0f ? hh - rad : 0.0f;
    uint32_t solid = PackPremulARGB(a, rC, gC, bC);

    for (int y = iy0; y < iy1; ++y) {
        float py = fabsf((y + 0.5f) - cy) - bhy;
        uint32_t* row = c.pixels + static_cast<size_t>(y) * c.width;
        for (int x = ix0; x < ix1; ++x) {
            float px = fabsf((x + 0.5f) - cx) - bhx;
            float d = 0.0f;
            if (px <= 0.0f || py <= 0.0f) {
                d = (px > py ? px : py) - rad;
            } else {
                d = sqrtf(px * px + py * py) - rad;
            }
            if (d > 0.55f) continue;
            if (d <= -0.55f) {
                WritePremulPx(row, x, a, solid);
            } else {
                float cov = ClampFloat(0.55f - d, 0.0f, 1.0f);
                uint8_t pa = static_cast<uint8_t>(Div255(static_cast<uint32_t>(a) * static_cast<uint8_t>(cov * 255.0f)));
                WritePremulPx(row, x, pa, PackPremulARGB(pa, rC, gC, bC));
            }
        }
    }
}

void ChibiEngine::FillTri(const ChibiCanvas& c, float x0, float y0, float x1, float y1, float x2, float y2,
                            uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const {
    if (a == 0) return;
    float minX = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
    float maxX = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
    float minY = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
    float maxY = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
    int ix0 = ClampInt(static_cast<int>(floorf(minX)), 0, c.width);
    int iy0 = ClampInt(static_cast<int>(floorf(minY)), 0, c.height);
    int ix1 = ClampInt(static_cast<int>(ceilf(maxX)), 0, c.width);
    int iy1 = ClampInt(static_cast<int>(ceilf(maxY)), 0, c.height);
    auto edge = [](float ax, float ay, float bx, float by, float px, float py) {
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
    };
    float area = edge(x0, y0, x1, y1, x2, y2);
    if (fabsf(area) < 1e-4f) return;
    float sign = area > 0.0f ? 1.0f : -1.0f;
    uint32_t col = PackPremulARGB(a, rC, gC, bC);
    for (int y = iy0; y < iy1; ++y) {
        float py = y + 0.5f;
        uint32_t* row = c.pixels + static_cast<size_t>(y) * c.width;
        for (int x = ix0; x < ix1; ++x) {
            float px = x + 0.5f;
            if (edge(x0, y0, x1, y1, px, py) * sign >= 0.0f &&
                edge(x1, y1, x2, y2, px, py) * sign >= 0.0f &&
                edge(x2, y2, x0, y0, px, py) * sign >= 0.0f) {
                WritePremulPx(row, x, a, col);
            }
        }
    }
}

void ChibiEngine::DrawEyeOverlays(const ChibiCanvas& c, float lx, float rx, float ey, float s,
                                    uint8_t alpha, bool isMaskedWhiteEyes, uint8_t ir, uint8_t ig, uint8_t ib,
                                    float blinkAmt, float lookX, float lookY) const {
    auto A = [&](uint8_t bA) -> uint8_t { return static_cast<uint8_t>(Div255(static_cast<uint32_t>(bA) * alpha)); };

    float open = ClampFloat(1.0f - blinkAmt, 0.12f, 1.0f);
    float rxEye = isMaskedWhiteEyes ? 2.45f * s : 2.35f * s;
    float ryEye = isMaskedWhiteEyes ? 1.85f * s : 2.05f * s;

    if (m_emotion == ChibiEmotion::Sleepy) {
        open *= 0.28f;
    } else if (m_emotion == ChibiEmotion::Surprised) {
        rxEye *= 1.18f;
        ryEye *= 1.28f;
    } else if (m_emotion == ChibiEmotion::Happy) {
        DrawCapsule(c, lx - 2.0f * s, ey + 0.5f * s, lx, ey - 1.2f * s, 0.65f * s, A(255), ir, ig, ib);
        DrawCapsule(c, lx, ey - 1.2f * s, lx + 2.0f * s, ey + 0.5f * s, 0.65f * s, A(255), ir, ig, ib);
        DrawCapsule(c, rx - 2.0f * s, ey + 0.5f * s, rx, ey - 1.2f * s, 0.65f * s, A(255), ir, ig, ib);
        DrawCapsule(c, rx, ey - 1.2f * s, rx + 2.0f * s, ey + 0.5f * s, 0.65f * s, A(255), ir, ig, ib);
        return;
    }

    if (open > 0.22f) {
        float ox = lookX * 0.48f, oy = lookY * 0.48f;
        if (isMaskedWhiteEyes) {
            FillEllipse(c, lx + ox * 0.6f, ey + oy * 0.6f, rxEye, ryEye * open, A(255), ir, ig, ib);
            FillEllipse(c, rx + ox * 0.6f, ey + oy * 0.6f, rxEye, ryEye * open, A(255), ir, ig, ib);
            FillCircle(c, lx - 0.55f * s + ox * 0.6f, ey - 0.4f * s + oy * 0.6f, 0.55f * s, A(220), 255, 255, 255);
            FillCircle(c, rx - 0.55f * s + ox * 0.6f, ey - 0.4f * s + oy * 0.6f, 0.55f * s, A(220), 255, 255, 255);
        } else {
            // Detailed anime/chibi eyes: white sclera + colored iris + tracking pupil + corner shine + lash
            FillEllipse(c, lx, ey, rxEye, ryEye * open, A(255), 248, 250, 255);
            FillEllipse(c, rx, ey, rxEye, ryEye * open, A(255), 248, 250, 255);
            float iR = 1.48f * s;
            FillCircle(c, lx + ox, ey + oy * 0.7f, iR, A(255), ir, ig, ib);
            FillCircle(c, rx + ox, ey + oy * 0.7f, iR, A(255), ir, ig, ib);
            FillCircle(c, lx + ox, ey + oy * 0.7f, 0.76f * s, A(255), 20, 22, 32);
            FillCircle(c, rx + ox, ey + oy * 0.7f, 0.76f * s, A(255), 20, 22, 32);
            FillCircle(c, lx - 0.65f * s + ox * 0.5f, ey - 0.65f * s + oy * 0.4f, 0.65f * s, A(255), 255, 255, 255);
            FillCircle(c, rx - 0.65f * s + ox * 0.5f, ey - 0.65f * s + oy * 0.4f, 0.65f * s, A(255), 255, 255, 255);
            DrawCapsule(c, lx - rxEye * 0.9f, ey - ryEye * open, lx + rxEye * 0.9f, ey - ryEye * open + 0.1f * s, 0.45f * s, A(220), 28, 24, 34);
            DrawCapsule(c, rx - rxEye * 0.9f, ey - ryEye * open + 0.1f * s, rx + rxEye * 0.9f, ey - ryEye * open, 0.45f * s, A(220), 28, 24, 34);
        }
    } else {
        DrawCapsule(c, lx - 1.8f * s, ey, lx + 1.8f * s, ey, 0.55f * s, A(240), ir, ig, ib);
        DrawCapsule(c, rx - 1.8f * s, ey, rx + 1.8f * s, ey, 0.55f * s, A(240), ir, ig, ib);
    }

    if (m_emotion == ChibiEmotion::Angry) {
        DrawCapsule(c, lx - 2.4f * s, ey - 2.6f * s, lx + 1.7f * s, ey - 1.0f * s, 0.72f * s, A(255), 32, 18, 22);
        DrawCapsule(c, rx + 2.4f * s, ey - 2.6f * s, rx - 1.7f * s, ey - 1.0f * s, 0.72f * s, A(255), 32, 18, 22);
    }
}

void ChibiEngine::DrawCuteMouth(const ChibiCanvas& c, float mx, float my, float s, uint8_t alpha) const {
    auto A = [&](uint8_t bA) -> uint8_t { return static_cast<uint8_t>(Div255(static_cast<uint32_t>(bA) * alpha)); };
    if (m_emotion == ChibiEmotion::Surprised) {
        FillCircle(c, mx, my + 0.3f * s, 1.15f * s, A(240), 175, 72, 78);
    } else if (m_emotion == ChibiEmotion::Happy || m_emotion == ChibiEmotion::Affection || m_emotion == ChibiEmotion::Vibing) {
        FillEllipse(c, mx, my + 0.25f * s, 1.6f * s, 1.0f * s, A(235), 185, 75, 88);
        DrawCapsule(c, mx - 1.5f * s, my - 0.1f * s, mx + 1.5f * s, my - 0.1f * s, 0.4f * s, A(240), 82, 38, 44);
    } else if (m_emotion == ChibiEmotion::Angry) {
        DrawCapsule(c, mx - 1.5f * s, my + 0.6f * s, mx, my - 0.2f * s, 0.45f * s, A(235), 68, 32, 38);
        DrawCapsule(c, mx, my - 0.2f * s, mx + 1.5f * s, my + 0.6f * s, 0.45f * s, A(235), 68, 32, 38);
    } else {
        DrawCapsule(c, mx - 1.2f * s, my, mx, my + 0.45f * s, 0.4f * s, A(210), 115, 62, 62);
        DrawCapsule(c, mx, my + 0.45f * s, mx + 1.2f * s, my, 0.4f * s, A(210), 115, 62, 62);
    }
}

void ChibiEngine::DrawHands(const ChibiCanvas& c, ChibiType type, float cx, float by, float s,
                            uint8_t alpha, float beat, float walkPhase) const {
    auto A = [&](uint8_t bA) -> uint8_t { return static_cast<uint8_t>(Div255(static_cast<uint32_t>(bA) * alpha)); };
    uint8_t rH = 225, gH = 230, bH = 240;
    uint8_t cR = 40, cG = 44, cB = 56;
    switch (type) {
    case ChibiType::SpiderMan:  rH = 226; gH = 34;  bH = 44;  cR = 26;  cG = 78;  cB = 185; break;
    case ChibiType::Deadpool:   rH = 205; gH = 30;  bH = 38;  cR = 32;  cG = 34;  cB = 42;  break;
    case ChibiType::MoonKnight: rH = 242; gH = 246; bH = 255; cR = 175; cG = 190; cB = 212; break;
    case ChibiType::Homelander: rH = 246; gH = 205; bH = 176; cR = 242; cG = 192; cB = 44;  break;
    case ChibiType::Scorpion:   rH = 240; gH = 174; bH = 24;  cR = 32;  cG = 32;  cB = 40;  break;
    case ChibiType::SubZero:    rH = 34;  gH = 132; bH = 236; cR = 128; cG = 232; cB = 255; break;
    case ChibiType::Omen:       rH = 74;  gH = 82;  bH = 128; cR = 92;  cG = 228; cB = 255; break;
    case ChibiType::Gekko:      rH = 224; gH = 174; bH = 140; cR = 52;  cG = 210; cB = 165; break;
    case ChibiType::Batman:     rH = 36;  gH = 38;  bH = 48;  cR = 242; cG = 196; cB = 44;  break;
    case ChibiType::IronMan:    rH = 214; gH = 34;  bH = 42;  cR = 246; cG = 198; cB = 48;  break;
    case ChibiType::Venom:      rH = 24;  gH = 26;  bH = 36;  cR = 225; cG = 232; cB = 248; break;
    case ChibiType::Gojo:       rH = 250; gH = 220; bH = 198; cR = 30;  cG = 36;  cB = 62;  break;
    case ChibiType::Naruto:     rH = 250; gH = 214; bH = 180; cR = 245; cG = 122; cB = 26;  break;
    case ChibiType::Jett:       rH = 246; gH = 212; bH = 186; cR = 115; cG = 188; cB = 242; break;
    case ChibiType::NoobSaibot: rH = 28;  gH = 28;  bH = 38;  cR = 132; cG = 72;  cB = 232; break;
    case ChibiType::Pikachu:    rH = 255; gH = 214; bH = 42;  cR = 224; cG = 172; cB = 24;  break;
    case ChibiType::Claude:     rH = 232; gH = 134; bH = 98;  cR = 48;  cG = 52;  cB = 74;  break;
    case ChibiType::Gpt:        rH = 240; gH = 248; bH = 246; cR = 16;  cG = 163; cB = 127; break;
    case ChibiType::Gemini:     rH = 238; gH = 244; bH = 255; cR = 108; cG = 128; cB = 238; break;
    default: break;
    }

    float armSwing = sinf(walkPhase) * 2.2f * s + sinf(m_animTime * 4.5f) * (0.4f * s + beat * 1.8f * s);
    float raiseL = (m_emotion == ChibiEmotion::Happy || m_pokeTimer > 0.25f) ? -3.2f * s : 0.0f;
    float raiseR = (m_emotion == ChibiEmotion::Happy) ? -3.2f * s : (m_pokeTimer > 0.25f ? -1.4f * s : 0.0f);
    float lx = cx - 7.8f * s, ly = by + 1.4f * s + armSwing + raiseL;
    float rx = cx + 7.8f * s, ry = by + 1.4f * s - armSwing + raiseR;

    DrawCapsule(c, cx - 5.2f * s, by - 0.6f * s, lx, ly, 1.45f * s, A(250), cR, cG, cB);
    DrawCapsule(c, cx + 5.2f * s, by - 0.6f * s, rx, ry, 1.45f * s, A(250), cR, cG, cB);
    FillShadedSphere(c, lx, ly, 1.85f * s, A(255), rH, gH, bH,
                     static_cast<uint8_t>(rH * 0.78f), static_cast<uint8_t>(gH * 0.78f), static_cast<uint8_t>(bH * 0.78f));
    FillShadedSphere(c, rx, ry, 1.85f * s, A(255), rH, gH, bH,
                     static_cast<uint8_t>(rH * 0.78f), static_cast<uint8_t>(gH * 0.78f), static_cast<uint8_t>(bH * 0.78f));
}

void ChibiEngine::DrawEmotionProps(const ChibiCanvas& c, ChibiType type, float cx, float hy, float s, uint8_t alpha) const {
    auto A = [&](uint8_t bA) -> uint8_t { return static_cast<uint8_t>(Div255(static_cast<uint32_t>(bA) * alpha)); };

    if (m_emotion == ChibiEmotion::Affection) {
        FillEllipse(c, cx - 5.2f * s, hy + 3.2f * s, 2.0f * s, 1.1f * s, A(145), 255, 108, 145);
        FillEllipse(c, cx + 5.2f * s, hy + 3.2f * s, 2.0f * s, 1.1f * s, A(145), 255, 108, 145);
        float floatY = hy - 11.2f * s - fabsf(sinf(m_animTime * 3.5f)) * 2.2f * s;
        float hx = cx + 8.5f * s;
        FillCircle(c, hx - 1.2f * s, floatY, 1.4f * s, A(245), 255, 92, 148);
        FillCircle(c, hx + 1.2f * s, floatY, 1.4f * s, A(245), 255, 92, 148);
        FillTri(c, hx - 2.5f * s, floatY + 0.4f * s, hx + 2.5f * s, floatY + 0.4f * s, hx, floatY + 3.2f * s, A(245), 255, 92, 148);
    } else if (m_emotion == ChibiEmotion::Vibing) {
        // Floating music note spark synchronized to song rhythm
        float bounce = fabsf(sinf(m_animTime * 5.2f)) * 2.6f * s;
        float nx = cx - 9.8f * s, ny = hy - 7.8f * s - bounce;
        DrawCapsule(c, nx + 1.2f * s, ny - 3.0f * s, nx + 1.2f * s, ny + 0.6f * s, 0.55f * s, A(235), 110, 236, 255);
        DrawCapsule(c, nx + 1.2f * s, ny - 3.0f * s, nx + 3.2f * s, ny - 2.0f * s, 0.55f * s, A(235), 110, 236, 255);
        FillCircle(c, nx + 0.4f * s, ny + 0.8f * s, 1.25f * s, A(245), 130, 240, 255);
    } else if (m_emotion == ChibiEmotion::Surprised) {
        float sx = cx + 10.5f * s, sy = hy - 9.5f * s;
        DrawCapsule(c, sx, sy - 4.0f * s, sx, sy - 1.0f * s, 0.85f * s, A(250), 255, 224, 72);
        FillCircle(c, sx, sy + 1.2f * s, 0.9f * s, A(250), 255, 224, 72);
    } else if (m_emotion == ChibiEmotion::Sleepy) {
        float t = fmodf(m_animTime * 0.9f, 1.0f);
        float zx = cx + 9.0f * s + t * 3.0f * s;
        float zy = hy - 7.0f * s - t * 6.5f * s;
        uint8_t za = A(static_cast<uint8_t>(220.0f * (1.0f - t)));
        DrawCapsule(c, zx - 1.5f * s, zy - 1.5f * s, zx + 1.5f * s, zy - 1.5f * s, 0.55f * s, za, 195, 225, 255);
        DrawCapsule(c, zx + 1.5f * s, zy - 1.5f * s, zx - 1.5f * s, zy + 1.5f * s, 0.55f * s, za, 195, 225, 255);
        DrawCapsule(c, zx - 1.5f * s, zy + 1.5f * s, zx + 1.5f * s, zy + 1.5f * s, 0.55f * s, za, 195, 225, 255);
    } else if (m_emotion == ChibiEmotion::Angry) {
        if (type == ChibiType::Homelander) {
            FillCircle(c, cx - 3.6f * s, hy + 0.2f * s, 3.8f * s, A(145), 255, 42, 42);
            FillCircle(c, cx + 3.6f * s, hy + 0.2f * s, 3.8f * s, A(145), 255, 42, 42);
        } else if (type == ChibiType::Scorpion) {
            FillCircle(c, cx - 10.0f * s, hy + 2.0f * s, 2.3f * s, A(185), 255, 130, 30);
            FillCircle(c, cx + 10.0f * s, hy + 1.0f * s, 2.1f * s, A(185), 255, 180, 40);
        } else if (type == ChibiType::SubZero) {
            FillCircle(c, cx - 10.0f * s, hy + 2.0f * s, 2.3f * s, A(175), 120, 230, 255);
            FillCircle(c, cx + 10.0f * s, hy + 1.0f * s, 2.1f * s, A(175), 150, 240, 255);
        } else if (type == ChibiType::Pikachu) {
            FillCircle(c, cx - 7.8f * s, hy + 2.6f * s, 2.4f * s, A(185), 255, 228, 52);
            FillCircle(c, cx + 7.8f * s, hy + 2.6f * s, 2.4f * s, A(185), 255, 228, 52);
        } else {
            // Classic anime cross-vein anger mark
            float vx = cx + 8.6f * s, vy = hy - 7.5f * s;
            DrawCapsule(c, vx - 1.5f * s, vy - 1.5f * s, vx - 0.5f * s, vy - 0.3f * s, 0.45f * s, A(235), 255, 86, 98);
            DrawCapsule(c, vx + 1.5f * s, vy + 1.5f * s, vx + 0.5f * s, vy + 0.3f * s, 0.45f * s, A(235), 255, 86, 98);
            DrawCapsule(c, vx + 1.5f * s, vy - 1.5f * s, vx + 0.5f * s, vy - 0.3f * s, 0.45f * s, A(235), 255, 86, 98);
            DrawCapsule(c, vx - 1.5f * s, vy + 1.5f * s, vx - 0.5f * s, vy + 0.3f * s, 0.45f * s, A(235), 255, 86, 98);
        }
    }

    if (m_idleSec >= 18.0f) {
        float cyc = fmodf(m_idleActionPhase, 5.0f);
        if (cyc > 2.2f) {
            float p = (cyc - 2.2f) / 2.8f;
            if (type == ChibiType::Homelander) {
                float len = 10.0f * s * sinf(p * 3.14159f);
                DrawCapsule(c, cx - 3.5f * s, hy + 0.3f * s, cx - 9.0f * s - len * 0.4f, hy + 5.0f * s + len, 0.9f * s, A(220), 255, 45, 45);
                DrawCapsule(c, cx + 3.5f * s, hy + 0.3f * s, cx - 3.0f * s - len * 0.4f, hy + 5.0f * s + len, 0.9f * s, A(220), 255, 45, 45);
            } else if (type == ChibiType::SpiderMan) {
                DrawCapsule(c, cx - 5.0f * s, hy + 8.0f * s, cx - 13.0f * s, hy + 2.0f * s, 0.55f * s, A(210), 245, 248, 255);
            } else if (type == ChibiType::MoonKnight) {
                float ang = p * 9.4f;
                FillCircle(c, cx - 11.0f * s + cosf(ang) * 2.0f * s, hy + 2.0f * s + sinf(ang) * 2.0f * s, 2.0f * s, A(220), 175, 240, 255);
            } else if (type == ChibiType::SubZero) {
                FillCircle(c, cx - 11.0f * s, hy + 4.0f * s, 2.6f * s * sinf(p * 3.14159f), A(210), 130, 232, 255);
            } else if (type == ChibiType::Scorpion) {
                FillCircle(c, cx - 11.0f * s, hy + 4.0f * s, 2.8f * s * sinf(p * 3.14159f), A(220), 255, 145, 25);
            } else if (type == ChibiType::Pikachu) {
                FillCircle(c, cx - 11.0f * s, hy + 3.5f * s, 2.5f * s * sinf(p * 3.14159f), A(225), 255, 232, 62);
            } else if (type == ChibiType::Gojo) {
                DrawRingArc(c, cx - 10.5f * s, hy + 2.5f * s, 3.0f * s * sinf(p * 3.14159f), 0.7f * s, A(225), 175, 92, 255);
            }
        }
    }
}

void ChibiEngine::DrawActionSignature(const ChibiCanvas& c, ChibiType type, float cx, float hy,
                                      float s, uint8_t alpha, bool toLeft) const {
    auto A = [&](uint8_t bA) -> uint8_t { return static_cast<uint8_t>(Div255(static_cast<uint32_t>(bA) * alpha)); };
    float dir = toLeft ? -1.0f : 1.0f;
    float p = ClampFloat(m_pokeTimer / 1.15f, 0.0f, 1.0f);
    if (p <= 0.02f) return;
    float pulse = sinf(p * 3.14159265f);

    switch (type) {
    case ChibiType::SpiderMan:
        DrawCapsule(c, cx + dir * 4.5f * s, hy + 7.5f * s, cx + dir * 13.5f * s, hy + 2.5f * s, 0.65f * s, A(235), 245, 250, 255);
        DrawRingArc(c, cx + dir * 13.5f * s, hy + 2.5f * s, 2.5f * s * pulse, 0.45f * s, A(225), 220, 240, 255);
        break;
    case ChibiType::Deadpool:
        DrawCapsule(c, cx - 9.0f * s, hy + 9.0f * s, cx + dir * 12.5f * s, hy + 1.0f * s, 0.85f * s, A(235), 225, 232, 245);
        FillCircle(c, cx + dir * 12.5f * s, hy + 1.0f * s, 1.8f * s * pulse, A(235), 255, 198, 92);
        break;
    case ChibiType::MoonKnight:
        DrawRingArc(c, cx + dir * 10.5f * s, hy + 2.0f * s, 3.2f * s, 0.85f * s, A(235), 200, 245, 255);
        FillCircle(c, cx + dir * 11.7f * s, hy + 2.0f * s, 2.2f * s, A(235), 22, 26, 40);
        break;
    case ChibiType::Homelander:
        DrawCapsule(c, cx - 3.6f * s, hy + 0.4f * s, cx + dir * 13.5f * s, hy + 5.8f * s, 1.0f * s, A(240), 255, 45, 45);
        DrawCapsule(c, cx + 3.6f * s, hy + 0.4f * s, cx + dir * 11.5f * s, hy + 6.4f * s, 1.0f * s, A(240), 255, 120, 90);
        break;
    case ChibiType::Scorpion:
        DrawCapsule(c, cx + dir * 4.5f * s, hy + 7.5f * s, cx + dir * 13.5f * s, hy + 3.0f * s, 0.65f * s, A(230), 255, 182, 42);
        FillCircle(c, cx + dir * 13.5f * s, hy + 3.0f * s, 3.0f * s * pulse, A(235), 255, 120, 25);
        break;
    case ChibiType::SubZero:
        FillTri(c, cx + dir * 7.0f * s, hy + 5.5f * s, cx + dir * 7.0f * s, hy + 1.5f * s,
                cx + dir * 14.5f * s, hy + 3.5f * s, A(235), 140, 238, 255);
        break;
    case ChibiType::Omen:
        FillCircle(c, cx + dir * 10.5f * s, hy + 3.5f * s, 4.0f * s * pulse, A(170), 42, 48, 92);
        DrawRingArc(c, cx + dir * 10.5f * s, hy + 3.5f * s, 3.6f * s * pulse, 0.65f * s, A(220), 95, 226, 255);
        break;
    case ChibiType::Gekko:
        FillCircle(c, cx + dir * 11.0f * s, hy + 3.5f * s, 3.2f * s * pulse, A(220), 178, 248, 52);
        break;
    case ChibiType::Batman:
        FillTri(c, cx + dir * 8.5f * s, hy + 2.0f * s, cx + dir * 13.8f * s, hy + 0.5f * s, cx + dir * 11.5f * s, hy + 4.8f * s, A(245), 28, 30, 38);
        DrawCapsule(c, cx + dir * 10.5f * s, hy + 2.6f * s, cx + dir * 13.2f * s, hy + 1.2f * s, 0.5f * s, A(240), 245, 200, 48);
        break;
    case ChibiType::IronMan:
        DrawCapsule(c, cx + dir * 4.5f * s, hy + 7.8f * s, cx + dir * 13.5f * s, hy + 5.0f * s, 1.35f * s, A(240), 95, 235, 255);
        FillCircle(c, cx + dir * 13.5f * s, hy + 5.0f * s, 2.7f * s * pulse, A(245), 230, 250, 255);
        break;
    case ChibiType::Venom:
        DrawCapsule(c, cx + dir * 4.0f * s, hy + 8.0f * s, cx + dir * 13.5f * s, hy + 2.5f * s, 1.25f * s, A(240), 24, 24, 34);
        DrawCapsule(c, cx + dir * 9.5f * s, hy + 4.5f * s, cx + dir * 13.0f * s, hy + 6.5f * s, 0.8f * s, A(240), 24, 24, 34);
        break;
    case ChibiType::Gojo:
        FillCircle(c, cx + dir * 11.5f * s, hy + 2.5f * s, 4.4f * s * pulse, A(175), 178, 72, 255);
        DrawRingArc(c, cx + dir * 11.5f * s, hy + 2.5f * s, 3.6f * s * pulse, 0.6f * s, A(235), 235, 242, 255);
        break;
    case ChibiType::Naruto:
        FillCircle(c, cx + dir * 11.0f * s, hy + 3.5f * s, 3.5f * s * pulse, A(225), 98, 226, 255);
        DrawRingArc(c, cx + dir * 11.0f * s, hy + 3.5f * s, 2.8f * s * pulse, 0.55f * s, A(245), 232, 250, 255);
        break;
    case ChibiType::Jett:
        DrawCapsule(c, cx + dir * 5.0f * s, hy + 7.5f * s, cx + dir * 13.8f * s, hy + 2.5f * s, 0.7f * s, A(235), 185, 242, 255);
        FillTri(c, cx + dir * 11.5f * s, hy + 3.5f * s, cx + dir * 14.5f * s, hy + 2.2f * s, cx + dir * 12.2f * s, hy + 4.6f * s, A(245), 245, 250, 255);
        break;
    case ChibiType::NoobSaibot:
        FillShadedSphere(c, cx + dir * 11.2f * s, hy + 3.2f * s, 4.2f * s * pulse, A(200), 54, 34, 88, 16, 16, 24);
        FillCircle(c, cx + dir * 10.2f * s, hy + 2.8f * s, 0.75f * s, A(230), 192, 138, 255);
        FillCircle(c, cx + dir * 12.2f * s, hy + 2.8f * s, 0.75f * s, A(230), 192, 138, 255);
        break;
    case ChibiType::Pikachu:
        DrawCapsule(c, cx + dir * 5.5f * s, hy + 2.6f * s, cx + dir * 10.5f * s, hy + 0.5f * s, 0.65f * s, A(245), 255, 232, 54);
        DrawCapsule(c, cx + dir * 10.5f * s, hy + 0.5f * s, cx + dir * 13.5f * s, hy + 3.2f * s, 0.65f * s, A(245), 255, 232, 54);
        FillCircle(c, cx + dir * 13.5f * s, hy + 3.2f * s, 1.8f * s * pulse, A(240), 255, 246, 150);
        break;
    case ChibiType::Claude: {
        float sx = cx + dir * 11.5f * s, sy = hy + 1.8f * s;
        for (int i = 0; i < 8; ++i) {
            float a = i * 0.785398f + m_animTime * 3.0f;
            DrawCapsule(c, sx, sy, sx + cosf(a) * 4.2f * s * pulse, sy + sinf(a) * 4.2f * s * pulse, 0.65f * s, A(245), 255, 158, 102);
        }
        break;
    }
    case ChibiType::Gpt:
        DrawRingArc(c, cx + dir * 11.2f * s, hy + 2.5f * s, 4.2f * s * pulse, 0.7f * s, A(240), 24, 212, 162);
        FillCircle(c, cx + dir * 11.2f * s, hy + 2.5f * s, 1.8f * s * pulse, A(235), 156, 255, 224);
        break;
    case ChibiType::Gemini: {
        float sx = cx + dir * 11.6f * s, sy = hy + 2.2f * s, r = 4.6f * s * pulse;
        FillTri(c, sx, sy - r, sx - r * 0.3f, sy, sx + r * 0.3f, sy, A(245), 116, 188, 255);
        FillTri(c, sx, sy + r, sx - r * 0.3f, sy, sx + r * 0.3f, sy, A(245), 232, 128, 255);
        FillTri(c, sx - r, sy, sx, sy - r * 0.3f, sx, sy + r * 0.3f, A(245), 162, 134, 255);
        FillTri(c, sx + r, sy, sx, sy - r * 0.3f, sx, sy + r * 0.3f, A(245), 255, 148, 178);
        break;
    }
    }
}

int ChibiEngine::PreloadAllSprites() const {
    int count = 0;
    for (int i = 0; i < kChibiCount; ++i) {
        if (EnsureChibiSprite(i) != nullptr) ++count;
    }
    return count;
}

int ChibiEngine::LoadedSpriteCount() const {
    int count = 0;
    for (int i = 0; i < kChibiCount; ++i) {
        if (g_chibiSprites[i].ok) ++count;
    }
    return count;
}

const uint32_t* ChibiEngine::GetSpritePixels(ChibiType type, int* outSize) {
    if (outSize) *outSize = kSpriteSize;
    return EnsureChibiSprite(static_cast<int>(type));
}

void ChibiEngine::ReleaseSharedSprites() {
    for (int i = 0; i < kChibiCount; ++i) {
        delete[] g_chibiSprites[i].premul;
        g_chibiSprites[i].premul = nullptr;
        g_chibiSprites[i].ok = false;
        g_chibiSprites[i].tried = false;
    }
}

void ChibiEngine::BlitSprite(const ChibiCanvas& c, int chibiIdx, float cx, float cy,
                             float drawW, float drawH, uint8_t alpha, bool flipX, float tiltRad) const {
    if (!c.pixels || alpha < 8 || drawW < 2.0f || drawH < 2.0f) return;
    const uint32_t* src = EnsureChibiSprite(chibiIdx);
    if (!src) return;

    float cosT = cosf(tiltRad);
    float sinT = sinf(tiltRad);
    float halfW = drawW * 0.5f;
    float halfH = drawH * 0.5f;
    float boundR = sqrtf(halfW * halfW + halfH * halfH) + 2.0f;

    int x0 = ClampInt(static_cast<int>(floorf(cx - boundR)), 0, c.width - 1);
    int x1 = ClampInt(static_cast<int>(ceilf(cx + boundR)), 0, c.width - 1);
    int y0 = ClampInt(static_cast<int>(floorf(cy - boundR)), 0, c.height - 1);
    int y1 = ClampInt(static_cast<int>(ceilf(cy + boundR)), 0, c.height - 1);

    float invW = static_cast<float>(kSpriteSize - 1) / drawW;
    float invH = static_cast<float>(kSpriteSize - 1) / drawH;

    for (int y = y0; y <= y1; ++y) {
        float dy = static_cast<float>(y) + 0.5f - cy;
        uint32_t* row = c.pixels + y * c.width;
        for (int x = x0; x <= x1; ++x) {
            float dx = static_cast<float>(x) + 0.5f - cx;
            // Inverse rotate into sprite local space
            float lx = dx * cosT + dy * sinT;
            float ly = -dx * sinT + dy * cosT;
            if (fabsf(lx) > halfW || fabsf(ly) > halfH) continue;

            float u = (flipX ? (halfW - lx) : (lx + halfW)) * invW;
            float v = (ly + halfH) * invH;
            int ix = static_cast<int>(u);
            int iy = static_cast<int>(v);
            if (ix < 0 || ix >= kSpriteSize - 1 || iy < 0 || iy >= kSpriteSize - 1) continue;
            float fx = u - ix;
            float fy = v - iy;

            const uint32_t* p00 = src + iy * kSpriteSize + ix;
            uint32_t c00 = p00[0];
            uint32_t c10 = p00[1];
            uint32_t c01 = p00[kSpriteSize];
            uint32_t c11 = p00[kSpriteSize + 1];
            if ((c00 | c10 | c01 | c11) == 0) continue;

            float w00 = (1.0f - fx) * (1.0f - fy);
            float w10 = fx * (1.0f - fy);
            float w01 = (1.0f - fx) * fy;
            float w11 = fx * fy;

            auto samp = [&](int shift) -> float {
                return static_cast<float>((c00 >> shift) & 0xFFu) * w00 +
                       static_cast<float>((c10 >> shift) & 0xFFu) * w10 +
                       static_cast<float>((c01 >> shift) & 0xFFu) * w01 +
                       static_cast<float>((c11 >> shift) & 0xFFu) * w11;
            };
            float saF = samp(24);
            if (saF < 1.5f) continue;

            float scA = static_cast<float>(alpha) * (1.0f / 255.0f);
            uint32_t sa = static_cast<uint32_t>(saF * scA + 0.5f);
            if (sa == 0) continue;
            uint32_t sr = static_cast<uint32_t>(samp(16) * scA + 0.5f);
            uint32_t sg = static_cast<uint32_t>(samp(8)  * scA + 0.5f);
            uint32_t sb = static_cast<uint32_t>(samp(0)  * scA + 0.5f);
            if (sa > 255) sa = 255;
            if (sr > sa) sr = sa;
            if (sg > sa) sg = sa;
            if (sb > sa) sb = sa;
            uint32_t premul = (sa << 24) | (sr << 16) | (sg << 8) | sb;
            WritePremulPx(row, x, static_cast<uint8_t>(sa), premul);
        }
    }
}

void ChibiEngine::DrawHugging(const ChibiCanvas& canvas, ChibiType type, float cx, float cy,
                              float scale, uint8_t alpha, float phase) const {
    if (alpha < 8 || !canvas.pixels) return;
    float s = scale;
    float hugBob = sinf(phase * 5.2f) * 1.4f * s;
    float hugSquash = 1.0f + sinf(phase * 5.2f) * 0.045f;
    float tilt = sinf(phase * 2.8f) * 0.14f - 0.10f; // cute leaning cling toward cursor tip!

    int idx = static_cast<int>(type);
    float drawH = 31.0f * s * hugSquash;
    float drawW = 31.0f * s / hugSquash;
    if (EnsureChibiSprite(idx) != nullptr) {
        BlitSprite(canvas, idx, cx, cy + hugBob, drawW, drawH, alpha, false, tilt);
    } else {
        Draw(canvas, type, cx, cy + hugBob, s, alpha, -1.0f * s, 0.0f, 0.0f, false);
    }

    // Adorable floating pink hearts while hugging the cursor!
    auto Af = [&](uint8_t bA) -> uint8_t { return static_cast<uint8_t>(Div255(static_cast<uint32_t>(bA) * alpha)); };
    for (int k = 0; k < 2; ++k) {
        float t = fmodf(phase * 0.72f + k * 0.5f, 1.0f);
        float hx = cx + (k == 0 ? -9.0f : 9.0f) * s + sinf(t * 6.28f + k) * 2.5f * s;
        float hy = cy - 9.0f * s - t * 14.0f * s;
        uint8_t ha = Af(static_cast<uint8_t>(235.0f * (1.0f - t) * ClampFloat(t * 5.0f, 0.0f, 1.0f)));
        float hr = (1.7f + 0.6f * (1.0f - t)) * s;
        FillCircle(canvas, hx - hr * 0.55f, hy, hr * 0.65f, ha, 255, 118, 168);
        FillCircle(canvas, hx + hr * 0.55f, hy, hr * 0.65f, ha, 255, 118, 168);
        FillTri(canvas, hx - hr * 1.15f, hy + hr * 0.15f, hx + hr * 1.15f, hy + hr * 0.15f, hx, hy + hr * 1.45f, ha, 255, 118, 168);
    }
}

void ChibiEngine::Draw(const ChibiCanvas& canvas, ChibiType type, float cx, float cy,
                       float scale, uint8_t alpha, float lookX, float lookY, float audioBass,
                       bool perchedLegs, float walkPhase, float walkDir) const {
    if (alpha < 8 || !canvas.pixels) return;
    auto A = [&](uint8_t bA) -> uint8_t { return static_cast<uint8_t>(Div255(static_cast<uint32_t>(bA) * alpha)); };

    float s = scale;
    float walkBounce = fabsf(sinf(walkPhase)) * 1.35f * s;
    float bobY = sinf(m_animTime * 2.7f) * 0.85f * s - walkBounce;
    float beat = (m_emotion == ChibiEmotion::Vibing) ? audioBass : 0.0f;
    float dodgeY = 0.0f, dodgeX = 0.0f;
    if (m_dodgeTimer > 0.0f) {
        float dp = ClampFloat(m_dodgeTimer / 0.85f, 0.0f, 1.0f);
        float arc = sinf(dp * 3.14159265f);
        if (type == ChibiType::Omen || type == ChibiType::NoobSaibot) {
            dodgeX = (dp > 0.35f && dp < 0.75f) ? 4.8f * s : 0.0f;
        } else {
            dodgeY = -4.2f * s * arc;
        }
    }

    float omenOffsetX = dodgeX;
    if (type == ChibiType::Omen && m_idleSec >= 18.0f) {
        float cyc = fmodf(m_idleActionPhase, 5.0f);
        if (cyc > 2.5f && cyc < 3.7f) omenOffsetX += sinf((cyc - 2.5f) * 5.2f) * 3.5f * s;
    }
    cx += omenOffsetX;
    cy += dodgeY;
    float hy = cy - 1.5f * s + bobY - beat * 1.5f * s;

    // Primary high-detail studio chibi sprite rendering (WIC-decoded 128x128 RGBA PNG!)
    int spIdx = static_cast<int>(type);
    if (EnsureChibiSprite(spIdx) != nullptr) {
        float breathe = 1.0f + sinf(m_animTime * 2.7f) * 0.025f + beat * 0.07f;
        float pokeSq = (m_pokeTimer > 0.0f) ? (1.0f + sinf(m_pokeTimer * 26.0f) * 0.08f * ClampFloat(m_pokeTimer / 0.55f, 0.0f, 1.0f)) : 1.0f;
        float baseSz = perchedLegs ? 32.0f * s : 28.5f * s;
        float drawW = baseSz / (breathe * pokeSq);
        float drawH = baseSz * breathe * pokeSq;
        float tilt = sinf(m_animTime * 1.9f) * 0.035f;
        if (fabsf(walkDir) > 0.01f) tilt += sinf(walkPhase) * 0.09f * (walkDir > 0.0f ? 1.0f : -1.0f);
        if (m_emotion == ChibiEmotion::Vibing) tilt += sinf(m_animTime * 6.5f) * 0.08f * (0.4f + beat);
        if (m_emotion == ChibiEmotion::Sleepy) tilt += 0.12f;
        if (m_emotion == ChibiEmotion::Angry) tilt += sinf(m_animTime * 22.0f) * 0.04f;
        bool flipX = (walkDir < -0.1f) || (fabsf(walkDir) <= 0.01f && lookX < -1.4f * s);
        float drawCy = cy + (perchedLegs ? 0.5f * s : 2.2f * s) + bobY - beat * 1.2f * s;

        BlitSprite(canvas, spIdx, cx, drawCy, drawW, drawH, alpha, flipX, tilt);
        DrawEmotionProps(canvas, type, cx, hy - 1.5f * s, s, alpha);
        if (m_pokeTimer > 0.02f || m_dodgeTimer > 0.15f) {
            DrawActionSignature(canvas, type, cx, hy, s, alpha, true);
        }

        // Friendship Lv 2..5 badges & accessories cleanly positioned around sprite!
        int fLvl = FriendshipLevelFromXp(m_friendshipXp);
        if (fLvl >= 2) {
            auto Af = [&](uint8_t bA) -> uint8_t { return static_cast<uint8_t>(Div255(static_cast<uint32_t>(bA) * alpha)); };
            if (fLvl >= 3) {
                float sx = cx + 10.5f * s + sinf(m_animTime * 2.4f) * 1.1f * s;
                float sy = drawCy - 8.5f * s + cosf(m_animTime * 3.1f) * 1.4f * s;
                FillCircle(canvas, sx, sy, 1.55f * s, Af(240), 255, 224, 96);
                FillCircle(canvas, sx, sy, 2.7f * s, Af(76), 255, 232, 128);
            }
            if (fLvl >= 4) {
                float cyTop = drawCy - drawH * 0.44f;
                FillRoundRect(canvas, cx - 3.8f * s, cyTop - 1.5f * s, cx + 3.8f * s, cyTop + 0.5f * s, 0.5f * s, Af(245), 255, 206, 62);
                FillTri(canvas, cx - 3.8f * s, cyTop - 1.3f * s, cx - 1.8f * s, cyTop - 4.0f * s, cx - 0.5f * s, cyTop - 1.3f * s, Af(245), 255, 220, 92);
                FillTri(canvas, cx - 1.2f * s, cyTop - 1.3f * s, cx, cyTop - 4.6f * s, cx + 1.2f * s, cyTop - 1.3f * s, Af(250), 255, 232, 118);
                FillTri(canvas, cx + 0.5f * s, cyTop - 1.3f * s, cx + 1.8f * s, cyTop - 4.0f * s, cx + 3.8f * s, cyTop - 1.3f * s, Af(245), 255, 220, 92);
            }
            if (fLvl >= 5) {
                for (int k = 0; k < 3; ++k) {
                    float ph = m_animTime * 2.8f + k * 2.094f;
                    float hx = cx + cosf(ph) * 12.2f * s;
                    float hyS = drawCy - 1.0f * s + sinf(ph) * 7.2f * s;
                    uint8_t rr = static_cast<uint8_t>(160 + 95 * cosf(ph));
                    uint8_t gg = static_cast<uint8_t>(160 + 95 * cosf(ph + 2.094f));
                    uint8_t bb = static_cast<uint8_t>(160 + 95 * cosf(ph + 4.188f));
                    FillCircle(canvas, hx, hyS, 1.35f * s, Af(235), rr, gg, bb);
                }
            }
        }
        return;
    }

    float bodyY = cy + 9.6f * s - beat * 0.5f * s;
    if (fabsf(walkDir) > 0.01f) {
        lookX = walkDir * 1.25f * s;
    }

    // Dangling / patrolling legs & boots when perched on an open window top edge!
    if (perchedLegs) {
        float legSwing = (fabsf(walkPhase) > 0.01f ? sinf(walkPhase) * 2.8f : sinf(m_animTime * 3.6f) * 1.6f) * s;
        uint8_t bootR = 26, bootG = 30, bootB = 42;
        if (type == ChibiType::SpiderMan || type == ChibiType::Deadpool) { bootR = 198; bootG = 28; bootB = 38; }
        else if (type == ChibiType::MoonKnight) { bootR = 225; bootG = 234; bootB = 248; }
        else if (type == ChibiType::Homelander || type == ChibiType::IronMan) { bootR = 212; bootG = 40; bootB = 48; }
        else if (type == ChibiType::Scorpion)   { bootR = 218; bootG = 162; bootB = 24; }
        else if (type == ChibiType::SubZero)    { bootR = 32;  bootG = 122; bootB = 228; }
        else if (type == ChibiType::Gekko)      { bootR = 162; bootG = 226; bootB = 52; }
        else if (type == ChibiType::Batman)     { bootR = 36;  bootG = 38;  bootB = 46; }
        else if (type == ChibiType::Venom)      { bootR = 18;  bootG = 20;  bootB = 26; }
        else if (type == ChibiType::Gojo)       { bootR = 32;  bootG = 38;  bootB = 64; }
        else if (type == ChibiType::Naruto)     { bootR = 245; bootG = 124; bootB = 28; }
        else if (type == ChibiType::Jett)       { bootR = 135; bootG = 208; bootB = 248; }
        else if (type == ChibiType::NoobSaibot) { bootR = 20;  bootG = 18;  bootB = 28; }
        else if (type == ChibiType::Pikachu)    { bootR = 248; bootG = 204; bootB = 36; }
        else if (type == ChibiType::Claude)     { bootR = 217; bootG = 119; bootB = 87; }
        else if (type == ChibiType::Gpt)        { bootR = 16;  bootG = 163; bootB = 127; }
        else if (type == ChibiType::Gemini)     { bootR = 116; bootG = 118; bootB = 234; }

        DrawCapsule(canvas, cx - 3.2f * s, cy + 11.8f * s, cx - 3.4f * s + legSwing, cy + 17.5f * s, 1.85f * s, A(250), bootR, bootG, bootB);
        DrawCapsule(canvas, cx + 3.2f * s, cy + 11.8f * s, cx + 3.4f * s - legSwing, cy + 17.5f * s, 1.85f * s, A(250), bootR, bootG, bootB);
        FillCircle(canvas, cx - 3.4f * s + legSwing, cy + 17.6f * s, 1.9f * s, A(250), static_cast<uint8_t>(bootR * 0.72f), static_cast<uint8_t>(bootG * 0.72f), static_cast<uint8_t>(bootB * 0.72f));
        FillCircle(canvas, cx + 3.4f * s - legSwing, cy + 17.6f * s, 1.9f * s, A(250), static_cast<uint8_t>(bootR * 0.72f), static_cast<uint8_t>(bootG * 0.72f), static_cast<uint8_t>(bootB * 0.72f));
    }

    float blinkAmt = 0.0f;
    if (m_blinkTimer > 0.0f && m_blinkTimer < 0.15f) {
        blinkAmt = sinf((m_blinkTimer / 0.15f) * 3.14159265f);
    }

    switch (type) {
    case ChibiType::SpiderMan: {
        FillShadedEllipse(canvas, cx, bodyY, 7.2f * s, 4.7f * s, A(252), 232, 36, 48, 168, 18, 28);
        FillShadedEllipse(canvas, cx - 4.7f * s, bodyY + 0.2f * s, 2.7f * s, 3.3f * s, A(250), 38, 96, 206, 22, 56, 134);
        FillShadedEllipse(canvas, cx + 4.7f * s, bodyY + 0.2f * s, 2.7f * s, 3.3f * s, A(250), 38, 96, 206, 22, 56, 134);
        // Chest Black Spider Emblem
        FillCircle(canvas, cx, bodyY - 0.8f * s, 1.15f * s, A(245), 18, 20, 26);
        DrawCapsule(canvas, cx - 2.6f * s, bodyY - 2.0f * s, cx + 2.6f * s, bodyY + 0.8f * s, 0.35f * s, A(235), 18, 20, 26);
        DrawCapsule(canvas, cx + 2.6f * s, bodyY - 2.0f * s, cx - 2.6f * s, bodyY + 0.8f * s, 0.35f * s, A(235), 18, 20, 26);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy, 9.6f * s, A(255), 240, 42, 50, 175, 22, 30);
        // Fine radial web lines over red mask
        DrawCapsule(canvas, cx, hy - 8.6f * s, cx, hy - 1.0f * s, 0.32f * s, A(115), 28, 10, 14);
        DrawCapsule(canvas, cx - 5.2f * s, hy - 7.0f * s, cx - 1.4f * s, hy - 1.8f * s, 0.3f * s, A(105), 28, 10, 14);
        DrawCapsule(canvas, cx + 5.2f * s, hy - 7.0f * s, cx + 1.4f * s, hy - 1.8f * s, 0.3f * s, A(105), 28, 10, 14);
        DrawCapsule(canvas, cx - 6.6f * s, hy + 4.0f * s, cx, hy + 2.4f * s, 0.28f * s, A(95), 28, 10, 14);
        DrawCapsule(canvas, cx + 6.6f * s, hy + 4.0f * s, cx, hy + 2.4f * s, 0.28f * s, A(95), 28, 10, 14);
        // Signature beveled black lens rims + sharp white optics
        FillEllipse(canvas, cx - 4.0f * s + lookX * 0.45f, hy + 0.4f * s + lookY * 0.45f, 3.45f * s, 2.75f * s, A(255), 18, 20, 28);
        FillEllipse(canvas, cx + 4.0f * s + lookX * 0.45f, hy + 0.4f * s + lookY * 0.45f, 3.45f * s, 2.75f * s, A(255), 18, 20, 28);
        DrawEyeOverlays(canvas, cx - 4.0f * s, cx + 4.0f * s, hy + 0.4f * s, s, alpha, true, 255, 255, 255, blinkAmt, lookX, lookY);
        break;
    }

    case ChibiType::Deadpool: {
        // Crossed twin katanas behind shoulders (wrapped grips + silver blades)
        DrawCapsule(canvas, cx - 4.5f * s, bodyY - 4.0f * s, cx - 11.4f * s, cy - 8.2f * s, 1.05f * s, A(248), 54, 60, 74);
        DrawCapsule(canvas, cx + 4.5f * s, bodyY - 4.0f * s, cx + 11.4f * s, cy - 8.2f * s, 1.05f * s, A(248), 54, 60, 74);
        FillCircle(canvas, cx - 11.4f * s, cy - 8.2f * s, 1.35f * s, A(250), 212, 168, 56);
        FillCircle(canvas, cx + 11.4f * s, cy - 8.2f * s, 1.35f * s, A(250), 212, 168, 56);
        FillShadedEllipse(canvas, cx, bodyY, 7.2f * s, 4.7f * s, A(252), 216, 34, 42, 148, 18, 24);
        DrawCapsule(canvas, cx - 4.2f * s, bodyY - 4.0f * s, cx + 4.2f * s, bodyY + 1.0f * s, 0.9f * s, A(240), 32, 36, 44);
        DrawCapsule(canvas, cx + 4.2f * s, bodyY - 4.0f * s, cx - 4.2f * s, bodyY + 1.0f * s, 0.9f * s, A(240), 32, 36, 44);
        FillRoundRect(canvas, cx - 6.6f * s, bodyY - 0.8f * s, cx + 6.6f * s, bodyY + 1.6f * s, 0.9f * s, A(250), 96, 62, 42);
        FillCircle(canvas, cx, bodyY + 0.4f * s, 1.75f * s, A(255), 224, 46, 54);
        FillCircle(canvas, cx, bodyY + 0.4f * s, 0.9f * s, A(240), 28, 30, 38);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy, 9.6f * s, A(255), 222, 34, 42, 152, 18, 24);
        // Signature asymmetric black teardrop patches
        FillEllipse(canvas, cx - 4.0f * s + lookX * 0.45f, hy + 0.3f * s + lookY * 0.45f, 3.55f * s, 3.55f * s, A(255), 22, 24, 34);
        FillEllipse(canvas, cx + 4.0f * s + lookX * 0.45f, hy + 0.3f * s + lookY * 0.45f, 3.55f * s, 3.55f * s, A(255), 22, 24, 34);
        DrawEyeOverlays(canvas, cx - 4.0f * s, cx + 4.0f * s, hy + 0.3f * s, s, alpha, true, 255, 255, 255, blinkAmt, lookX, lookY);
        break;
    }

    case ChibiType::MoonKnight: {
        float capeSway = sinf(m_animTime * 2.4f) * 0.9f * s;
        FillShadedEllipse(canvas, cx + capeSway * 0.4f, bodyY + 0.4f * s, 9.2f * s, 5.1f * s, A(250), 240, 246, 255, 198, 210, 230);
        FillShadedEllipse(canvas, cx, bodyY, 6.2f * s, 4.4f * s, A(252), 248, 252, 255, 212, 222, 238);
        // Gold-silver chest crescent crest
        FillCircle(canvas, cx, bodyY - 0.5f * s, 1.85f * s, A(245), 168, 232, 255);
        FillCircle(canvas, cx + 0.65f * s, bodyY - 0.65f * s, 1.4f * s, A(255), 235, 242, 252);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy - 0.3f * s, 10.0f * s, A(255), 252, 254, 255, 206, 216, 236);
        FillEllipse(canvas, cx, hy + 1.1f * s, 6.5f * s, 6.9f * s, A(255), 20, 24, 38);
        // Luminous forehead Crescent Moon
        FillCircle(canvas, cx, hy - 6.6f * s, 2.1f * s, A(235), 152, 238, 255);
        FillCircle(canvas, cx + 0.72f * s, hy - 6.9f * s, 1.55f * s, A(255), 246, 250, 255);
        DrawEyeOverlays(canvas, cx - 3.0f * s, cx + 3.0f * s, hy + 0.8f * s, s * 0.9f, alpha, true, 225, 250, 255, blinkAmt, lookX, lookY);
        break;
    }

    case ChibiType::Homelander: {
        float capeSway = sinf(m_animTime * 2.8f) * 0.8f * s;
        FillShadedEllipse(canvas, cx + capeSway * 0.4f, bodyY + 0.4f * s, 9.2f * s, 5.1f * s, A(250), 216, 32, 42, 152, 18, 26);
        FillShadedEllipse(canvas, cx, bodyY, 7.1f * s, 4.6f * s, A(254), 38, 92, 204, 22, 54, 140);
        // Sculpted Gold Eagle Shoulder Pauldrons & Gold Belt
        FillShadedSphere(canvas, cx - 5.6f * s, bodyY - 1.4f * s, 2.45f * s, A(255), 255, 212, 62, 198, 138, 24);
        FillShadedSphere(canvas, cx + 5.6f * s, bodyY - 1.4f * s, 2.45f * s, A(255), 255, 212, 62, 198, 138, 24);
        FillRoundRect(canvas, cx - 5.5f * s, bodyY + 2.0f * s, cx + 5.5f * s, bodyY + 3.6f * s, 0.7f * s, A(250), 246, 196, 46);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.6f * s, 9.1f * s, A(255), 255, 218, 190, 234, 182, 150);
        // Rich volumetric golden pompadour hair + highlight swoop
        FillShadedEllipse(canvas, cx, hy - 6.3f * s, 9.3f * s, 4.8f * s, A(255), 255, 224, 84, 218, 166, 34);
        FillEllipse(canvas, cx - 2.0f * s, hy - 8.6f * s, 5.4f * s, 3.0f * s, A(255), 255, 236, 118);
        FillEllipse(canvas, cx + 6.6f * s, hy - 4.0f * s, 2.8f * s, 3.4f * s, A(255), 236, 186, 48);
        uint8_t er = (m_emotion == ChibiEmotion::Angry) ? 255 : 54;
        uint8_t eg = (m_emotion == ChibiEmotion::Angry) ? 46  : 148;
        uint8_t eb = (m_emotion == ChibiEmotion::Angry) ? 46  : 245;
        DrawEyeOverlays(canvas, cx - 3.5f * s, cx + 3.5f * s, hy + 0.4f * s, s, alpha, (m_emotion == ChibiEmotion::Angry), er, eg, eb, blinkAmt, lookX, lookY);
        DrawCuteMouth(canvas, cx, hy + 4.4f * s, s, alpha);
        break;
    }

    case ChibiType::Scorpion: {
        FillShadedEllipse(canvas, cx, bodyY, 7.5f * s, 4.9f * s, A(252), 34, 36, 46, 18, 20, 26);
        FillTri(canvas, cx - 5.6f * s, bodyY - 3.5f * s, cx + 5.6f * s, bodyY - 3.5f * s, cx, bodyY + 2.8f * s, A(252), 246, 182, 24);
        FillTri(canvas, cx - 3.4f * s, bodyY - 3.5f * s, cx + 3.4f * s, bodyY - 3.5f * s, cx, bodyY + 0.5f * s, A(252), 32, 34, 42);
        FillRoundRect(canvas, cx - 6.2f * s, bodyY + 1.8f * s, cx + 6.2f * s, bodyY + 3.5f * s, 0.7f * s, A(250), 228, 168, 22);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy, 9.6f * s, A(255), 34, 36, 46, 18, 20, 26);
        FillRoundRect(canvas, cx - 6.6f * s, hy - 2.2f * s, cx + 6.6f * s, hy + 2.2f * s, 1.5f * s, A(255), 236, 188, 154);
        // Sculpted metallic gold ninja mask with breathing vents
        FillShadedEllipse(canvas, cx, hy + 4.4f * s, 8.2f * s, 5.1f * s, A(255), 248, 188, 32, 182, 120, 14);
        FillRoundRect(canvas, cx - 2.2f * s, hy + 2.0f * s, cx + 2.2f * s, hy + 8.6f * s, 1.0f * s, A(255), 186, 126, 18);
        DrawCapsule(canvas, cx - 4.2f * s, hy + 4.2f * s, cx - 2.8f * s, hy + 6.5f * s, 0.4f * s, A(210), 42, 26, 14);
        DrawCapsule(canvas, cx + 4.2f * s, hy + 4.2f * s, cx + 2.8f * s, hy + 6.5f * s, 0.4f * s, A(210), 42, 26, 14);
        DrawEyeOverlays(canvas, cx - 3.4f * s, cx + 3.4f * s, hy + 0.1f * s, s * 0.92f, alpha, true, 255, 228, 118, blinkAmt, lookX, lookY);
        break;
    }

    case ChibiType::SubZero: {
        FillShadedEllipse(canvas, cx, bodyY, 7.5f * s, 4.9f * s, A(252), 32, 38, 54, 18, 22, 34);
        FillTri(canvas, cx - 5.6f * s, bodyY - 3.5f * s, cx + 5.6f * s, bodyY - 3.5f * s, cx, bodyY + 2.8f * s, A(252), 42, 148, 248);
        FillCircle(canvas, cx, bodyY - 1.2f * s, 1.4f * s, A(245), 158, 240, 255);
        FillRoundRect(canvas, cx - 6.2f * s, bodyY + 1.8f * s, cx + 6.2f * s, bodyY + 3.5f * s, 0.7f * s, A(250), 42, 142, 240);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy, 9.6f * s, A(255), 32, 38, 54, 18, 22, 34);
        FillRoundRect(canvas, cx - 6.6f * s, hy - 2.2f * s, cx + 6.6f * s, hy + 2.2f * s, 1.5f * s, A(255), 240, 204, 178);
        // Subtle Lin Kuei brow scar
        DrawCapsule(canvas, cx + 3.6f * s, hy - 2.1f * s, cx + 4.3f * s, hy + 1.4f * s, 0.35f * s, A(175), 178, 86, 86);
        FillShadedEllipse(canvas, cx, hy + 4.4f * s, 8.2f * s, 5.1f * s, A(255), 54, 162, 252, 24, 96, 194);
        FillRoundRect(canvas, cx - 2.2f * s, hy + 2.0f * s, cx + 2.2f * s, hy + 8.6f * s, 1.0f * s, A(255), 24, 96, 192);
        DrawCapsule(canvas, cx - 4.2f * s, hy + 4.2f * s, cx - 2.8f * s, hy + 6.5f * s, 0.4f * s, A(210), 14, 42, 78);
        DrawCapsule(canvas, cx + 4.2f * s, hy + 4.2f * s, cx + 2.8f * s, hy + 6.5f * s, 0.4f * s, A(210), 14, 42, 78);
        DrawEyeOverlays(canvas, cx - 3.4f * s, cx + 3.4f * s, hy + 0.1f * s, s * 0.92f, alpha, true, 172, 246, 255, blinkAmt, lookX, lookY);
        break;
    }

    case ChibiType::Omen: {
        float capeSway = sinf(m_animTime * 2.5f) * 0.8f * s;
        FillShadedEllipse(canvas, cx + capeSway * 0.4f, bodyY + 0.4f * s, 9.2f * s, 5.2f * s, A(248), 38, 44, 78, 20, 24, 44);
        FillShadedEllipse(canvas, cx, bodyY, 6.2f * s, 4.4f * s, A(252), 58, 66, 110, 32, 36, 66);
        // Indigo shadow bandage stripes
        DrawCapsule(canvas, cx - 4.5f * s, bodyY - 2.0f * s, cx + 4.5f * s, bodyY + 0.6f * s, 0.65f * s, A(210), 86, 98, 152);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy, 10.1f * s, A(255), 42, 50, 86, 22, 26, 50);
        FillEllipse(canvas, cx, hy + 1.0f * s, 6.8f * s, 7.2f * s, A(255), 12, 14, 24);
        float open = ClampFloat(1.0f - blinkAmt, 0.2f, 1.0f);
        if (m_emotion == ChibiEmotion::Sleepy) open *= 0.3f;
        float slitH = 2.65f * s * open;
        float ox = cx + lookX * 0.48f, oy = hy + 0.6f * s + lookY * 0.48f;
        uint8_t orr = (m_emotion == ChibiEmotion::Angry) ? 168 : 96;
        DrawCapsule(canvas, ox - 2.6f * s, oy - slitH, ox - 2.6f * s, oy + slitH, 0.8f * s, A(255), orr, 230, 255);
        DrawCapsule(canvas, ox,            oy - slitH * 1.18f, ox,     oy + slitH * 1.18f, 0.8f * s, A(255), orr, 240, 255);
        DrawCapsule(canvas, ox + 2.6f * s, oy - slitH, ox + 2.6f * s, oy + slitH, 0.8f * s, A(255), orr, 230, 255);
        break;
    }

    case ChibiType::Gekko: {
        FillShadedEllipse(canvas, cx, bodyY, 7.4f * s, 4.8f * s, A(252), 68, 58, 106, 40, 34, 68);
        FillRoundRect(canvas, cx - 3.6f * s, bodyY - 2.5f * s, cx + 3.6f * s, bodyY + 2.0f * s, 1.0f * s, A(250), 46, 214, 174);
        DrawCapsule(canvas, cx - 2.6f * s, bodyY - 2.0f * s, cx - 1.2f * s, bodyY + 1.5f * s, 0.55f * s, A(240), 255, 132, 46);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.6f * s, 8.9f * s, A(255), 232, 182, 148, 202, 148, 114);
        // Sculpted neon-lime hair + spikes + visor tint
        FillShadedEllipse(canvas, cx, hy - 6.6f * s, 8.9f * s, 4.6f * s, A(255), 192, 250, 56, 138, 206, 32);
        FillTri(canvas, cx - 6.2f * s, hy - 7.0f * s, cx - 1.0f * s, hy - 8.6f * s, cx - 4.2f * s, hy - 12.6f * s, A(255), 196, 252, 62);
        FillTri(canvas, cx - 1.5f * s, hy - 8.0f * s, cx + 4.5f * s, hy - 8.0f * s, cx + 1.5f * s, hy - 13.0f * s, A(255), 188, 248, 50);
        FillTri(canvas, cx + 3.0f * s, hy - 7.0f * s, cx + 7.5f * s, hy - 5.5f * s, cx + 6.5f * s, hy - 10.8f * s, A(255), 165, 232, 38);
        DrawEyeOverlays(canvas, cx - 3.3f * s, cx + 3.3f * s, hy + 0.5f * s, s * 0.92f, alpha, false, 48, 42, 64, blinkAmt, lookX, lookY);
        // Amber street visor glasses gleam!
        FillRoundRect(canvas, cx - 6.5f * s, hy - 1.8f * s, cx - 0.8f * s, hy + 2.2f * s, 1.0f * s, A(82), 255, 165, 42);
        FillRoundRect(canvas, cx + 0.8f * s, hy - 1.8f * s, cx + 6.5f * s, hy + 2.2f * s, 1.0f * s, A(82), 255, 165, 42);
        DrawCapsule(canvas, cx - 1.0f * s, hy - 0.4f * s, cx + 1.0f * s, hy - 0.4f * s, 0.4f * s, A(210), 255, 165, 42);
        DrawCuteMouth(canvas, cx, hy + 4.4f * s, s, alpha);
        // Bouncing detailed Wingman buddy beside Gekko!
        float wx = cx + 10.2f * s;
        float wy = cy + 6.0f * s - fabsf(sinf(m_animTime * 4.5f)) * 2.2f * s;
        FillShadedSphere(canvas, wx, wy, 3.5f * s, A(252), 252, 224, 82, 222, 178, 42);
        FillTri(canvas, wx - 1.2f * s, wy - 3.2f * s, wx + 1.2f * s, wy - 3.2f * s, wx, wy - 5.2f * s, A(245), 148, 86, 225);
        FillRoundRect(canvas, wx - 2.4f * s, wy + 1.2f * s, wx + 2.4f * s, wy + 3.0f * s, 0.7f * s, A(235), 245, 248, 255);
        FillCircle(canvas, wx - 1.0f * s, wy - 0.4f * s, 0.7f * s, A(255), 26, 28, 36);
        FillCircle(canvas, wx + 1.0f * s, wy - 0.4f * s, 0.7f * s, A(255), 26, 28, 36);
        break;
    }

    case ChibiType::Batman: {
        float capeSway = sinf(m_animTime * 2.4f) * 0.7f * s;
        FillShadedEllipse(canvas, cx + capeSway * 0.35f, bodyY + 0.5f * s, 9.5f * s, 5.2f * s, A(252), 34, 38, 52, 16, 18, 26);
        FillShadedEllipse(canvas, cx, bodyY, 6.8f * s, 4.4f * s, A(252), 86, 94, 112, 54, 60, 74);
        // Gold utility belt + oval Bat chest badge!
        FillRoundRect(canvas, cx - 5.6f * s, bodyY + 1.8f * s, cx + 5.6f * s, bodyY + 3.6f * s, 0.7f * s, A(252), 248, 202, 46);
        FillEllipse(canvas, cx, bodyY - 0.8f * s, 2.5f * s, 1.4f * s, A(248), 245, 198, 44);
        FillEllipse(canvas, cx, bodyY - 0.8f * s, 1.8f * s, 0.85f * s, A(250), 22, 24, 32);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillTri(canvas, cx - 7.8f * s, hy - 3.5f * s, cx - 3.2f * s, hy - 7.0f * s, cx - 6.8f * s, hy - 14.2f * s, A(255), 28, 32, 44);
        FillTri(canvas, cx + 7.8f * s, hy - 3.5f * s, cx + 3.2f * s, hy - 7.0f * s, cx + 6.8f * s, hy - 14.2f * s, A(255), 28, 32, 44);
        FillShadedSphere(canvas, cx, hy, 9.6f * s, A(255), 44, 48, 62, 22, 24, 34);
        FillShadedEllipse(canvas, cx, hy + 4.9f * s, 5.8f * s, 3.6f * s, A(255), 248, 210, 182, 220, 174, 146);
        DrawCapsule(canvas, cx - 1.5f * s, hy + 5.4f * s, cx + 1.5f * s, hy + 5.0f * s, 0.45f * s, A(210), 115, 76, 62);
        DrawEyeOverlays(canvas, cx - 3.5f * s, cx + 3.5f * s, hy + 0.1f * s, s * 0.94f, alpha, true, 255, 255, 255, blinkAmt, lookX, lookY);
        break;
    }

    case ChibiType::IronMan: {
        FillShadedEllipse(canvas, cx, bodyY, 7.6f * s, 4.8f * s, A(252), 222, 34, 42, 152, 18, 24);
        FillShadedSphere(canvas, cx - 5.4f * s, bodyY - 1.2f * s, 2.2f * s, A(252), 252, 206, 54, 198, 142, 24);
        FillShadedSphere(canvas, cx + 5.4f * s, bodyY - 1.2f * s, 2.2f * s, A(252), 252, 206, 54, 198, 142, 24);
        // Radiant Mark-85 Arc Reactor with outer glow & hexagonal core feel
        FillCircle(canvas, cx, bodyY - 0.5f * s, 2.8f * s, A(175), 72, 225, 255);
        DrawRingArc(canvas, cx, bodyY - 0.5f * s, 2.1f * s, 0.55f * s, A(255), 118, 242, 255);
        FillCircle(canvas, cx, bodyY - 0.5f * s, 1.25f * s, A(255), 240, 252, 255);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy, 9.6f * s, A(255), 224, 34, 42, 154, 18, 24);
        FillShadedEllipse(canvas, cx, hy + 0.8f * s, 7.2f * s, 7.4f * s, A(255), 255, 212, 64, 214, 158, 28);
        FillRoundRect(canvas, cx - 2.6f * s, hy - 8.2f * s, cx + 2.6f * s, hy - 4.0f * s, 0.8f * s, A(255), 214, 32, 40);
        DrawCapsule(canvas, cx - 2.5f * s, hy + 5.4f * s, cx + 2.5f * s, hy + 5.4f * s, 0.5f * s, A(165), 148, 92, 16);
        DrawEyeOverlays(canvas, cx - 3.3f * s, cx + 3.3f * s, hy + 0.3f * s, s * 0.9f, alpha, true, 145, 246, 255, blinkAmt, lookX, lookY);
        break;
    }

    case ChibiType::Venom: {
        // Writhing symbiote shoulder tendrils
        DrawCapsule(canvas, cx - 5.5f * s, bodyY - 2.0f * s, cx - 10.8f * s, hy + 5.5f * s + sinf(m_animTime * 4.0f) * 1.4f * s, 1.2f * s, A(235), 20, 22, 30);
        DrawCapsule(canvas, cx + 5.5f * s, bodyY - 2.0f * s, cx + 10.8f * s, hy + 5.5f * s - sinf(m_animTime * 4.0f) * 1.4f * s, 1.2f * s, A(235), 20, 22, 30);
        FillShadedEllipse(canvas, cx, bodyY, 7.9f * s, 5.0f * s, A(254), 32, 38, 52, 12, 14, 20);
        // Stark white spider legs & crest across Venom's chest
        FillCircle(canvas, cx, bodyY - 0.6f * s, 1.75f * s, A(248), 240, 244, 252);
        DrawCapsule(canvas, cx - 4.4f * s, bodyY - 2.4f * s, cx + 4.4f * s, bodyY + 1.2f * s, 0.45f * s, A(240), 238, 242, 252);
        DrawCapsule(canvas, cx + 4.4f * s, bodyY - 2.4f * s, cx - 4.4f * s, bodyY + 1.2f * s, 0.45f * s, A(240), 238, 242, 252);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy, 9.8f * s, A(255), 34, 40, 56, 12, 14, 20);
        // Jagged curving symbiote white eyes + grim toothy grin + tongue
        FillEllipse(canvas, cx - 3.9f * s + lookX * 0.4f, hy - 0.6f * s + lookY * 0.4f, 3.35f * s, 2.0f * s, A(255), 248, 250, 255);
        FillEllipse(canvas, cx + 3.9f * s + lookX * 0.4f, hy - 0.6f * s + lookY * 0.4f, 3.35f * s, 2.0f * s, A(255), 248, 250, 255);
        FillEllipse(canvas, cx, hy + 4.8f * s, 5.6f * s, 2.5f * s, A(252), 244, 248, 255);
        DrawCapsule(canvas, cx - 4.4f * s, hy + 4.7f * s, cx + 4.4f * s, hy + 4.7f * s, 0.72f * s, A(245), 18, 18, 24);
        if (m_dodgeTimer > 0.0f || m_pokeTimer > 0.0f || m_emotion == ChibiEmotion::Happy) {
            float wig = sinf(m_animTime * 9.0f) * 0.9f * s;
            DrawCapsule(canvas, cx, hy + 5.2f * s, cx + 2.8f * s + wig, hy + 9.2f * s, 1.05f * s, A(250), 238, 72, 132);
        }
        break;
    }

    case ChibiType::Gojo: {
        FillShadedEllipse(canvas, cx, bodyY, 7.5f * s, 4.8f * s, A(252), 36, 44, 74, 20, 24, 44);
        FillRoundRect(canvas, cx - 4.4f * s, bodyY - 3.6f * s, cx + 4.4f * s, bodyY - 0.8f * s, 1.2f * s, A(252), 44, 52, 86);
        FillCircle(canvas, cx + 1.5f * s, bodyY - 1.2f * s, 0.7f * s, A(250), 245, 206, 78);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.6f * s, 8.9f * s, A(255), 255, 228, 210, 232, 194, 170);
        // Layered snow-white spiky Gojo hair
        FillShadedEllipse(canvas, cx, hy - 6.2f * s, 9.4f * s, 5.0f * s, A(255), 250, 252, 255, 202, 216, 240);
        FillTri(canvas, cx - 6.5f * s, hy - 6.5f * s, cx - 1.5f * s, hy - 8.5f * s, cx - 5.2f * s, hy - 13.6f * s, A(255), 246, 250, 255);
        FillTri(canvas, cx - 2.0f * s, hy - 8.5f * s, cx + 3.0f * s, hy - 8.5f * s, cx + 0.5f * s, hy - 14.0f * s, A(255), 252, 254, 255);
        FillTri(canvas, cx + 2.0f * s, hy - 7.5f * s, cx + 7.2f * s, hy - 6.0f * s, cx + 5.8f * s, hy - 13.0f * s, A(255), 236, 244, 255);
        bool revealSixEyes = (m_pokeTimer > 0.0f || m_dodgeTimer > 0.0f || m_emotion == ChibiEmotion::Surprised || m_emotion == ChibiEmotion::Angry);
        if (revealSixEyes) {
            FillRoundRect(canvas, cx - 8.6f * s, hy - 4.4f * s, cx + 8.6f * s, hy - 1.0f * s, 1.2f * s, A(255), 22, 24, 34);
            DrawRingArc(canvas, cx, hy + 0.6f * s, 10.6f * s, 0.55f * s, A(145), 118, 232, 255);
            DrawEyeOverlays(canvas, cx - 3.3f * s, cx + 3.3f * s, hy + 1.2f * s, s * 0.94f, alpha, false, 78, 224, 255, blinkAmt, lookX, lookY);
        } else {
            FillRoundRect(canvas, cx - 8.9f * s, hy - 2.2f * s, cx + 8.9f * s, hy + 2.3f * s, 1.6f * s, A(255), 18, 20, 30);
        }
        DrawCuteMouth(canvas, cx, hy + 4.8f * s, s, alpha);
        break;
    }

    case ChibiType::Naruto: {
        FillShadedEllipse(canvas, cx, bodyY, 7.6f * s, 4.9f * s, A(252), 255, 134, 32, 208, 86, 14);
        FillRoundRect(canvas, cx - 4.4f * s, bodyY - 3.4f * s, cx + 4.4f * s, bodyY - 0.8f * s, 1.0f * s, A(252), 244, 248, 255);
        DrawCapsule(canvas, cx, bodyY - 2.0f * s, cx, bodyY + 3.2f * s, 0.55f * s, A(235), 32, 36, 46);
        FillCircle(canvas, cx + 4.2f * s, bodyY - 0.4f * s, 1.15f * s, A(240), 224, 42, 48);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.6f * s, 8.9f * s, A(255), 255, 220, 186, 226, 180, 142);
        FillShadedEllipse(canvas, cx, hy - 6.0f * s, 9.2f * s, 4.5f * s, A(255), 255, 218, 56, 226, 168, 22);
        FillTri(canvas, cx - 6.5f * s, hy - 6.5f * s, cx - 1.5f * s, hy - 8.0f * s, cx - 5.2f * s, hy - 13.0f * s, A(255), 255, 224, 68);
        FillTri(canvas, cx - 1.5f * s, hy - 8.0f * s, cx + 3.5f * s, hy - 8.0f * s, cx + 1.0f * s, hy - 13.5f * s, A(255), 255, 224, 68);
        FillTri(canvas, cx + 2.5f * s, hy - 7.0f * s, cx + 7.0f * s, hy - 5.5f * s, cx + 5.8f * s, hy - 12.2f * s, A(255), 248, 198, 36);
        // Konoha ninja headband + steel plate + spiral engraving
        FillRoundRect(canvas, cx - 8.8f * s, hy - 5.2f * s, cx + 8.8f * s, hy - 2.3f * s, 1.0f * s, A(255), 34, 48, 86);
        FillRoundRect(canvas, cx - 3.9f * s, hy - 5.0f * s, cx + 3.9f * s, hy - 2.5f * s, 0.8f * s, A(255), 200, 212, 228);
        FillCircle(canvas, cx, hy - 3.75f * s, 0.7f * s, A(190), 58, 66, 82);
        // Signature 3 whisker marks per cheek
        for (int wi = -1; wi <= 1; ++wi) {
            float wy2 = hy + (2.9f + wi * 1.15f) * s;
            DrawCapsule(canvas, cx - 6.6f * s, wy2, cx - 4.4f * s, wy2 + wi * 0.15f * s, 0.36f * s, A(215), 118, 68, 44);
            DrawCapsule(canvas, cx + 4.4f * s, wy2 + wi * 0.15f * s, cx + 6.6f * s, wy2, 0.36f * s, A(215), 118, 68, 44);
        }
        DrawEyeOverlays(canvas, cx - 3.3f * s, cx + 3.3f * s, hy + 0.5f * s, s * 0.92f, alpha, false, 46, 146, 248, blinkAmt, lookX, lookY);
        DrawCuteMouth(canvas, cx, hy + 4.5f * s, s, alpha);
        break;
    }

    case ChibiType::Jett: {
        FillShadedEllipse(canvas, cx, bodyY, 7.6f * s, 4.9f * s, A(252), 104, 182, 238, 62, 128, 190);
        FillRoundRect(canvas, cx - 3.8f * s, bodyY - 2.6f * s, cx + 3.8f * s, bodyY + 1.5f * s, 0.9f * s, A(252), 238, 246, 255);
        DrawCapsule(canvas, cx - 3.2f * s, bodyY - 3.4f * s, cx + 3.8f * s, bodyY + 2.2f * s, 0.7f * s, A(230), 34, 42, 58);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy - 10.2f * s, 4.1f * s, A(255), 248, 252, 255, 198, 212, 232);
        FillShadedSphere(canvas, cx, hy + 0.6f * s, 8.9f * s, A(255), 252, 220, 194, 222, 182, 152);
        FillShadedEllipse(canvas, cx, hy - 6.0f * s, 9.1f * s, 4.6f * s, A(255), 250, 252, 255, 206, 220, 238);
        // Wispy silver bangs + wind curl accent
        FillTri(canvas, cx - 7.5f * s, hy - 5.0f * s, cx - 4.0f * s, hy - 6.5f * s, cx - 7.2f * s, hy + 1.5f * s, A(248), 235, 242, 252);
        FillTri(canvas, cx + 7.5f * s, hy - 5.0f * s, cx + 4.0f * s, hy - 6.5f * s, cx + 7.2f * s, hy + 1.5f * s, A(248), 235, 242, 252);
        DrawEyeOverlays(canvas, cx - 3.2f * s, cx + 3.2f * s, hy + 0.5f * s, s * 0.9f, alpha, false, 72, 190, 240, blinkAmt, lookX, lookY);
        DrawCuteMouth(canvas, cx, hy + 4.5f * s, s, alpha);
        break;
    }

    case ChibiType::NoobSaibot: {
        // Mini dark wraith clone peeking beside shoulder when active
        if (m_pokeTimer > 0.1f || m_emotion == ChibiEmotion::Vibing) {
            FillShadedSphere(canvas, cx - 10.6f * s, bodyY - 2.2f * s, 3.2f * s, A(170), 32, 24, 52, 12, 12, 20);
            FillCircle(canvas, cx - 11.4f * s, bodyY - 2.5f * s, 0.6f * s, A(200), 192, 138, 255);
            FillCircle(canvas, cx - 9.8f * s, bodyY - 2.5f * s, 0.6f * s, A(200), 192, 138, 255);
        }
        FillShadedEllipse(canvas, cx, bodyY, 7.6f * s, 5.0f * s, A(252), 26, 26, 36, 12, 12, 18);
        FillTri(canvas, cx - 5.5f * s, bodyY - 3.5f * s, cx + 5.5f * s, bodyY - 3.5f * s, cx, bodyY + 2.6f * s, A(250), 132, 66, 228);
        FillRoundRect(canvas, cx - 5.8f * s, bodyY + 1.8f * s, cx + 5.8f * s, bodyY + 3.4f * s, 0.6f * s, A(250), 96, 52, 178);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy, 9.6f * s, A(255), 28, 28, 38, 12, 12, 18);
        // Sculpted obsidian skull-ninja lower mask + metallic ridge
        FillShadedEllipse(canvas, cx, hy + 4.0f * s, 7.6f * s, 4.8f * s, A(255), 52, 54, 72, 24, 24, 34);
        FillRoundRect(canvas, cx - 1.5f * s, hy + 2.2f * s, cx + 1.5f * s, hy + 8.0f * s, 0.7f * s, A(250), 124, 62, 212);
        DrawEyeOverlays(canvas, cx - 3.4f * s, cx + 3.4f * s, hy + 0.1f * s, s * 0.92f, alpha, true, 196, 146, 255, blinkAmt, lookX, lookY);
        break;
    }

    case ChibiType::Pikachu: {
        // Iconic zig-zag lightning bolt tail wagging gently!
        float tailWag = sinf(m_animTime * 4.8f) * 1.4f * s;
        DrawCapsule(canvas, cx + 5.5f * s, bodyY + 1.5f * s, cx + 10.2f * s, bodyY - 2.2f * s + tailWag, 1.0f * s, A(248), 165, 96, 24);
        DrawCapsule(canvas, cx + 10.2f * s, bodyY - 2.2f * s + tailWag, cx + 8.8f * s, bodyY - 5.2f * s + tailWag, 1.15f * s, A(250), 255, 214, 42);
        DrawCapsule(canvas, cx + 8.8f * s, bodyY - 5.2f * s + tailWag, cx + 13.5f * s, bodyY - 8.6f * s + tailWag, 1.45f * s, A(252), 255, 224, 58);

        // Long black-tipped Pikachu ears
        float earWig = sinf(m_animTime * 2.8f) * 0.45f * s;
        DrawCapsule(canvas, cx - 4.8f * s, hy - 6.0f * s, cx - 8.4f * s, hy - 14.0f * s + earWig, 2.25f * s, A(255), 255, 214, 38);
        DrawCapsule(canvas, cx + 4.8f * s, hy - 6.0f * s, cx + 8.4f * s, hy - 14.0f * s - earWig, 2.25f * s, A(255), 255, 214, 38);
        FillCircle(canvas, cx - 8.4f * s, hy - 14.0f * s + earWig, 2.15f * s, A(255), 24, 24, 28);
        FillCircle(canvas, cx + 8.4f * s, hy - 14.0f * s - earWig, 2.15f * s, A(255), 24, 24, 28);

        FillShadedEllipse(canvas, cx, bodyY, 7.4f * s, 4.8f * s, A(252), 255, 222, 52, 232, 178, 22);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.4f * s, 9.4f * s, A(255), 255, 224, 56, 234, 180, 24);
        // Rosy scarlet electric cheek pouches
        FillShadedSphere(canvas, cx - 5.6f * s, hy + 2.8f * s, 2.25f * s, A(255), 255, 86, 78, 214, 38, 36);
        FillShadedSphere(canvas, cx + 5.6f * s, hy + 2.8f * s, 2.25f * s, A(255), 255, 86, 78, 214, 38, 36);
        DrawEyeOverlays(canvas, cx - 3.2f * s, cx + 3.2f * s, hy - 0.3f * s, s * 0.92f, alpha, false, 38, 28, 24, blinkAmt, lookX, lookY);
        FillCircle(canvas, cx, hy + 1.4f * s, 0.72f * s, A(250), 38, 26, 24);
        DrawCuteMouth(canvas, cx, hy + 3.0f * s, s, alpha);
        break;
    }

    case ChibiType::Claude: {
        // Мини-Клод: warm terracotta coral mascot with cream scarf, glasses & floating sunburst spark!
        float spY = hy - 10.6f * s + sinf(m_animTime * 3.2f) * 1.1f * s;
        float rot = m_animTime * 0.9f;
        for (int i = 0; i < 8; ++i) {
            float a = rot + i * 0.785398f;
            float len = ((i % 2 == 0) ? 3.6f : 2.4f) * s;
            DrawCapsule(canvas, cx, spY, cx + cosf(a) * len, spY + sinf(a) * len, 0.72f * s, A(245), 255, 168, 118);
        }
        FillCircle(canvas, cx, spY, 1.3f * s, alpha, 255, 242, 220);
        FillShadedEllipse(canvas, cx, bodyY, 7.1f * s, 4.7f * s, A(252), 48, 52, 74, 24, 26, 40);
        FillRoundRect(canvas, cx - 5.2f * s, bodyY - 4.4f * s, cx + 5.2f * s, bodyY - 1.6f * s, 1.3f * s, A(252), 248, 238, 224);
        FillRoundRect(canvas, cx + 2.2f * s, bodyY - 2.0f * s, cx + 4.4f * s, bodyY + 2.6f * s, 0.9f * s, A(248), 236, 220, 198);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.2f * s, 9.2f * s, alpha, 236, 142, 106, 198, 96, 66);
        FillEllipse(canvas, cx, hy - 7.8f * s, 3.6f * s, 1.4f * s, A(180), 255, 196, 162);
        DrawRingArc(canvas, cx - 3.3f * s, hy - 0.1f * s, 2.9f * s, 0.45f * s, A(245), 250, 236, 212);
        DrawRingArc(canvas, cx + 3.3f * s, hy - 0.1f * s, 2.9f * s, 0.45f * s, A(245), 250, 236, 212);
        DrawCapsule(canvas, cx - 0.4f * s, hy - 0.2f * s, cx + 0.4f * s, hy - 0.2f * s, 0.4f * s, A(245), 250, 236, 212);
        DrawEyeOverlays(canvas, cx - 3.3f * s, cx + 3.3f * s, hy - 0.1f * s, s * 0.85f, alpha, false, 52, 34, 28, blinkAmt, lookX, lookY);
        DrawCuteMouth(canvas, cx, hy + 3.3f * s, s, alpha);
        break;
    }

    case ChibiType::Gpt: {
        // Мини-Джипити: sleek emerald-teal & matte-white bot with rotating hexagonal ring!
        float rot = m_animTime * 1.1f;
        for (int i = 0; i < 6; ++i) {
            float a0 = rot + i * 1.0472f, a1 = a0 + 1.0472f, rr = 11.4f * s;
            DrawCapsule(canvas, cx + cosf(a0) * rr, hy + sinf(a0) * rr, cx + cosf(a1) * rr, hy + sinf(a1) * rr, 0.55f * s, A(200), 44, 224, 178);
        }
        FillShadedEllipse(canvas, cx, bodyY, 7.0f * s, 4.8f * s, A(252), 240, 248, 246, 186, 206, 202);
        DrawRingArc(canvas, cx, bodyY - 0.2f * s, 2.2f * s, 0.55f * s, A(250), 16, 163, 127);
        FillCircle(canvas, cx, bodyY - 0.2f * s, 0.9f * s, alpha, 56, 242, 192);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.1f * s, 9.2f * s, alpha, 246, 252, 250, 192, 214, 208);
        FillShadedEllipse(canvas, cx - 8.6f * s, hy + 0.2f * s, 2.0f * s, 3.0f * s, alpha, 28, 196, 152, 14, 128, 98);
        FillShadedEllipse(canvas, cx + 8.6f * s, hy + 0.2f * s, 2.0f * s, 3.0f * s, alpha, 28, 196, 152, 14, 128, 98);
        FillRoundRect(canvas, cx - 6.8f * s, hy - 3.6f * s, cx + 6.8f * s, hy + 3.4f * s, 3.2f * s, alpha, 14, 26, 26);
        float ey = hy - 0.3f * s + lookY * 0.4f, ox = lookX * 0.45f;
        float open = (m_emotion == ChibiEmotion::Sleepy) ? 0.3f : ClampFloat(1.0f - blinkAmt, 0.15f, 1.0f);
        if (m_emotion == ChibiEmotion::Happy) {
            DrawCapsule(canvas, cx - 4.6f * s, ey + 0.5f * s, cx - 2.8f * s, ey - 1.1f * s, 0.65f * s, alpha, 76, 255, 208);
            DrawCapsule(canvas, cx - 2.8f * s, ey - 1.1f * s, cx - 1.0f * s, ey + 0.5f * s, 0.65f * s, alpha, 76, 255, 208);
            DrawCapsule(canvas, cx + 1.0f * s, ey + 0.5f * s, cx + 2.8f * s, ey - 1.1f * s, 0.65f * s, alpha, 76, 255, 208);
            DrawCapsule(canvas, cx + 2.8f * s, ey - 1.1f * s, cx + 4.6f * s, ey + 0.5f * s, 0.65f * s, alpha, 76, 255, 208);
        } else {
            FillEllipse(canvas, cx - 2.8f * s + ox, ey, 1.55f * s, 1.85f * s * open, alpha, 82, 255, 212);
            FillEllipse(canvas, cx + 2.8f * s + ox, ey, 1.55f * s, 1.85f * s * open, alpha, 82, 255, 212);
            FillCircle(canvas, cx - 3.2f * s + ox, ey - 0.5f * s, 0.55f * s, A(235), 240, 255, 252);
            FillCircle(canvas, cx + 2.4f * s + ox, ey - 0.5f * s, 0.55f * s, A(235), 240, 255, 252);
        }
        break;
    }

    case ChibiType::Gemini: {
        // Мини-Гемини: luminous indigo-violet-rose cosmic star spirit with orbiting 4-point diamond star!
        FillShadedEllipse(canvas, cx, bodyY, 7.2f * s, 4.8f * s, A(252), 62, 74, 186, 26, 28, 72);
        FillRoundRect(canvas, cx - 5.4f * s, bodyY - 4.2f * s, cx + 5.4f * s, bodyY - 1.8f * s, 1.2f * s, A(248), 155, 114, 218);
        float stY = bodyY + 0.5f * s;
        FillTri(canvas, cx, stY - 2.6f * s, cx - 1.0f * s, stY, cx + 1.0f * s, stY, alpha, 152, 232, 255);
        FillTri(canvas, cx, stY + 2.6f * s, cx - 1.0f * s, stY, cx + 1.0f * s, stY, alpha, 226, 134, 255);
        FillTri(canvas, cx - 2.6f * s, stY, cx, stY - 0.9f * s, cx, stY + 0.9f * s, alpha, 98, 178, 255);
        FillTri(canvas, cx + 2.6f * s, stY, cx, stY - 0.9f * s, cx, stY + 0.9f * s, alpha, 242, 128, 168);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.1f * s, 9.2f * s, alpha, 108, 154, 255, 138, 92, 214);
        FillEllipse(canvas, cx + 3.2f * s, hy - 3.6f * s, 4.2f * s, 2.2f * s, A(125), 232, 118, 168);
        float orbA = m_animTime * 2.1f;
        float s1x = cx + cosf(orbA) * 10.6f * s, s1y = hy - 5.2f * s + sinf(orbA) * 2.8f * s;
        FillTri(canvas, s1x, s1y - 3.0f * s, s1x - 1.0f * s, s1y, s1x + 1.0f * s, s1y, alpha, 248, 252, 255);
        FillTri(canvas, s1x, s1y + 3.0f * s, s1x - 1.0f * s, s1y, s1x + 1.0f * s, s1y, alpha, 172, 224, 255);
        FillTri(canvas, s1x - 2.8f * s, s1y, s1x, s1y - 0.9f * s, s1x, s1y + 0.9f * s, alpha, 206, 156, 255);
        FillTri(canvas, s1x + 2.8f * s, s1y, s1x, s1y - 0.9f * s, s1x, s1y + 0.9f * s, alpha, 255, 168, 204);
        DrawEyeOverlays(canvas, cx - 3.2f * s, cx + 3.2f * s, hy + 0.1f * s, s * 0.95f, alpha, false, 226, 242, 255, blinkAmt, lookX, lookY);
        DrawCuteMouth(canvas, cx, hy + 3.5f * s, s, alpha);
        break;
    }

    case ChibiType::Pudge: {
        // Пудж (Dota 2): rotund butcher apron, olive-pale stitched skin, curved meat hook & green rot puffs!
        float rotP = 0.5f + 0.5f * sinf(m_animTime * 3.0f);
        FillCircle(canvas, cx - 8.2f * s, bodyY - 1.0f * s, (3.2f + rotP * 1.4f) * s, A(68), 118, 178, 72);
        FillCircle(canvas, cx + 8.4f * s, bodyY - 2.0f * s, (2.8f + rotP * 1.2f) * s, A(58), 108, 166, 66);
        // Curved meat hook right hand
        DrawCapsule(canvas, cx + 6.5f * s, bodyY - 1.0f * s, cx + 10.6f * s, bodyY - 5.2f * s, 1.0f * s, alpha, 172, 182, 194);
        DrawRingArc(canvas, cx + 9.2f * s, bodyY - 6.8f * s, 2.6f * s, 0.95f * s, alpha, 212, 220, 230);
        // Chubby torso + stained apron
        FillShadedEllipse(canvas, cx, bodyY + 0.6f * s, 8.6f * s, 5.6f * s, alpha, 152, 166, 128, 96, 108, 78);
        FillRoundRect(canvas, cx - 5.6f * s, bodyY - 2.6f * s, cx + 5.6f * s, bodyY + 4.8f * s, 1.5f * s, A(248), 162, 54, 48);
        FillRoundRect(canvas, cx - 4.4f * s, bodyY - 1.8f * s, cx + 4.4f * s, bodyY + 3.8f * s, 1.0f * s, A(140), 106, 26, 26);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        // Butcher head + stitches + spiky dark hair tufts
        FillShadedSphere(canvas, cx, hy + 0.2f * s, 9.2f * s, alpha, 168, 182, 138, 112, 126, 92);
        FillTri(canvas, cx - 4.5f * s, hy - 8.4f * s, cx - 1.0f * s, hy - 11.4f * s, cx + 0.4f * s, hy - 8.2f * s, alpha, 48, 42, 38);
        FillTri(canvas, cx + 0.2f * s, hy - 8.4f * s, cx + 3.6f * s, hy - 11.2f * s, cx + 4.8f * s, hy - 8.0f * s, alpha, 48, 42, 38);
        // Stitched grin line
        DrawCapsule(canvas, cx - 4.0f * s, hy + 3.6f * s, cx + 4.0f * s, hy + 3.4f * s, 0.5f * s, alpha, 64, 34, 32);
        DrawCapsule(canvas, cx - 2.0f * s, hy + 2.4f * s, cx - 2.0f * s, hy + 4.6f * s, 0.35f * s, alpha, 48, 28, 28);
        DrawCapsule(canvas, cx + 2.0f * s, hy + 2.4f * s, cx + 2.0f * s, hy + 4.6f * s, 0.35f * s, alpha, 48, 28, 28);
        DrawEyeOverlays(canvas, cx - 3.2f * s, cx + 3.2f * s, hy - 0.5f * s, s * 0.9f, alpha, false, 232, 248, 120, blinkAmt, lookX, lookY);
        break;
    }

    case ChibiType::Invoker: {
        // Инвокер (Dota 2): royal cape, gold collar, swept blonde hair & orbiting Quas/Wex/Exort orbs!
        FillShadedEllipse(canvas, cx, bodyY + 0.4f * s, 7.6f * s, 5.2f * s, alpha, 142, 48, 66, 72, 22, 38);
        FillRoundRect(canvas, cx - 5.4f * s, bodyY - 4.2f * s, cx + 5.4f * s, bodyY - 1.2f * s, 1.4f * s, alpha, 244, 236, 214);
        FillRoundRect(canvas, cx - 4.8f * s, bodyY - 3.8f * s, cx + 4.8f * s, bodyY - 2.6f * s, 0.6f * s, alpha, 238, 194, 72);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.2f * s, 8.8f * s, alpha, 248, 224, 198, 218, 184, 152);
        // Swept golden-blonde elven hair
        FillShadedEllipse(canvas, cx, hy - 5.2f * s, 9.6f * s, 4.6f * s, alpha, 255, 228, 118, 218, 168, 52);
        FillTri(canvas, cx - 8.2f * s, hy - 4.2f * s, cx - 10.6f * s, hy - 1.0f * s, cx - 6.8f * s, hy - 1.5f * s, alpha, 238, 196, 78);
        FillTri(canvas, cx + 8.2f * s, hy - 4.2f * s, cx + 10.6f * s, hy - 1.0f * s, cx + 6.8f * s, hy - 1.5f * s, alpha, 238, 196, 78);
        // Orbiting Quas (blue), Wex (magenta), Exort (orange-gold) orbs!
        static const uint8_t kOrbC[3][3] = { { 78, 206, 255 }, { 226, 98, 255 }, { 255, 164, 48 } };
        for (int oi = 0; oi < 3; ++oi) {
            float ang = m_animTime * 2.5f + oi * 2.094f;
            float ox = cx + cosf(ang) * 11.4f * s;
            float oy = hy - 3.0f * s + sinf(ang) * 4.4f * s;
            FillCircle(canvas, ox, oy, 3.0f * s, A(95), kOrbC[oi][0], kOrbC[oi][1], kOrbC[oi][2]);
            FillCircle(canvas, ox, oy, 1.9f * s, alpha, kOrbC[oi][0], kOrbC[oi][1], kOrbC[oi][2]);
            FillCircle(canvas, ox - 0.5f * s, oy - 0.5f * s, 0.7f * s, alpha, 255, 255, 255);
        }
        DrawEyeOverlays(canvas, cx - 3.0f * s, cx + 3.0f * s, hy + 0.3f * s, s * 0.9f, alpha, true, 245, 248, 255, blinkAmt, lookX, lookY);
        DrawCuteMouth(canvas, cx, hy + 3.6f * s, s, alpha);
        break;
    }

    case ChibiType::AntiMage: {
        // Анти-Маг (Dota 2): sleek purple/violet attire, mohawk, glowing mana eyes & twin curved glaives!
        DrawRingArc(canvas, cx - 9.0f * s, bodyY - 2.0f * s, 4.0f * s, 1.0f * s, alpha, 178, 118, 255);
        DrawRingArc(canvas, cx + 9.0f * s, bodyY - 2.0f * s, 4.0f * s, 1.0f * s, alpha, 178, 118, 255);
        FillShadedEllipse(canvas, cx, bodyY + 0.4f * s, 7.2f * s, 4.9f * s, alpha, 98, 62, 138, 42, 24, 68);
        FillRoundRect(canvas, cx - 5.2f * s, bodyY - 2.0f * s, cx + 5.2f * s, bodyY + 0.4f * s, 0.8f * s, alpha, 218, 186, 116);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.1f * s, 8.9f * s, alpha, 224, 198, 232, 178, 146, 196);
        // Dark violet mohawk stripe
        FillTri(canvas, cx - 2.4f * s, hy - 8.2f * s, cx, hy - 12.2f * s, cx + 2.4f * s, hy - 8.2f * s, alpha, 68, 36, 98);
        // Fierce purple brow mask
        FillRoundRect(canvas, cx - 6.8f * s, hy - 2.4f * s, cx + 6.8f * s, hy + 2.2f * s, 1.6f * s, A(240), 74, 34, 108);
        DrawEyeOverlays(canvas, cx - 3.0f * s, cx + 3.0f * s, hy + 0.0f * s, s * 0.9f, alpha, true, 212, 152, 255, blinkAmt, lookX, lookY);
        break;
    }

    case ChibiType::Juggernaut: {
        // Джаггернаут (Dota 2): iconic carved ivory-crimson mask, katana & flowing red scarf!
        DrawCapsule(canvas, cx + 6.0f * s, bodyY - 1.0f * s, cx + 11.8f * s, bodyY - 8.5f * s, 0.9f * s, alpha, 242, 218, 142);
        FillShadedEllipse(canvas, cx, bodyY + 0.5f * s, 7.6f * s, 5.0f * s, alpha, 176, 86, 48, 106, 42, 24);
        FillRoundRect(canvas, cx - 5.6f * s, bodyY - 4.0f * s, cx + 5.6f * s, bodyY - 1.8f * s, 1.0f * s, alpha, 214, 52, 48);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.1f * s, 9.0f * s, alpha, 246, 238, 222, 214, 198, 174);
        // Crimson samurai mask markings
        FillRoundRect(canvas, cx - 6.6f * s, hy - 6.2f * s, cx + 6.6f * s, hy - 3.2f * s, 1.2f * s, alpha, 214, 54, 48);
        FillTri(canvas, cx - 4.0f * s, hy + 3.0f * s, cx, hy + 7.2f * s, cx + 4.0f * s, hy + 3.0f * s, alpha, 198, 52, 46);
        // Slit glowing mask eyes
        FillRoundRect(canvas, cx - 4.8f * s, hy - 0.8f * s, cx - 1.2f * s, hy + 1.0f * s, 0.5f * s, alpha, 255, 196, 82);
        FillRoundRect(canvas, cx + 1.2f * s, hy - 0.8f * s, cx + 4.8f * s, hy + 1.0f * s, 0.5f * s, alpha, 255, 196, 82);
        break;
    }

    case ChibiType::ShadowFiend: {
        // Шэдоу Финд / СФ (Dota 2): obsidian-crimson shadow demon with blazing soul flames & curved horns!
        float fP = 0.5f + 0.5f * sinf(m_animTime * 4.8f);
        FillCircle(canvas, cx, bodyY - 2.0f * s, (8.5f + fP * 1.6f) * s, A(62), 255, 68, 36);
        FillShadedEllipse(canvas, cx, bodyY + 0.5f * s, 7.6f * s, 5.2f * s, alpha, 44, 20, 26, 16, 8, 12);
        FillEllipse(canvas, cx, bodyY - 0.4f * s, 4.2f * s, 2.8f * s, A(210), 255, 92, 34);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        // Curved demonic horns
        FillTri(canvas, cx - 6.6f * s, hy - 4.8f * s, cx - 11.4f * s, hy - 11.2f * s, cx - 3.6f * s, hy - 7.8f * s, alpha, 42, 18, 22);
        FillTri(canvas, cx + 6.6f * s, hy - 4.8f * s, cx + 11.4f * s, hy - 11.2f * s, cx + 3.6f * s, hy - 7.8f * s, alpha, 42, 18, 22);
        FillShadedSphere(canvas, cx, hy + 0.1f * s, 9.0f * s, alpha, 46, 22, 28, 18, 8, 12, 255, 84, 38);
        // Blazing crimson-amber eyes
        FillEllipse(canvas, cx - 3.2f * s + lookX * 0.4f, hy - 0.2f * s + lookY * 0.35f, 2.0f * s, 1.3f * s, alpha, 255, 112, 42);
        FillEllipse(canvas, cx + 3.2f * s + lookX * 0.4f, hy - 0.2f * s + lookY * 0.35f, 2.0f * s, 1.3f * s, alpha, 255, 112, 42);
        FillCircle(canvas, cx - 3.2f * s + lookX * 0.4f, hy - 0.2f * s, 0.8f * s, alpha, 255, 240, 140);
        FillCircle(canvas, cx + 3.2f * s + lookX * 0.4f, hy - 0.2f * s, 0.8f * s, alpha, 255, 240, 140);
        break;
    }

    case ChibiType::CrystalMaiden: {
        // Кристал Мейден / ЦМ (Dota 2): frosty blue hooded cape, golden blonde hair & glowing ice crystal staff!
        DrawCapsule(canvas, cx + 7.4f * s, bodyY + 3.5f * s, cx + 9.2f * s, hy - 5.5f * s, 0.8f * s, alpha, 142, 196, 232);
        FillCircle(canvas, cx + 9.3f * s, hy - 6.6f * s, 2.6f * s, A(95), 112, 232, 255);
        FillTri(canvas, cx + 9.3f * s, hy - 9.4f * s, cx + 7.4f * s, hy - 6.4f * s, cx + 11.2f * s, hy - 6.4f * s, alpha, 206, 248, 255);
        FillShadedEllipse(canvas, cx, bodyY + 0.5f * s, 7.6f * s, 5.2f * s, alpha, 108, 196, 248, 46, 112, 192);
        FillRoundRect(canvas, cx - 5.4f * s, bodyY - 3.6f * s, cx + 5.4f * s, bodyY - 1.4f * s, 1.2f * s, alpha, 242, 248, 255);
        DrawHands(canvas, type, cx, bodyY, s, alpha, beat, walkPhase);
        FillShadedSphere(canvas, cx, hy + 0.2f * s, 8.9f * s, alpha, 252, 232, 214, 224, 192, 168);
        // Blonde bangs + icy blue hood
        FillShadedEllipse(canvas, cx, hy - 5.2f * s, 9.5f * s, 4.4f * s, alpha, 118, 206, 252, 62, 136, 214);
        FillEllipse(canvas, cx, hy - 3.4f * s, 7.8f * s, 2.4f * s, alpha, 255, 232, 132);
        DrawEyeOverlays(canvas, cx - 3.0f * s, cx + 3.0f * s, hy + 0.4f * s, s * 0.92f, alpha, false, 88, 204, 255, blinkAmt, lookX, lookY);
        DrawCuteMouth(canvas, cx, hy + 3.6f * s, s, alpha);
        break;
    }
    }

    DrawEmotionProps(canvas, type, cx, hy, s, alpha);

    // Subtle idle / active click-poke signature aura
    if (m_pokeTimer > 0.02f || m_dodgeTimer > 0.15f) {
        DrawActionSignature(canvas, type, cx, hy, s, alpha, true);
    }

    // Unlockable Friendship Level accessories (Lv 2..5!)
    int fLvl = FriendshipLevelFromXp(m_friendshipXp);
    if (fLvl >= 2) {
        auto Af = [&](uint8_t bA) -> uint8_t { return static_cast<uint8_t>(Div255(static_cast<uint32_t>(bA) * alpha)); };
        // Lv 2: Cozy bright teal-ice mini scarf under chin
        FillRoundRect(canvas, cx - 5.2f * s, hy + 5.8f * s, cx + 5.2f * s, hy + 8.0f * s, 1.0f * s, Af(225), 96, 212, 255);
        if (fLvl >= 3) {
            // Lv 3: Floating golden mini star orbiting slightly right-top
            float sx = cx + 9.2f * s + sinf(m_animTime * 2.4f) * 1.1f * s;
            float sy = hy - 5.8f * s + cosf(m_animTime * 3.1f) * 1.6f * s;
            FillCircle(canvas, sx, sy, 1.6f * s, Af(240), 255, 224, 96);
            FillCircle(canvas, sx, sy, 2.7f * s, Af(80), 255, 232, 128);
        }
        if (fLvl >= 4) {
            // Lv 4: Sleek mini golden crown atop head!
            float cyTop = hy - 8.2f * s;
            FillRoundRect(canvas, cx - 4.2f * s, cyTop - 1.6f * s, cx + 4.2f * s, cyTop + 0.6f * s, 0.6f * s, Af(245), 255, 206, 62);
            FillTri(canvas, cx - 4.2f * s, cyTop - 1.4f * s, cx - 2.0f * s, cyTop - 4.4f * s, cx - 0.6f * s, cyTop - 1.4f * s, Af(245), 255, 220, 92);
            FillTri(canvas, cx - 1.4f * s, cyTop - 1.4f * s, cx, cyTop - 5.0f * s, cx + 1.4f * s, cyTop - 1.4f * s, Af(250), 255, 232, 118);
            FillTri(canvas, cx + 0.6f * s, cyTop - 1.4f * s, cx + 2.0f * s, cyTop - 4.4f * s, cx + 4.2f * s, cyTop - 1.4f * s, Af(245), 255, 220, 92);
        }
        if (fLvl >= 5) {
            // Lv 5: Shimmering rainbow halo sparkles orbiting hero
            for (int k = 0; k < 3; ++k) {
                float ph = m_animTime * 2.8f + k * 2.094f;
                float hx = cx + cosf(ph) * 11.2f * s;
                float hyS = hy - 1.0f * s + sinf(ph) * 6.5f * s;
                uint8_t rr = static_cast<uint8_t>(160 + 95 * cosf(ph));
                uint8_t gg = static_cast<uint8_t>(160 + 95 * cosf(ph + 2.094f));
                uint8_t bb = static_cast<uint8_t>(160 + 95 * cosf(ph + 4.188f));
                FillCircle(canvas, hx, hyS, 1.35f * s, Af(235), rr, gg, bb);
            }
        }
    }
}

void ChibiEngine::DrawDuo(const ChibiCanvas& canvas, ChibiType host, ChibiType guest,
                          float hostX, float guestX, float cy, float scale, uint8_t alpha,
                          float lookX, float lookY, float audioBass, bool perchedLegs) const {
    if (alpha < 8 || !canvas.pixels) return;
    DuoRelation rel = GetDuoRelation(host, guest);
    float s = scale;
    float midX = (hostX + guestX) * 0.5f;
    float sway = sinf(m_animTime * 4.2f) * 1.4f * s;

    float hx = hostX + ((rel == DuoRelation::Friends) ? -fabsf(sway) * 0.45f : 0.0f);
    float gx = guestX + ((rel == DuoRelation::Friends) ? fabsf(sway) * 0.45f : 0.0f);

    Draw(canvas, guest, gx, cy + 0.5f * s, s * 0.84f, static_cast<uint8_t>(alpha * 0.94f),
         1.2f * s, lookY, audioBass, perchedLegs);
    Draw(canvas, host, hx, cy, s, alpha, lookX, lookY, audioBass, perchedLegs);

    auto A = [&](uint8_t bA) -> uint8_t { return static_cast<uint8_t>(Div255(static_cast<uint32_t>(bA) * alpha)); };
    float midY = cy - 1.0f * s + sinf(m_animTime * 5.0f) * 1.8f * s;
    float clashScale = 0.75f + 0.35f * sinf(m_animTime * 9.5f);

    if (rel == DuoRelation::Rivals) {
        uint8_t c1R = 255, c1G = 135, c1B = 38;
        uint8_t c2R = 115, c2G = 230, c2B = 255;
        if (host == ChibiType::SpiderMan || guest == ChibiType::Venom) {
            c1R = 235; c1G = 242; c1B = 255; c2R = 48; c2G = 22; c2B = 64;
        }
        DrawCapsule(canvas, gx + 4.0f * s, cy, midX, midY, 0.85f * s, A(210), c1R, c1G, c1B);
        DrawCapsule(canvas, hx - 4.0f * s, cy, midX, midY, 0.85f * s, A(210), c2R, c2G, c2B);
        FillCircle(canvas, midX, midY, 2.7f * s * clashScale, A(235), 255, 245, 195);
    } else if (rel == DuoRelation::PowerCombo) {
        DrawCapsule(canvas, gx + 3.0f * s, cy - 1.0f * s, midX, midY - 2.0f * s, 0.8f * s, A(210), 255, 224, 68);
        DrawCapsule(canvas, midX, midY - 2.0f * s, hx - 3.0f * s, cy - 1.0f * s, 0.8f * s, A(210), 115, 232, 255);
        FillCircle(canvas, midX, midY - 2.0f * s, 2.4f * s * clashScale, A(240), 235, 250, 255);
    } else {
        float by = cy - 9.5f * s - fabsf(sinf(m_animTime * 4.2f)) * 2.5f * s;
        FillCircle(canvas, midX - 1.0f * s, by, 1.2f * s, A(235), 255, 118, 168);
        FillCircle(canvas, midX + 1.0f * s, by, 1.2f * s, A(235), 255, 118, 168);
        FillTri(canvas, midX - 2.1f * s, by + 0.3f * s, midX + 2.1f * s, by + 0.3f * s, midX, by + 2.6f * s, A(235), 255, 118, 168);
    }
}

} // namespace ds
