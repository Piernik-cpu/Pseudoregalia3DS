#include "zone_arena.h"
#include <3ds.h>
#include <cstdlib>

static inline size_t alignUp(size_t v, size_t a) {
    return (v + (a - 1)) & ~(a - 1);
}

bool ZoneArena::init(size_t linearBytes, size_t heapBytes) {
    linearBase_ = (uint8_t*)linearMemAlign(linearBytes, 128);
    heapBase_ = (uint8_t*)std::malloc(heapBytes);
    if (!linearBase_ || !heapBase_) {
        shutdown();
        return false;
    }
    linearCap_ = linearBytes;
    heapCap_ = heapBytes;
    linearOffset_ = 0;
    heapOffset_ = 0;
    return true;
}

void ZoneArena::shutdown() {
    if (linearBase_) { linearFree(linearBase_); linearBase_ = nullptr; }
    if (heapBase_)   { std::free(heapBase_);    heapBase_ = nullptr; }
    linearCap_ = linearOffset_ = 0;
    heapCap_ = heapOffset_ = 0;
}

void ZoneArena::reset() {
    linearOffset_ = 0;
    heapOffset_ = 0;
}

void* ZoneArena::allocLinear(size_t bytes, size_t align) {
    size_t off = alignUp(linearOffset_, align);
    if (off + bytes > linearCap_) return nullptr;
    linearOffset_ = off + bytes;
    return linearBase_ + off;
}

void* ZoneArena::allocHeap(size_t bytes, size_t align) {
    size_t off = alignUp(heapOffset_, align);
    if (off + bytes > heapCap_) return nullptr;
    heapOffset_ = off + bytes;
    return heapBase_ + off;
}

void ZoneArena::flushLinear() const {
    if (linearBase_ && linearOffset_ > 0) {
        GSPGPU_FlushDataCache(linearBase_, linearOffset_);
    }
}
