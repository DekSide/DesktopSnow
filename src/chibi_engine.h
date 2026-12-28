#pragma once
#include "types.h"

namespace ds {

struct ChibiCanvas {
    uint32_t* pixels = nullptr;
    int width = 0;
    int height = 0;
    float dpi = 1.0f;
};

enum class DuoRelation : int {
    Friends    = 0,
    Rivals     = 1,
    PowerCombo = 2
};

enum class ReturnAnimKind : int {
    WebSwing = 0,
    JetFlight,
    ShadowPortal,
    SmokeDash,
    WindUpdraft,
    LightningZip,
    CrescentGlide,
    GrappleZip,
    ArcLeap
};

ReturnAnimKind GetReturnAnimFor(ChibiType type);

class ChibiEngine {
public:
    void Reset();

    // Desktop & interaction signals
    void NotifyUserActivity();
    void OnWindowChanged(bool closedOrOpened, bool violentShake);
    void OnPlowEvent(bool isGiant, bool exploded);
    void OnSnowmanSpawned();
    void OnChibiClicked();
    void OnDuoSpark();
    void OnTimerFinished();
    void OnLightning();
    void OnProjectileReact(ChibiType type);

    void Update(float dt, bool cursorNear, bool hoveringChibi,
                bool audioActive, float audioBass, float highTempC);

    void Draw(const ChibiCanvas& canvas, ChibiType type, float cx, float cy,
              float scale, uint8_t alpha, float lookX, float lookY, float audioBass,
              bool perchedLegs = false, float walkPhase = 0.0f, float walkDir = 0.0f) const;

    void DrawHugging(const ChibiCanvas& canvas, ChibiType type, float cx, float cy,
                     float scale, uint8_t alpha, float phase) const;

    int PreloadAllSprites() const;
    int LoadedSpriteCount() const;
    static const uint32_t* GetSpritePixels(ChibiType type, int* outSize);
    static void ReleaseSharedSprites();

    void DrawDuo(const ChibiCanvas& canvas, ChibiType host, ChibiType guest,
                 float hostX, float guestX, float cy, float scale, uint8_t alpha,
                 float lookX, float lookY, float audioBass, bool perchedLegs = false) const;

    ChibiEmotion CurrentEmotion() const { return m_emotion; }
    bool IsIdlePerforming() const { return m_idleSec > 16.0f; }
    bool IsReacting() const { return m_dodgeTimer > 0.0f || m_pokeTimer > 0.0f || m_emotionTimer > 0.0f; }
    void SetFriendshipXp(int xp) { m_friendshipXp = xp > 0 ? xp : 0; }
    int FriendshipXp() const { return m_friendshipXp; }
    static int FriendshipLevelFromXp(int xp) {
        if (xp >= 100) return 5;
        if (xp >= 50) return 4;
        if (xp >= 25) return 3;
        if (xp >= 10) return 2;
        return 1;
    }
    static int FriendshipNextThreshold(int xp) {
        if (xp < 10) return 10;
        if (xp < 25) return 25;
        if (xp < 50) return 50;
        if (xp < 100) return 100;
        return 100;
    }
    static int FriendshipPrevThreshold(int xp) {
        if (xp < 10) return 0;
        if (xp < 25) return 10;
        if (xp < 50) return 25;
        if (xp < 100) return 50;
        return 100;
    }
    static const wchar_t* GetFriendshipTitle(int level) {
        switch (level) {
        case 2: return L"Приятель";
        case 3: return L"Друг";
        case 4: return L"Лучший друг";
        case 5: return L"Легенда";
        default: return L"Знакомый";
        }
    }
    static const wchar_t* GetFriendshipPerk(int level) {
        switch (level) {
        case 2: return L"Бонус: быстрая радость";
        case 3: return L"Бонус: звезда · XP ×1.2";
        case 4: return L"Бонус: корона · обнимашки++";
        case 5: return L"Бонус: радужная аура";
        default: return L"Побудьте вместе (5 мин = +1 XP)";
        }
    }
    static const wchar_t* GetAccessoryName(int level) {
        switch (level) {
        case 2: return L"Быстрое настроение";
        case 3: return L"Золотая звезда";
        case 4: return L"Корона героя";
        case 5: return L"Корона + Аура";
        default: return L"До 10 XP";
        }
    }

    static ChibiType GetGuestPartner(ChibiType host, int altSeed = 0);
    static DuoRelation GetDuoRelation(ChibiType a, ChibiType b);
    static const wchar_t* GetChibiDisplayName(ChibiType type);

private:
    void SetEmotion(ChibiEmotion em, float durationSec);

    void BlendPx(const ChibiCanvas& c, int x, int y, uint32_t premul) const;
    void FillCircle(const ChibiCanvas& c, float cx, float cy, float r, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const;
    void FillShadedSphere(const ChibiCanvas& c, float cx, float cy, float r, uint8_t alpha,
                          uint8_t rT, uint8_t gT, uint8_t bT, uint8_t rB, uint8_t gB, uint8_t bB,
                          uint8_t outR = 14, uint8_t outG = 16, uint8_t outB = 26) const;
    void FillEllipse(const ChibiCanvas& c, float cx, float cy, float rx, float ry, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const;
    void FillShadedEllipse(const ChibiCanvas& c, float cx, float cy, float rx, float ry, uint8_t alpha,
                           uint8_t rT, uint8_t gT, uint8_t bT, uint8_t rB, uint8_t gB, uint8_t bB,
                           uint8_t outR = 14, uint8_t outG = 16, uint8_t outB = 26) const;
    void DrawRingArc(const ChibiCanvas& c, float cx, float cy, float r, float halfT, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const;
    void DrawCapsule(const ChibiCanvas& c, float x0, float y0, float x1, float y1, float halfT, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const;
    void FillRoundRect(const ChibiCanvas& c, float x0, float y0, float x1, float y1, float rad, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const;
    void FillTri(const ChibiCanvas& c, float x0, float y0, float x1, float y1, float x2, float y2, uint8_t a, uint8_t rC, uint8_t gC, uint8_t bC) const;

    void DrawEyeOverlays(const ChibiCanvas& c, float lx, float rx, float ey, float s,
                         uint8_t alpha, bool isMaskedWhiteEyes, uint8_t ir, uint8_t ig, uint8_t ib,
                         float blinkAmt, float lookX, float lookY) const;
    void DrawCuteMouth(const ChibiCanvas& c, float mx, float my, float s, uint8_t alpha) const;
    void DrawHands(const ChibiCanvas& c, ChibiType type, float cx, float by, float s, uint8_t alpha, float beat, float walkPhase) const;
    void DrawEmotionProps(const ChibiCanvas& c, ChibiType type, float cx, float hy, float s, uint8_t alpha) const;
    void DrawActionSignature(const ChibiCanvas& c, ChibiType type, float cx, float hy, float s, uint8_t alpha, bool toLeft) const;
    void BlitSprite(const ChibiCanvas& c, int chibiIdx, float cx, float cy,
                    float drawW, float drawH, uint8_t alpha, bool flipX, float tiltRad) const;

    ChibiEmotion m_emotion = ChibiEmotion::Calm;
    float m_emotionTimer = 0.0f;
    float m_animTime = 0.0f;
    float m_blinkTimer = 2.8f;
    float m_idleSec = 0.0f;
    float m_petSec = 0.0f;
    float m_idleActionPhase = 0.0f;
    float m_dodgeTimer = 0.0f;
    float m_pokeTimer = 0.0f;
    int m_recentClicks = 0;
    float m_clickDecayTimer = 0.0f;
    int m_friendshipXp = 0;
};

} // namespace ds
