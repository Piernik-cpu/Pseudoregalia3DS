#pragma once
#include "formats.h"
#include "zone.h"
#include "player.h"
#include "progression.h"
#include "math3d.h"
#include <citro2d.h>
#include <tex3ds.h>
#include <cstdint>
#include <vector>

enum class BottomMode {
    FullMap = 0,
    SplitCamMap = 1,
    Diagnostics = 2,
};

class BottomMapUI {
public:
    bool init();
    void shutdown();

    bool loadZoneMap(const char* zoneName, int zoneIndex);
    void handleTouch(bool touchDown, bool touchHeld, int tx, int ty,
                     float& outCamOrbitX, float& outCamOrbitY);
    void draw(const Zone& zone, const Player& player, const GameProgression& prog,
              const char* diagText, bool mapRevealAssist = false,
              bool bossActive = false, const Vec3& bossPos = {0, 0, 0});

    BottomMode mode() const { return mode_; }
    void setMode(BottomMode m) { mode_ = m; }
    void cycleMode();
    void setZoneIndex(int idx) { zoneIdx_ = idx; }

private:
    BottomMode mode_ = BottomMode::SplitCamMap;
    C3D_Tex mapTex_{};
    Tex3DS_SubTexture subTex_{};
    C2D_Image mapImg_{};
    bool hasMap_ = false;
    bool isPrincessArena_ = false;
    int zoneIdx_ = 0;

    float aspectRatio_ = 1.0f;
    float contentRect_[4]{0.0f, 0.0f, 1.0f, 1.0f};
    float affineU_[4]{};
    float affineV_[4]{};
    float axisSign_[2]{1.0f, 1.0f};
    uint8_t axisIdx_[2]{0, 2};
    std::vector<P3MPRoom> rooms_;
    std::vector<P3MPExit> exits_;

    float zoom_ = 1.0f;
    float panX_ = 0.0f, panY_ = 0.0f;
    bool recenterPending_ = false;

    bool dragging_ = false;
    int prevTx_ = 0, prevTy_ = 0;
    float pulseTimer_ = 0.0f;

    C2D_TextBuf textBuf_ = nullptr;

    int findRoomForPos(const Zone& zone, const Vec3& pos) const;
    const P3MPRoom* findRoomEntry(int roomId) const;
    void worldToCanvasUV(const Vec3& pos, int roomId, float& outU, float& outV) const;
    void drawDiamond(float cx, float cy, float r, float z, u32 col) const;
};
