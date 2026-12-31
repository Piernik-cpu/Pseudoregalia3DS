#pragma once
#include <3ds.h>
#include <atomic>
#include <cstddef>
#include <cstdint>

struct SettingsData;

enum class LogGameplayKind : uint8_t {
    Upgrade = 0,
    HeartPiece,
    Dialogue,
    Note,
    BossStart,
    BossDefeat,
    PlayerHurt,
    PlayerDie,
    Respawn,
    SaveSlot,
    LoadSlot,
    EraseSlot,
    SettingsChanged,
    OutfitSwap,
    ZoneWarp,
    TrialStart,
    TrialEnd,
};

enum class LogAudioKind : uint8_t {
    DspInit = 0,
    BgmStart,
    BgmRefillSlow,
    VoiceSteal,
    BossBank,
};

enum LogFrameFlags : uint16_t {
    LFF_GROUNDED     = 1u << 0,
    LFF_SLIDING      = 1u << 1,
    LFF_WALLRIDING   = 1u << 2,
    LFF_ONPOLE       = 1u << 3,
    LFF_LEDGEGRAB    = 1u << 4,
    LFF_FIRSTPERSON  = 1u << 5,
    LFF_LOCKON       = 1u << 6,
    LFF_BOSS_ACTIVE  = 1u << 7,
    LFF_TRIAL_ACTIVE = 1u << 8,
    LFF_STEREO       = 1u << 9,
    LFF_IN_GAME      = 1u << 10,
    LFF_FROZEN_WORLD = 1u << 11,
    LFF_HITSTOP      = 1u << 12,
    LFF_PLUNGING     = 1u << 13,
    LFF_ATTIRE_PREV  = 1u << 14,
    LFF_BOTTOM_MODE  = 1u << 15, // reserved/unused; bottom mode encoded in bottomMode field if needed
};

class O3dsLogger {
public:
    struct FrameInput {
        uint32_t frameIdx = 0;
        uint8_t appState = 0;
        uint8_t zoneIdx = 0;
        int16_t roomId = -1;
        uint32_t dtUs = 0;
        uint16_t fpsX10 = 0;
        uint8_t simTicks = 0;
        uint8_t bottomMode = 0;

        uint32_t tInput = 0;
        uint32_t tSim = 0;
        uint32_t tAudAnimVfx = 0;
        uint32_t tCullTex = 0;
        uint32_t tFrameWait = 0;
        uint32_t tSubmitL = 0;
        uint32_t tSubmitR = 0;
        uint32_t tBottomEnd = 0;

        uint16_t c3dCpuX100 = 0;
        uint16_t c3dGpuX100 = 0;
        uint16_t cmdBufX1000 = 0;
        uint16_t sliderX100 = 0;

        uint16_t visChunks = 0;
        uint16_t visTrans = 0;
        uint16_t totChunks = 0;
        uint32_t tris = 0;

        uint16_t texLoaded = 0;
        uint16_t texVramKB = 0;
        uint16_t texEvictsDelta = 0;
        uint16_t texFlushed = 0;
        uint16_t texLinFb = 0;

        uint16_t vfxParts = 0;
        uint8_t enemies = 0;
        uint8_t dynCols = 0;
        uint16_t bvhQueries = 0;
        uint16_t bvhTris = 0;
        uint8_t bvhOverflows = 0;

        int32_t posX_cm = 0;
        int32_t posY_cm = 0;
        int32_t posZ_cm = 0;
        int16_t velX_cm = 0;
        int16_t velY_cm = 0;
        int16_t velZ_cm = 0;
        int16_t yawX10 = 0;
        uint16_t fovX10 = 0;
        uint16_t flags = 0;
        uint8_t animState = 0;
        uint8_t hp = 0;
        uint8_t maxHp = 0;
        uint8_t pwrX2 = 0; // power * 2

        uint32_t appFreeKB = 0;
        uint32_t linFreeKB = 0;
        uint32_t vramFreeKB = 0;
        uint32_t arenaLinKB = 0;
        uint32_t arenaHeapKB = 0;

        uint8_t bgmRefills = 0;
        uint8_t sfxVoices = 0;
    };

    static O3dsLogger& instance();
    static uint32_t queryFreeAppHeapKB();

    void init(Result romfsRc);
    void beginShutdown();              // ask the writer to finish
    bool waitStopped(uint64_t timeoutNs); // true once the writer has ended
    void shutdown();

    bool isActive() const { return active_; }
    const char* sessionBase() const { return sessionBase_; }
    void setIoBusy(bool busy) { ioBusy_.store(busy, std::memory_order_release); }
    void requestFlush();

    void recordFrame(const FrameInput& in);
    void logBootStage(const char* name, uint32_t ticksElapsed, int32_t rc, uint32_t a = 0, uint32_t b = 0);
    void logSettings(const SettingsData& s, bool initial);
    void logZoneLoad(int fromZone, int toZone, uint32_t transitionNum, bool ok,
                     uint32_t tFile, uint32_t tTex, uint32_t tEnt, uint32_t tTotal,
                     uint32_t numMats, uint32_t numChunks, uint32_t numColTris,
                     uint32_t numBvhNodes, uint32_t numActors,
                     uint32_t arenaLinKB, uint32_t arenaHeapKB,
                     uint32_t appFreeKB, uint32_t linFreeKB, uint32_t vramFreeKB,
                     uint32_t texLoaded, uint32_t texEvictsDelta, uint32_t texLinFb,
                     float spawnX, float spawnY, float spawnZ, const char* startTag);
    void logStateChange(uint8_t prevState, uint8_t newState, uint32_t extra0 = 0, uint32_t extra1 = 0);
    void logRoomChange(int zoneIdx, int prevRoom, int newRoom, float px, float py, float pz);
    void logGameplay(LogGameplayKind kind, int32_t id, int32_t val0, int32_t val1, const char* label);
    void logAssetError(const char* subsystem, int32_t code, const char* path);
    void logAudio(LogAudioKind kind, int32_t rc, uint32_t v0, uint32_t v1, const char* path);

    void formatDiagStatus(char* out, size_t outSize) const;

    O3dsLogger(const O3dsLogger&) = delete;
    O3dsLogger& operator=(const O3dsLogger&) = delete;

private:
    O3dsLogger() = default;

    enum class RecordKind : uint8_t {
        Frame = 0,
        BootStage,
        ZoneLoad,
        StateChange,
        RoomChange,
        Gameplay,
        AssetError,
        AudioInfo,
        AptEvent,
        Settings,
    };

    struct FrameRecord {
        uint32_t frameIdx;
        uint32_t dtUs;
        uint32_t tInput;
        uint32_t tSim;
        uint32_t tAudAnimVfx;
        uint32_t tCullTex;
        uint32_t tFrameWait;
        uint32_t tSubmitL;
        uint32_t tSubmitR;
        uint32_t tBottomEnd;

        uint32_t tris;
        int32_t posX_cm;
        int32_t posY_cm;
        int32_t posZ_cm;

        uint16_t fpsX10;
        uint16_t c3dCpuX100;
        uint16_t c3dGpuX100;
        uint16_t cmdBufX1000;
        uint16_t sliderX100;
        uint16_t visChunks;
        uint16_t totChunks;
        uint16_t texLoaded;
        uint16_t texVramKB;
        uint16_t vfxParts;
        uint16_t bvhQueries;
        uint16_t bvhTris;
        int16_t velX_cm;
        int16_t velY_cm;
        int16_t velZ_cm;
        int16_t yawX10;
        uint16_t fovX10;
        uint16_t flags;
        int16_t roomId;

        uint16_t appFreeKB;
        uint16_t linFreeKB;
        uint16_t vramFreeKB;
        uint16_t arenaLinKB;
        uint16_t arenaHeapKB;

        uint8_t texEvictsDelta;
        uint8_t texFlushed;
        uint8_t texLinFb;
        uint8_t appState;
        uint8_t zoneIdx;
        uint8_t simTicks;
        uint8_t enemies;
        uint8_t dynCols;
        uint8_t animState;
        uint8_t hp;
        uint8_t maxHp;
        uint8_t pwrX2;
        uint8_t bgmRefills;
        uint8_t sfxVoices;
        uint8_t bvhOverflows;
        uint8_t visTrans;
    };

    struct BootStageRecord {
        const char* name;
        uint32_t ticks;
        int32_t rc;
        uint32_t a;
        uint32_t b;
    };

    struct ZoneLoadRecord {
        int8_t fromZone;
        int8_t toZone;
        uint8_t ok;
        uint8_t texLinFb;
        uint32_t transNum;
        uint32_t tFile;
        uint32_t tTex;
        uint32_t tEnt;
        uint32_t tTotal;
        uint32_t numMats;
        uint32_t numChunks;
        uint32_t numColTris;
        uint32_t numBvhNodes;
        uint32_t numActors;
        uint16_t arenaLinKB;
        uint16_t arenaHeapKB;
        uint16_t appFreeKB;
        uint16_t linFreeKB;
        uint16_t vramFreeKB;
        uint16_t texLoaded;
        uint16_t texEvictsDelta;
        uint16_t pad0;
        int32_t spawnX_cm;
        int32_t spawnY_cm;
        int32_t spawnZ_cm;
        char startTag[16];
    };

    struct StateChangeRecord {
        uint8_t prevState;
        uint8_t newState;
        uint16_t pad;
        uint32_t extra0;
        uint32_t extra1;
    };

    struct RoomChangeRecord {
        int16_t zoneIdx;
        int16_t prevRoom;
        int16_t newRoom;
        int16_t pad;
        int32_t posX_cm;
        int32_t posY_cm;
        int32_t posZ_cm;
    };

    struct GameplayRecord {
        uint8_t kind;
        uint8_t pad[3];
        int32_t id;
        int32_t val0;
        int32_t val1;
        char label[40];
    };

    struct AssetErrorRecord {
        const char* subsystem;
        int32_t code;
        char path[72];
    };

    struct AudioInfoRecord {
        uint8_t subKind;
        uint8_t pad[3];
        int32_t rc;
        uint32_t v0;
        uint32_t v1;
        char path[56];
    };

    struct AptEventRecord {
        uint8_t hookType;
    };

    struct SettingsRecord {
        uint8_t initial;
        uint8_t flags; // bit0 invertY, bit1 crispTex, bit2 retroAnim, bit3 mapReveal, bit4 sandbox
        uint8_t preset;
        uint8_t pad;
        uint16_t depthX100;
        uint16_t bgmX100;
        uint16_t sfxX100;
        uint16_t camSensX100;
    };

    struct RecordSlot {
        uint8_t kind;
        uint8_t pad[3];
        uint32_t relMs;
        union {
            FrameRecord frame;
            BootStageRecord boot;
            ZoneLoadRecord zoneLoad;
            StateChangeRecord stateChange;
            RoomChangeRecord roomChange;
            GameplayRecord gameplay;
            AssetErrorRecord assetErr;
            AudioInfoRecord audio;
            AptEventRecord apt;
            SettingsRecord settings;
            uint8_t raw[120];
        } u;
    };

    static_assert(sizeof(FrameRecord) <= 120, "FrameRecord must fit in 120 bytes");
    static_assert(sizeof(RecordSlot) == 128, "RecordSlot must be exactly 128 bytes");

    static constexpr uint32_t kRingCap = 1024;
    static constexpr uint32_t kSlowSdWriteUs = 250000;
    static constexpr uint32_t kRingMask = kRingCap - 1;
    static constexpr size_t kFrameStageCap = 24 * 1024;
    static constexpr size_t kEventStageCap = 8 * 1024;
    static constexpr size_t kFrameFlushThreshold = 20 * 1024;
    static constexpr size_t kEventFlushThreshold = 6 * 1024;
    static constexpr size_t kWriterStackSize = 16 * 1024;
    static constexpr uint32_t kMinFreeBytes = 16u * 1024u * 1024u;
    static constexpr uint32_t kMaxSessionBytesCap = 64u * 1024u * 1024u;
    static constexpr int kMaxKeptSessions = 10;

    bool detectHardware(u8& outModel, uint32_t& outFreeBytes, uint32_t& outClusterSize,
                        uint32_t& outTotalMB, uint32_t& outFreeMB);
    bool openSessionFiles(uint32_t freeBytes);
    void rotateOldLogs();
    void writeBootHeader(Result romfsRc, u8 model, uint32_t clusterSize,
                         uint32_t totalMB, uint32_t freeMB);
    void writeCsvHeader();
    void closeFiles();

    bool pushSlot(const RecordSlot& slot, bool urgent);
    uint32_t currentRelMs() const;

    static void writerEntry(void* arg);
    void writerLoop();
    bool skipFrameOnStop(const RecordSlot& s) const;
    void processSlot(const RecordSlot& slot);
    void processFrame(const FrameRecord& f, uint32_t relMs);
    void emitStatSummary(uint32_t nowMs);
    void emitSessionEnd();
    void flushBuffers(bool forceEvents, bool forceFrames, bool fsFlushEvents, bool fsFlushFrames);
    bool writeFileRaw(Handle fh, uint64_t& offset, const char* data, size_t len, bool doFlush);

    static void aptHookCallback(APT_HookType hook, void* param);
    static void exceptionHandler(ERRF_ExceptionInfo* excep, CpuRegisters* regs);
    void handleException(ERRF_ExceptionInfo* excep, CpuRegisters* regs);

    bool active_ = false;
    bool filesOpen_ = false;
    bool ptmuOk_ = false;
    bool diskFull_ = false;
    bool onCore1_ = false;
    char statusReason_[16] = "OFF";
    char sessionBase_[32]{};

    uint64_t startTick_ = 0;
    uint32_t lastWakeFrame_ = 0;
    uint32_t maxSessionBytes_ = kMaxSessionBytesCap;

    FS_Archive sdmcArchive_ = 0;
    Handle eventsFile_ = 0;
    Handle framesFile_ = 0;
    uint64_t eventsOffset_ = 0;
    uint64_t framesOffset_ = 0;
    std::atomic<uint32_t> eventsOffsetSnap_{0};

    Thread writerThread_ = nullptr;
    LightEvent wakeEvent_{};
    aptHookCookie aptCookie_{};

    std::atomic<uint32_t> head_{0};
    std::atomic<uint32_t> tail_{0};
    std::atomic<uint32_t> dropped_{0};
    std::atomic<uint32_t> bytesWritten_{0};
    std::atomic<bool> stopping_{false};
    std::atomic<bool> ioBusy_{false};
    std::atomic<bool> urgentFlushReq_{false};
    std::atomic<bool> flushDoneFlag_{false};
    std::atomic<bool> inFsWrite_{false};
    std::atomic<bool> writerEnabled_{true};

    // Cached snapshot for crash handler (written by Core 0 as relaxed 32-bit fields)
    std::atomic<uint32_t> snapFrame_{0};
    std::atomic<uint32_t> snapStateZoneRoom_{0};
    std::atomic<int32_t> snapPosX_{0};
    std::atomic<int32_t> snapPosY_{0};
    std::atomic<int32_t> snapPosZ_{0};
    std::atomic<uint32_t> snapArenaKB_{0};
    std::atomic<uint32_t> snapMemKB_{0};

    // Ring & staging buffers in static BSS
    RecordSlot ring_[kRingCap]{};
    alignas(32) char frameStage_[kFrameStageCap]{};
    alignas(32) char eventStage_[kEventStageCap]{};
    size_t frameStageLen_ = 0;
    size_t eventStageLen_ = 0;

    // Writer-thread stats state
    uint32_t totalFramesLogged_ = 0;
    uint32_t totalEventsLogged_ = 0;
    uint32_t histBuckets_[7]{}; // <16.7, <20, <25, <33.3, <50, <100, >=100 ms
    uint32_t lastFlushMs_ = 0;
    uint32_t lastStatMs_ = 0;
    uint32_t lastHitchMs_ = 0;
    uint32_t suppressedHitches_ = 0;
    uint32_t lastCmdBufWarnMs_ = 0;
    uint32_t maxCmdBufX1000_ = 0;
    uint32_t lastSimClampWarnMs_ = 0;
    uint32_t minAppFreeKB_ = 0xFFFFFFFFu;
    uint32_t minLinFreeKB_ = 0xFFFFFFFFu;
    uint32_t minVramFreeKB_ = 0xFFFFFFFFu;
    uint32_t lastTexLinFb_ = 0;

    uint32_t statFrames_ = 0;
    uint32_t statDtMinUs_ = 0xFFFFFFFFu;
    uint32_t statDtMaxUs_ = 0;
    uint64_t statDtSumUs_ = 0;
    uint32_t statCpuSumX100_ = 0;
    uint32_t statCpuMaxX100_ = 0;
    uint32_t statGpuSumX100_ = 0;
    uint32_t statGpuMaxX100_ = 0;
    uint32_t statCmdMaxX1000_ = 0;
    uint32_t statSimSumUs_ = 0;
    uint32_t statSimMaxUs_ = 0;
    uint32_t statWaitSumUs_ = 0;
    uint32_t statSubmitSumUs_ = 0;
    uint32_t statSubmitMaxUs_ = 0;
    uint16_t statDtSamples_[320]{};
    uint32_t statDtSampleCount_ = 0;
    uint32_t statRingPeakPct_ = 0;
    bool sdSlow_ = false; // last SD write was slower than kSlowSdWriteUs
    uint32_t statSdWrites_ = 0;
    uint32_t statSdWriteSumUs_ = 0;
    uint32_t statSdWriteMaxUs_ = 0;
    uint32_t lastAppFreeKB_ = 0;
    uint32_t lastLinFreeKB_ = 0;
    uint32_t lastVramFreeKB_ = 0;
    uint32_t lastArenaLinKB_ = 0;
    uint32_t lastArenaHeapKB_ = 0;
    uint8_t lastZoneIdx_ = 0;
    uint8_t lastState_ = 0;

    // Exception handler dedicated static stack & dump buffer
    alignas(8) uint32_t excStack_[1024]{};
    ERRF_ExceptionData excData_{};
    char excBuf_[2048]{};
};
