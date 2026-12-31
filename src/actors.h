#pragma once
#include "math3d.h"
#include "zone.h"
#include "player.h"
#include "progression.h"
#include "prop_mesh.h"
#include "skel.h"
#include "vfx.h"
#include "collision.h"
#include "audio.h"
#include <citro3d.h>
#include <cstdint>
#include <vector>

struct PendingTransition {
    bool triggered = false;
    char targetZone[32]{};
    char startTag[32]{};
};

struct WorldFlags {
    uint32_t collectedMask[16]{}; // 512 persistent bits across 9 zones (zoneIdx*56 + local)
    char respawnZone[24] = "ZONE_Dungeon";
    Vec3 respawnPos{0.0f, 2.0f, 0.0f};
    float respawnYaw = 0.0f;
    bool hasRespawn = false;
    bool mirrorSeen = false;
    float timeTrialBest[10]{};
    int8_t timeTrialMedal[10]{};
};

struct ActorPopupEvent {
    enum Kind { None, Upgrade, HeartPiece, Dialogue, Note, Toast } kind = None;
    int id = 0;
    char title[48]{};
    char body[360]{};
};

class WorldActors {
public:
    static constexpr int kMaxActors = 320;
    static constexpr int kMaxDynColliders = 128;

    bool initGraphics();
    void shutdownGraphics();

    void loadFromZone(const Zone& zone, int zoneIndex, const WorldFlags& flags, TexCache& texCache,
                      const Vec3& spawnPos = {0.0f, 0.0f, 0.0f});
    void resetTransitionAnchor(const Vec3& pos);
    void setEncounterLocked(int encId, bool locked);
    void spawnSmallKey(const Vec3& pos);
    void restoreKeeperKey(const WorldFlags& flags, const Vec3& pos);
    bool isRestPoint(const Vec3& feetPos) const;
    void prepareVisible(const Frustum& fL, const Frustum& fR, bool stereo, const Vec3& camPos, float farZ);

    void update(const Zone& zone, int zoneIndex, Player& player, GameProgression& prog,
                WorldFlags& flags, bool interactDown, float dt,
                VfxSystem& vfx, AudioSystem& audio,
                PendingTransition& outTrans, ActorPopupEvent& outPopup,
                bool& outStartKeeperBoss, bool& outSaveNow);

    const DynamicCollider* dynamicColliders() const { return dynCols_; }
    int dynamicColliderCount() const { return dynColCount_; }

    // Time trial HUD info
    bool trialActive() const { return trialRunning_; }
    float trialTimer() const { return trialTimer_; }
    int trialGatesPassed() const { return trialGatesPassed_; }
    int trialGatesTotal() const { return trialGatesTotal_; }
    float trialGoalGold() const { return trialGoals_[2]; }
    float trialGoalSilver() const { return trialGoals_[1]; }
    float trialGoalBronze() const { return trialGoals_[0]; }

    // Contextual interact prompt & transition hint
    const char* interactPrompt() const { return (interactPrompt_[0] != '\0') ? interactPrompt_ : nullptr; }
    const char* transitionHint() const { return (transHint_[0] != '\0') ? transHint_ : nullptr; }

    void drawProps(const C3D_Mtx& view, int uWorldMV, int uWorldUvOffset, int uWorldColorTint,
                   const PropMeshCache& props, TexCache& texCache, float timeSec, bool translucentPass) const;
    void drawGoatlings(const C3D_Mtx& proj, const C3D_Mtx& view,
                       int uProj, int uView, int uLight, int uAmb, int uDiff, int uBones,
                       TexCache& texCache,
                       float ambR, float ambG, float ambB,
                       float diffR, float diffG, float diffB) const;

    const char* toastText() const { return (toastTimer_ > 0.0f) ? toast_ : nullptr; }
    void setToast(const char* msg, float dur = 2.5f);

    bool loadDialogues(const char* romfsPath);

private:
    struct RuntimeActor {
        uint8_t type = 0;
        uint8_t subtype = 0;
        uint16_t flags = 0;
        int16_t propMeshId = -1;
        int16_t persistIdx = -1;
        int16_t links[4]{-1, -1, -1, -1};
        bool active = true;
        bool triggered = false;
        Vec3 basePos{0, 0, 0};
        Vec3 pos{0, 0, 0};
        Vec3 rot{0, 0, 0};
        Vec3 scale{1, 1, 1};
        Vec3 extent{1, 1, 1};
        Vec3 deltaPos{0, 0, 0};
        Vec3 prevPos{0, 0, 0};
        float fparam[4]{};
        int32_t iparam[2]{};
        char tag[32]{};
        char param[32]{};
        float timer = 0.0f;
        float moveT = 0.0f;
        int dynIdx = -1;
    };

    struct DialogueEntry {
        char key[24];
        char text[360];
    };

    RuntimeActor list_[kMaxActors]{};
    int count_ = 0;
    int zoneToLocal_[1024]{};

    DynamicCollider dynCols_[kMaxDynColliders]{};
    int dynColCount_ = 0;

    SkelMesh goatlingMesh_;
    AnimClip goatlingIdle_;
    AnimClip goatlingTalk_;
    bool hasGoatlings_ = false;
    float goatTime_ = 0.0f;

    std::vector<DialogueEntry> dialogues_;

    // Time trial runtime state
    bool trialRunning_ = false;
    int activeTrialIdx_ = -1;
    int activeTrialActor_ = -1;
    float trialTimer_ = 0.0f;
    int trialGatesPassed_ = 0;
    int trialGatesTotal_ = 0;
    float trialGoals_[3]{60.0f, 40.0f, 30.0f};
    bool trialOpenOrder_ = false;

    float transGraceTimer_ = 1.8f;
    Vec3 spawnPos_{0.0f, 0.0f, 0.0f};
    bool leftSpawnZone_ = false;
    float animPhase_ = 0.0f;
    char interactPrompt_[48]{};
    char transHint_[48]{};
    char toast_[64]{};
    float toastTimer_ = 0.0f;

    int visOpaque_[kMaxActors]{};
    int visOpaqueCount_ = 0;
    int visTrans_[kMaxActors]{};
    int visTransCount_ = 0;
    int visGoatlings_[32]{};
    int visGoatlingCount_ = 0;

    void rebuildDynamicColliders();
    static bool flagGet(const WorldFlags& fl, int zoneIdx, int actorIdx);
    static void flagSet(WorldFlags& fl, int zoneIdx, int actorIdx);
};
