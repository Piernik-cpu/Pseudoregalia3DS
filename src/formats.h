#pragma once
#include <cstdint>

#pragma pack(push, 1)

struct P3TXHeader {
    char magic[4]; // "P3TX"
    uint32_t count;
};

struct P3TXEntry {
    uint16_t id;
    uint16_t width;
    uint16_t height;
    uint8_t format;    // 0=ETC1, 1=ETC1A4, 2=RGBA5551
    uint8_t hasAlpha;
};

struct P3ZHeader {
    char magic[4]; // "P3Z1"
    uint32_t version; // 2
    float spawnPos[3];
    float spawnYaw;
    uint32_t numMaterials;
    uint32_t numChunks;
    uint32_t numColTris;
    uint32_t numBvhNodes;
    uint32_t numActors;
    // v2 ambience block
    uint8_t clearRgb[3];
    uint8_t fogRgb[3];
    uint8_t ambKeyRgb[3];
    uint8_t ambShadeRgb[3];
    float fogStart;
    float fogEnd;
    float fogDensity;
    float ambIntensity;
    float farZ;
    uint32_t zoneFlags; // bit 0: hasSkySphere, bit 1: isDarkCapable
    uint32_t numLightTransitions;
};

struct P3ZLightTransition {
    float pos[3];
    float extent[3];
    float targetIntensity;
    uint32_t pad;
};

struct P3ZMaterial {
    int16_t texId;
    uint8_t blendMode; // 0=opaque, 1=masked, 2=translucent
    uint8_t twoSided;
    uint8_t tint[4];
    uint8_t flags;     // bit 0: unlit/emissive, bit 1: additive, bit 2: uvScroll
    uint8_t pad0;
    int16_t uvScrollU; // 1/1000 uv/sec
    int16_t uvScrollV; // 1/1000 uv/sec
    uint16_t pad1;
};

struct P3SMHeader {
    char magic[4]; // "P3SM"
    uint32_t version; // 1
    int16_t texId;
    uint8_t blendMode;
    uint8_t flags; // bit 0: unlit, bit 1: additive, bit 2: twoSided
    uint32_t numVertices;
    uint32_t numIndices;
};

struct P3ZChunkHeader {
    float aabbMin[3];
    float aabbMax[3];
    float sphereCenter[3];
    float sphereRadius;
    uint16_t materialIndex;
    uint16_t pad;
    uint32_t numVertices;
    uint32_t numIndices;
};

struct P3WorldVert {
    float pos[3];
    int8_t nrm[4];
    uint8_t col[4];
    float uv[2];
};

struct P3ColTri {
    float v0[3];
    float v1[3];
    float v2[3];
    float normal[3];
    uint32_t flags;
};

struct P3BvhNode {
    float aabbMin[3];
    float aabbMax[3];
    int32_t leftOrFirst;
    uint16_t triCount;
    uint16_t rightOffset;
};

struct P3ZActor {
    uint8_t type;
    uint8_t subtype;
    uint16_t flags;
    int16_t propMeshId;
    int16_t linkedIdx[4];
    float pos[3];
    float rot[3];
    float scale[3];
    float extent[3];
    float deltaPos[3];
    float fparam[4];
    int32_t iparam[2];
    char tag[32];
    char param[32];
};

struct P3SKHeader {
    char magic[4]; // "P3SK"
    uint32_t version; // 2
    uint32_t numBones;
    uint32_t numBatches;
    int16_t socketBoneIdx;
    uint16_t pad;
};

struct P3SKBone {
    int32_t parent;
    float refTrans[3];
    float refQuat[4];
    float refScale[3];
    float invBind[12]; // 3x4 row-major
};

struct P3SKBatchHeader {
    int16_t texId;
    uint8_t paletteSize;
    uint8_t pad;
    uint8_t palette[20];
    uint32_t numVertices;
    uint32_t numIndices;
};

struct P3SkelVert {
    float pos[3];
    int8_t nrm[4];
    float uv[2];
    uint8_t boneIdx[4]; // Pre-multiplied by 3
    uint8_t boneWgt[4];
};

struct P3ANHeader {
    char magic[4]; // "P3AN"
    uint32_t version;
    uint32_t numBones;
    float duration;
    uint32_t numFrames;
};

struct P3ANBonePose {
    float trans[3];
    float quat[4];
};

struct P3ADHeader {
    char magic[4]; // "P3AD"
    uint32_t sampleRate;
    uint32_t sampleCount;
    uint32_t loopStart;
    uint32_t loopEnd;
    uint16_t channels;
    uint16_t pad;
    int16_t coefs[16];
    uint16_t initPs;
    int16_t initYn1;
    int16_t initYn2;
    uint16_t pad2;
};

static_assert(sizeof(P3ADHeader) == 64, "P3ADHeader must be 64 bytes");

struct P3MPHeaderV2 {
    char magic[4];          // "P3MP"
    uint32_t version;       // 2
    float aspectRatio;      // canvasW / canvasH
    float contentRect[4];   // [u0, v0, u1, v1] inside 256x256 texture
    float affineU[4];       // global fallback: u = m0*x + m1*y + m2*z + m3
    float affineV[4];       // global fallback: v = n0*x + n1*y + n2*z + n3
    float axisSign[2];      // dominant horizontal/vertical signs for room-local
    uint8_t axisIdx[2];     // 0=x, 1=y, 2=z for (u, v) inside a room volume
    uint16_t numRooms;
    uint16_t numExits;
};

struct P3MPRoom {
    int16_t roomId;
    uint16_t flags;         // bit 0: hasWorldVolume
    float uvBBox[4];        // [u0, v0, u1, v1] in normalized canvas [0..1]
    float uvCenter[2];      // [cu, cv]
    float worldMin[3];      // union BP_MapVolume AABB min (engine meters)
    float worldMax[3];      // union BP_MapVolume AABB max (engine meters)
};

struct P3MPExit {
    float uv[2];
    int16_t exitId;
    uint16_t pad;
    char label[24];         // e.g. "to CASTLE SANSA"
};

#pragma pack(pop)
