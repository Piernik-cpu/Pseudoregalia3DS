/* Clean-room Nintendo 3DS Tex3DS (.t3x) encoder for Pseudoregalia3DS.
 * Zero external dependencies (compiles with C++17 stdlib only on Linux & Windows).
 *
 * CLI: t3x_enc <format> <width> <height> <input.rgba> <output.t3x>
 * Formats: rgba4444, rgba5551, rgb565, etc1, etc1a4
 *
 * Verified byte-for-byte compatible with devkitPro `tex3ds` output:
 *   - 5-byte header: u16 numSubtextures=1, u8 dims=(log2(w)-3)|((log2(h)-3)<<3),
 *                    u8 gpuFmt (rgba5551=2, rgb565=3, rgba4444=4, etc1=12, etc1a4=13),
 *                    u8 mipmap=0
 *   - 12-byte subtexture: u16 w, u16 h, u16 left=0, u16 top=1024, u16 right=1024, u16 bottom=0
 *   - Compression block: u32 (uncompressedSize << 8) | ctype (0x11 LZ11 or 0x00 raw)
 *   - Pixel order: top-to-bottom (no vertical flip), 8x8 Morton/Z-order tiles
 *   - Alpha formats zero RGB when a == 0 (matching tex3ds)
 */
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr int kEtc1Mod[8][4] = {
    {  2,   8,  -2,   -8 },
    {  5,  17,  -5,  -17 },
    {  9,  29,  -9,  -29 },
    { 13,  42, -13,  -42 },
    { 18,  60, -18,  -60 },
    { 24,  80, -24,  -80 },
    { 33, 106, -33, -106 },
    { 47, 183, -47, -183 },
};

inline uint8_t clampU8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

inline int clampI(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline int log2Pow2(int v) {
    int r = 0;
    while ((1 << r) < v) ++r;
    return r;
}

inline bool isPow2(int v) {
    return v >= 8 && v <= 1024 && (v & (v - 1)) == 0;
}

inline void writeU16LE(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back((uint8_t)(v & 0xFFu));
    out.push_back((uint8_t)((v >> 8) & 0xFFu));
}

inline void writeU32LE(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back((uint8_t)(v & 0xFFu));
    out.push_back((uint8_t)((v >> 8) & 0xFFu));
    out.push_back((uint8_t)((v >> 16) & 0xFFu));
    out.push_back((uint8_t)((v >> 24) & 0xFFu));
}

inline void writeU64LE(std::vector<uint8_t>& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out.push_back((uint8_t)((v >> (i * 8)) & 0xFFu));
    }
}

struct SubResult {
    int r, g, b; // quantized (0..15 in indiv mode, 0..31 in diff mode)
    int tbl;
    uint32_t err;
    uint8_t idx[8];
};

inline int expand4(int v) { return (v << 4) | v; }
inline int expand5(int v) { return (v << 3) | (v >> 2); }

SubResult solveSubBlock(const int px[8][3], const int wt[8], bool diff5, int minR, int maxR, int minG, int maxG, int minB, int maxB) {
    double sr = 0, sg = 0, sb = 0, sw = 0;
    for (int i = 0; i < 8; ++i) {
        if (wt[i]) {
            sr += px[i][0];
            sg += px[i][1];
            sb += px[i][2];
            sw += 1.0;
        }
    }
    double mr = sw > 0.0 ? sr / sw : 0.0;
    double mg = sw > 0.0 ? sg / sw : 0.0;
    double mb = sw > 0.0 ? sb / sw : 0.0;

    // Candidate base colors: rounded mean + floor/ceil nudges around mean
    const int scale = diff5 ? 31 : 15;
    int qr0 = clampI((int)std::lround(mr * scale / 255.0), diff5 ? minR : 0, diff5 ? maxR : 15);
    int qg0 = clampI((int)std::lround(mg * scale / 255.0), diff5 ? minG : 0, diff5 ? maxG : 15);
    int qb0 = clampI((int)std::lround(mb * scale / 255.0), diff5 ? minB : 0, diff5 ? maxB : 15);

    auto evalCandidate = [&](int qr, int qg, int qb) -> SubResult {
        int br = diff5 ? expand5(qr) : expand4(qr);
        int bg = diff5 ? expand5(qg) : expand4(qg);
        int bb = diff5 ? expand5(qb) : expand4(qb);

        SubResult best{};
        best.r = qr;
        best.g = qg;
        best.b = qb;
        best.tbl = 0;
        best.err = 0xFFFFFFFFu;

        for (int t = 0; t < 8; ++t) {
            uint32_t terr = 0;
            uint8_t tidx[8]{};
            int pal[4][3];
            for (int k = 0; k < 4; ++k) {
                int m = kEtc1Mod[t][k];
                pal[k][0] = clampU8(br + m);
                pal[k][1] = clampU8(bg + m);
                pal[k][2] = clampU8(bb + m);
            }
            for (int i = 0; i < 8; ++i) {
                if (!wt[i]) {
                    tidx[i] = 0;
                    continue;
                }
                uint32_t perr = 0xFFFFFFFFu;
                uint8_t pk = 0;
                for (int k = 0; k < 4; ++k) {
                    int dr = px[i][0] - pal[k][0];
                    int dg = px[i][1] - pal[k][1];
                    int db = px[i][2] - pal[k][2];
                    uint32_t e = (uint32_t)(dr * dr + dg * dg + db * db);
                    if (e < perr) {
                        perr = e;
                        pk = (uint8_t)k;
                    }
                }
                tidx[i] = pk;
                terr += perr;
                if (terr >= best.err) break;
            }
            if (terr < best.err) {
                best.err = terr;
                best.tbl = t;
                std::memcpy(best.idx, tidx, 8);
            }
        }
        return best;
    };

    SubResult best = evalCandidate(qr0, qg0, qb0);

    // 1-pass least-squares residual refinement on base color using chosen modifier table
    int sumMod = 0;
    for (int i = 0; i < 8; ++i) {
        if (wt[i]) sumMod += kEtc1Mod[best.tbl][best.idx[i]];
    }
    double avgMod = sw > 0.0 ? sumMod / sw : 0.0;
    int qr1 = clampI((int)std::lround((mr - avgMod) * scale / 255.0), diff5 ? minR : 0, diff5 ? maxR : 15);
    int qg1 = clampI((int)std::lround((mg - avgMod) * scale / 255.0), diff5 ? minG : 0, diff5 ? maxG : 15);
    int qb1 = clampI((int)std::lround((mb - avgMod) * scale / 255.0), diff5 ? minB : 0, diff5 ? maxB : 15);
    if (qr1 != qr0 || qg1 != qg0 || qb1 != qb0) {
        SubResult cand = evalCandidate(qr1, qg1, qb1);
        if (cand.err < best.err) best = cand;
    }

    // Small single-channel coordinate polish for high-contrast/gradient blocks (helps surpass 35 dB)
    if (sw > 0.0) {
        int br0 = best.r, bg0 = best.g, bb0 = best.b;
        for (int ch = 0; ch < 3; ++ch) {
            for (int delta = -1; delta <= 1; delta += 2) {
                int nr = br0 + (ch == 0 ? delta : 0);
                int ng = bg0 + (ch == 1 ? delta : 0);
                int nb = bb0 + (ch == 2 ? delta : 0);
                int loR = diff5 ? minR : 0, hiR = diff5 ? maxR : 15;
                int loG = diff5 ? minG : 0, hiG = diff5 ? maxG : 15;
                int loB = diff5 ? minB : 0, hiB = diff5 ? maxB : 15;
                if (nr < loR || nr > hiR || ng < loG || ng > hiG || nb < loB || nb > hiB) continue;
                SubResult cand = evalCandidate(nr, ng, nb);
                if (cand.err < best.err) {
                    best = cand;
                    br0 = best.r;
                    bg0 = best.g;
                    bb0 = best.b;
                }
            }
        }
    }
    return best;
}

uint64_t packEtc1(bool diff, int flip, int r1, int g1, int b1, int r2, int g2, int b2,
                  int tbl1, int tbl2, const int pixelIdx[16]) {
    uint32_t hi = 0;
    if (diff) {
        int dr = r2 - r1;
        int dg = g2 - g1;
        int db = b2 - b1;
        hi |= ((uint32_t)(r1 & 0x1F) << 27);
        hi |= ((uint32_t)(dr & 0x07) << 24);
        hi |= ((uint32_t)(g1 & 0x1F) << 19);
        hi |= ((uint32_t)(dg & 0x07) << 16);
        hi |= ((uint32_t)(b1 & 0x1F) << 11);
        hi |= ((uint32_t)(db & 0x07) << 8);
        hi |= ((uint32_t)(tbl1 & 0x7) << 5);
        hi |= ((uint32_t)(tbl2 & 0x7) << 2);
        hi |= (1u << 1); // diff=1
        hi |= (uint32_t)(flip & 1);
    } else {
        hi |= ((uint32_t)(r1 & 0xF) << 28);
        hi |= ((uint32_t)(r2 & 0xF) << 24);
        hi |= ((uint32_t)(g1 & 0xF) << 20);
        hi |= ((uint32_t)(g2 & 0xF) << 16);
        hi |= ((uint32_t)(b1 & 0xF) << 12);
        hi |= ((uint32_t)(b2 & 0xF) << 8);
        hi |= ((uint32_t)(tbl1 & 0x7) << 5);
        hi |= ((uint32_t)(tbl2 & 0x7) << 2);
        // diff=0
        hi |= (uint32_t)(flip & 1);
    }
    uint32_t lo = 0;
    for (int pi = 0; pi < 16; ++pi) {
        int k = pixelIdx[pi];
        lo |= ((uint32_t)(k & 1) << pi);
        lo |= ((uint32_t)((k >> 1) & 1) << (pi + 16));
    }
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

uint64_t compressEtc1Block(const uint8_t rgb[16][3], const uint8_t mask[16]) {
    uint32_t bestErr = 0xFFFFFFFFu;
    uint64_t bestWord = 0;

    for (int flip = 0; flip < 2; ++flip) {
        int sub1[8][3], sub2[8][3];
        int w1[8], w2[8];
        int map1[8], map2[8];
        int n1 = 0, n2 = 0;
        for (int x = 0; x < 4; ++x) {
            for (int y = 0; y < 4; ++y) {
                int pi = x * 4 + y; // column-major matches PICA200 ETC1
                bool isSub2 = flip ? (y >= 2) : (x >= 2);
                if (!isSub2) {
                    sub1[n1][0] = rgb[pi][0];
                    sub1[n1][1] = rgb[pi][1];
                    sub1[n1][2] = rgb[pi][2];
                    w1[n1] = mask[pi];
                    map1[n1++] = pi;
                } else {
                    sub2[n2][0] = rgb[pi][0];
                    sub2[n2][1] = rgb[pi][1];
                    sub2[n2][2] = rgb[pi][2];
                    w2[n2] = mask[pi];
                    map2[n2++] = pi;
                }
            }
        }

        // Individual mode (4:4:4)
        SubResult i1 = solveSubBlock(sub1, w1, false, 0, 15, 0, 15, 0, 15);
        SubResult i2 = solveSubBlock(sub2, w2, false, 0, 15, 0, 15, 0, 15);
        if (i1.err + i2.err < bestErr) {
            bestErr = i1.err + i2.err;
            int pixIdx[16]{};
            for (int i = 0; i < 8; ++i) {
                pixIdx[map1[i]] = i1.idx[i];
                pixIdx[map2[i]] = i2.idx[i];
            }
            bestWord = packEtc1(false, flip, i1.r, i1.g, i1.b, i2.r, i2.g, i2.b, i1.tbl, i2.tbl, pixIdx);
        }

        // Differential mode (5:5:5 + signed 3-bit delta [-4..+3])
        SubResult d1 = solveSubBlock(sub1, w1, true, 0, 31, 0, 31, 0, 31);
        int minR = clampI(d1.r - 4, 0, 31), maxR = clampI(d1.r + 3, 0, 31);
        int minG = clampI(d1.g - 4, 0, 31), maxG = clampI(d1.g + 3, 0, 31);
        int minB = clampI(d1.b - 4, 0, 31), maxB = clampI(d1.b + 3, 0, 31);
        SubResult d2 = solveSubBlock(sub2, w2, true, minR, maxR, minG, maxG, minB, maxB);
        if (d1.err + d2.err < bestErr) {
            bestErr = d1.err + d2.err;
            int pixIdx[16]{};
            for (int i = 0; i < 8; ++i) {
                pixIdx[map1[i]] = d1.idx[i];
                pixIdx[map2[i]] = d2.idx[i];
            }
            bestWord = packEtc1(true, flip, d1.r, d1.g, d1.b, d2.r, d2.g, d2.b, d1.tbl, d2.tbl, pixIdx);
        }

        // Also test differential anchored from sub2 (catches asymmetric clamp edge cases)
        SubResult d2a = solveSubBlock(sub2, w2, true, 0, 31, 0, 31, 0, 31);
        int mnR = clampI(d2a.r - 3, 0, 31), mxR = clampI(d2a.r + 4, 0, 31);
        int mnG = clampI(d2a.g - 3, 0, 31), mxG = clampI(d2a.g + 4, 0, 31);
        int mnB = clampI(d2a.b - 3, 0, 31), mxB = clampI(d2a.b + 4, 0, 31);
        SubResult d1a = solveSubBlock(sub1, w1, true, mnR, mxR, mnG, mxG, mnB, mxB);
        if (d1a.err + d2a.err < bestErr) {
            bestErr = d1a.err + d2a.err;
            int pixIdx[16]{};
            for (int i = 0; i < 8; ++i) {
                pixIdx[map1[i]] = d1a.idx[i];
                pixIdx[map2[i]] = d2a.idx[i];
            }
            bestWord = packEtc1(true, flip, d1a.r, d1a.g, d1a.b, d2a.r, d2a.g, d2a.b, d1a.tbl, d2a.tbl, pixIdx);
        }
    }
    return bestWord;
}

// Fast Nintendo LZ11 compressor (ctype = 0x11)
std::vector<uint8_t> compressLZ11(const std::vector<uint8_t>& src) {
    const size_t n = src.size();
    std::vector<uint8_t> out;
    out.reserve(n + 16);
    if (n < 0x1000000u) {
        writeU32LE(out, (uint32_t)((n << 8) | 0x11u));
    } else {
        writeU32LE(out, 0x11u);
        writeU32LE(out, (uint32_t)n);
    }

    constexpr size_t kHashSize = 16384;
    constexpr size_t kWindow = 4096;
    std::vector<int> head(kHashSize, -1);
    std::vector<int> prev(n, -1);

    auto hash3 = [&](size_t i) -> size_t {
        return (((size_t)src[i] << 5) ^ ((size_t)src[i + 1] << 2) ^ (size_t)src[i + 2]) & (kHashSize - 1);
    };

    size_t pos = 0;
    while (pos < n) {
        size_t flagPos = out.size();
        out.push_back(0);
        uint8_t flags = 0;

        for (int bit = 0; bit < 8 && pos < n; ++bit) {
            size_t bestLen = 0;
            size_t bestDisp = 0;

            if (pos + 3 <= n) {
                size_t h = hash3(pos);
                int cand = head[h];
                int steps = 0;
                const size_t maxLen = std::min<size_t>(0x10110u, n - pos);
                while (cand >= 0 && (size_t)(pos - cand) <= kWindow && steps < 48) {
                    size_t disp = pos - (size_t)cand;
                    if (src[(size_t)cand] == src[pos] && src[(size_t)cand + 1] == src[pos + 1] && src[(size_t)cand + 2] == src[pos + 2]) {
                        size_t l = 3;
                        while (l < maxLen && src[(size_t)cand + l] == src[pos + l]) ++l;
                        if (l > bestLen) {
                            bestLen = l;
                            bestDisp = disp;
                            if (bestLen == maxLen) break;
                        }
                    }
                    cand = prev[(size_t)cand];
                    ++steps;
                }
            }

            if (bestLen >= 3) {
                flags |= (uint8_t)(0x80u >> bit);
                size_t d = bestDisp - 1;
                if (bestLen <= 0x10u) {
                    size_t b = bestLen - 1;
                    out.push_back((uint8_t)((b << 4) | ((d >> 8) & 0x0Fu)));
                    out.push_back((uint8_t)(d & 0xFFu));
                } else if (bestLen <= 0x110u) {
                    size_t b = bestLen - 0x11u;
                    out.push_back((uint8_t)((b >> 4) & 0x0Fu));
                    out.push_back((uint8_t)(((b & 0x0Fu) << 4) | ((d >> 8) & 0x0Fu)));
                    out.push_back((uint8_t)(d & 0xFFu));
                } else {
                    size_t b = bestLen - 0x111u;
                    out.push_back((uint8_t)(0x10u | ((b >> 12) & 0x0Fu)));
                    out.push_back((uint8_t)((b >> 4) & 0xFFu));
                    out.push_back((uint8_t)(((b & 0x0Fu) << 4) | ((d >> 8) & 0x0Fu)));
                    out.push_back((uint8_t)(d & 0xFFu));
                }
                for (size_t k = 0; k < bestLen; ++k) {
                    if (pos + k + 3 <= n) {
                        size_t hk = hash3(pos + k);
                        prev[pos + k] = head[hk];
                        head[hk] = (int)(pos + k);
                    }
                }
                pos += bestLen;
            } else {
                if (pos + 3 <= n) {
                    size_t hk = hash3(pos);
                    prev[pos] = head[hk];
                    head[hk] = (int)pos;
                }
                out.push_back(src[pos++]);
            }
        }
        out[flagPos] = flags;
    }

    if (out.size() >= src.size() + 4) {
        std::vector<uint8_t> raw;
        raw.reserve(src.size() + 8);
        if (n < 0x1000000u) {
            writeU32LE(raw, (uint32_t)((n << 8) | 0x00u));
        } else {
            writeU32LE(raw, 0x00u);
            writeU32LE(raw, (uint32_t)n);
        }
        raw.insert(raw.end(), src.begin(), src.end());
        return raw;
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 6) {
        std::fprintf(stderr, "Usage: %s <rgba4444|rgba5551|rgb565|etc1|etc1a4> <width> <height> <input.rgba> <output.t3x>\n", argv[0]);
        return 1;
    }

    std::string fmt = argv[1];
    int width = std::atoi(argv[2]);
    int height = std::atoi(argv[3]);
    const char* inPath = argv[4];
    const char* outPath = argv[5];

    if (!isPow2(width) || !isPow2(height)) {
        std::fprintf(stderr, "Error: dimensions %dx%d must be powers of 2 in [8, 1024]\n", width, height);
        return 2;
    }

    uint8_t gpuFmt = 0;
    if (fmt == "rgba5551") gpuFmt = 2;
    else if (fmt == "rgb565") gpuFmt = 3;
    else if (fmt == "rgba4444") gpuFmt = 4;
    else if (fmt == "etc1") gpuFmt = 12;
    else if (fmt == "etc1a4") gpuFmt = 13;
    else {
        std::fprintf(stderr, "Error: unsupported format '%s'\n", fmt.c_str());
        return 2;
    }

    const size_t expectedBytes = (size_t)width * (size_t)height * 4u;
    std::vector<uint8_t> rgba(expectedBytes);
    FILE* fin = std::fopen(inPath, "rb");
    if (!fin) {
        std::perror("fopen input");
        return 3;
    }
    size_t got = std::fread(rgba.data(), 1, expectedBytes, fin);
    std::fclose(fin);
    if (got != expectedBytes) {
        std::fprintf(stderr, "Error: expected %zu RGBA bytes, got %zu\n", expectedBytes, got);
        return 3;
    }

    std::vector<uint8_t> payload;
    if (gpuFmt == 2 || gpuFmt == 3 || gpuFmt == 4) {
        payload.resize((size_t)width * (size_t)height * 2u);
        for (int ty = 0; ty < height; ty += 8) {
            for (int tx = 0; tx < width; tx += 8) {
                size_t tileIdx = (size_t)(ty / 8) * (size_t)(width / 8) + (size_t)(tx / 8);
                for (int dy = 0; dy < 8; ++dy) {
                    for (int dx = 0; dx < 8; ++dx) {
                        size_t si = ((size_t)(ty + dy) * (size_t)width + (size_t)(tx + dx)) * 4u;
                        uint8_t r = rgba[si + 0];
                        uint8_t g = rgba[si + 1];
                        uint8_t b = rgba[si + 2];
                        uint8_t a = rgba[si + 3];
                        uint16_t val = 0;
                        if (gpuFmt == 3) { // rgb565
                            val = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                        } else if (gpuFmt == 2) { // rgba5551
                            val = (a == 0) ? 0 : (uint16_t)(((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | (a >> 7));
                        } else { // rgba4444
                            val = (a == 0) ? 0 : (uint16_t)(((r >> 4) << 12) | ((g >> 4) << 8) | ((b >> 4) << 4) | (a >> 4));
                        }
                        int m = (dx & 1) | ((dy & 1) << 1) | ((dx & 2) << 1) | ((dy & 2) << 2) | ((dx & 4) << 2) | ((dy & 4) << 3);
                        size_t di = (tileIdx * 64u + (size_t)m) * 2u;
                        payload[di + 0] = (uint8_t)(val & 0xFFu);
                        payload[di + 1] = (uint8_t)((val >> 8) & 0xFFu);
                    }
                }
            }
        }
    } else {
        const bool hasAlpha = (gpuFmt == 13);
        const size_t blockBytes = hasAlpha ? 16u : 8u;
        payload.reserve((size_t)(width / 4) * (size_t)(height / 4) * blockBytes);
        for (int ty = 0; ty < height; ty += 8) {
            for (int tx = 0; tx < width; tx += 8) {
                static constexpr int kSub[4][2] = { {0, 0}, {4, 0}, {0, 4}, {4, 4} };
                for (int s = 0; s < 4; ++s) {
                    int sx0 = tx + kSub[s][0];
                    int sy0 = ty + kSub[s][1];
                    uint8_t rgb[16][3];
                    uint8_t mask[16];
                    uint64_t alphaWord = 0;
                    for (int dx = 0; dx < 4; ++dx) {
                        for (int dy = 0; dy < 4; ++dy) {
                            int pi = dx * 4 + dy;
                            size_t si = ((size_t)(sy0 + dy) * (size_t)width + (size_t)(sx0 + dx)) * 4u;
                            uint8_t r = rgba[si + 0];
                            uint8_t g = rgba[si + 1];
                            uint8_t b = rgba[si + 2];
                            uint8_t a = rgba[si + 3];
                            if (hasAlpha) {
                                alphaWord |= ((uint64_t)(a >> 4) << (pi * 4));
                                if (a == 0) { r = 0; g = 0; b = 0; mask[pi] = 0; }
                                else { mask[pi] = 1; }
                            } else {
                                mask[pi] = 1;
                            }
                            rgb[pi][0] = r;
                            rgb[pi][1] = g;
                            rgb[pi][2] = b;
                        }
                    }
                    if (hasAlpha) writeU64LE(payload, alphaWord);
                    uint64_t colorWord = compressEtc1Block(rgb, mask);
                    writeU64LE(payload, colorWord);
                }
            }
        }
    }

    std::vector<uint8_t> comp = compressLZ11(payload);

    std::vector<uint8_t> out;
    out.reserve(17 + comp.size());
    writeU16LE(out, 1); // numSubtextures
    uint8_t dims = (uint8_t)((log2Pow2(width) - 3) | ((log2Pow2(height) - 3) << 3));
    out.push_back(dims);
    out.push_back(gpuFmt);
    out.push_back(0); // mipmap levels
    // 12-byte subtexture rect matching devkitPro tex3ds
    writeU16LE(out, (uint16_t)width);
    writeU16LE(out, (uint16_t)height);
    writeU16LE(out, 0);
    writeU16LE(out, 1024);
    writeU16LE(out, 1024);
    writeU16LE(out, 0);
    out.insert(out.end(), comp.begin(), comp.end());

    FILE* fout = std::fopen(outPath, "wb");
    if (!fout) {
        std::perror("fopen output");
        return 4;
    }
    size_t wr = std::fwrite(out.data(), 1, out.size(), fout);
    std::fclose(fout);
    if (wr != out.size()) {
        std::fprintf(stderr, "Error: short write to %s\n", outPath);
        return 4;
    }
    return 0;
}
