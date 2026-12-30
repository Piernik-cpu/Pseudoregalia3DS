#pragma once
#include "math3d.h"
#include "zone.h"
#include "skel.h"
#include "tex_cache.h"
#include "prop_mesh.h"
#include "vfx.h"
#include "actors.h"
#include "enemies.h"
#include "boss.h"
#include <citro3d.h>
#include <vector>

class Renderer {
public:
    bool init();
    void shutdown();

    void onZoneLoaded(const Zone& zone);
    void setDarkRoomMul(float mul) { darkMul_ = mul; }
    float darkRoomMul() const { return darkMul_; }
    void setAnimTime(float sec) { worldTime_ = sec; }

    void prepareFrame(const Zone& zone, const C3D_Mtx& view, const Vec3& camPos,
                      float fovDeg, float nearZ, float farZ, float iod, float screenDist,
                      WorldActors& actors, EnemySystem& enemies);

    void renderEye(C3D_RenderTarget* target, const Zone& zone, const SkelMesh& sybil,
                   const PropMeshCache& props, const VfxSystem& vfx,
                   const WorldActors& actors, const EnemySystem& enemies,
                   const KeeperBoss& keeper, const PrincessBoss& boss,
                   const C3D_Mtx& sybilModel, const C3D_Mtx& camPosMtx,
                   const Vec3& camPos, const C3D_Mtx& view,
                   bool hasDreamBreaker, bool hasAscendantLight, bool weaponThrown,
                   const ThrownWeapon& thrownWeapon,
                   float fovDeg, float nearZ, float farZ, float iod, float screenDist,
                   TexCache& texCache, bool hideSybil = false);

    void renderTitleEye(C3D_RenderTarget* target, const SkelMesh& sybil, const VfxSystem& vfx,
                        const C3D_Mtx& sybilModel, const C3D_Mtx& view,
                        float fovDeg, float nearZ, float farZ, float iod, float screenDist,
                        TexCache& texCache);

    uint32_t visibleChunks() const { return (uint32_t)(visibleOpaque_.size() + visibleTrans_.size()); }
    uint32_t visibleTransChunks() const { return (uint32_t)visibleTrans_.size(); }
    uint32_t drawnTriangles() const { return drawnTris_; }
    uint32_t cmdBufGuardTrips() const { return cmdBufGuardTrips_; }

    void cycleDebugRenderMode() { debugMode_ = (debugMode_ + 1) & 3; }
    int debugRenderMode() const { return debugMode_; }
    const char* debugRenderModeName() const {
        static const char* kNames[4] = {"OFF", "NO_PASS2", "NO_FOG", "FULL_RST"};
        return kNames[debugMode_ & 3];
    }

private:
    DVLB_s* worldDvlb_ = nullptr;
    shaderProgram_s worldProg_{};
    int uWorldProj_ = -1;
    int uWorldMV_ = -1;
    int uWorldUvOffset_ = -1;
    int uWorldColorTint_ = -1;
    C3D_AttrInfo worldAttr_{};

    DVLB_s* skelDvlb_ = nullptr;
    shaderProgram_s skelProg_{};
    int uSkelProj_ = -1;
    int uSkelView_ = -1;
    int uSkelLight_ = -1;
    int uSkelAmb_ = -1;
    int uSkelDiff_ = -1;
    int uSkelBones_ = -1;
    C3D_AttrInfo skelAttr_{};

    C3D_FogLut fogLut_{};
    u32 fogColorBgr_ = 0x28141A;
    u32 clearColor565_ = rgb565Clear(0x1A, 0x14, 0x28);
    float darkMul_ = 1.0f;
    float worldTime_ = 0.0f;

    float skelAmb_[3]{0.55f, 0.52f, 0.62f};
    float skelDiff_[3]{0.78f, 0.75f, 0.72f};

    std::vector<uint32_t> visibleOpaque_;
    std::vector<uint32_t> visibleTrans_;
    uint32_t drawnTris_ = 0;
    uint32_t cmdBufGuardTrips_ = 0;
    int debugMode_ = 0;

    void buildZoneFog(const ZoneAmbience& amb, float nearZ, float farZ);
};
