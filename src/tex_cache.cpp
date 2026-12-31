#include "tex_cache.h"
#include "asset_path.h"
#include "o3ds_logger.h"
#include <3ds.h>
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace {
char sTexIoBuf[32768];
} // namespace

bool TexCache::init(size_t vramCapBytes) {
    vramCap_ = vramCapBytes;
    vramUsed_ = 0;
    loadedCount_ = 0;
    evictionCount_ = 0;
    linearFallbackTotal_ = 0;
    linearFallbackActive_ = 0;
    loadFailCount_ = 0;
    lastFlushCount_ = 0;
    frameCounter_ = 0;
    pendingCount_ = 0;
    failedCount_ = 0;
    whiteTexReady_ = false;
    for (size_t i = 0; i < kMaxEntries; ++i) {
        entries_[i] = Entry{};
    }

    // Permanent 8x8 opaque white texture so GPU_TEXTURE0 is never bound to nullptr
    bool wtOk = C3D_TexInitVRAM(&whiteTex_, 8, 8, GPU_RGBA8);
    if (!wtOk) {
        wtOk = C3D_TexInit(&whiteTex_, 8, 8, GPU_RGBA8);
    }
    if (wtOk) {
        void* buf = linearMemAlign(8 * 8 * 4, 16);
        if (buf) {
            std::memset(buf, 0xFF, 8 * 8 * 4);
            GSPGPU_FlushDataCache(buf, 8 * 8 * 4);
            C3D_TexUpload(&whiteTex_, buf);
            C3D_TexFlush(&whiteTex_);
            linearFree(buf);
        }
        C3D_TexSetFilter(&whiteTex_, GPU_NEAREST, GPU_NEAREST);
        C3D_TexSetWrap(&whiteTex_, GPU_REPEAT, GPU_REPEAT);
        whiteTexReady_ = true;
    } else {
        O3dsLogger::instance().logAssetError("TexCache::whiteTex", -1, "init_failed");
    }
    return true;
}

void TexCache::shutdown() {
    for (size_t i = 0; i < kMaxEntries; ++i) {
        if (entries_[i].loaded) {
            C3D_TexDelete(&entries_[i].tex);
        }
        entries_[i] = Entry{};
    }
    if (whiteTexReady_) {
        C3D_TexDelete(&whiteTex_);
        whiteTexReady_ = false;
    }
    vramUsed_ = 0;
    loadedCount_ = 0;
    linearFallbackActive_ = 0;
}

void TexCache::evictLRU() {
    int bestIdx = -1;
    u64 oldest = UINT64_MAX;
    for (size_t i = 0; i < kMaxEntries; ++i) {
        if (entries_[i].loaded && !entries_[i].pinned && entries_[i].inVram && entries_[i].lastUsedFrame < oldest) {
            oldest = entries_[i].lastUsedFrame;
            bestIdx = (int)i;
        }
    }
    if (bestIdx < 0) {
        for (size_t i = 0; i < kMaxEntries; ++i) {
            if (entries_[i].loaded && !entries_[i].pinned && entries_[i].lastUsedFrame < oldest) {
                oldest = entries_[i].lastUsedFrame;
                bestIdx = (int)i;
            }
        }
    }
    if (bestIdx >= 0) {
        if (entries_[bestIdx].inVram) vramUsed_ -= entries_[bestIdx].byteSize;
        else if (linearFallbackActive_ > 0) --linearFallbackActive_;
        C3D_TexDelete(&entries_[bestIdx].tex);
        entries_[bestIdx] = Entry{};
        --loadedCount_;
        ++evictionCount_;
    }
}

bool TexCache::loadFromRomfs(int16_t texId, Entry& out) {
    char relPath[48];
    char path[128];
    std::snprintf(relPath, sizeof(relPath), "tex/%d.t3x", (int)texId);
    AssetPath::resolve(relPath, path, sizeof(path));
    FILE* f = std::fopen(path, "rb");
    if (!f) {
        ++loadFailCount_;
        O3dsLogger::instance().logAssetError("TexCache::fopen", texId, path);
        return false;
    }
    std::setvbuf(f, sTexIoBuf, _IOFBF, sizeof(sTexIoBuf));

    Tex3DS_Texture t3x = Tex3DS_TextureImportStdio(f, &out.tex, nullptr, true);
    std::fclose(f);
    if (!t3x) {
        // Fallback to Linear FCRAM if VRAM is fragmented
        f = std::fopen(path, "rb");
        if (!f) {
            ++loadFailCount_;
            O3dsLogger::instance().logAssetError("TexCache::fopen_fb", texId, path);
            return false;
        }
        std::setvbuf(f, sTexIoBuf, _IOFBF, sizeof(sTexIoBuf));
        t3x = Tex3DS_TextureImportStdio(f, &out.tex, nullptr, false);
        std::fclose(f);
        if (!t3x) {
            ++loadFailCount_;
            O3dsLogger::instance().logAssetError("TexCache::import", texId, path);
            return false;
        }
        out.inVram = false;
        ++linearFallbackTotal_;
        ++linearFallbackActive_;
    } else {
        out.inVram = true;
    }

    out.byteSize = out.tex.size;
    out.hasAlpha = (out.tex.fmt == GPU_ETC1A4 || out.tex.fmt == GPU_RGBA4 ||
                    out.tex.fmt == GPU_RGBA5551 || out.tex.fmt == GPU_RGBA8 ||
                    out.tex.fmt == GPU_LA8 || out.tex.fmt == GPU_LA4 ||
                    out.tex.fmt == GPU_A8 || out.tex.fmt == GPU_A4);
    if (out.inVram) {
        vramUsed_ += out.byteSize;
    } else {
        C3D_TexFlush(&out.tex);
    }
    GPU_TEXTURE_FILTER_PARAM filt = crispNearest_ ? GPU_NEAREST : GPU_LINEAR;
    C3D_TexSetFilter(&out.tex, filt, filt);
    C3D_TexSetWrap(&out.tex, GPU_REPEAT, GPU_REPEAT);
    Tex3DS_TextureFree(t3x);
    out.texId = texId;
    out.loaded = true;
    out.pinned = false;
    ++loadedCount_;
    return true;
}

void TexCache::setFilterMode(bool crispNearest) {
    if (crispNearest_ == crispNearest) return;
    crispNearest_ = crispNearest;
    GPU_TEXTURE_FILTER_PARAM f = crispNearest_ ? GPU_NEAREST : GPU_LINEAR;
    for (size_t i = 0; i < kMaxEntries; ++i) {
        if (entries_[i].loaded) {
            C3D_TexSetFilter(&entries_[i].tex, f, f);
        }
    }
}

bool TexCache::preload(int16_t texId, bool pinEntry) {
    if (texId < 0) return false;
    for (size_t i = 0; i < kMaxEntries; ++i) {
        if (entries_[i].loaded && entries_[i].texId == texId) {
            entries_[i].lastUsedFrame = frameCounter_;
            if (pinEntry) entries_[i].pinned = true;
            return true;
        }
    }

    while (vramUsed_ > vramCap_) {
        size_t before = vramUsed_;
        evictLRU();
        if (vramUsed_ == before) break;
    }

    if (loadedCount_ >= kMaxEntries) {
        evictLRU();
    }

    for (size_t i = 0; i < kMaxEntries; ++i) {
        if (!entries_[i].loaded) {
            bool ok = loadFromRomfs(texId, entries_[i]);
            setFailed(texId, !ok);
            if (ok) {
                entries_[i].lastUsedFrame = frameCounter_;
                entries_[i].pinned = pinEntry;
                return true;
            }
            return false;
        }
    }
    return false;
}

// An explicit preload() (zone or outfit load) still retries a failed texture
void TexCache::setFailed(int16_t texId, bool failed) {
    for (size_t i = 0; i < failedCount_; ++i) {
        if (failedIds_[i] != texId) continue;
        if (!failed) failedIds_[i] = failedIds_[--failedCount_];
        return;
    }
    if (failed && failedCount_ < kMaxEntries) failedIds_[failedCount_++] = texId;
}

void TexCache::pin(int16_t texId) {
    if (texId < 0) return;
    for (size_t i = 0; i < kMaxEntries; ++i) {
        if (entries_[i].loaded && entries_[i].texId == texId) {
            entries_[i].pinned = true;
            return;
        }
    }
}

void TexCache::unpinAll() {
    for (size_t i = 0; i < kMaxEntries; ++i) {
        entries_[i].pinned = false;
    }
}

bool TexCache::hasAlpha(int16_t texId) const {
    if (texId < 0) return false;
    for (size_t i = 0; i < kMaxEntries; ++i) {
        if (entries_[i].loaded && entries_[i].texId == texId) {
            return entries_[i].hasAlpha;
        }
    }
    return false;
}

void TexCache::flushPendingLoads() {
    lastFlushCount_ = (uint32_t)pendingCount_;
    if (pendingCount_ > 0) {
        C3D_FrameSync();
        for (size_t i = 0; i < pendingCount_; ++i) {
            preload(pendingIds_[i]);
        }
        pendingCount_ = 0;
    }
}

C3D_Tex* TexCache::get(int16_t texId) {
    if (texId < 0) return nullptr;
    ++frameCounter_;

    for (size_t i = 0; i < kMaxEntries; ++i) {
        if (entries_[i].loaded && entries_[i].texId == texId) {
            entries_[i].lastUsedFrame = frameCounter_;
            return &entries_[i].tex;
        }
    }

    for (size_t i = 0; i < failedCount_; ++i) {
        if (failedIds_[i] == texId) return nullptr;
    }
    // Never call Tex3DS_TextureImportStdio inside C3D_FrameBegin..C3D_FrameEnd; defer until pre-frame
    for (size_t i = 0; i < pendingCount_; ++i) {
        if (pendingIds_[i] == texId) return nullptr;
    }
    if (pendingCount_ < kMaxEntries) {
        pendingIds_[pendingCount_++] = texId;
    }
    return nullptr;
}
