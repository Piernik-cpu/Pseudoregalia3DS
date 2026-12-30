#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <emmintrin.h>
#include <sys/stat.h>

#define __int64 int64_t

typedef uint8_t byte;
typedef uint8_t uint8;
typedef uint16_t uint16;
typedef int16_t int16;
typedef uint32_t uint32;
typedef int32_t int32;
typedef uint64_t uint64;
typedef int64_t int64;
typedef unsigned int uint;

#ifndef __forceinline
#define __forceinline inline __attribute__((always_inline))
#endif

#define _byteswap_ushort(x) __builtin_bswap16(x)
#define _byteswap_ulong(x) __builtin_bswap32(x)
#define _byteswap_uint64(x) __builtin_bswap64(x)

static inline unsigned char _BitScanForward(unsigned long *Index, unsigned long Mask) {
    if (Mask == 0) return 0;
    *Index = (unsigned long)__builtin_ctzl(Mask);
    return 1;
}

static inline unsigned char _BitScanForward(uint32_t *Index, uint32_t Mask) {
    if (Mask == 0) return 0;
    *Index = (uint32_t)__builtin_ctz(Mask);
    return 1;
}

static inline unsigned char _BitScanReverse(unsigned long *Index, unsigned long Mask) {
    if (Mask == 0) return 0;
    *Index = (unsigned long)(sizeof(unsigned long) * 8 - 1 - __builtin_clzl(Mask));
    return 1;
}

static inline unsigned char _BitScanReverse(uint32_t *Index, uint32_t Mask) {
    if (Mask == 0) return 0;
    *Index = (uint32_t)(31 - __builtin_clz(Mask));
    return 1;
}

static inline unsigned int _rotl(unsigned int value, int shift) {
    unsigned int s = (unsigned int)shift & 31U;
    return (s == 0) ? value : ((value << s) | (value >> (32U - s)));
}

static inline unsigned int _rotr(unsigned int value, int shift) {
    unsigned int s = (unsigned int)shift & 31U;
    return (s == 0) ? value : ((value >> s) | (value << (32U - s)));
}

// Stubs for Windows-only CLI helpers in kraken.cpp (unused in shared library)
typedef union { int64 QuadPart; } LARGE_INTEGER;
typedef void* HMODULE;
typedef void* HINSTANCE;
#ifndef WINAPI
#define WINAPI
#endif
static inline void* LoadLibraryA(const char*) { return nullptr; }
static inline void* GetProcAddress(void*, const char*) { return nullptr; }
static inline int QueryPerformanceCounter(LARGE_INTEGER* p) { p->QuadPart = 0; return 1; }
static inline int QueryPerformanceFrequency(LARGE_INTEGER* p) { p->QuadPart = 1; return 1; }
