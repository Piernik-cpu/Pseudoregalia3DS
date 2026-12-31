#pragma once
#include <citro3d.h>
#include <tex3ds.h>
#include <cstdint>

class TexCache {
public:
    bool init(size_t vramCapBytes = 3400 * 1024);
    void shutdown();

    bool preload(int16_t texId, bool pinEntry = false);
    void pin(int16_t texId);
    void unpinAll();
    bool hasAlpha(int16_t texId) const;
    void flushPendingLoads();
    void setFilterMode(bool crispNearest);
    bool crispFilter() const { return crispNearest_; }
    C3D_Tex* get(int16_t texId);
    C3D_Tex* whiteTex() { return whiteTexReady_ ? &whiteTex_ : nullptr; }
    size_t vramUsed() const { return vramUsed_; }
    size_t vramCap() const { return vramCap_; }
    uint32_t loadedCount() const { return loadedCount_; }
    uint32_t evictionCount() const { return evictionCount_; }
    uint32_t linearFallbackActive() const { return linearFallbackActive_; }
    uint32_t linearFallbackTotal() const { return linearFallbackTotal_; }
    uint32_t loadFailCount() const { return loadFailCount_; }
    uint32_t lastFlushCount() const { return lastFlushCount_; }
    uint32_t pendingCount() const { return (uint32_t)pendingCount_; }

private:
    struct Entry {
        int16_t texId = -1;
        C3D_Tex tex{};
        size_t byteSize = 0;
        u64 lastUsedFrame = 0;
        bool inVram = false;
        bool loaded = false;
        bool pinned = false;
        bool hasAlpha = false;
    };

    static constexpr size_t kMaxEntries = 128;

    bool loadFromRomfs(int16_t texId, Entry& out);
    void evictLRU();
    void setFailed(int16_t texId, bool failed);

    Entry entries_[kMaxEntries];
    int16_t pendingIds_[kMaxEntries]{};
    size_t pendingCount_ = 0;
    int16_t failedIds_[kMaxEntries]{}; // get() must not retry these every frame (SD access + log line)
    size_t failedCount_ = 0;
    size_t vramCap_ = 0;
    size_t vramUsed_ = 0;
    uint32_t loadedCount_ = 0;
    uint32_t evictionCount_ = 0;
    uint32_t linearFallbackTotal_ = 0;
    uint32_t linearFallbackActive_ = 0;
    uint32_t loadFailCount_ = 0;
    uint32_t lastFlushCount_ = 0;
    u64 frameCounter_ = 0;
    bool crispNearest_ = true;
    C3D_Tex whiteTex_{};
    bool whiteTexReady_ = false;
};
