#pragma once
#include "formats.h"
#include "math3d.h"
#include <citro3d.h>
#include <cstdint>

class SkelMesh;
class TexCache;

class VfxSystem {
public:
    static constexpr int kMaxParticles = 128;
    static constexpr int kMaxAfterimages = 3;

    bool init();
    void shutdown();
    void clear();

    void update(float dt);
    void buildBillboards(const Vec3& camRight, const Vec3& camUp);

    void drawParticles(const C3D_Mtx& view, int uWorldMV, int uWorldUvOffset, int uWorldColorTint, TexCache& texCache) const;

    // Emitters
    void spawnDust(const Vec3& pos, int count = 5);
    void spawnSparks(const Vec3& pos, int count = 6, u8 r = 255, u8 g = 225, u8 b = 120);
    void spawnKickRing(const Vec3& pos);
    void spawnSlashArc(const Vec3& pos, float yaw, int comboStep, bool indignationTier2, bool indignationTier3);
    void spawnHitBurst(const Vec3& pos, u8 r = 255, u8 g = 235, u8 b = 155);
    void spawnDeathBurst(const Vec3& pos);
    void spawnSparkle(const Vec3& pos, int count = 8, u8 r = 130, u8 g = 255, u8 b = 180);
    void spawnHealRing(const Vec3& pos);
    void spawnShards(const Vec3& pos, int count = 10, u8 r = 215, u8 g = 185, u8 b = 155);
    void spawnBubblePop(const Vec3& pos);
    void spawnWarpVortex(const Vec3& pos);
    void spawnTrail(const Vec3& pos, u8 r = 215, u8 g = 235, u8 b = 255);
    void spawnDreamMotes(float dt);
    void spawnPortalMote(const Vec3& pos);

    // Sybil speed afterimages (stores pose snapshot matrix)
    void pushAfterimage(const C3D_Mtx& model, const Mat3x4* skinMtx, uint32_t numBones,
                        float r, float g, float b);
    struct Afterimage {
        bool active = false;
        float life = 0.0f;
        float maxLife = 0.25f;
        float r = 0.4f, g = 0.75f, b = 1.0f;
        C3D_Mtx model{};
        uint32_t numBones = 0;
        Mat3x4 skinMtx[80]{};
    };
    const Afterimage* afterimages() const { return afterimages_; }
    int activeParticleCount() const { return activeVerts_ / 6; }
    int activeAfterimageCount() const {
        int c = 0;
        for (int i = 0; i < kMaxAfterimages; ++i) if (afterimages_[i].active) ++c;
        return c;
    }

private:
    struct Particle {
        bool active = false;
        Vec3 pos{0, 0, 0};
        Vec3 vel{0, 0, 0};
        float life = 0.0f;
        float maxLife = 0.4f;
        float size0 = 0.2f;
        float size1 = 0.5f;
        float gravity = 0.0f;
        u8 r = 255, g = 255, b = 255;
        u8 a = 220;
        uint8_t spriteTile = 0;
        bool additive = true;
    };

    Particle pool_[kMaxParticles]{};
    Afterimage afterimages_[kMaxAfterimages]{};
    int nextAfterimage_ = 0;
    float moteTimer_ = 0.0f;

    C3D_Tex spriteTex_{};
    bool spriteTexReady_ = false;
    P3WorldVert* vbo_ = nullptr;
    C3D_BufInfo bufInfo_{};
    int activeVerts_ = 0;
    int alphaVerts_ = 0;
    int addVerts_ = 0;

    void emit(const Vec3& pos, const Vec3& vel, float life, float s0, float s1,
              float grav, u8 r, u8 g, u8 b, u8 a,
              uint8_t spriteTile = 0, bool additive = true);
    static float randf(float lo, float hi);
};
