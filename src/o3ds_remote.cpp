#include "o3ds_remote.h"
#include "o3ds_logger.h"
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

    if (serverThread_) {
        threadJoin(serverThread_, 2000000000ULL);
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

void O3dsRemote::prepareFrameEndCapture(float slider3d) {
    if (!shotRequested_.load(std::memory_order_acquire)) {
        pendingFbTopL_ = pendingFbBot_ = pendingFbTopR_ = nullptr;
        return;
    }
    pendingFbTopL_ = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, nullptr, nullptr);
    pendingFbBot_  = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, nullptr, nullptr);
    pendingFbTopR_ = (slider3d > 0.0f) ? gfxGetFramebuffer(GFX_TOP, GFX_RIGHT, nullptr, nullptr) : nullptr;
}

bool O3dsRemote::onFrameEnd(float slider3d, uint32_t frameIdx, uint8_t appState,
                            uint8_t zoneIdx, int16_t roomId, uint16_t fpsX10) {
    if (!shotRequested_.load(std::memory_order_acquire)) return false;
    // If SHOT arrived between prepareFrameEndCapture and C3D_FrameEnd, wait for the next frame
    if (!pendingFbTopL_ || !pendingFbBot_) return false;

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

        char json[768];
        int jlen = std::snprintf(
            json, sizeof(json),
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
        if (jlen > 0) {
            char hdr[48];
            int hlen = std::snprintf(hdr, sizeof(hdr), "OK JSON %d\n", jlen);
            if (hlen > 0) queueTx(idx, hdr, size_t(hlen));
            queueTx(idx, json, size_t(jlen));
        }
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

    auto pushCmd = [&](const PendingCommand& pc) -> bool {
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
    };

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
            if (clients_[i].fd >= 0) {
                pumpClientStreams(i, now);
                if (clients_[i].fd >= 0) {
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
            if (clients_[i].fd >= 0 && FD_ISSET(clients_[i].fd, &rfds)) {
                handleClientRead(i);
            }
            if (clients_[i].fd >= 0 && (FD_ISSET(clients_[i].fd, &wfds) || clients_[i].txOff < clients_[i].txLen)) {
                pumpClientTx(i);
            }
        }
    }
    threadExit(0);
}
