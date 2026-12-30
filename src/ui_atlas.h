#pragma once
#include <citro2d.h>
#include <cstdint>

enum class UiSpriteId : int {
    HudBackground = 0,
    HudBase,
    HeartOuter,
    HeartFill,
    PowerBar,
    KeySmall,
    BigKey,
    HeartPieceBack,
    HeartPiece1,
    HeartPiece2,
    HeartPiece3,
    HeartPieceFull,
    HeartPiecePartial,
    HeartPieceBgFull,
    UiBg,
    UiPauseTop,
    TabButtonHover,
    LockonIcon,
    IconAttack,
    IconGreaves,
    IconSlide,
    IconPlunge,
    IconClingGem,
    IconLight,
    IconProjectile,
    IconIndignation,
    IconSlideJump,
    IconChargeAttack,
    IconRecovery,
    IconHeliacalPower,
    IconPilgrimage,
    IconGraces,
    IconClearMind,
    IconEmpathy,
    IconMartialProwess,
    IconMemento,
    Count
};

class UiAtlas {
public:
    bool load(const char* t3xPath, const char* binPath);
    void shutdown();
    bool loaded() const { return loaded_; }

    // Draw sprite with optional normalized sub-rect [u0..u1, v0..v1] (e.g. half-heart u: 0..0.5)
    void drawSprite(UiSpriteId id, float x, float y, float w, float h, float z,
                    u32 tint = 0xFFFFFFFFu, float tintBlend = 0.0f,
                    float subU0 = 0.0f, float subV0 = 0.0f,
                    float subU1 = 1.0f, float subV1 = 1.0f,
                    bool flipX = false) const;

    void drawSpriteRotated(UiSpriteId id, float cx, float cy, float w, float h, float z,
                           float rotRad, u32 tint = 0xFFFFFFFFu, float tintBlend = 0.0f) const;

private:
    #pragma pack(push, 1)
    struct SpriteRect {
        float u0, v0, u1, v1;
        uint16_t w, h;
    };
    #pragma pack(pop)

    bool loaded_ = false;
    C3D_Tex tex_{};
    float bLeft_ = 0.0f, bRight_ = 1.0f, bTop_ = 1.0f, bBottom_ = 0.0f;
    SpriteRect rects_[(int)UiSpriteId::Count]{};
    int count_ = 0;
};

class BitmapFont {
public:
    bool load(const char* t3xPath, const char* binPath);
    void shutdown();
    bool loaded() const { return loaded_; }

    float lineHeight() const { return float(lineH_); }
    float measureWidth(const char* text, float scale = 1.0f) const;

    void drawText(const char* text, float x, float y, float z, float scale, u32 col,
                  bool dropShadow = true) const;
    void drawCentered(const char* text, float cx, float y, float z, float scale, u32 col,
                      bool dropShadow = true) const;
    void drawWrapped(const char* text, float x, float y, float maxWidth, float z,
                     float scale, u32 col, int maxLines = 16) const;

private:
    #pragma pack(push, 1)
    struct Glyph {
        float u0, v0, u1, v1;
        uint16_t w, h;
        int16_t xoff, yoff, adv;
    };
    #pragma pack(pop)

    bool loaded_ = false;
    C3D_Tex tex_{};
    float bLeft_ = 0.0f, bRight_ = 1.0f, bTop_ = 1.0f, bBottom_ = 0.0f;
    uint16_t lineH_ = 16;
    uint16_t ascent_ = 12;
    uint16_t firstChar_ = 32;
    uint16_t count_ = 0;
    Glyph glyphs_[96]{};
};
