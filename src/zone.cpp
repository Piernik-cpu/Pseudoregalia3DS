#include "zone.h"
#include "asset_path.h"
#include "o3ds_logger.h"
#include <cstdio>
#include <cstring>

namespace {
char sZoneIoBuf[65536];

struct ScopedZoneFile {
    FILE* f = nullptr;
    ~ScopedZoneFile() {
        if (f) std::fclose(f);
    }
};
} // namespace

void Zone::clear() {
    numMaterials_ = numChunks_ = numColTris_ = numBvhNodes_ = numActors_ = numLightTransitions_ = 0;
    materials_ = nullptr;
    chunks_ = nullptr;
    colTris_ = nullptr;
    bvhNodes_ = nullptr;
    actors_ = nullptr;
    lightTransitions_ = nullptr;
}

bool Zone::load(const char* assetPath, ZoneArena& arena) {
    // The arena was reset, so the previous zone's pointers are dead. On any failure leave an empty zone.
    clear();
    if (loadFile(assetPath, arena)) return true;
    clear();
    return false;
}

bool Zone::loadFile(const char* assetPath, ZoneArena& arena) {
    char fullPath[128];
    AssetPath::resolve(assetPath, fullPath, sizeof(fullPath));
    ScopedZoneFile sf;
    sf.f = std::fopen(fullPath, "rb");
    if (!sf.f) {
        O3dsLogger::instance().logAssetError("Zone::load", 1, fullPath);
        return false;
    }
    std::setvbuf(sf.f, sZoneIoBuf, _IOFBF, sizeof(sZoneIoBuf));
    FILE* f = sf.f;

    P3ZHeader hdr{};
    if (std::fread(&hdr, sizeof(hdr), 1, f) != 1 || std::memcmp(hdr.magic, "P3Z1", 4) != 0 || hdr.version != 2) {
        O3dsLogger::instance().logAssetError("Zone::load", 2, fullPath);
        return false;
    }

    spawnPos_ = {hdr.spawnPos[0], hdr.spawnPos[1], hdr.spawnPos[2]};
    spawnYaw_ = hdr.spawnYaw;
    numMaterials_ = hdr.numMaterials;
    numChunks_ = hdr.numChunks;
    numColTris_ = hdr.numColTris;
    numBvhNodes_ = hdr.numBvhNodes;
    numActors_ = hdr.numActors;

    std::memcpy(ambience_.clearRgb, hdr.clearRgb, 3);
    std::memcpy(ambience_.fogRgb, hdr.fogRgb, 3);
    std::memcpy(ambience_.ambKeyRgb, hdr.ambKeyRgb, 3);
    std::memcpy(ambience_.ambShadeRgb, hdr.ambShadeRgb, 3);
    ambience_.fogStart = hdr.fogStart;
    ambience_.fogEnd = hdr.fogEnd;
    ambience_.fogDensity = hdr.fogDensity;
    ambience_.ambIntensity = hdr.ambIntensity;
    ambience_.farZ = (hdr.farZ >= 60.0f) ? hdr.farZ : 115.0f;
    ambience_.zoneFlags = hdr.zoneFlags;
    numLightTransitions_ = hdr.numLightTransitions;

    materials_ = (P3ZMaterial*)arena.allocHeap(sizeof(P3ZMaterial) * numMaterials_);
    if (!materials_ || std::fread(materials_, sizeof(P3ZMaterial), numMaterials_, f) != numMaterials_) {
        O3dsLogger::instance().logAssetError("Zone::load", 3, fullPath);
        return false;
    }

    chunks_ = (ZoneChunk*)arena.allocHeap(sizeof(ZoneChunk) * numChunks_);
    if (!chunks_) {
        O3dsLogger::instance().logAssetError("Zone::load", 4, fullPath);
        return false;
    }

    for (uint32_t i = 0; i < numChunks_; ++i) {
        P3ZChunkHeader ch{};
        if (std::fread(&ch, sizeof(ch), 1, f) != 1) {
            O3dsLogger::instance().logAssetError("Zone::load", 5, fullPath);
            return false;
        }

        size_t vbytes = sizeof(P3WorldVert) * ch.numVertices;
        size_t ibytes = sizeof(uint16_t) * ch.numIndices;
        size_t ibytesAligned = (ibytes + 3) & ~size_t(3);

        void* vbo = arena.allocLinear(vbytes, 16);
        uint16_t* ibo = (uint16_t*)arena.allocLinear(ibytesAligned, 16);
        if (!vbo || !ibo) {
            O3dsLogger::instance().logAssetError("Zone::load", 6, fullPath);
            return false;
        }

        if (std::fread(vbo, 1, vbytes, f) != vbytes) {
            O3dsLogger::instance().logAssetError("Zone::load", 7, fullPath);
            return false;
        }
        if (std::fread(ibo, 1, ibytesAligned, f) != ibytesAligned) {
            O3dsLogger::instance().logAssetError("Zone::load", 7, fullPath);
            return false;
        }

        ZoneChunk& c = chunks_[i];
        std::memcpy(c.aabbMin, ch.aabbMin, sizeof(c.aabbMin));
        std::memcpy(c.aabbMax, ch.aabbMax, sizeof(c.aabbMax));
        std::memcpy(c.sphereCenter, ch.sphereCenter, sizeof(c.sphereCenter));
        c.sphereRadius = ch.sphereRadius;
        c.materialIndex = ch.materialIndex;
        c.numIndices = ch.numIndices;
        c.indices = ibo;

        BufInfo_Init(&c.bufInfo);
        BufInfo_Add(&c.bufInfo, vbo, sizeof(P3WorldVert), 4, 0x3210);
    }

    arena.flushLinear();

    if (numColTris_ > 0) {
        colTris_ = (P3ColTri*)arena.allocLinear(sizeof(P3ColTri) * numColTris_, 16);
        if (!colTris_ || std::fread(colTris_, sizeof(P3ColTri), numColTris_, f) != numColTris_) {
            O3dsLogger::instance().logAssetError("Zone::load", 8, fullPath);
            return false;
        }
    }
    if (numBvhNodes_ > 0) {
        bvhNodes_ = (P3BvhNode*)arena.allocHeap(sizeof(P3BvhNode) * numBvhNodes_);
        if (!bvhNodes_ || std::fread(bvhNodes_, sizeof(P3BvhNode), numBvhNodes_, f) != numBvhNodes_) {
            O3dsLogger::instance().logAssetError("Zone::load", 9, fullPath);
            return false;
        }
    }
    if (numActors_ > 0) {
        actors_ = (P3ZActor*)arena.allocHeap(sizeof(P3ZActor) * numActors_);
        if (!actors_ || std::fread(actors_, sizeof(P3ZActor), numActors_, f) != numActors_) {
            O3dsLogger::instance().logAssetError("Zone::load", 10, fullPath);
            return false;
        }
    }
    if (numLightTransitions_ > 0) {
        lightTransitions_ = (P3ZLightTransition*)arena.allocHeap(sizeof(P3ZLightTransition) * numLightTransitions_);
        if (!lightTransitions_ || std::fread(lightTransitions_, sizeof(P3ZLightTransition), numLightTransitions_, f) != numLightTransitions_) {
            O3dsLogger::instance().logAssetError("Zone::load", 11, fullPath);
            return false;
        }
    } else {
        lightTransitions_ = nullptr;
    }

    return true;
}
