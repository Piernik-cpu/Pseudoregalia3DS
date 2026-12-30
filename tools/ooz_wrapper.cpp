#include <stdint.h>
#include <stddef.h>

#ifdef _WIN32
#include <sys/stat.h>
#define OOZ_EXPORT __declspec(dllexport)
#else
#define OOZ_EXPORT
#endif

#define main ooz_cli_main_unused
#include "kraken.cpp"
#undef main

extern "C" OOZ_EXPORT int ooz_decompress(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len) {
    return Kraken_Decompress(src, src_len, dst, dst_len);
}
