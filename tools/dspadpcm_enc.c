/* Clean-room Nintendo DSP-ADPCM (4-bit) encoder for Pseudoregalia3DS (.p3adpcm).
 * Uses the exact Nintendo 3DS DSP-ADPCM hardware decoding formula and per-file
 * optimal 8-pair Q11 LPC predictor training (slot 0 reserved as {0, 0}). */
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#pragma pack(push, 1)
typedef struct {
    char magic[4];          /* "P3AD" */
    uint32_t sample_rate;
    uint32_t sample_count;
    uint32_t loop_start;
    uint32_t loop_end;
    uint16_t channels;      /* 1 */
    uint16_t pad;
    int16_t coefs[16];      /* 8 predictor pairs (a1, a2) in Q11 */
    uint16_t init_ps;
    int16_t init_yn1;
    int16_t init_yn2;
    uint16_t pad2;
} P3ADHeader;
#pragma pack(pop)

#if defined(_MSC_VER) && !defined(__cplusplus)
typedef char p3ad_header_size_check[(sizeof(P3ADHeader) == 64) ? 1 : -1];
#else
_Static_assert(sizeof(P3ADHeader) == 64, "P3ADHeader must be 64 bytes");
#endif

/* Fallback well-conditioned 8-pair Q11 predictor bank (used only for tiny/silent clips). */
static const int16_t kDefaultCoefs[16] = {
       0,     0,
    1800,     0,
    3276, -1434,
    1536,   400,
    2048,  -256,
    2867, -1024,
    2458,  -614,
    1024,   768,
};

typedef struct {
    double r00, r01, r02, r11, r12, r22;
} FrameCov;

static inline int16_t clamp16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

static inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* Enforce strict AR(2) pole stability via reflection coefficients (|k1|, |k2| <= 0.97). */
static void stabilize_lpc(double *a1, double *a2) {
    double k2 = -(*a2);
    if (k2 > 0.97) k2 = 0.97;
    if (k2 < -0.97) k2 = -0.97;
    double sa2 = -k2;
    double denom = 1.0 - sa2;
    double k1 = -(*a1) / denom;
    if (k1 > 0.97) k1 = 0.97;
    if (k1 < -0.97) k1 = -0.97;
    *a1 = -k1 * denom;
    *a2 = sa2;
}

static void solve_lpc_cov(const FrameCov *c, double *out_a1, double *out_a2) {
    double reg = 1e-3 * 0.5 * (c->r11 + c->r22) + 1.0;
    double m11 = c->r11 + reg;
    double m22 = c->r22 + reg;
    double m12 = c->r12;
    double det = m11 * m22 - m12 * m12;
    if (det <= 1e-6) {
        *out_a1 = 0.0;
        *out_a2 = 0.0;
        return;
    }
    double a1 = (m22 * c->r01 - m12 * c->r02) / det;
    double a2 = (m11 * c->r02 - m12 * c->r01) / det;
    stabilize_lpc(&a1, &a2);
    *out_a1 = a1;
    *out_a2 = a2;
}

static inline double cov_pred_err(const FrameCov *c, double a1, double a2) {
    return c->r00
         - 2.0 * a1 * c->r01
         - 2.0 * a2 * c->r02
         + a1 * a1 * c->r11
         + a2 * a2 * c->r22
         + 2.0 * a1 * a2 * c->r12;
}

/* Train all 8 optimal stable Q11 LPC predictor pairs via binary LBG splitting + k-means. */
static void train_lpc_coefs(const int16_t *pcm, uint32_t nsamples, uint32_t nframes, int16_t out_coefs[16]) {
    memcpy(out_coefs, kDefaultCoefs, sizeof(kDefaultCoefs));
    if (nframes < 16) return;

    FrameCov *covs = (FrameCov *)malloc(nframes * sizeof(FrameCov));
    int *assign = (int *)malloc(nframes * sizeof(int));
    if (!covs || !assign) {
        free(covs);
        free(assign);
        return;
    }

    uint32_t nact = 0;
    for (uint32_t f = 0; f < nframes; ++f) {
        uint32_t base = f * 14;
        uint32_t rem = nsamples - base;
        int cnt = rem >= 14 ? 14 : (int)rem;
        double y1 = (base >= 1) ? (double)pcm[base - 1] : 0.0;
        double y2 = (base >= 2) ? (double)pcm[base - 2] : 0.0;
        FrameCov c = {0, 0, 0, 0, 0, 0};
        for (int i = 0; i < cnt; ++i) {
            double y0 = (double)pcm[base + (uint32_t)i];
            c.r00 += y0 * y0;
            c.r01 += y0 * y1;
            c.r02 += y0 * y2;
            c.r11 += y1 * y1;
            c.r12 += y1 * y2;
            c.r22 += y2 * y2;
            y2 = y1;
            y1 = y0;
        }
        if (c.r00 >= 1e3) {
            covs[nact++] = c;
        }
    }

    if (nact < 16) {
        free(covs);
        free(assign);
        return;
    }

    /* Binary LBG splitting 1 -> 2 -> 4 -> 8 across all 8 predictor pairs. */
    double cb_a1[8] = {0}, cb_a2[8] = {0};
    FrameCov sum_all = {0, 0, 0, 0, 0, 0};
    for (uint32_t i = 0; i < nact; ++i) {
        sum_all.r00 += covs[i].r00;
        sum_all.r01 += covs[i].r01;
        sum_all.r02 += covs[i].r02;
        sum_all.r11 += covs[i].r11;
        sum_all.r12 += covs[i].r12;
        sum_all.r22 += covs[i].r22;
    }
    solve_lpc_cov(&sum_all, &cb_a1[0], &cb_a2[0]);
    int n_adapt = 1;

    while (n_adapt < 8) {
        int prev = n_adapt;
        for (int p = 0; p < prev; ++p) {
            int np = prev + p;
            double a1 = cb_a1[p], a2 = cb_a2[p];
            double d1 = 0.04 * (fabs(a1) + 0.25);
            double d2 = 0.04 * (fabs(a2) + 0.25);
            cb_a1[p] = a1 + d1;
            cb_a2[p] = a2 - d2;
            cb_a1[np] = a1 - d1;
            cb_a2[np] = a2 + d2;
            stabilize_lpc(&cb_a1[p], &cb_a2[p]);
            stabilize_lpc(&cb_a1[np], &cb_a2[np]);
        }
        n_adapt = prev * 2;

        /* K-means refinement iterations (12 passes per split). */
        for (int iter = 0; iter < 12; ++iter) {
            FrameCov acc[8];
            int cnt[8];
            memset(acc, 0, sizeof(acc));
            memset(cnt, 0, sizeof(cnt));
            for (uint32_t i = 0; i < nact; ++i) {
                double best_e = cov_pred_err(&covs[i], cb_a1[0], cb_a2[0]);
                int best_p = 0;
                for (int p = 1; p < n_adapt; ++p) {
                    double e = cov_pred_err(&covs[i], cb_a1[p], cb_a2[p]);
                    if (e < best_e) { best_e = e; best_p = p; }
                }
                assign[i] = best_p;
                acc[best_p].r00 += covs[i].r00;
                acc[best_p].r01 += covs[i].r01;
                acc[best_p].r02 += covs[i].r02;
                acc[best_p].r11 += covs[i].r11;
                acc[best_p].r12 += covs[i].r12;
                acc[best_p].r22 += covs[i].r22;
                ++cnt[best_p];
            }
            for (int p = 0; p < n_adapt; ++p) {
                if (cnt[p] > 0) {
                    solve_lpc_cov(&acc[p], &cb_a1[p], &cb_a2[p]);
                }
            }
        }
    }

    for (int p = 0; p < 8; ++p) {
        double a1 = cb_a1[p], a2 = cb_a2[p];
        stabilize_lpc(&a1, &a2);
        int32_t c0 = clamp_i32((int32_t)llround(a1 * 2048.0), -4050, 4050);
        int32_t c1 = clamp_i32((int32_t)llround(a2 * 2048.0), -2010, 2010);
        out_coefs[p * 2 + 0] = (int16_t)c0;
        out_coefs[p * 2 + 1] = (int16_t)c1;
    }

    free(covs);
    free(assign);
}

static inline int16_t hw_decode_sample(int32_t q, int32_t step, int32_t c0, int32_t c1, int16_t y1, int16_t y2) {
    int32_t acc = (int32_t)((uint32_t)(q * step) << 11) + (int32_t)y1 * c0 + (int32_t)y2 * c1 + 1024;
    return clamp16(acc >> 11);
}

static void encode_block(
    const int16_t *pcm, int count, const int16_t coefs[16],
    int16_t *yn1_io, int16_t *yn2_io, uint8_t out_frame[8])
{
    double best_err = 1e30;
    int best_p = 0;
    int best_scale = 0;
    int8_t best_nibbles[14] = {0};
    int16_t best_yn1 = *yn1_io;
    int16_t best_yn2 = *yn2_io;

    for (int p = 0; p < 8; ++p) {
        int32_t c0 = coefs[p * 2];
        int32_t c1 = coefs[p * 2 + 1];

        /* Estimate max residual for initial scale */
        int16_t y1 = *yn1_io, y2 = *yn2_io;
        int32_t max_res = 0;
        for (int i = 0; i < count; ++i) {
            int32_t pred = ((int32_t)y1 * c0 + (int32_t)y2 * c1 + 1024) >> 11;
            int32_t res = (int32_t)pcm[i] - pred;
            int32_t ares = res < 0 ? -res : res;
            if (ares > max_res) max_res = ares;
            y2 = y1;
            y1 = pcm[i];
        }

        int s0 = 0;
        while (s0 < 12 && (7 << s0) < max_res) ++s0;

        int s_lo = s0 > 1 ? s0 - 2 : 0;
        int s_hi = s0 + 1 <= 12 ? s0 + 1 : 12;

        for (int scale = s_lo; scale <= s_hi; ++scale) {
            int32_t step = 1 << scale;
            y1 = *yn1_io;
            y2 = *yn2_io;
            double err = 0.0;
            int8_t nibs[14] = {0};

            for (int i = 0; i < count; ++i) {
                int32_t pred = ((int32_t)y1 * c0 + (int32_t)y2 * c1 + 1024) >> 11;
                int32_t diff = (int32_t)pcm[i] - pred;
                int32_t q = (diff >= 0) ? (diff + (step >> 1)) / step : -((-diff + (step >> 1)) / step);
                if (q > 7) q = 7;
                if (q < -8) q = -8;

                int16_t recon = hw_decode_sample(q, step, c0, c1, y1, y2);
                int32_t q_best = q;
                int32_t err_best = abs((int32_t)pcm[i] - (int32_t)recon);
                for (int dq = -1; dq <= 1; dq += 2) {
                    int32_t qc = q + dq;
                    if (qc < -8 || qc > 7) continue;
                    int16_t rc = hw_decode_sample(qc, step, c0, c1, y1, y2);
                    int32_t ec = abs((int32_t)pcm[i] - (int32_t)rc);
                    if (ec < err_best) {
                        err_best = ec;
                        q_best = qc;
                        recon = rc;
                    }
                }

                double e = (double)((int32_t)pcm[i] - (int32_t)recon);
                err += e * e;

                nibs[i] = (int8_t)(q_best & 0xF);
                y2 = y1;
                y1 = recon;
            }

            if (err < best_err) {
                best_err = err;
                best_p = p;
                best_scale = scale;
                memcpy(best_nibbles, nibs, 14);
                best_yn1 = y1;
                best_yn2 = y2;
            }
        }
    }

    out_frame[0] = (uint8_t)((best_p << 4) | best_scale);
    for (int i = 0; i < 7; ++i) {
        uint8_t hi = (uint8_t)(best_nibbles[i * 2] & 0xF);
        uint8_t lo = (uint8_t)(best_nibbles[i * 2 + 1] & 0xF);
        out_frame[1 + i] = (uint8_t)((hi << 4) | lo);
    }
    *yn1_io = best_yn1;
    *yn2_io = best_yn2;
}

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "Usage: %s <sample_rate> <in_s16le.pcm> <out.p3adpcm> [loop_start_sample]\n", argv[0]);
        return 1;
    }
    uint32_t sr = (uint32_t)atoi(argv[1]);
    const char *in_path = argv[2];
    const char *out_path = argv[3];
    uint32_t loop_start = (argc >= 5) ? (uint32_t)atoi(argv[4]) : 0;

    FILE *fin = fopen(in_path, "rb");
    if (!fin) { perror("fopen in"); return 1; }
    fseek(fin, 0, SEEK_END);
    long sz = ftell(fin);
    fseek(fin, 0, SEEK_SET);
    uint32_t nsamples = (uint32_t)(sz / 2);
    int16_t *pcm = (int16_t *)malloc((nsamples + 14) * sizeof(int16_t));
    if (!pcm) { fclose(fin); return 1; }
    memset(pcm, 0, (nsamples + 14) * sizeof(int16_t));
    if (nsamples > 0 && fread(pcm, 2, nsamples, fin) != nsamples) {
        fclose(fin);
        free(pcm);
        return 1;
    }
    fclose(fin);

    uint32_t nframes = (nsamples + 13) / 14;
    uint8_t *frames = (uint8_t *)malloc((nframes > 0 ? nframes : 1) * 8);
    if (!frames) { free(pcm); return 1; }

    int16_t coefs[16];
    train_lpc_coefs(pcm, nsamples, nframes, coefs);

    int16_t yn1 = 0, yn2 = 0;
    uint16_t loop_ps = 0;
    int16_t loop_yn1 = 0, loop_yn2 = 0;
    uint32_t loop_frame = loop_start / 14;

    for (uint32_t f = 0; f < nframes; ++f) {
        int16_t prev_y1 = yn1, prev_y2 = yn2;
        uint32_t rem = nsamples - f * 14;
        int cnt = rem >= 14 ? 14 : (int)rem;
        encode_block(pcm + f * 14, cnt, coefs, &yn1, &yn2, frames + f * 8);
        if (f == loop_frame) {
            loop_ps = frames[f * 8];
            loop_yn1 = prev_y1;
            loop_yn2 = prev_y2;
        }
    }

    P3ADHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, "P3AD", 4);
    hdr.sample_rate = sr;
    hdr.sample_count = nsamples;
    hdr.loop_start = loop_start;
    hdr.loop_end = nsamples;
    hdr.channels = 1;
    memcpy(hdr.coefs, coefs, sizeof(coefs));
    if (loop_start == 0 || nframes == 0) {
        hdr.init_ps = (nframes > 0) ? frames[0] : 0;
        hdr.init_yn1 = 0;
        hdr.init_yn2 = 0;
    } else {
        hdr.init_ps = loop_ps;
        hdr.init_yn1 = loop_yn1;
        hdr.init_yn2 = loop_yn2;
    }
    hdr.pad2 = 0;

    FILE *fout = fopen(out_path, "wb");
    if (!fout) { perror("fopen out"); free(pcm); free(frames); return 1; }
    fwrite(&hdr, sizeof(hdr), 1, fout);
    if (nframes > 0) fwrite(frames, 8, nframes, fout);
    fclose(fout);

    free(pcm);
    free(frames);
    return 0;
}
