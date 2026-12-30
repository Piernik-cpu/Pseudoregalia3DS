#pragma once
#include "formats.h"
#include "math3d.h"
#include <3ds.h>
#include <atomic>
#include <cstdio>
#include <cstdint>

enum class SfxId : int {
    // Movement (0..14)
    Jump = 0,
    Land,
    Slide,
    LongJump,
    HighJump,
    BackFlip,
    PlungeWhoosh,
    PlungeLand,
    WallKick,
    WallJump,
    WallRide,
    WallBad,
    LedgeGrab,
    Bunnyhop,
    Skid,
    // Footsteps (15..20)
    StepStone1,
    StepStone2,
    StepStone3,
    StepWater,
    Climb1,
    Climb2,
    // Combat (21..29)
    AtkSwish1,
    AtkSwish2,
    AtkSwish3,
    HitEnemy,
    ChargeReady,
    ProjFire,
    Reflect,
    Guard,
    NoWeapon,
    // Player status (30..34)
    HealStep,
    HealDone,
    HitPlayer,
    PlayerDie,
    PlayerRez,
    // Regular enemies (35..41)
    EnemyDie,
    HornBlow,
    MaidCast,
    StatueStep,
    StatueSwing,
    WardCharge,
    WardFire,
    // Boss 1: Strong Eyes bank (42..45)
    KeeperHowl,
    KeeperSlam,
    KeeperEmbed,
    KeeperFall,
    // Boss 2: Princess bank (46..52)
    PrincessShot,
    PrincessRapid,
    PrincessHurt,
    PrincessCharge,
    PrincessSpin,
    PrincessClap,
    VortexOpen,
    // World actors (53..65)
    Save,
    UpgradeGet,
    KeyGet,
    SwitchHit,
    DoorSlide,
    DoorStop,
    BubblePop,
    BubbleBreak,
    RockBreak,
    GlassBreak,
    AxeWhoosh,
    Stalactite,
    TrialGate,
    // Environment (66)
    MirrorFirst,
    // UI / System (67..74)
    UiNav,
    UiSelect,
    UiCancel,
    LockOn,
    LockOff,
    DeleteSave,
    DialogueEnd,
    StartGame,
    Count
};

class AudioSystem {
public:
    static constexpr int kNumSfx = (int)SfxId::Count; // 75

    bool init();
    void shutdown();

    bool startBGM(const char* romfsPath);
    void startBGMDelayed(const char* romfsPath, float delaySec);
    void fadeOutTo(const char* romfsPath, float fadeSec = 0.35f);
    void stopBGM();
    void update(float dt);
    void updateBGM() { update(1.0f / 60.0f); }

    // Boss bank lazy loader: 0 = unload boss banks, 1 = Keeper, 2 = Princess
    void loadBossBank(int bank);

    void updateListener(const Vec3& pos, const Vec3& rightVec);
    void playSFX(SfxId id, float volume = 0.85f, float pitchJitter = 0.0f);
    void playSFX3D(SfxId id, const Vec3& worldPos, float volume = 0.85f, float maxDist = 28.0f);

    void setBgmVolume(float vol);
    void setSfxVolume(float vol) { sfxVol_ = vol; }

    bool dspAvailable() const { return dspOk_; }
    Result ndspInitResult() const { return ndspRc_; }
    bool bgmPlaying() const { return bgmActive_; }
    size_t sfxLinearBytes() const { return sfxLinearBytes_; }
    int sfxLoadedCount() const;
    int activeVoiceCount() const;
    int activeBossBank() const { return activeBossBank_; }
    uint32_t sfxStealCount() const { return sfxStealCount_; }
    uint32_t consumeBgmRefills() {
        uint32_t r = bgmRefillsThisFrame_;
        bgmRefillsThisFrame_ = 0;
        return r;
    }
    bool consumeBgmLoaded() {
        bool v = bgmLoadedThisFrame_;
        bgmLoadedThisFrame_ = false;
        return v;
    }
    const char* currentBgmPath() const { return curBgmPath_; }

private:
    static constexpr int kBgmChn = 0;
    static constexpr int kFirstVoiceChn = 2;
    static constexpr int kNumVoices = 22; // ndsp channels 2..23
    static constexpr size_t kBgmRamCapBytes = 2304 * 1024; // 2.25 MB fits all 11 BGM tracks
    static constexpr size_t kBgmChunkBytes = 64 * 1024;    // multiple of 8 bytes (~5.2s/chunk at 22 kHz)
    static constexpr int kBgmStreamSlots = 3;

    bool dspOk_ = false;
    Result ndspRc_ = 0;
    bool bgmActive_ = false;
    bool bgmInRam_ = false;
    bool bgmLoadedThisFrame_ = false;
    uint32_t bgmRefillsThisFrame_ = 0;
    uint32_t sfxStealCount_ = 0;
    uint32_t sfxFailCount_ = 0;
    bool nextChunkIsLoopStart_ = true;
    float bgmVol_ = 0.55f;
    float bgmGain_ = 1.0f;
    float sfxVol_ = 0.80f;

    // Fade / delayed start state machine
    char curBgmPath_[96]{};
    char pendingBgmPath_[96]{};
    float fadeDur_ = 0.35f;
    float fadeTimer_ = 0.0f;
    float startDelayTimer_ = 0.0f;
    enum class BgmFade { None, FadeOut, FadeIn } fadeState_ = BgmFade::None;

    FILE* bgmFile_ = nullptr;
    P3ADHeader bgmHdr_{};
    ndspAdpcmData bgmAdpcm_[kBgmStreamSlots]{};
    ndspWaveBuf bgmWave_[kBgmStreamSlots]{};
    uint8_t* bgmRamBuf_ = nullptr;
    uint32_t bgmDataStart_ = 0;
    uint32_t bgmDataBytes_ = 0;
    uint32_t bgmFilePos_ = 0;
    uint32_t bgmSamplesPlayed_ = 0;

    // Background reader thread fallback (only used if a track ever exceeds kBgmRamCapBytes)
    uint8_t* bgmStreamBuf_[kBgmStreamSlots]{};
    uint32_t bgmSlotBytes_[kBgmStreamSlots]{};
    uint32_t bgmSlotSamples_[kBgmStreamSlots]{};
    bool bgmSlotLoopStart_[kBgmStreamSlots]{};
    std::atomic<uint8_t> bgmSlotState_[kBgmStreamSlots]{}; // 0=empty, 1=ready, 2=queued
    std::atomic<bool> bgmThreadStop_{false};
    LightEvent bgmWake_{};
    Thread bgmThread_ = nullptr;

    struct SfxSample {
        bool loaded = false;
        P3ADHeader hdr{};
        uint8_t* buf = nullptr;
        uint32_t dataBytes = 0;
    };

    struct Voice {
        bool active = false;
        uint32_t age = 0;
        ndspAdpcmData adpcm{};
        ndspWaveBuf wave{};
    };

    SfxSample sfx_[kNumSfx]{};
    Voice voices_[kNumVoices]{};
    uint32_t voiceCounter_ = 0;
    int activeBossBank_ = 0;
    size_t sfxLinearBytes_ = 0;

    Vec3 listenerPos_{0, 0, 0};
    Vec3 listenerRight_{1, 0, 0};
    uint32_t rngState_ = 0x12345678u;

    bool loadSfxFile(int idx, const char* romfsPath);
    void unloadSfx(int idx);
    void muteAndClearChn(int chn);
    void fillBgmBuffer(int idx);
    void submitStreamSlot(int idx);
    void stopBgmStreamThread();
    static void bgmThreadEntry(void* arg);
    void bgmThreadLoop();
    void applyBgmMix();
    int allocVoice();
    void playOnVoice(SfxId id, float vol, float pan, float pitchScale);
    float randJitter(float amount);
};
