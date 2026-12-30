#pragma once
#include "math3d.h"
#include "zone.h"
#include "player.h"
#include "progression.h"
#include "skel.h"
#include "prop_mesh.h"
#include "vfx.h"
#include "audio.h"
#include <citro3d.h>
#include <cstdint>

class EnemySystem {
public:
    static constexpr int kMaxEnemies = 64;
    static constexpr int kMaxProjectiles = 32;
    static constexpr int kNumArchetypes = 8;

    bool initGraphics();
    void shutdownGraphics();

    void loadFromZone(const Zone& zone, TexCache& texCache);
    void update(const Zone& zone, Player& player, GameProgression& prog, float dt,
                VfxSystem& vfx, AudioSystem& audio,
                const DynamicCollider* dyn, int dynCount,
                bool& outHitEnemy, bool& outPlayerHurt, bool& outReflected);

    bool findLockOnTarget(const Vec3& playerPos, const Vec3& camFwd, Vec3& outTarget) const;
    void prepareVisible(const Frustum& fL, const Frustum& fR, bool stereo, const Vec3& camPos, float farZ);
    void drawSkinned(const C3D_Mtx& proj, const C3D_Mtx& view,
                     int uProj, int uView, int uLight, int uAmb, int uDiff, int uBones,
                     TexCache& texCache,
                     float ambR, float ambG, float ambB,
                     float diffR, float diffG, float diffB) const;
    void drawProjectiles(const C3D_Mtx& view, int uWorldMV, int uWorldUvOffset, int uWorldColorTint,
                         const PropMeshCache& props, TexCache& texCache) const;

    int aliveCount() const;

private:
    struct Archetype {
        SkelMesh mesh;
        AnimClip idle;
        AnimClip walk;
        AnimClip atk;
        bool loaded = false;
    };

    struct Enemy {
        uint8_t kind = 0; // 0=Egg, 1=Horn, 2=Maid, 3=Statue, 4=Jumper, 5=Floater, 6=Ward, 7=Wheel
        bool alive = false;
        Vec3 pos{0, 0, 0};
        Vec3 home{0, 0, 0};
        Vec3 vel{0, 0, 0};
        float yaw = 0.0f;
        float hp = 30.0f;
        float maxHp = 30.0f;
        float stateTimer = 0.0f;
        float hitFlash = 0.0f;
        float animTime = 0.0f;
        float phase = 0.0f;
        bool attacking = false;
    };

    struct Projectile {
        bool active = false;
        bool reflected = false;
        uint8_t kind = 0; // 0=horn, 1=maid, 2=ward
        Vec3 pos{0, 0, 0};
        Vec3 vel{0, 0, 0};
        float life = 0.0f;
    };

    Archetype arch_[kNumArchetypes];
    Enemy enemies_[kMaxEnemies]{};
    int enemyCount_ = 0;
    Projectile projs_[kMaxProjectiles]{};

    static constexpr int kMaxCachedPoses = 32;
    static constexpr int kMaxRenderedEnemies = 24;
    int visEnemies_[kMaxEnemies]{};
    int visEnemyCount_ = 0;
    int visProjs_[kMaxProjectiles]{};
    int visProjCount_ = 0;
    Mat3x4 visSkin_[kMaxCachedPoses][48]{};
    uint32_t visSkinBones_[kMaxCachedPoses]{};

    void spawnProjectile(uint8_t kind, const Vec3& pos, const Vec3& vel);
    void ensureArchetype(int kind, TexCache& texCache);
    void unloadUnused(const bool needed[kNumArchetypes]);
};
