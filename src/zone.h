#pragma once
#include "formats.h"
#include "math3d.h"
#include "zone_arena.h"
#include <citro3d.h>
#include <cstdint>

struct ZoneChunk {
    float aabbMin[3];
    float aabbMax[3];
    float sphereCenter[3];
    float sphereRadius;
    uint16_t materialIndex;
    uint32_t numIndices;
    uint16_t* indices;
    C3D_BufInfo bufInfo;
};

struct ZoneAmbience {
    uint8_t clearRgb[3]{0x1A, 0x14, 0x28};
    uint8_t fogRgb[3]{0x1A, 0x14, 0x28};
    uint8_t ambKeyRgb[3]{0xFF, 0xF9, 0xEF};
    uint8_t ambShadeRgb[3]{0x49, 0x18, 0x8D};
    float fogStart = 7.0f;
    float fogEnd = 42.0f;
    float fogDensity = 0.5f;
    float ambIntensity = 0.6f;
    float farZ = 115.0f;
    uint32_t zoneFlags = 0; // bit 0: hasSkySphere, bit 1: isDarkCapable
};

class Zone {
public:
    bool load(const char* romfsPath, ZoneArena& arena);

    const Vec3& spawnPos() const { return spawnPos_; }
    float spawnYaw() const { return spawnYaw_; }
    const ZoneAmbience& ambience() const { return ambience_; }

    uint32_t numMaterials() const { return numMaterials_; }
    const P3ZMaterial* materials() const { return materials_; }

    uint32_t numChunks() const { return numChunks_; }
    const ZoneChunk* chunks() const { return chunks_; }

    uint32_t numColTris() const { return numColTris_; }
    const P3ColTri* colTris() const { return colTris_; }

    uint32_t numBvhNodes() const { return numBvhNodes_; }
    const P3BvhNode* bvhNodes() const { return bvhNodes_; }

    uint32_t numActors() const { return numActors_; }
    const P3ZActor* actors() const { return actors_; }

    uint32_t numLightTransitions() const { return numLightTransitions_; }
    const P3ZLightTransition* lightTransitions() const { return lightTransitions_; }

private:
    void clear();
    bool loadFile(const char* assetPath, ZoneArena& arena);

    Vec3 spawnPos_{0.0f, 2.0f, 0.0f};
    float spawnYaw_ = 0.0f;
    ZoneAmbience ambience_{};

    uint32_t numMaterials_ = 0;
    P3ZMaterial* materials_ = nullptr;

    uint32_t numChunks_ = 0;
    ZoneChunk* chunks_ = nullptr;

    uint32_t numColTris_ = 0;
    P3ColTri* colTris_ = nullptr;

    uint32_t numBvhNodes_ = 0;
    P3BvhNode* bvhNodes_ = nullptr;

    uint32_t numActors_ = 0;
    P3ZActor* actors_ = nullptr;

    uint32_t numLightTransitions_ = 0;
    P3ZLightTransition* lightTransitions_ = nullptr;
};
