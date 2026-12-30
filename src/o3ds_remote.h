#pragma once
#include <3ds.h>
#include <atomic>
#include <cstddef>
#include <cstdint>

class O3dsRemote {
public:
    static constexpr uint16_t kDefaultPort = 5678;

    struct StatusSnapshot {
        uint32_t relMs = 0;
        uint32_t frameIdx = 0;
        uint8_t appState = 0;
        uint8_t zoneIdx = 0;
        int16_t roomId = -1;
        float posX = 0.0f;
        float posY = 0.0f;
        float posZ = 0.0f;
        float velX = 0.0f;
        float velY = 0.0f;
        float velZ = 0.0f;
        float yawRad = 0.0f;
        bool grounded = false;
        uint8_t animState = 0;
        int32_t hp = 0;
        int32_t maxHp = 0;
        float power = 0.0f;
        uint32_t abilities = 0;
        float fps = 0.0f;
        float c3dCpuMs = 0.0f;
        float c3dGpuMs = 0.0f;
        float cmdBufPct = 0.0f;
        float slider3d = 0.0f;
        uint16_t visChunks = 0;
        uint16_t totChunks = 0;
        uint32_t tris = 0;
        uint32_t linFreeKB = 0;
        uint32_t vramFreeKB = 0;
        uint32_t appFreeKB = 0;
        uint32_t arenaLinKB = 0;
        uint32_t arenaHeapKB = 0;
        uint8_t bottomMode = 0;
        uint8_t debugMode = 0;
    };

    struct PendingCommand {
        enum Type : uint8_t {
            None = 0,
            Warp,
            Teleport,
            SetProg,
            BottomMode,
            Flush,
            Quit,
            ReturnTitle,
            SetOutfit,
        };
        Type type = None;
        int32_t zoneIdx = 0;
        char startTag[24]{};
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float yaw = 0.0f;
        bool hasYaw = false;
        uint32_t abilities = 0;
        int32_t hp = -1;
        int32_t maxHp = -1;
        int32_t outfitsMask = -1;
        uint8_t bottomMode = 0;
        int32_t outfitIdx = 0;
        uint8_t pantsToggle = 0;
    };

    static O3dsRemote& instance();

    void init(const char* sessionBase);
    void shutdown();

    bool isActive() const { return active_.load(std::memory_order_acquire); }
    void formatDiagStatus(char* out, size_t outSize) const;

    // Called from O3dsLogger (Core 1 or init)
    void onBootHeader(const char* data, size_t len);
    void onCsvHeader(const char* data, size_t len);
    void onEventBytes(const char* data, size_t len);
    void onFrameBytes(const char* data, size_t len);

    // Called from Core 0 main loop
    void updateStatus(const StatusSnapshot& snap);
    void applyInput(u32& kHeld, u32& kDown, touchPosition& touch, bool& touchDown, bool& touchHeld);
    void applyCirclePad(circlePosition& cpad);
    bool pollCommand(PendingCommand& out);

    // Core-0 frame-stepped LZ4+XOR-delta capture (opt-in via REC_START on TCP 5678)
    bool isRecActive() const { return recActive_.load(std::memory_order_acquire); }
    float recStepDt() const { return 1.0f / float(recFps_ > 0 ? recFps_ : 30); }
    int recFixedTicks() const { return (recFps_ <= 30) ? 2 : 1; }
    void recordSfxEvent(uint32_t bit) {
        if (recActive_.load(std::memory_order_relaxed)) recSfxMask_ |= bit;
    }
    bool recBeginFrame(u32& kHeld, u32& kDown, touchPosition& touch,
                       bool& touchDown, bool& touchHeld, bool& outGotStep);
    void recOnFrameSkipped(float slider3d, uint32_t frameIdx, uint8_t appState,
                           uint8_t zoneIdx, int16_t roomId, uint16_t fpsX10);
    void recAbort();

    // Called on Core 0 immediately before and right after C3D_FrameEnd(0)
    void prepareFrameEndCapture(float slider3d);
    bool onFrameEnd(float slider3d, uint32_t frameIdx, uint8_t appState,
                    uint8_t zoneIdx, int16_t roomId, uint16_t fpsX10);

    O3dsRemote(const O3dsRemote&) = delete;
    O3dsRemote& operator=(const O3dsRemote&) = delete;

private:
    O3dsRemote();

    static constexpr int kMaxClients = 3;
    static constexpr size_t kSocBufSize = 0x100000; // 1 MiB
    static constexpr size_t kThreadStackSize = 16 * 1024;
    static constexpr size_t kEventRingCap = 32 * 1024;
    static constexpr size_t kFrameRingCap = 64 * 1024;
    static constexpr size_t kBootHdrCap = 4096;
    static constexpr size_t kCsvHdrCap = 512;
    static constexpr size_t kShotBufCap = 36 + 192000 + 153600 + 192000; // P3SC hdr + TopL + Bot + TopR
    static constexpr size_t kTopBytes = 240u * 400u * 2u;
    static constexpr size_t kBotBytes = 240u * 320u * 2u;
    static constexpr uint32_t kRecHashSize = 4096u;

    struct RingBuf {
        char* data = nullptr;
        size_t cap = 0;
        uint64_t head = 0; // monotonic byte counter

        void push(const char* src, size_t len);
        size_t readSince(uint64_t& cursor, char* dst, size_t maxLen) const;
    };

    enum class ClientMode : uint8_t {
        Command = 0,
        StreamEvents = 1,
        StreamFrames = 2,
        StreamBoth = 3,
        Capture = 4,
    };

    struct ClientSlot {
        int fd = -1;
        ClientMode mode = ClientMode::Command;
        uint64_t evCursor = 0;
        uint64_t frCursor = 0;
        uint32_t lastPingMs = 0;
        char rxBuf[256]{};
        size_t rxLen = 0;

        uint8_t* txBuf = nullptr;
        size_t txCap = 0;
        size_t txLen = 0;
        size_t txOff = 0;
        bool closeAfterTx = false;
    };

    static void serverEntry(void* arg);
    void serverLoop();
    bool checkEnabled() const;
    void acceptClients();
    void handleClientRead(int idx);
    void handleCommandLine(int idx, const char* line);
    void pumpClientStreams(int idx, uint32_t nowMs);
    void pumpClientTx(int idx);
    void closeClient(int idx);
    bool queueTx(int idx, const void* data, size_t len, bool closeAfter = false);
    bool queueFramedChunk(int idx, const char tag[4], const void* payload, uint32_t len);
    void refreshStreamCount();
    bool allocShotBuf();
    void freeShotBuf();
    bool pushCmd(const PendingCommand& pc);
    int formatStatusJson(char* json, size_t jsonSize);
    bool recAllocBuffers(uint8_t mask);
    void recFreeBuffers();
    void recResetDelta();
    void recCleanup(bool closeSock);
    bool recSendAll(const void* data, size_t len);
    bool recHandleCommandLine(const char* line, bool& outStartStep, bool& outInlineCmd);
    bool recSendFrame(const uint8_t* topL, const uint8_t* bot, const uint8_t* topR,
                      uint8_t reqMask, float slider3d, uint32_t frameIdx, uint8_t appState,
                      uint8_t zoneIdx, int16_t roomId, uint16_t fpsX10);

    uint32_t nowMs() const;

    std::atomic<bool> active_{false};
    std::atomic<bool> stopping_{false};
    std::atomic<bool> shotRequested_{false};
    std::atomic<uint8_t> shotMask_{0}; // bit0=topL, bit1=bot, bit2=topR
    std::atomic<bool> shotReady_{false};
    std::atomic<uint8_t> streamSubscribers_{0};
    std::atomic<uint8_t> connectedClients_{0};
    std::atomic<bool> recActive_{false};

    bool socInited_ = false;
    bool onCore1_ = false;
    u32* socBuf_ = nullptr;
    int listenFd_ = -1;
    uint32_t ipAddr_ = 0;
    uint64_t startTick_ = 0;
    char sessionBase_[32]{};
    char statusStr_[16] = "OFF";

    Thread serverThread_ = nullptr;
    LightEvent shotDoneEvent_{};
    LightLock logLock_{};
    LightLock statusLock_{};
    LightLock inputLock_{};
    LightLock cmdLock_{};
    LightLock shotLock_{};
    LightLock recLock_{};

    RingBuf eventRing_{};
    RingBuf frameRing_{};
    char bootHdrBuf_[kBootHdrCap]{};
    size_t bootHdrLen_ = 0;
    char csvHdrBuf_[kCsvHdrCap]{};
    size_t csvHdrLen_ = 0;

    uint8_t* shotBuf_ = nullptr;
    bool shotBufIsLinear_ = false;
    size_t shotTotalLen_ = 0;
    u8* pendingFbTopL_ = nullptr;
    u8* pendingFbBot_ = nullptr;
    u8* pendingFbTopR_ = nullptr;

    StatusSnapshot status_{};

    // Virtual input override state
    u32 vButtons_ = 0;
    u32 prevVButtons_ = 0;
    int16_t vCpadX_ = 0;
    int16_t vCpadY_ = 0;
    bool vTouching_ = false;
    bool prevVTouching_ = false;
    u16 vTouchX_ = 0;
    u16 vTouchY_ = 0;
    uint64_t vExpireTick_ = 0;

    // Pending command queue (single-slot overwrite or small ring)
    static constexpr int kCmdQueueCap = 8;
    PendingCommand cmdQueue_[kCmdQueueCap]{};
    int cmdHead_ = 0;
    int cmdTail_ = 0;

    // Core-0 frame-stepped capture state (buffers allocated on App Heap only)
    int recFd_ = -1;
    int recSlotIdx_ = -1;
    int recFps_ = 30;
    uint8_t recDefaultMask_ = 3;
    uint8_t recStepMask_ = 3;
    int recBatchRem_ = 0;
    uint32_t recSeq_ = 0;
    uint32_t recSfxMask_ = 0;
    bool recForceKey_ = false;
    bool recCaptureThisFrame_ = false;
    bool recHasPrevTop_ = false;
    bool recHasPrevBot_ = false;
    bool recHasPrevTopR_ = false;
    u32 recButtons_ = 0;
    u32 recPrevButtons_ = 0;
    int16_t recCpadX_ = 0;
    int16_t recCpadY_ = 0;
    bool recTouching_ = false;
    bool recPrevTouching_ = false;
    u16 recTouchX_ = 0;
    u16 recTouchY_ = 0;
    char recRxBuf_[256]{};
    size_t recRxLen_ = 0;
    uint8_t* recPrevTopL_ = nullptr;
    uint8_t* recPrevBot_ = nullptr;
    uint8_t* recPrevTopR_ = nullptr;
    uint8_t* recXorBuf_ = nullptr;
    uint8_t* recCompBuf_ = nullptr;
    uint32_t* recLz4Hash_ = nullptr;

    ClientSlot clients_[kMaxClients]{};
};
