#pragma once
#include <cstddef>
#include <cstdint>

class ZoneArena {
public:
    bool init(size_t linearBytes, size_t heapBytes);
    void shutdown();
    void reset();

    void* allocLinear(size_t bytes, size_t align = 16);
    void* allocHeap(size_t bytes, size_t align = 16);
    void flushLinear() const;

    size_t linearUsed() const { return linearOffset_; }
    size_t linearCap() const { return linearCap_; }
    size_t heapUsed() const { return heapOffset_; }
    size_t heapCap() const { return heapCap_; }

private:
    uint8_t* linearBase_ = nullptr;
    size_t linearCap_ = 0;
    size_t linearOffset_ = 0;

    uint8_t* heapBase_ = nullptr;
    size_t heapCap_ = 0;
    size_t heapOffset_ = 0;
};
