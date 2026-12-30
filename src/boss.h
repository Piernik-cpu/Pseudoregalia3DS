#pragma once
#include "math3d.h"
#include "zone.h"
#include "skel.h"
#include "prop_mesh.h"
#include "vfx.h"
#include "audio.h"
#include "player.h"
#include "progression.h"
#include "tex_cache.h"
#include <citro3d.h>

class KeeperBoss {
public:
    static constexpr int kMaxRocks = 12;

    bool init();
    void shutdown();

    void loadFromZone(const Zone& zone, bool alreadyDefeated, TexCache& texCache);
    bool activate(TexCache& texCache, AudioSystem& audio);
    void update(const Zone& zone, Player& player, GameProgression& prog, float dt,
                VfxSystem& vfx, AudioSystem& audio,
                bool& outHitBoss, bool& outPlayerHurt, bool& outDefeatedNow);

    void drawSkinned(const C3D_Mtx& proj, const C3D_Mtx& view,
                     int uProj, int uView, int uLight, int uAmb, int uDiff, int uBones,
                     TexCache& texCache,
                     float ambR, float ambG, float ambB,
                     float diffR, float diffG, float diffB) const;
    void drawProps(const C3D_Mtx& view, int uWorldMV, int uWorldUvOffset, int uWorldColorTint,
                   const PropMeshCache& props, TexCache& texCache) const;

    bool spawned() const { return spawned_; }
    bool active() const { return active_; }
    bool defeated() const { return defeated_; }
    float hp() const { return hp_; }
    float maxHp() const { return maxHp_; }
    Vec3 pos() const { return pos_; }
    int encounterId() const { return encId_; }

private:
    SkelMesh mesh_;
    AnimClip idle_, walk_, atk1_, atk2_, atkRev_, charge_, wake_;
    bool loaded_ = false;
    bool spawned_ = false;
    bool active_ = false;
    bool defeated_ = false;
    int encId_ = 1;
    int phase_ = 1;

    Vec3 home_{0, 0, 0};
    Vec3 pos_{0, 0, 0};
    float yaw_ = 0.0f;
    float hp_ = 240.0f;
    float maxHp_ = 240.0f;
    float hitFlash_ = 0.0f;
    float stateTimer_ = 1.6f;
    float animTime_ = 0.0f;
    int moveIdx_ = 0;
    int curState_ = 0; // 0=walk, 1=howl, 2=swipe, 3=jump, 4=slam, 5=barrage, 6=backstep, 7=stagger

    struct Rock {
        bool active = false;
        Vec3 pos{0, 0, 0};
        Vec3 vel{0, 0, 0};
        float life = 0.0f;
    } rocks_[kMaxRocks]{};

    void spawnRock(const Vec3& p, const Vec3& v);
    bool ensureLoaded(TexCache& texCache);
};

class PrincessBoss {
public:
    static constexpr int kMaxWarpPoints = 16;
    static constexpr int kMaxBossOrbs = 32;

    bool init();
    void shutdown();

    void loadFromZone(const Zone& zone, bool alreadyDefeated, TexCache& texCache);
    void update(const Zone& zone, Player& player, GameProgression& prog, float dt,
                VfxSystem& vfx, AudioSystem& audio,
                bool& outHitBoss, bool& outPlayerHurt, bool& outDefeatedNow);

    void drawSkinned(const C3D_Mtx& proj, const C3D_Mtx& view,
                     int uProj, int uView, int uLight, int uAmb, int uDiff, int uBones,
                     TexCache& texCache,
                     float ambR, float ambG, float ambB,
                     float diffR, float diffG, float diffB) const;
    void drawOrbs(const C3D_Mtx& view, int uWorldMV, int uWorldUvOffset, int uWorldColorTint,
                  const PropMeshCache& props, TexCache& texCache) const;

    bool active() const { return active_; }
    bool defeated() const { return defeated_; }
    float hp() const { return hp_; }
    float maxHp() const { return maxHp_; }
    Vec3 pos() const { return pos_; }

private:
    SkelMesh mesh_;
    AnimClip idle_, clap_, fire1_, fireSpin_, charge_, hurt_, melee1_, melee2_, spin_;
    bool meshLoaded_ = false;
    bool active_ = false;
    bool defeated_ = false;
    int phase_ = 1;
    bool phase2Staggered_ = false;

    Vec3 pos_{0, 0, 0};
    float yaw_ = 0.0f;
    float hp_ = 300.0f;
    float maxHp_ = 300.0f;
    float hitFlash_ = 0.0f;
    float warpTimer_ = 4.0f;
    float attackTimer_ = 1.8f;
    float animTime_ = 0.0f;
    int animState_ = 0; // 0=idle, 1=fire1, 2=firespin, 3=melee1, 4=melee2, 5=spin, 6=clap, 7=charge, 8=hurt
    float actionLockTimer_ = 0.0f;

    Vec3 warpPoints_[kMaxWarpPoints]{};
    int warpCount_ = 0;
    int curWarp_ = 0;

    struct Orb {
        bool active = false;
        bool homing = false;
        bool reflected = false;
        Vec3 pos{0, 0, 0};
        Vec3 vel{0, 0, 0};
        float life = 0.0f;
    } orbs_[kMaxBossOrbs]{};

    void spawnOrb(const Vec3& pos, const Vec3& vel, bool homing);
};
