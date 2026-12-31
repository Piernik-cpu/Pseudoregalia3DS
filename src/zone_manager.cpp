#include "zone_manager.h"
#include "o3ds_logger.h"
#include <cstdio>
#include <cstring>
#include <strings.h>

namespace {
struct ZoneMeta {
    const char* name;
    const char* displayName;
    const char* bgm;
};

constexpr ZoneMeta kZones[ZoneManager::kNumZones] = {
    {"ZONE_Dungeon",          "Dilapidated Dungeon", "audio/bgm_dungeon.p3adpcm"},
    {"ZONE_LowerCastle",      "Castle Sansa",        "audio/bgm_lowercastle.p3adpcm"},
    {"ZONE_Exterior",         "Empty Bailey",        "audio/bgm_exterior.p3adpcm"},
    {"Zone_Library",          "Listless Library",    "audio/bgm_library.p3adpcm"},
    {"Zone_Caves",            "The Underbelly",      "audio/bgm_caves.p3adpcm"},
    {"Zone_Theatre",          "Twilight Theatre",    "audio/bgm_theatre.p3adpcm"},
    {"Zone_Tower",            "Tower Remains",       "audio/bgm_tower.p3adpcm"},
    {"Zone_Upper",            "Sansa Keep",          "audio/bgm_upper.p3adpcm"},
    {"Zone_PrincessChambers", "The Great Door",      "audio/bgm_boss_princess.p3adpcm"},
};
} // namespace

const char* ZoneManager::zoneName(int idx) {
    if (idx < 0 || idx >= kNumZones) return kZones[0].name;
    return kZones[idx].name;
}

const char* ZoneManager::zoneDisplayName(int idx) {
    if (idx < 0 || idx >= kNumZones) return kZones[0].displayName;
    return kZones[idx].displayName;
}

const char* ZoneManager::zoneBgmPath(int idx) {
    if (idx < 0 || idx >= kNumZones) return kZones[0].bgm;
    return kZones[idx].bgm;
}

int ZoneManager::findZoneIndex(const char* name) {
    if (!name) return -1;
    for (int i = 0; i < kNumZones; ++i) {
        if (strcasecmp(name, kZones[i].name) == 0) return i;
    }
    return -1;
}

bool ZoneManager::transitionTo(const char* name, const char* startTag,
                               ZoneArena& arena, TexCache& texCache,
                               Renderer& renderer, TopHUD& hud,
                               Player& player, PlayerCamera& cam,
                               BottomMapUI& mapUI, AudioSystem& audio,
                               WorldActors& actors, EnemySystem& enemies,
                               KeeperBoss& keeper, PrincessBoss& boss,
                               VfxSystem& vfx, WorldFlags& flags,
                               bool keeperDefeated, bool princessDefeated) {
    int idx = findZoneIndex(name);
    if (idx < 0) {
        O3dsLogger::instance().logAssetError("ZoneMgr::find", -1, name ? name : "null");
        return false;
    }

    int prevZoneIdx = curZoneIdx_;
    uint32_t prevEvicts = texCache.evictionCount();
    uint32_t tStart = (uint32_t)svcGetSystemTick();
    O3dsLogger::instance().setIoBusy(true);

    arena.reset();
    char path[96];
    std::snprintf(path, sizeof(path), "zones/%s.p3z", kZones[idx].name);
    if (!zone_.load(path, arena)) {
        uint32_t tFail = (uint32_t)svcGetSystemTick();
        O3dsLogger::instance().setIoBusy(false);
        O3dsLogger::instance().logZoneLoad(
            prevZoneIdx, idx, transitions_, false,
            tFail - tStart, 0, 0, tFail - tStart,
            0, 0, 0, 0, 0,
            (uint32_t)(arena.linearUsed() / 1024), (uint32_t)(arena.heapUsed() / 1024),
            O3dsLogger::queryFreeAppHeapKB(),
            (uint32_t)(linearSpaceFree() / 1024),
            (uint32_t)(vramSpaceFree() / 1024),
            texCache.loadedCount(), texCache.evictionCount() - prevEvicts,
            texCache.linearFallbackActive(),
            0.0f, 0.0f, 0.0f, startTag);
        return false;
    }
    uint32_t tAfterFile = (uint32_t)svcGetSystemTick();

    // Preload zone textures outside C3D_FrameBegin..C3D_FrameEnd
    const P3ZMaterial* mats = zone_.materials();
    for (uint32_t i = 0; i < zone_.numMaterials(); ++i) {
        if (mats[i].texId >= 0) {
            texCache.preload(mats[i].texId);
        }
    }
    uint32_t tAfterTex = (uint32_t)svcGetSystemTick();

    curZoneIdx_ = idx;
    ++transitions_;
    vfx.clear();
    renderer.onZoneLoaded(zone_);

    Vec3 spawnPos = zone_.spawnPos();
    float spawnYaw = zone_.spawnYaw();
    if (startTag && startTag[0] != '\0') {
        const P3ZActor* za = zone_.actors();
        for (uint32_t i = 0; i < zone_.numActors(); ++i) {
            if (za[i].type == 0 && strncasecmp(za[i].tag, startTag, 32) == 0) {
                spawnPos = {za[i].pos[0], za[i].pos[1], za[i].pos[2]};
                spawnYaw = za[i].rot[1];
                break;
            }
        }
    }

    // Ensure spawn yaw faces into the room away from any nearby TransitionZone doorway
    {
        const P3ZActor* za = zone_.actors();
        Vec3 fwd{std::sin(spawnYaw), 0.0f, std::cos(spawnYaw)};
        for (uint32_t i = 0; i < zone_.numActors(); ++i) {
            if (za[i].type != 1) continue;
            Vec3 toTr{za[i].pos[0] - spawnPos.x, 0.0f, za[i].pos[2] - spawnPos.z};
            float d2 = lengthSq(toTr);
            if (d2 > 0.01f && d2 < 8.0f * 8.0f) {
                if (dot(fwd, normalize(toTr)) > 0.35f) {
                    spawnYaw += 3.14159265f;
                }
                break;
            }
        }
    }

    player.init(spawnPos, spawnYaw);
    cam.init(spawnYaw);
    actors.loadFromZone(zone_, curZoneIdx_, flags, texCache, spawnPos);
    enemies.loadFromZone(zone_, texCache);
    keeper.loadFromZone(zone_, keeperDefeated, texCache);
    if (idx == 0 && keeperDefeated) actors.restoreKeeperKey(flags, keeper.pos());
    boss.loadFromZone(zone_, princessDefeated, texCache);
    mapUI.loadZoneMap(kZones[idx].name, curZoneIdx_);
    audio.loadBossBank(idx == 0 ? 1 : (idx == 8 ? 2 : 0));
    audio.fadeOutTo(kZones[idx].bgm, 0.35f);
    hud.triggerZoneBanner(kZones[idx].displayName, 3.2f);

    if (!flags.hasRespawn) {
        std::snprintf(flags.respawnZone, sizeof(flags.respawnZone), "%s", kZones[idx].name);
        flags.respawnPos = spawnPos;
        flags.respawnYaw = spawnYaw;
    }

    uint32_t tEnd = (uint32_t)svcGetSystemTick();
    O3dsLogger::instance().setIoBusy(false);
    O3dsLogger::instance().logZoneLoad(
        prevZoneIdx, idx, transitions_, true,
        tAfterFile - tStart, tAfterTex - tAfterFile, tEnd - tAfterTex, tEnd - tStart,
        zone_.numMaterials(), zone_.numChunks(), zone_.numColTris(),
        zone_.numBvhNodes(), zone_.numActors(),
        (uint32_t)(arena.linearUsed() / 1024), (uint32_t)(arena.heapUsed() / 1024),
        O3dsLogger::queryFreeAppHeapKB(),
        (uint32_t)(linearSpaceFree() / 1024),
        (uint32_t)(vramSpaceFree() / 1024),
        texCache.loadedCount(), texCache.evictionCount() - prevEvicts,
        texCache.linearFallbackActive(),
        spawnPos.x, spawnPos.y, spawnPos.z, startTag);
    return true;
}
