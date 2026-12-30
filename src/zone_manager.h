#pragma once
#include "zone.h"
#include "zone_arena.h"
#include "player.h"
#include "camera.h"
#include "map_ui.h"
#include "audio.h"
#include "actors.h"
#include "enemies.h"
#include "boss.h"
#include "renderer.h"
#include "ui_hud.h"
#include "vfx.h"
#include "tex_cache.h"

class ZoneManager {
public:
    static constexpr int kNumZones = 9;
    static const char* zoneName(int idx);
    static const char* zoneDisplayName(int idx);
    static const char* zoneBgmPath(int idx);
    static int findZoneIndex(const char* name);

    bool transitionTo(const char* zoneName, const char* startTag,
                      ZoneArena& arena, TexCache& texCache,
                      Renderer& renderer, TopHUD& hud,
                      Player& player, PlayerCamera& cam,
                      BottomMapUI& mapUI, AudioSystem& audio,
                      WorldActors& actors, EnemySystem& enemies,
                      KeeperBoss& keeper, PrincessBoss& boss,
                      VfxSystem& vfx, WorldFlags& flags,
                      bool keeperDefeated, bool princessDefeated);

    const Zone& zone() const { return zone_; }
    int currentZoneIndex() const { return curZoneIdx_; }
    const char* currentZoneName() const { return zoneName(curZoneIdx_); }
    const char* currentDisplayName() const { return zoneDisplayName(curZoneIdx_); }
    uint32_t transitionCount() const { return transitions_; }

private:
    Zone zone_;
    int curZoneIdx_ = 0;
    uint32_t transitions_ = 0;
};
