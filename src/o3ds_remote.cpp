#include "o3ds_remote.h"
#include "o3ds_logger.h"
#include "thread_util.h"
#include "zone_manager.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <malloc.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>

namespace {

constexpr uint64_t kTicksPerSec = SYSCLOCK_ARM11;

inline uint32_t ticksToMs(uint64_t ticks) {
    return (uint32_t)((ticks * 1000ULL) / kTicksPerSec);
}

bool setNonBlocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

const char* appStateName(uint8_t st) {
    switch (st) {
        case 0: return "Title";
        case 1: return "FileSelect";
        case 2: return "Playing";
        case 3: return "Pause";
        case 4: return "Popup";
        case 5: return "Ending";
        case 6: return "Credits";
        case 7: return "ThankYou";
        case 8: return "MissingAssets";
        default: return "Unknown";
    }
}

void writeU16LE(uint8_t* p, uint16_t v) {
    p[0] = uint8_t(v & 0xFFu);
    p[1] = uint8_t((v >> 8) & 0xFFu);
}

void writeU32LE(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v & 0xFFu);
    p[1] = uint8_t((v >> 8) & 0xFFu);
    p[2] = uint8_t((v >> 16) & 0xFFu);
    p[3] = uint8_t((v >> 24) & 0xFFu);
}

inline uint32_t readU32(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}

// Fast standard LZ4 raw block compressor (no header/frame wrapper).
// Returns 0 if incompressible or output would reach/exceed dstCap.
uint32_t lz4CompressFast(const uint8_t* src, uint32_t srcLen,
                         uint8_t* dst, uint32_t dstCap,
                         uint32_t* hashTab, uint32_t hashSize) {
    constexpr uint32_t kMinMatch = 4u;
    constexpr uint32_t kLastLiterals = 5u;
    constexpr uint32_t kMfLimit = 12u;
    constexpr uint32_t kMaxDist = 65535u;
    if (!src || !dst || !hashTab || hashSize != 4096u || srcLen < kMfLimit + 1u || dstCap < 16u) {
        return 0;
    }

    std::memset(hashTab, 0, hashSize * sizeof(uint32_t));

    const uint32_t ipLimit = srcLen - kMfLimit;
    const uint32_t matchLimit = srcLen - kLastLiterals;
    uint32_t ip = 0;
    uint32_t anchor = 0;
    uint32_t op = 0;

    auto emitLen = [&](uint32_t extra) -> bool {
        while (extra >= 255u) {
            if (op >= dstCap) return false;
            dst[op++] = 255u;
            extra -= 255u;
        }
        if (op >= dstCap) return false;
        dst[op++] = uint8_t(extra);
        return true;
    };

    hashTab[(readU32(src) * 2654435761u) >> 20] = 1u;
    ++ip;

    while (ip <= ipLimit) {
        uint32_t step = 1u;
        uint32_t searchMatchNb = 64u; // accelerates skipping incompressible runs
        uint32_t ref = 0;
        bool found = false;

        while (ip <= ipLimit) {
            uint32_t cur = readU32(src + ip);
            uint32_t h = (cur * 2654435761u) >> 20;
            uint32_t cand = hashTab[h];
            hashTab[h] = ip + 1u;
            if (cand != 0u) {
                ref = cand - 1u;
                if (ip > ref && (ip - ref) <= kMaxDist && readU32(src + ref) == cur) {
                    found = true;
                    break;
                }
            }
            step = searchMatchNb >> 6;
            searchMatchNb += 1u;
            ip += step;
        }
        if (!found) break;

        uint32_t litLen = ip - anchor;
        if (op + 1u + (litLen / 255u) + 1u + litLen + 2u >= dstCap) return 0;
        uint32_t tokenPos = op++;
        uint8_t token = uint8_t((litLen >= 15u ? 15u : litLen) << 4);
        if (litLen >= 15u) {
            if (!emitLen(litLen - 15u)) return 0;
        }
        if (op + litLen + 2u >= dstCap) return 0;
        if (litLen > 0u) {
            std::memcpy(dst + op, src + anchor, litLen);
            op += litLen;
        }

        uint16_t offset = uint16_t(ip - ref);
        dst[op++] = uint8_t(offset & 0xFFu);
        dst[op++] = uint8_t((offset >> 8) & 0xFFu);

        uint32_t matchStart = ip;
        ip += kMinMatch;
        uint32_t r = ref + kMinMatch;
        while (ip + 4u <= matchLimit && readU32(src + ip) == readU32(src + r)) {
            ip += 4u;
            r += 4u;
        }
        while (ip < matchLimit && src[ip] == src[r]) {
            ++ip;
            ++r;
        }

        uint32_t matchLen = (ip - matchStart) - kMinMatch;
        if (matchLen >= 15u) {
            token |= 15u;
            if (!emitLen(matchLen - 15u)) return 0;
        } else {
            token |= uint8_t(matchLen);
        }
        dst[tokenPos] = token;
        anchor = ip;

        if (ip <= ipLimit) {
            hashTab[(readU32(src + ip - 2u) * 2654435761u) >> 20] = (ip - 2u) + 1u;
        }
    }

    uint32_t lastLit = srcLen - anchor;
    if (op + 1u + (lastLit / 255u) + 1u + lastLit >= dstCap) return 0;
    if (lastLit >= 15u) {
        dst[op++] = uint8_t(15u << 4);
        if (!emitLen(lastLit - 15u)) return 0;
    } else {
        dst[op++] = uint8_t(lastLit << 4);
    }
    if (op + lastLit > dstCap) return 0;
    std::memcpy(dst + op, src + anchor, lastLit);
    op += lastLit;
    return op;
}

uint32_t compressPlane(const uint8_t* src, uint32_t len, uint8_t* prevBuf, bool& hasPrev,
                       bool forceKey, uint8_t* xorBuf, uint8_t* compBuf, uint32_t* hashTab,
                       bool& outIsDelta, bool& outIsRaw) {
    outIsDelta = false;
    outIsRaw = false;
    const uint8_t* inPtr = src;
    if (!forceKey && hasPrev) {
        const uint32_t* s32 = reinterpret_cast<const uint32_t*>(src);
        uint32_t* p32 = reinterpret_cast<uint32_t*>(prevBuf);
        uint32_t* x32 = reinterpret_cast<uint32_t*>(xorBuf);
        size_t words = len / 4u;
        for (size_t i = 0; i < words; ++i) {
            uint32_t cur = s32[i];
            x32[i] = cur ^ p32[i];
            p32[i] = cur;
        }
        inPtr = xorBuf;
        outIsDelta = true;
    } else {
        std::memcpy(prevBuf, src, len);
    }
    hasPrev = true;

    uint32_t csz = lz4CompressFast(inPtr, len, compBuf, len, hashTab, 4096u);
    if (csz == 0u || csz >= len) {
        outIsDelta = false;
        outIsRaw = true;
        return len;
    }
    return csz;
}

} // namespace

void O3dsRemote::RingBuf::push(const char* src, size_t len) {
    if (!data || cap == 0 || !src || len == 0) return;
    if (len >= cap) {
        src += (len - cap);
        len = cap;
        std::memcpy(data, src, len);
        head += len;
        return;
    }
    size_t pos = size_t(head % cap);
    size_t first = std::min(len, cap - pos);
    std::memcpy(data + pos, src, first);
    if (len > first) {
        std::memcpy(data, src + first, len - first);
    }
    head += len;
}

size_t O3dsRemote::RingBuf::readSince(uint64_t& cursor, char* dst, size_t maxLen) const {
    if (!data || cap == 0 || !dst || maxLen == 0) return 0;
    if (head <= cursor) return 0;
    uint64_t avail = head - cursor;
    if (avail > cap) {
        cursor = head - cap;
        avail = cap;
    }
    size_t toRead = std::min<size_t>(size_t(avail), maxLen);
    size_t pos = size_t(cursor % cap);
    size_t first = std::min(toRead, cap - pos);
    std::memcpy(dst, data + pos, first);
    if (toRead > first) {
        std::memcpy(dst + first, data, toRead - first);
    }
    cursor += toRead;
    return toRead;
}

O3dsRemote::O3dsRemote() {
    LightEvent_Init(&shotDoneEvent_, RESET_ONESHOT);
    LightLock_Init(&logLock_);
    LightLock_Init(&statusLock_);
    LightLock_Init(&inputLock_);
    LightLock_Init(&cmdLock_);
    LightLock_Init(&shotLock_);
    LightLock_Init(&recLock_);
}

O3dsRemote& O3dsRemote::instance() {
    static O3dsRemote sRemote;
    return sRemote;
}

bool O3dsRemote::allocShotBuf() {
    if (shotBuf_) return true;
    shotBuf_ = static_cast<uint8_t*>(std::malloc(kShotBufCap));
    if (shotBuf_) {
        shotBufIsLinear_ = false;
        return true;
    }
    shotBuf_ = static_cast<uint8_t*>(linearMemAlign(kShotBufCap, 16));
    if (shotBuf_) {
        shotBufIsLinear_ = true;
        return true;
    }
    shotBufIsLinear_ = false;
    return false;
}

void O3dsRemote::freeShotBuf() {
    if (!shotBuf_) return;
    if (shotBufIsLinear_) linearFree(shotBuf_);
    else std::free(shotBuf_);
    shotBuf_ = nullptr;
    shotBufIsLinear_ = false;
    shotTotalLen_ = 0;
}

uint32_t O3dsRemote::nowMs() const {
    return ticksToMs(svcGetSystemTick() - startTick_);
}

bool O3dsRemote::checkEnabled() const {
    struct stat st{};
    if (stat("sdmc:/3ds/Pseudoregalia3DS/disable_remote_test", &st) == 0) {
        return false;
    }
    if (stat("sdmc:/3ds/Pseudoregalia3DS/enable_remote_test", &st) == 0) {
        return true;
    }
    // Also allow emulator test harness opt-in via enable_emu_log
    s64 emuOut = 0;
    bool isEmu = (R_SUCCEEDED(svcGetSystemInfo(&emuOut, 0x20000, 0)) && emuOut != 0) ||
                 (OS_SharedConfig->running_hw == 0 || OS_KernelConfig->kernel_ver == 0);
    if (isEmu && stat("sdmc:/3ds/Pseudoregalia3DS/enable_emu_log", &st) == 0) {
        return true;
    }
    return false;
}

void O3dsRemote::init(const char* sessionBase) {
    if (active_.load(std::memory_order_acquire)) return;

    if (sessionBase && sessionBase[0]) {
        std::snprintf(sessionBase_, sizeof(sessionBase_), "%s", sessionBase);
    } else {
        std::snprintf(sessionBase_, sizeof(sessionBase_), "nosession");
    }

    if (!checkEnabled()) {
        std::snprintf(statusStr_, sizeof(statusStr_), "OFF");
        return;
    }

    socBuf_ = (u32*)memalign(0x1000, kSocBufSize);
    if (!socBuf_) {
        std::snprintf(statusStr_, sizeof(statusStr_), "NoMem");
        return;
    }

    Result rc = socInit(socBuf_, kSocBufSize);
    if (R_FAILED(rc)) {
        std::free(socBuf_);
        socBuf_ = nullptr;
        std::snprintf(statusStr_, sizeof(statusStr_), "NoWiFi");
        return;
    }
    socInited_ = true;

    struct in_addr ip{}, netmask{}, gw{};
    if (R_SUCCEEDED(SOCU_GetIPInfo(&ip, &netmask, &gw))) {
        ipAddr_ = ip.s_addr;
    } else {
        ipAddr_ = 0;
    }

    listenFd_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenFd_ < 0) {
        socExit();
        socInited_ = false;
        std::free(socBuf_);
        socBuf_ = nullptr;
        std::snprintf(statusStr_, sizeof(statusStr_), "SockErr");
        return;
    }

    int yes = 1;
    setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    setNonBlocking(listenFd_);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(kDefaultPort);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(listenFd_, 4) != 0) {
        close(listenFd_);
        listenFd_ = -1;
        socExit();
        socInited_ = false;
        std::free(socBuf_);
        socBuf_ = nullptr;
        std::snprintf(statusStr_, sizeof(statusStr_), "BindErr");
        return;
    }

    eventRing_.data = static_cast<char*>(std::malloc(kEventRingCap));
    eventRing_.cap = eventRing_.data ? kEventRingCap : 0;
    eventRing_.head = 0;

    frameRing_.data = static_cast<char*>(std::malloc(kFrameRingCap));
    frameRing_.cap = frameRing_.data ? kFrameRingCap : 0;
    frameRing_.head = 0;

    shotTotalLen_ = 0;

    if (!eventRing_.data || !frameRing_.data) {
        std::free(eventRing_.data); eventRing_.data = nullptr;
        std::free(frameRing_.data); frameRing_.data = nullptr;
        close(listenFd_);
        listenFd_ = -1;
        socExit();
        socInited_ = false;
        std::free(socBuf_);
        socBuf_ = nullptr;
        std::snprintf(statusStr_, sizeof(statusStr_), "NoBuf");
        return;
    }

    startTick_ = svcGetSystemTick();
    stopping_.store(false, std::memory_order_relaxed);
    shotRequested_.store(false, std::memory_order_relaxed);
    shotReady_.store(false, std::memory_order_relaxed);
    pendingFbTopL_ = pendingFbBot_ = pendingFbTopR_ = nullptr;
    streamSubscribers_.store(0, std::memory_order_relaxed);
    connectedClients_.store(0, std::memory_order_relaxed);

    s32 mainPrio = 0x30;
    svcGetThreadPriority(&mainPrio, CUR_THREAD_HANDLE);
    s32 prio1 = std::min<s32>(0x3E, mainPrio + 3);
    serverThread_ = threadCreate(serverEntry, this, kThreadStackSize, prio1, 1, false);
    if (serverThread_) {
        onCore1_ = true;
    } else {
        s32 prio0 = std::min<s32>(0x3F, mainPrio + 7);
        serverThread_ = threadCreate(serverEntry, this, kThreadStackSize, prio0, 0, false);
        onCore1_ = false;
    }

    if (!serverThread_) {
        std::free(eventRing_.data); eventRing_.data = nullptr;
        std::free(frameRing_.data); frameRing_.data = nullptr;
        close(listenFd_);
        listenFd_ = -1;
        socExit();
        socInited_ = false;
        std::free(socBuf_);
        socBuf_ = nullptr;
        std::snprintf(statusStr_, sizeof(statusStr_), "ThrErr");
        return;
    }

    std::snprintf(statusStr_, sizeof(statusStr_), ":%u", unsigned(kDefaultPort));
    active_.store(true, std::memory_order_release);
}

void O3dsRemote::shutdown() {
    if (!active_.exchange(false, std::memory_order_acq_rel)) return;

    stopping_.store(true, std::memory_order_release);
    shotRequested_.store(false, std::memory_order_release);
    LightEvent_Signal(&shotDoneEvent_);
    recAbort();

    if (serverThread_) {
        if (!threadEnded(serverThread_, kThreadStopTimeoutNs)) exitProcessNow();
        threadFree(serverThread_);
        serverThread_ = nullptr;
    }

    for (int i = 0; i < kMaxClients; ++i) {
        closeClient(i);
    }

    if (listenFd_ >= 0) {
        close(listenFd_);
        listenFd_ = -1;
    }

    if (socInited_) {
        socExit();
        socInited_ = false;
    }
    if (socBuf_) {
        std::free(socBuf_);
        socBuf_ = nullptr;
    }

    std::free(eventRing_.data); eventRing_.data = nullptr;
    std::free(frameRing_.data); frameRing_.data = nullptr;
    LightLock_Lock(&shotLock_);
    freeShotBuf();
    pendingFbTopL_ = pendingFbBot_ = pendingFbTopR_ = nullptr;
    LightLock_Unlock(&shotLock_);
}

void O3dsRemote::formatDiagStatus(char* out, size_t outSize) const {
    if (!out || outSize == 0) return;
    if (!active_.load(std::memory_order_relaxed)) {
        std::snprintf(out, outSize, "%s", statusStr_);
        return;
    }
    uint32_t ipHost = ntohl(ipAddr_);
    uint8_t c = connectedClients_.load(std::memory_order_relaxed);
    if (ipHost != 0) {
        std::snprintf(out, outSize, "%lu.%lu.%lu.%lu:%u(%u)",
                      (unsigned long)((ipHost >> 24) & 0xFFu),
                      (unsigned long)((ipHost >> 16) & 0xFFu),
                      (unsigned long)((ipHost >> 8) & 0xFFu),
                      (unsigned long)(ipHost & 0xFFu),
                      unsigned(kDefaultPort),
                      unsigned(c));
    } else {
        std::snprintf(out, outSize, ":%u(%u)", unsigned(kDefaultPort), unsigned(c));
    }
}

void O3dsRemote::onBootHeader(const char* data, size_t len) {
    if (!data || len == 0) return;
    LightLock_Lock(&logLock_);
    size_t copyLen = std::min(len, kBootHdrCap);
    std::memcpy(bootHdrBuf_, data, copyLen);
    bootHdrLen_ = copyLen;
    LightLock_Unlock(&logLock_);
}

void O3dsRemote::onCsvHeader(const char* data, size_t len) {
    if (!data || len == 0) return;
    LightLock_Lock(&logLock_);
    size_t copyLen = std::min(len, kCsvHdrCap);
    std::memcpy(csvHdrBuf_, data, copyLen);
    csvHdrLen_ = copyLen;
    LightLock_Unlock(&logLock_);
}

void O3dsRemote::onEventBytes(const char* data, size_t len) {
    if (!active_.load(std::memory_order_acquire) || !data || len == 0) return;
    LightLock_Lock(&logLock_);
    eventRing_.push(data, len);
    LightLock_Unlock(&logLock_);
}

void O3dsRemote::onFrameBytes(const char* data, size_t len) {
    if (!active_.load(std::memory_order_acquire) || !data || len == 0) return;
    if (streamSubscribers_.load(std::memory_order_relaxed) == 0) return;
    LightLock_Lock(&logLock_);
    frameRing_.push(data, len);
    LightLock_Unlock(&logLock_);
}

void O3dsRemote::updateStatus(const StatusSnapshot& snap) {
    if (!active_.load(std::memory_order_relaxed)) return;
    LightLock_Lock(&statusLock_);
    status_ = snap;
    LightLock_Unlock(&statusLock_);
}

void O3dsRemote::applyInput(u32& kHeld, u32& kDown, touchPosition& touch, bool& touchDown, bool& touchHeld) {
    if (!active_.load(std::memory_order_relaxed)) return;
    if (recActive_.load(std::memory_order_relaxed)) return;

    u32 held = 0;
    u32 down = 0;
    bool touching = false;
    bool tDown = false;
    u16 tx = 0, ty = 0;

    LightLock_Lock(&inputLock_);
    u64 now = svcGetSystemTick();
    if (vExpireTick_ != 0 && now < vExpireTick_) {
        held = vButtons_;
        down = held & ~prevVButtons_;
        prevVButtons_ = held;

        touching = vTouching_;
        tDown = touching && !prevVTouching_;
        prevVTouching_ = touching;
        tx = vTouchX_;
        ty = vTouchY_;
    } else {
        vButtons_ = 0;
        prevVButtons_ = 0;
        vCpadX_ = 0;
        vCpadY_ = 0;
        vTouching_ = false;
        prevVTouching_ = false;
        vExpireTick_ = 0;
    }
    LightLock_Unlock(&inputLock_);

    kHeld |= held;
    kDown |= down;
    if (touching) {
        touch.px = tx;
        touch.py = ty;
        touchHeld = true;
        if (tDown) touchDown = true;
    }
}

void O3dsRemote::applyCirclePad(circlePosition& cpad) {
    if (!active_.load(std::memory_order_relaxed)) return;
    if (recActive_.load(std::memory_order_relaxed)) {
        cpad.dx = recCpadX_;
        cpad.dy = recCpadY_;
        return;
    }
    LightLock_Lock(&inputLock_);
    if (vExpireTick_ != 0 && svcGetSystemTick() < vExpireTick_) {
        if (vCpadX_ != 0 || vCpadY_ != 0) {
            cpad.dx = vCpadX_;
            cpad.dy = vCpadY_;
        }
    }
    LightLock_Unlock(&inputLock_);
}

bool O3dsRemote::pollCommand(PendingCommand& out) {
    if (!active_.load(std::memory_order_relaxed)) return false;
    LightLock_Lock(&cmdLock_);
    if (cmdHead_ == cmdTail_) {
        LightLock_Unlock(&cmdLock_);
        return false;
    }
    out = cmdQueue_[cmdTail_];
    cmdTail_ = (cmdTail_ + 1) % kCmdQueueCap;
    LightLock_Unlock(&cmdLock_);
    return true;
}

bool O3dsRemote::pushCmd(const PendingCommand& pc) {
    LightLock_Lock(&cmdLock_);
    int next = (cmdHead_ + 1) % kCmdQueueCap;
    if (next == cmdTail_) {
        LightLock_Unlock(&cmdLock_);
        return false;
    }
    cmdQueue_[cmdHead_] = pc;
    cmdHead_ = next;
    LightLock_Unlock(&cmdLock_);
    return true;
}

int O3dsRemote::formatStatusJson(char* json, size_t jsonSize) {
    StatusSnapshot s{};
    LightLock_Lock(&statusLock_);
    s = status_;
    LightLock_Unlock(&statusLock_);

    uint32_t ipHost = ntohl(ipAddr_);
    char ipStr[24];
    std::snprintf(ipStr, sizeof(ipStr), "%lu.%lu.%lu.%lu",
                  (unsigned long)((ipHost >> 24) & 0xFFu),
                  (unsigned long)((ipHost >> 16) & 0xFFu),
                  (unsigned long)((ipHost >> 8) & 0xFFu),
                  (unsigned long)(ipHost & 0xFFu));

    int len = std::snprintf(
        json, jsonSize,
        "{\"session\":\"%s\",\"relMs\":%lu,\"frame\":%lu,"
        "\"appState\":%u,\"appStateName\":\"%s\","
        "\"zoneIdx\":%u,\"zoneName\":\"%s\",\"roomId\":%d,"
        "\"pos\":[%.2f,%.2f,%.2f],\"vel\":[%.2f,%.2f,%.2f],\"yaw\":%.3f,"
        "\"grounded\":%s,\"anim\":%u,\"hp\":%ld,\"maxHp\":%ld,\"power\":%.1f,"
        "\"abilities\":%lu,\"fps\":%.1f,\"c3dCpuMs\":%.2f,\"c3dGpuMs\":%.2f,"
        "\"cmdBufPct\":%.1f,\"slider3d\":%.2f,\"visChunks\":%u,\"totChunks\":%u,"
        "\"tris\":%lu,\"linFreeKB\":%lu,\"vramFreeKB\":%lu,\"appFreeKB\":%lu,"
        "\"arenaLinKB\":%lu,\"arenaHeapKB\":%lu,\"bottomMode\":%u,\"debugMode\":%u,"
        "\"ip\":\"%s\",\"clients\":%u}\n",
        sessionBase_,
        (unsigned long)nowMs(),
        (unsigned long)s.frameIdx,
        unsigned(s.appState),
        appStateName(s.appState),
        unsigned(s.zoneIdx),
        ZoneManager::zoneName(s.zoneIdx),
        int(s.roomId),
        s.posX, s.posY, s.posZ,
        s.velX, s.velY, s.velZ,
        s.yawRad,
        s.grounded ? "true" : "false",
        unsigned(s.animState),
        long(s.hp), long(s.maxHp), s.power,
        (unsigned long)s.abilities,
        s.fps, s.c3dCpuMs, s.c3dGpuMs,
        s.cmdBufPct, s.slider3d,
        unsigned(s.visChunks), unsigned(s.totChunks),
        (unsigned long)s.tris,
        (unsigned long)s.linFreeKB,
        (unsigned long)s.vramFreeKB,
        (unsigned long)s.appFreeKB,
        (unsigned long)s.arenaLinKB,
        (unsigned long)s.arenaHeapKB,
        unsigned(s.bottomMode),
        unsigned(s.debugMode),
        ipStr,
        unsigned(connectedClients_.load(std::memory_order_relaxed)));
    // snprintf returns the untruncated length; callers send that many bytes from json
    return std::min(len, int(jsonSize) - 1);
}

bool O3dsRemote::recAllocBuffers(uint8_t mask) {
    recFreeBuffers();
    recPrevTopL_ = static_cast<uint8_t*>(std::malloc(kTopBytes));
    recPrevBot_  = static_cast<uint8_t*>(std::malloc(kBotBytes));
    recXorBuf_   = static_cast<uint8_t*>(std::malloc(kTopBytes));
    size_t compCap = kTopBytes + kBotBytes + ((mask & 0x04u) ? kTopBytes : 0u);
    recCompBuf_  = static_cast<uint8_t*>(std::malloc(compCap));
    recLz4Hash_  = static_cast<uint32_t*>(std::malloc(kRecHashSize * sizeof(uint32_t)));
    if (mask & 0x04u) {
        recPrevTopR_ = static_cast<uint8_t*>(std::malloc(kTopBytes));
    }
    if (!recPrevTopL_ || !recPrevBot_ || !recXorBuf_ || !recCompBuf_ || !recLz4Hash_ ||
        ((mask & 0x04u) && !recPrevTopR_)) {
        recFreeBuffers();
        return false;
    }
    recResetDelta();
    return true;
}

void O3dsRemote::recFreeBuffers() {
    std::free(recPrevTopL_); recPrevTopL_ = nullptr;
    std::free(recPrevBot_);  recPrevBot_ = nullptr;
    std::free(recPrevTopR_); recPrevTopR_ = nullptr;
    std::free(recXorBuf_);   recXorBuf_ = nullptr;
    std::free(recCompBuf_);  recCompBuf_ = nullptr;
    std::free(recLz4Hash_);  recLz4Hash_ = nullptr;
    recResetDelta();
}

void O3dsRemote::recResetDelta() {
    recHasPrevTop_ = false;
    recHasPrevBot_ = false;
    recHasPrevTopR_ = false;
}

void O3dsRemote::recCleanup(bool closeSock) {
    LightLock_Lock(&recLock_);
    int slot = recSlotIdx_;
    int fd = recFd_;
    recFd_ = -1;
    recSlotIdx_ = -1;
    recBatchRem_ = 0;
    recCaptureThisFrame_ = false;
    recForceKey_ = false;
    recRxLen_ = 0;
    recButtons_ = 0;
    recPrevButtons_ = 0;
    recCpadX_ = 0;
    recCpadY_ = 0;
    recTouching_ = false;
    recPrevTouching_ = false;
    recSfxMask_ = 0;
    recFreeBuffers();
    recActive_.store(false, std::memory_order_release);
    if (slot >= 0 && slot < kMaxClients) {
        if (closeSock) {
            if (clients_[slot].fd == fd && fd >= 0) {
                close(fd);
                clients_[slot].fd = -1;
            } else if (fd >= 0) {
                close(fd);
            }
            std::free(clients_[slot].txBuf);
            clients_[slot].txBuf = nullptr;
            clients_[slot].txCap = 0;
            clients_[slot].txLen = 0;
            clients_[slot].txOff = 0;
            clients_[slot].rxLen = 0;
            clients_[slot].closeAfterTx = false;
        }
        clients_[slot].mode = ClientMode::Command;
        refreshStreamCount();
    } else if (closeSock && fd >= 0) {
        close(fd);
    }
    LightLock_Unlock(&recLock_);
}

void O3dsRemote::recAbort() {
    if (recActive_.load(std::memory_order_acquire) || recFd_ >= 0) {
        recCleanup(true);
    }
}

bool O3dsRemote::recSendAll(const void* data, size_t len) {
    if (recFd_ < 0 || !data || len == 0) return true;
    const uint8_t* ptr = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    uint64_t tStart = svcGetSystemTick();
    while (sent < len) {
        ssize_t n = send(recFd_, ptr + sent, len - sent, 0);
        if (n > 0) {
            sent += size_t(n);
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            if ((svcGetSystemTick() - tStart) > (10ULL * kTicksPerSec)) return false;
            svcSleepThread(500000LL);
        } else {
            return false;
        }
    }
    return true;
}

bool O3dsRemote::recHandleCommandLine(const char* line, bool& outStartStep, bool& outInlineCmd) {
    outStartStep = false;
    outInlineCmd = false;
    char cmd[32]{};
    char arg1[64]{};
    char arg2[64]{};
    int nTok = std::sscanf(line, "%31s %63s %63s", cmd, arg1, arg2);
    if (nTok <= 0) return true;

    if (std::strcmp(cmd, "STEP") == 0) {
        int count = 0;
        unsigned long btnHex = 0;
        int cx = 0, cy = 0, touching = 0, tx = 0, ty = 0;
        int maskOv = -1;
        int keyOv = 0;
        int parsed = std::sscanf(line + 4, "%d %lx %d %d %d %d %d %d %d",
                                 &count, &btnHex, &cx, &cy, &touching, &tx, &ty, &maskOv, &keyOv);
        if (parsed < 7) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        recBatchRem_ = std::clamp(count, 1, 300);
        recButtons_ = u32(btnHex);
        recCpadX_ = int16_t(std::clamp(cx, -156, 156));
        recCpadY_ = int16_t(std::clamp(cy, -156, 156));
        recTouching_ = (touching != 0);
        recTouchX_ = u16(std::clamp(tx, 0, 319));
        recTouchY_ = u16(std::clamp(ty, 0, 239));
        recStepMask_ = (maskOv >= 1 && maskOv <= 7) ? uint8_t(maskOv) : recDefaultMask_;
        recForceKey_ = (keyOv != 0);
        outStartStep = true;
        return true;
    }

    if (std::strcmp(cmd, "REC_END") == 0) {
        static constexpr char kOk[] = "OK REC_END\n";
        recSendAll(kOk, sizeof(kOk) - 1);
        recCleanup(false);
        return true;
    }

    if (std::strcmp(cmd, "PING") == 0) {
        StatusSnapshot s{};
        LightLock_Lock(&statusLock_);
        s = status_;
        LightLock_Unlock(&statusLock_);
        char resp[64];
        int len = std::snprintf(resp, sizeof(resp), "OK PONG %lu %lu\n",
                                (unsigned long)nowMs(), (unsigned long)s.frameIdx);
        return (len <= 0) || recSendAll(resp, size_t(len));
    }

    if (std::strcmp(cmd, "STATUS") == 0) {
        char json[768];
        int jlen = formatStatusJson(json, sizeof(json));
        if (jlen > 0) {
            char hdr[48];
            int hlen = std::snprintf(hdr, sizeof(hdr), "OK JSON %d\n", jlen);
            if (hlen > 0 && !recSendAll(hdr, size_t(hlen))) return false;
            return recSendAll(json, size_t(jlen));
        }
        return true;
    }

    if (std::strcmp(cmd, "WARP") == 0) {
        if (nTok < 2) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        int zIdx = -1;
        char* endp = nullptr;
        long parsed = std::strtol(arg1, &endp, 10);
        if (endp && *endp == '\0') zIdx = int(parsed);
        else zIdx = ZoneManager::findZoneIndex(arg1);
        if (zIdx < 0 || zIdx >= ZoneManager::kNumZones) {
            static constexpr char kErr[] = "ERR BAD_ZONE\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        PendingCommand pc{};
        pc.type = PendingCommand::Warp;
        pc.zoneIdx = zIdx;
        if (nTok >= 3) std::snprintf(pc.startTag, sizeof(pc.startTag), "%s", arg2);
        if (!pushCmd(pc)) {
            static constexpr char kErr[] = "ERR CMD_FULL\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        recResetDelta();
        outInlineCmd = true;
        char ok[32];
        int olen = std::snprintf(ok, sizeof(ok), "OK WARP %d\n", zIdx);
        return (olen <= 0) || recSendAll(ok, size_t(olen));
    }

    if (std::strcmp(cmd, "TELEPORT") == 0) {
        float x = 0, y = 0, z = 0, yaw = 0;
        int cnt = std::sscanf(line + 8, "%f %f %f %f", &x, &y, &z, &yaw);
        if (cnt < 3) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        PendingCommand pc{};
        pc.type = PendingCommand::Teleport;
        pc.x = x; pc.y = y; pc.z = z;
        pc.hasYaw = (cnt >= 4); pc.yaw = yaw;
        if (!pushCmd(pc)) {
            static constexpr char kErr[] = "ERR CMD_FULL\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        recResetDelta();
        outInlineCmd = true;
        static constexpr char kOk[] = "OK TELEPORT\n";
        return recSendAll(kOk, sizeof(kOk) - 1);
    }

    if (std::strcmp(cmd, "SET_PROG") == 0) {
        unsigned long ab = 0;
        int hp = -1, maxHp = -1;
        unsigned long outfits = 0;
        int cnt = std::sscanf(line + 8, "%lx %d %d %lx", &ab, &hp, &maxHp, &outfits);
        if (cnt < 1) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        PendingCommand pc{};
        pc.type = PendingCommand::SetProg;
        pc.abilities = uint32_t(ab);
        pc.hp = (cnt >= 2) ? hp : -1;
        pc.maxHp = (cnt >= 3) ? maxHp : -1;
        pc.outfitsMask = (cnt >= 4) ? int32_t(outfits & 0xFFFFu) : -1;
        if (!pushCmd(pc)) {
            static constexpr char kErr[] = "ERR CMD_FULL\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        recResetDelta();
        outInlineCmd = true;
        static constexpr char kOk[] = "OK PROG\n";
        return recSendAll(kOk, sizeof(kOk) - 1);
    }

    if (std::strcmp(cmd, "BOTTOM_MODE") == 0) {
        int m = 0;
        if (nTok < 2 || std::sscanf(arg1, "%d", &m) != 1 || m < 0 || m > 2) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        PendingCommand pc{};
        pc.type = PendingCommand::BottomMode;
        pc.bottomMode = uint8_t(m);
        pushCmd(pc);
        recResetDelta();
        outInlineCmd = true;
        char ok[32];
        int olen = std::snprintf(ok, sizeof(ok), "OK BOTTOM %d\n", m);
        return (olen <= 0) || recSendAll(ok, size_t(olen));
    }

    if (std::strcmp(cmd, "TITLE") == 0) {
        PendingCommand pc{};
        pc.type = PendingCommand::ReturnTitle;
        if (!pushCmd(pc)) {
            static constexpr char kErr[] = "ERR CMD_FULL\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        recResetDelta();
        outInlineCmd = true;
        static constexpr char kOk[] = "OK TITLE\n";
        return recSendAll(kOk, sizeof(kOk) - 1);
    }

    if (std::strcmp(cmd, "OUTFIT") == 0) {
        int oIdx = 0, pants = 0;
        int cnt = std::sscanf(line + 6, "%d %d", &oIdx, &pants);
        if (cnt < 1) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        PendingCommand pc{};
        pc.type = PendingCommand::SetOutfit;
        pc.outfitIdx = std::clamp(oIdx, 0, 11);
        pc.pantsToggle = (cnt >= 2 && pants != 0) ? 1u : 0u;
        if (!pushCmd(pc)) {
            static constexpr char kErr[] = "ERR CMD_FULL\n";
            return recSendAll(kErr, sizeof(kErr) - 1);
        }
        recResetDelta();
        outInlineCmd = true;
        static constexpr char kOk[] = "OK OUTFIT\n";
        return recSendAll(kOk, sizeof(kOk) - 1);
    }

    static constexpr char kUnk[] = "ERR UNKNOWN_CMD\n";
    return recSendAll(kUnk, sizeof(kUnk) - 1);
}

bool O3dsRemote::recBeginFrame(u32& kHeld, u32& kDown, touchPosition& touch,
                               bool& touchDown, bool& touchHeld, bool& outGotStep) {
    outGotStep = false;
    recCaptureThisFrame_ = false;
    if (!recActive_.load(std::memory_order_acquire)) return false;

    uint64_t idleStart = svcGetSystemTick();
    while (recBatchRem_ == 0 && recActive_.load(std::memory_order_acquire)) {
        if (!aptMainLoop()) {
            recCleanup(true);
            return false;
        }
        hidScanInput();
        u32 physHeld = hidKeysHeld();
        if ((physHeld & KEY_START) && (physHeld & KEY_SELECT)) {
            recCleanup(true);
            return false;
        }

        if ((svcGetSystemTick() - idleStart) > (20ULL * kTicksPerSec)) {
            recCleanup(true);
            return false;
        }

        // Process any complete buffered line before waiting on socket
        char* nl = static_cast<char*>(std::memchr(recRxBuf_, '\n', recRxLen_));
        if (nl) {
            size_t lineLen = size_t(nl - recRxBuf_);
            char lineCopy[256];
            size_t copyLen = std::min(lineLen, sizeof(lineCopy) - 1);
            std::memcpy(lineCopy, recRxBuf_, copyLen);
            lineCopy[copyLen] = '\0';
            if (copyLen > 0 && lineCopy[copyLen - 1] == '\r') lineCopy[copyLen - 1] = '\0';
            size_t remain = recRxLen_ - (lineLen + 1);
            if (remain > 0) std::memmove(recRxBuf_, nl + 1, remain);
            recRxLen_ = remain;

            bool startStep = false;
            bool inlineCmd = false;
            if (!recHandleCommandLine(lineCopy, startStep, inlineCmd)) {
                recCleanup(true);
                return false;
            }
            if (!recActive_.load(std::memory_order_acquire)) {
                return false;
            }
            idleStart = svcGetSystemTick();
            if (startStep) break;
            if (inlineCmd) {
                return true; // let main.cpp drain cmdQueue_ without rendering a frame
            }
            continue;
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        if (recFd_ < 0) {
            recCleanup(true);
            return false;
        }
        FD_SET(recFd_, &rfds);
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 50000;
        int ready = select(recFd_ + 1, &rfds, nullptr, nullptr, &tv);
        if (ready < 0) {
            if (errno == EINTR) continue;
            recCleanup(true);
            return false;
        }
        if (ready == 0) continue;

        char tmp[256];
        size_t avail = sizeof(recRxBuf_) - 1 - recRxLen_;
        if (avail == 0) {
            recRxLen_ = 0;
            avail = sizeof(recRxBuf_) - 1;
        }
        ssize_t n = recv(recFd_, tmp, std::min(sizeof(tmp), avail), 0);
        if (n == 0) {
            recCleanup(true);
            return false;
        }
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
            recCleanup(true);
            return false;
        }
        std::memcpy(recRxBuf_ + recRxLen_, tmp, size_t(n));
        recRxLen_ += size_t(n);
    }

    if (recBatchRem_ > 0 && recActive_.load(std::memory_order_acquire)) {
        --recBatchRem_;
        outGotStep = true;
        recCaptureThisFrame_ = true;
        recSfxMask_ = 0;

        kHeld = recButtons_;
        kDown = recButtons_ & ~recPrevButtons_;
        recPrevButtons_ = recButtons_;

        touchHeld = recTouching_;
        touchDown = recTouching_ && !recPrevTouching_;
        recPrevTouching_ = recTouching_;
        if (recTouching_) {
            touch.px = recTouchX_;
            touch.py = recTouchY_;
        } else {
            touch.px = 0;
            touch.py = 0;
        }
        return true;
    }
    return false;
}

bool O3dsRemote::recSendFrame(const uint8_t* topL, const uint8_t* bot, const uint8_t* topR,
                              uint8_t reqMask, float slider3d, uint32_t frameIdx, uint8_t appState,
                              uint8_t zoneIdx, int16_t roomId, uint16_t fpsX10) {
    if (!recActive_.load(std::memory_order_acquire) || recFd_ < 0 || !recCompBuf_ || !recXorBuf_ || !recLz4Hash_) {
        return false;
    }
    if (reqMask == 0) reqMask = recDefaultMask_;
    bool forceKey = recForceKey_ || ((recSeq_ % 30u) == 0u);
    recForceKey_ = false;

    uint16_t flags = 0;
    uint32_t topSz = 0, botSz = 0, topRSz = 0;

    // Compress and stream planes one at a time reusing recCompBuf_ (200 KB)
    const uint8_t* sendPtrs[3] = {nullptr, nullptr, nullptr};
    uint32_t sendLens[3] = {0, 0, 0};

    uint8_t* compOut = recCompBuf_;

    if ((reqMask & 0x01u) && topL) {
        bool isDelta = false, isRaw = false;
        topSz = compressPlane(topL, kTopBytes, recPrevTopL_, recHasPrevTop_, forceKey,
                              recXorBuf_, compOut, recLz4Hash_, isDelta, isRaw);
        flags |= 0x01u;
        if (isDelta) flags |= 0x08u;
        if (isRaw) {
            flags |= 0x20u;
            sendPtrs[0] = topL;
        } else {
            sendPtrs[0] = compOut;
            compOut += topSz;
        }
        sendLens[0] = topSz;
    }
    if ((reqMask & 0x02u) && bot) {
        bool isDelta = false, isRaw = false;
        botSz = compressPlane(bot, kBotBytes, recPrevBot_, recHasPrevBot_, forceKey,
                              recXorBuf_, compOut, recLz4Hash_, isDelta, isRaw);
        flags |= 0x02u;
        if (isDelta) flags |= 0x10u;
        if (isRaw) {
            flags |= 0x40u;
            sendPtrs[1] = bot;
        } else {
            sendPtrs[1] = compOut;
            compOut += botSz;
        }
        sendLens[1] = botSz;
    }
    if ((reqMask & 0x04u) && slider3d > 0.0f && topR && recPrevTopR_) {
        bool isDelta = false, isRaw = false;
        topRSz = compressPlane(topR, kTopBytes, recPrevTopR_, recHasPrevTopR_, forceKey,
                               recXorBuf_, compOut, recLz4Hash_, isDelta, isRaw);
        flags |= 0x04u;
        if (isRaw) {
            flags |= 0x80u;
            sendPtrs[2] = topR;
        } else {
            sendPtrs[2] = compOut;
            compOut += topRSz;
        }
        sendLens[2] = topRSz;
    }

    uint8_t hdr[40];
    hdr[0] = 'P'; hdr[1] = '3'; hdr[2] = 'V'; hdr[3] = 'F';
    writeU16LE(hdr + 4, 1);
    writeU16LE(hdr + 6, flags);
    writeU32LE(hdr + 8, frameIdx);
    writeU32LE(hdr + 12, recSeq_++);
    hdr[16] = zoneIdx;
    hdr[17] = appState;
    writeU16LE(hdr + 18, uint16_t(roomId));
    writeU16LE(hdr + 20, uint16_t(std::clamp(int(slider3d * 100.0f), 0, 100)));
    writeU16LE(hdr + 22, fpsX10);
    writeU32LE(hdr + 24, recSfxMask_);
    writeU32LE(hdr + 28, topSz);
    writeU32LE(hdr + 32, botSz);
    writeU32LE(hdr + 36, topRSz);
    recSfxMask_ = 0;

    bool ok = recSendAll(hdr, sizeof(hdr));
    for (int i = 0; ok && i < 3; ++i) {
        if (sendLens[i] > 0 && sendPtrs[i]) {
            ok = recSendAll(sendPtrs[i], sendLens[i]);
        }
    }
    if (!ok) {
        recCleanup(true);
        return false;
    }
    return true;
}

void O3dsRemote::recOnFrameSkipped(float slider3d, uint32_t frameIdx, uint8_t appState,
                                   uint8_t zoneIdx, int16_t roomId, uint16_t fpsX10) {
    if (!recCaptureThisFrame_) return;
    recCaptureThisFrame_ = false;
    uint8_t reqMask = recStepMask_ ? recStepMask_ : recDefaultMask_;
    const uint8_t* tPtr = recHasPrevTop_ ? recPrevTopL_ : nullptr;
    const uint8_t* bPtr = recHasPrevBot_ ? recPrevBot_ : nullptr;
    const uint8_t* rPtr = recHasPrevTopR_ ? recPrevTopR_ : nullptr;
    recSendFrame(tPtr, bPtr, rPtr, reqMask, slider3d, frameIdx, appState, zoneIdx, roomId, fpsX10);
}

void O3dsRemote::prepareFrameEndCapture(float slider3d) {
    if (!shotRequested_.load(std::memory_order_acquire) && !recCaptureThisFrame_) {
        pendingFbTopL_ = pendingFbBot_ = pendingFbTopR_ = nullptr;
        return;
    }
    pendingFbTopL_ = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, nullptr, nullptr);
    pendingFbBot_  = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, nullptr, nullptr);
    pendingFbTopR_ = (slider3d > 0.0f) ? gfxGetFramebuffer(GFX_TOP, GFX_RIGHT, nullptr, nullptr) : nullptr;
}

bool O3dsRemote::onFrameEnd(float slider3d, uint32_t frameIdx, uint8_t appState,
                            uint8_t zoneIdx, int16_t roomId, uint16_t fpsX10) {
    bool doRec = recCaptureThisFrame_;
    bool doShot = shotRequested_.load(std::memory_order_acquire);
    if (!doRec && !doShot) return false;
    // If SHOT arrived between prepareFrameEndCapture and C3D_FrameEnd, wait for the next frame
    if (!pendingFbTopL_ || !pendingFbBot_) {
        if (doRec) recOnFrameSkipped(slider3d, frameIdx, appState, zoneIdx, roomId, fpsX10);
        return false;
    }

    u8* srcTopL = pendingFbTopL_;
    u8* srcBot  = pendingFbBot_;
    u8* srcTopR = pendingFbTopR_;

    // Wait for C3D_FrameEnd(0)'s gxQueue (P3D + PPF transfers + onQueueFinish buffer swap) to complete
    u64 tWait0 = svcGetSystemTick();
    while (gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, nullptr, nullptr) == srcBot ||
           gfxGetFramebuffer(GFX_TOP, GFX_LEFT, nullptr, nullptr) == srcTopL) {
        gspWaitForAnyEvent();
        if (svcGetSystemTick() - tWait0 > SYSCLOCK_ARM11) break;
    }
    gspWaitForVBlank();

    pendingFbTopL_ = pendingFbBot_ = pendingFbTopR_ = nullptr;

    if (doRec) {
        recCaptureThisFrame_ = false;
        uint8_t reqMask = recStepMask_ ? recStepMask_ : recDefaultMask_;
        if ((reqMask & 0x01u) && srcTopL) GSPGPU_InvalidateDataCache(srcTopL, kTopBytes);
        if ((reqMask & 0x02u) && srcBot)  GSPGPU_InvalidateDataCache(srcBot, kBotBytes);
        if ((reqMask & 0x04u) && slider3d > 0.0f && srcTopR) GSPGPU_InvalidateDataCache(srcTopR, kTopBytes);
        recSendFrame(srcTopL, srcBot, srcTopR, reqMask, slider3d, frameIdx, appState, zoneIdx, roomId, fpsX10);
        if (!doShot) return true;
    }

    LightLock_Lock(&shotLock_);
    if (!shotRequested_.load(std::memory_order_acquire) || !shotBuf_) {
        shotReady_.store(false, std::memory_order_release);
        shotRequested_.store(false, std::memory_order_release);
        LightLock_Unlock(&shotLock_);
        LightEvent_Signal(&shotDoneEvent_);
        return true;
    }

    uint8_t reqMask = shotMask_.load(std::memory_order_relaxed);
    if (reqMask == 0) reqMask = 0x03;

    constexpr uint32_t kTopBytes = 240u * 400u * 2u;
    constexpr uint32_t kBotBytes = 240u * 320u * 2u;

    uint32_t topLSize = 0;
    uint32_t botSize = 0;
    uint32_t topRSize = 0;
    uint8_t actualFlags = 0;
    uint8_t* dst = shotBuf_ + 36;

    if ((reqMask & 0x01u) && srcTopL) {
        GSPGPU_InvalidateDataCache(srcTopL, kTopBytes);
        std::memcpy(dst, srcTopL, kTopBytes);
        dst += kTopBytes;
        topLSize = kTopBytes;
        actualFlags |= 0x01u;
    }
    if ((reqMask & 0x02u) && srcBot) {
        GSPGPU_InvalidateDataCache(srcBot, kBotBytes);
        std::memcpy(dst, srcBot, kBotBytes);
        dst += kBotBytes;
        botSize = kBotBytes;
        actualFlags |= 0x02u;
    }
    if ((reqMask & 0x04u) && slider3d > 0.0f && srcTopR) {
        GSPGPU_InvalidateDataCache(srcTopR, kTopBytes);
        std::memcpy(dst, srcTopR, kTopBytes);
        dst += kTopBytes;
        topRSize = kTopBytes;
        actualFlags |= 0x04u;
    }

    // Write 36-byte P3SC header (<4sHHIIBBHhHIII)
    uint8_t* hdr = shotBuf_;
    hdr[0] = 'P'; hdr[1] = '3'; hdr[2] = 'S'; hdr[3] = 'C';
    writeU16LE(hdr + 4, 1);
    writeU16LE(hdr + 6, actualFlags);
    writeU32LE(hdr + 8, frameIdx);
    writeU32LE(hdr + 12, nowMs());
    hdr[16] = zoneIdx;
    hdr[17] = appState;
    writeU16LE(hdr + 18, uint16_t(roomId));
    writeU16LE(hdr + 20, uint16_t(std::clamp(int(slider3d * 100.0f), 0, 100)));
    writeU16LE(hdr + 22, fpsX10);
    writeU32LE(hdr + 24, topLSize);
    writeU32LE(hdr + 28, botSize);
    writeU32LE(hdr + 32, topRSize);

    shotTotalLen_ = 36u + topLSize + botSize + topRSize;
    shotReady_.store(true, std::memory_order_release);
    shotRequested_.store(false, std::memory_order_release);
    LightLock_Unlock(&shotLock_);
    LightEvent_Signal(&shotDoneEvent_);
    return true;
}

void O3dsRemote::serverEntry(void* arg) {
    static_cast<O3dsRemote*>(arg)->serverLoop();
}

void O3dsRemote::closeClient(int idx) {
    ClientSlot& c = clients_[idx];
    if (c.fd >= 0) {
        close(c.fd);
        c.fd = -1;
    }
    std::free(c.txBuf);
    c.txBuf = nullptr;
    c.txCap = 0;
    c.txLen = 0;
    c.txOff = 0;
    c.rxLen = 0;
    c.mode = ClientMode::Command;
    c.closeAfterTx = false;
    refreshStreamCount();
}

void O3dsRemote::refreshStreamCount() {
    uint8_t subs = 0;
    uint8_t conns = 0;
    for (int i = 0; i < kMaxClients; ++i) {
        if (clients_[i].fd >= 0) {
            ++conns;
            if (clients_[i].mode != ClientMode::Command) ++subs;
        }
    }
    streamSubscribers_.store(subs, std::memory_order_relaxed);
    connectedClients_.store(conns, std::memory_order_relaxed);
}

bool O3dsRemote::queueTx(int idx, const void* data, size_t len, bool closeAfter) {
    ClientSlot& c = clients_[idx];
    if (c.fd < 0 || !data || len == 0) return false;

    // Compact remaining unsent bytes first
    if (c.txOff > 0 && c.txOff < c.txLen) {
        size_t rem = c.txLen - c.txOff;
        std::memmove(c.txBuf, c.txBuf + c.txOff, rem);
        c.txLen = rem;
        c.txOff = 0;
    } else if (c.txOff >= c.txLen) {
        c.txLen = 0;
        c.txOff = 0;
    }

    size_t needed = c.txLen + len;
    if (needed > c.txCap) {
        size_t newCap = std::max(needed, std::max<size_t>(4096, c.txCap * 2));
        uint8_t* nb = static_cast<uint8_t*>(std::realloc(c.txBuf, newCap));
        if (!nb) return false;
        c.txBuf = nb;
        c.txCap = newCap;
    }
    std::memcpy(c.txBuf + c.txLen, data, len);
    c.txLen += len;
    if (closeAfter) c.closeAfterTx = true;
    return true;
}

bool O3dsRemote::queueFramedChunk(int idx, const char tag[4], const void* payload, uint32_t len) {
    uint8_t hdr[8];
    hdr[0] = uint8_t(tag[0]);
    hdr[1] = uint8_t(tag[1]);
    hdr[2] = uint8_t(tag[2]);
    hdr[3] = uint8_t(tag[3]);
    writeU32LE(hdr + 4, len);
    if (!queueTx(idx, hdr, 8)) return false;
    if (len > 0 && payload) {
        if (!queueTx(idx, payload, len)) return false;
    }
    return true;
}

void O3dsRemote::pumpClientTx(int idx) {
    ClientSlot& c = clients_[idx];
    while (c.fd >= 0 && c.txOff < c.txLen) {
        size_t rem = c.txLen - c.txOff;
        ssize_t n = send(c.fd, c.txBuf + c.txOff, rem, 0);
        if (n > 0) {
            c.txOff += size_t(n);
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        } else {
            closeClient(idx);
            return;
        }
    }
    if (c.fd >= 0 && c.txOff >= c.txLen) {
        c.txLen = 0;
        c.txOff = 0;
        if (c.closeAfterTx) {
            closeClient(idx);
        } else if (c.txCap > 16384) {
            std::free(c.txBuf);
            c.txBuf = nullptr;
            c.txCap = 0;
        }
    }
}

void O3dsRemote::acceptClients() {
    while (true) {
        sockaddr_in cli{};
        socklen_t clen = sizeof(cli);
        int fd = accept(listenFd_, reinterpret_cast<sockaddr*>(&cli), &clen);
        if (fd < 0) break;

        setNonBlocking(fd);
        int nodelay = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

        int slot = -1;
        for (int i = 0; i < kMaxClients; ++i) {
            if (clients_[i].fd < 0) { slot = i; break; }
        }
        if (slot < 0) {
            static constexpr char kBusy[] = "ERR BUSY\n";
            send(fd, kBusy, sizeof(kBusy) - 1, 0);
            close(fd);
            continue;
        }
        ClientSlot& c = clients_[slot];
        c.fd = fd;
        c.mode = ClientMode::Command;
        c.rxLen = 0;
        c.txLen = 0;
        c.txOff = 0;
        c.closeAfterTx = false;
        c.lastPingMs = nowMs();
        refreshStreamCount();
    }
}

void O3dsRemote::handleClientRead(int idx) {
    ClientSlot& c = clients_[idx];
    if (c.fd < 0) return;

    char tmp[256];
    ssize_t n = recv(c.fd, tmp, sizeof(tmp), 0);
    if (n == 0) {
        closeClient(idx);
        return;
    }
    if (n < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            closeClient(idx);
        }
        return;
    }

    for (ssize_t i = 0; i < n; ++i) {
        char ch = tmp[i];
        if (ch == '\r') continue;
        if (ch == '\n') {
            c.rxBuf[c.rxLen] = '\0';
            if (c.rxLen > 0) {
                handleCommandLine(idx, c.rxBuf);
            }
            c.rxLen = 0;
            if (c.fd < 0) return;
        } else if (c.rxLen + 1 < sizeof(c.rxBuf)) {
            c.rxBuf[c.rxLen++] = ch;
        }
    }
}

void O3dsRemote::handleCommandLine(int idx, const char* line) {
    char cmd[32]{};
    char arg1[64]{};
    char arg2[64]{};
    int nTok = std::sscanf(line, "%31s %63s %63s", cmd, arg1, arg2);
    if (nTok <= 0) return;

    if (std::strcmp(cmd, "PING") == 0) {
        StatusSnapshot s{};
        LightLock_Lock(&statusLock_);
        s = status_;
        LightLock_Unlock(&statusLock_);
        char resp[64];
        int len = std::snprintf(resp, sizeof(resp), "OK PONG %lu %lu\n",
                                (unsigned long)nowMs(), (unsigned long)s.frameIdx);
        if (len > 0) queueTx(idx, resp, size_t(len));
        return;
    }

    if (std::strcmp(cmd, "STATUS") == 0) {
        char json[768];
        int jlen = formatStatusJson(json, sizeof(json));
        if (jlen > 0) {
            char hdr[48];
            int hlen = std::snprintf(hdr, sizeof(hdr), "OK JSON %d\n", jlen);
            if (hlen > 0) queueTx(idx, hdr, size_t(hlen));
            queueTx(idx, json, size_t(jlen));
        }
        return;
    }

    if (std::strcmp(cmd, "REC_START") == 0) {
        if (recActive_.load(std::memory_order_acquire)) {
            static constexpr char kBusy[] = "ERR REC_BUSY\n";
            queueTx(idx, kBusy, sizeof(kBusy) - 1);
            return;
        }
        int fps = 30;
        int mask = 3;
        if (nTok >= 2) fps = std::clamp(std::atoi(arg1), 10, 60);
        if (nTok >= 3) mask = std::clamp(std::atoi(arg2), 1, 7);

        LightLock_Lock(&recLock_);
        if (!recAllocBuffers(uint8_t(mask))) {
            LightLock_Unlock(&recLock_);
            static constexpr char kOom[] = "ERR REC_OOM\n";
            queueTx(idx, kOom, sizeof(kOom) - 1);
            return;
        }
        char ok[64];
        int olen = std::snprintf(ok, sizeof(ok), "OK REC_START %d %d\n", fps, mask);
        if (olen > 0) {
            queueTx(idx, ok, size_t(olen));
            pumpClientTx(idx);
        }
        if (clients_[idx].fd < 0 || clients_[idx].txOff < clients_[idx].txLen) {
            // Failed to flush OK synchronously
            recFreeBuffers();
            LightLock_Unlock(&recLock_);
            closeClient(idx);
            return;
        }
        recFd_ = clients_[idx].fd;
        recSlotIdx_ = idx;
        recFps_ = fps;
        recDefaultMask_ = uint8_t(mask);
        recStepMask_ = uint8_t(mask);
        recBatchRem_ = 0;
        recSeq_ = 0;
        recSfxMask_ = 0;
        recForceKey_ = true;
        recCaptureThisFrame_ = false;
        recRxLen_ = 0;
        // Note: clients_[idx].rxBuf holds the just-executed REC_START command itself; do not copy it.
        clients_[idx].rxLen = 0;
        clients_[idx].mode = ClientMode::Capture;
        recActive_.store(true, std::memory_order_release);
        LightLock_Unlock(&recLock_);
        return;
    }

    if (std::strcmp(cmd, "SHOT") == 0) {
        uint8_t mask = 0x03; // both
        if (nTok >= 2) {
            if (std::strcmp(arg1, "top") == 0) mask = 0x01;
            else if (std::strcmp(arg1, "bot") == 0) mask = 0x02;
            else if (std::strcmp(arg1, "both") == 0) mask = 0x03;
            else if (std::strcmp(arg1, "3d") == 0) mask = 0x07;
        }
        LightLock_Lock(&shotLock_);
        if (!allocShotBuf()) {
            LightLock_Unlock(&shotLock_);
            static constexpr char kOom[] = "ERR SHOT_OOM\n";
            queueTx(idx, kOom, sizeof(kOom) - 1);
            return;
        }
        LightEvent_Clear(&shotDoneEvent_);
        shotReady_.store(false, std::memory_order_relaxed);
        shotMask_.store(mask, std::memory_order_relaxed);
        shotTotalLen_ = 0;
        shotRequested_.store(true, std::memory_order_release);
        LightLock_Unlock(&shotLock_);

        int waitRc = LightEvent_WaitTimeout(&shotDoneEvent_, 2000000000ULL);
        LightLock_Lock(&shotLock_);
        if (waitRc != 0 || !shotReady_.load(std::memory_order_acquire) || shotTotalLen_ == 0 || !shotBuf_) {
            shotRequested_.store(false, std::memory_order_release);
            freeShotBuf();
            LightLock_Unlock(&shotLock_);
            static constexpr char kErr[] = "ERR SHOT_TIMEOUT\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        char hdr[48];
        int hlen = std::snprintf(hdr, sizeof(hdr), "OK SHOT %lu\n", (unsigned long)shotTotalLen_);
        if (hlen > 0) queueTx(idx, hdr, size_t(hlen));
        queueTx(idx, shotBuf_, shotTotalLen_);
        freeShotBuf();
        LightLock_Unlock(&shotLock_);
        return;
    }

    if (std::strcmp(cmd, "STREAM") == 0) {
        ClientMode m = ClientMode::StreamBoth;
        const char* modeName = "both";
        if (nTok >= 2) {
            if (std::strcmp(arg1, "events") == 0) { m = ClientMode::StreamEvents; modeName = "events"; }
            else if (std::strcmp(arg1, "frames") == 0) { m = ClientMode::StreamFrames; modeName = "frames"; }
        }
        bool replay = true;
        if (nTok >= 3 && (std::strcmp(arg2, "replay=0") == 0 || std::strcmp(arg2, "0") == 0)) {
            replay = false;
        }

        ClientSlot& c = clients_[idx];
        c.mode = m;
        c.lastPingMs = nowMs();
        refreshStreamCount();

        char ack[96];
        int alen = std::snprintf(ack, sizeof(ack), "OK STREAM %s %s\n", modeName, sessionBase_);
        if (alen > 0) queueTx(idx, ack, size_t(alen));

        LightLock_Lock(&logLock_);
        if (replay) {
            if ((m == ClientMode::StreamEvents || m == ClientMode::StreamBoth) && bootHdrLen_ > 0) {
                queueFramedChunk(idx, "EVNT", bootHdrBuf_, uint32_t(bootHdrLen_));
            }
            if ((m == ClientMode::StreamFrames || m == ClientMode::StreamBoth) && csvHdrLen_ > 0) {
                queueFramedChunk(idx, "FRAM", csvHdrBuf_, uint32_t(csvHdrLen_));
            }
            c.evCursor = (eventRing_.head > eventRing_.cap) ? (eventRing_.head - eventRing_.cap) : 0;
            c.frCursor = frameRing_.head;
        } else {
            c.evCursor = eventRing_.head;
            c.frCursor = frameRing_.head;
        }
        LightLock_Unlock(&logLock_);
        return;
    }

    if (std::strcmp(cmd, "INPUT") == 0) {
        unsigned long btnHex = 0;
        int cx = 0, cy = 0, touching = 0, tx = 0, ty = 0;
        unsigned long ttlMs = 0;
        if (std::sscanf(line + 5, "%lx %d %d %d %d %d %lu",
                        &btnHex, &cx, &cy, &touching, &tx, &ty, &ttlMs) < 7) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        ttlMs = std::min<unsigned long>(ttlMs, 5000ul);
        LightLock_Lock(&inputLock_);
        if (ttlMs == 0) {
            vButtons_ = 0;
            prevVButtons_ = 0;
            vCpadX_ = 0;
            vCpadY_ = 0;
            vTouching_ = false;
            prevVTouching_ = false;
            vExpireTick_ = 0;
        } else {
            vButtons_ = u32(btnHex);
            vCpadX_ = int16_t(std::clamp(cx, -156, 156));
            vCpadY_ = int16_t(std::clamp(cy, -156, 156));
            vTouching_ = (touching != 0);
            vTouchX_ = u16(std::clamp(tx, 0, 319));
            vTouchY_ = u16(std::clamp(ty, 0, 239));
            vExpireTick_ = svcGetSystemTick() + (uint64_t(ttlMs) * kTicksPerSec) / 1000ULL;
        }
        LightLock_Unlock(&inputLock_);
        static constexpr char kOk[] = "OK INPUT\n";
        queueTx(idx, kOk, sizeof(kOk) - 1);
        return;
    }

    if (std::strcmp(cmd, "WARP") == 0) {
        if (nTok < 2) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        int zIdx = -1;
        char* endp = nullptr;
        long parsed = std::strtol(arg1, &endp, 10);
        if (endp && *endp == '\0') {
            zIdx = int(parsed);
        } else {
            zIdx = ZoneManager::findZoneIndex(arg1);
        }
        if (zIdx < 0 || zIdx >= ZoneManager::kNumZones) {
            static constexpr char kErr[] = "ERR BAD_ZONE\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        PendingCommand pc{};
        pc.type = PendingCommand::Warp;
        pc.zoneIdx = zIdx;
        if (nTok >= 3) {
            std::snprintf(pc.startTag, sizeof(pc.startTag), "%s", arg2);
        }
        if (!pushCmd(pc)) {
            static constexpr char kErr[] = "ERR CMD_FULL\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        char ok[32];
        int olen = std::snprintf(ok, sizeof(ok), "OK WARP %d\n", zIdx);
        if (olen > 0) queueTx(idx, ok, size_t(olen));
        return;
    }

    if (std::strcmp(cmd, "TELEPORT") == 0) {
        float x = 0, y = 0, z = 0, yaw = 0;
        int cnt = std::sscanf(line + 8, "%f %f %f %f", &x, &y, &z, &yaw);
        if (cnt < 3) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        PendingCommand pc{};
        pc.type = PendingCommand::Teleport;
        pc.x = x;
        pc.y = y;
        pc.z = z;
        pc.hasYaw = (cnt >= 4);
        pc.yaw = yaw;
        if (!pushCmd(pc)) {
            static constexpr char kErr[] = "ERR CMD_FULL\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        static constexpr char kOk[] = "OK TELEPORT\n";
        queueTx(idx, kOk, sizeof(kOk) - 1);
        return;
    }

    if (std::strcmp(cmd, "SET_PROG") == 0) {
        unsigned long ab = 0;
        int hp = -1, maxHp = -1;
        unsigned long outfits = 0;
        int cnt = std::sscanf(line + 8, "%lx %d %d %lx", &ab, &hp, &maxHp, &outfits);
        if (cnt < 1) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        PendingCommand pc{};
        pc.type = PendingCommand::SetProg;
        pc.abilities = uint32_t(ab);
        pc.hp = (cnt >= 2) ? hp : -1;
        pc.maxHp = (cnt >= 3) ? maxHp : -1;
        pc.outfitsMask = (cnt >= 4) ? int32_t(outfits & 0xFFFFu) : -1;
        if (!pushCmd(pc)) {
            static constexpr char kErr[] = "ERR CMD_FULL\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        static constexpr char kOk[] = "OK PROG\n";
        queueTx(idx, kOk, sizeof(kOk) - 1);
        return;
    }

    if (std::strcmp(cmd, "BOTTOM_MODE") == 0) {
        int m = 0;
        if (nTok < 2 || std::sscanf(arg1, "%d", &m) != 1 || m < 0 || m > 2) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        PendingCommand pc{};
        pc.type = PendingCommand::BottomMode;
        pc.bottomMode = uint8_t(m);
        pushCmd(pc);
        char ok[32];
        int olen = std::snprintf(ok, sizeof(ok), "OK BOTTOM %d\n", m);
        if (olen > 0) queueTx(idx, ok, size_t(olen));
        return;
    }

    if (std::strcmp(cmd, "FLUSH") == 0) {
        PendingCommand pc{};
        pc.type = PendingCommand::Flush;
        pushCmd(pc);
        O3dsLogger::instance().requestFlush();
        static constexpr char kOk[] = "OK FLUSH\n";
        queueTx(idx, kOk, sizeof(kOk) - 1);
        return;
    }

    if (std::strcmp(cmd, "QUIT") == 0) {
        PendingCommand pc{};
        pc.type = PendingCommand::Quit;
        pushCmd(pc);
        static constexpr char kOk[] = "OK QUIT\n";
        queueTx(idx, kOk, sizeof(kOk) - 1, true);
        return;
    }

    if (std::strcmp(cmd, "TITLE") == 0) {
        PendingCommand pc{};
        pc.type = PendingCommand::ReturnTitle;
        if (!pushCmd(pc)) {
            static constexpr char kErr[] = "ERR CMD_FULL\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        static constexpr char kOk[] = "OK TITLE\n";
        queueTx(idx, kOk, sizeof(kOk) - 1);
        return;
    }

    if (std::strcmp(cmd, "OUTFIT") == 0) {
        int oIdx = 0, pants = 0;
        int cnt = std::sscanf(line + 6, "%d %d", &oIdx, &pants);
        if (cnt < 1) {
            static constexpr char kErr[] = "ERR BAD_ARGS\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        PendingCommand pc{};
        pc.type = PendingCommand::SetOutfit;
        pc.outfitIdx = std::clamp(oIdx, 0, 11);
        pc.pantsToggle = (cnt >= 2 && pants != 0) ? 1u : 0u;
        if (!pushCmd(pc)) {
            static constexpr char kErr[] = "ERR CMD_FULL\n";
            queueTx(idx, kErr, sizeof(kErr) - 1);
            return;
        }
        static constexpr char kOk[] = "OK OUTFIT\n";
        queueTx(idx, kOk, sizeof(kOk) - 1);
        return;
    }

    static constexpr char kUnk[] = "ERR UNKNOWN_CMD\n";
    queueTx(idx, kUnk, sizeof(kUnk) - 1);
}

void O3dsRemote::pumpClientStreams(int idx, uint32_t now) {
    ClientSlot& c = clients_[idx];
    if (c.fd < 0 || c.mode == ClientMode::Command) return;
    // Avoid unbounded txBuf growth if client stopped reading
    if (c.txLen - c.txOff > 128 * 1024) return;

    char tmp[4096];
    bool sentData = false;

    if (c.mode == ClientMode::StreamEvents || c.mode == ClientMode::StreamBoth) {
        LightLock_Lock(&logLock_);
        size_t n = eventRing_.readSince(c.evCursor, tmp, sizeof(tmp));
        LightLock_Unlock(&logLock_);
        if (n > 0) {
            queueFramedChunk(idx, "EVNT", tmp, uint32_t(n));
            sentData = true;
        }
    }
    if (c.mode == ClientMode::StreamFrames || c.mode == ClientMode::StreamBoth) {
        LightLock_Lock(&logLock_);
        size_t n = frameRing_.readSince(c.frCursor, tmp, sizeof(tmp));
        LightLock_Unlock(&logLock_);
        if (n > 0) {
            queueFramedChunk(idx, "FRAM", tmp, uint32_t(n));
            sentData = true;
        }
    }

    if (sentData) {
        c.lastPingMs = now;
    } else if (now - c.lastPingMs >= 2000) {
        queueFramedChunk(idx, "PING", nullptr, 0);
        c.lastPingMs = now;
    }
}

void O3dsRemote::serverLoop() {
    while (!stopping_.load(std::memory_order_acquire)) {
        fd_set rfds, wfds;
        FD_ZERO(&rfds);
        FD_ZERO(&wfds);

        int maxFd = listenFd_;
        if (listenFd_ >= 0) FD_SET(listenFd_, &rfds);

        uint32_t now = nowMs();
        for (int i = 0; i < kMaxClients; ++i) {
            if (clients_[i].fd >= 0 && clients_[i].mode != ClientMode::Capture) {
                pumpClientStreams(i, now);
                if (clients_[i].fd >= 0 && clients_[i].mode != ClientMode::Capture) {
                    FD_SET(clients_[i].fd, &rfds);
                    if (clients_[i].txOff < clients_[i].txLen) {
                        FD_SET(clients_[i].fd, &wfds);
                    }
                    if (clients_[i].fd > maxFd) maxFd = clients_[i].fd;
                }
            }
        }

        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 25000; // 25ms
        int ready = select(maxFd + 1, &rfds, &wfds, nullptr, &tv);
        if (ready < 0) {
            if (errno == EINTR) continue;
            svcSleepThread(10000000LL);
            continue;
        }

        if (listenFd_ >= 0 && FD_ISSET(listenFd_, &rfds)) {
            acceptClients();
        }
        for (int i = 0; i < kMaxClients; ++i) {
            if (clients_[i].fd >= 0 && clients_[i].mode != ClientMode::Capture && FD_ISSET(clients_[i].fd, &rfds)) {
                handleClientRead(i);
            }
            if (clients_[i].fd >= 0 && clients_[i].mode != ClientMode::Capture &&
                (FD_ISSET(clients_[i].fd, &wfds) || clients_[i].txOff < clients_[i].txLen)) {
                pumpClientTx(i);
            }
        }
    }
    threadExit(0);
}
