#include <stdint.h>
#include <stddef.h>

#define main ooz_cli_main_unused
#include "kraken.cpp"
#undef main

extern "C" int ooz_decompress(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len) {
    return Kraken_Decompress(src, src_len, dst, dst_len);
}
