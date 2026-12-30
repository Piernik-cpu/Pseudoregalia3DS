#pragma once
#include "formats.h"
#include "math3d.h"
#include "tex_cache.h"
#include <citro3d.h>
#include <cstdint>

enum class PropId : int {
    SkySphere = 0,
    UpgradeOrb = 1,
    JumpBubble = 2,
    SilverOrb = 3,
    EnemyOrb = 4,
    BounceHitter = 5,
    HpHitable = 6,
    TrialGate = 7,
    ForceWall = 8,
    SaveCrystal = 9,
    SmallKey = 10,
    BigKey = 11,
    LockedDoor = 12,
    DoorLock = 13,
    AxeSwing = 14,
    AxeTop = 15,
    Stalactite = 16,
    ChainPlane = 17,
    ClimbPole = 18,
    MovingBlock = 19,
    FirstMirror = 20,
    RestChair = 21,
    BreakableBlock = 22,
    MainWeapon = 23,
    KeeperSword = 24,
    Lever = 25,
    Megadoor = 26,
    Count = 27
};

struct PropMesh {
    bool loaded = false;
    int16_t texId = -1;
    uint8_t blendMode = 0;
    uint8_t flags = 0; // bit 0: unlit, bit 1: additive, bit 2: twoSided
    uint32_t numIndices = 0;
    Vec3 localMin{0, 0, 0};
    Vec3 localMax{0, 0, 0};
    void* vbo = nullptr;
    uint16_t* ibo = nullptr;
    C3D_BufInfo bufInfo{};
};

class PropMeshCache {
public:
    bool init();
    void shutdown();

    void preloadAll(TexCache& texCache);
    bool ensureLoaded(int id, TexCache& texCache);
    const PropMesh* get(int id) const;

    void draw(int id, const C3D_Mtx& view, const C3D_Mtx& model,
              int uWorldMV, int uWorldUvOffset, int uWorldColorTint,
              TexCache& texCache,
              float tintR = 1.0f, float tintG = 1.0f, float tintB = 1.0f, float tintA = 1.0f,
              float uvOffX = 0.0f, float uvOffY = 0.0f) const;

private:
    PropMesh props_[(int)PropId::Count]{};
    static const char* pathForId(int id);
};
