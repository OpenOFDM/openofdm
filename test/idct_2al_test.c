/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Differential parity & benchmark test for Ticks #2al:
 *  - Pruned Loeffler/butterfly FP16 NEON IDCT (idct_8x8_all / idct_8x8_u8_f16 / idct_8x4_all / idct_8x4_u8_f16)
 *    against scalar float32 reference across 2,000+ randomized blocks covering max_k = 4, 8, 12, 16, 24, 32
 *    and all 6 OFDM_MODES, plus bit-exact split=0 vs split=1 check.
 *  - Fast NEON look_luma / look_rows across all presets (Natural, Vivid, Night, Sun) & Custom slider extremes.
 *  - Execution timing benchmark on dark (max_k<=4), mid (max_k<=16), and dense high-AC (max_k=32) rows,
 *    plus look_rows() across Brightness-only, Vivid (Q14 affine), Night, and Sun.
 */
#include "ofdm_blocks.h"
#include "ofdm_tables.h"
#include "look.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static uint64_t g_rng = 0x2a10cafe12345678ull;
static uint32_t rnd32(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 16);
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec * 1e-6;
}

/* ---- Scalar float32 reference decoder (matches view/ofdm_blocks.c scalar path) ---- */
typedef struct { unsigned __int128 x; } ref_bits128_t;
typedef struct { int32_t plus, minus; } ref_zero_t;

static float   r_dct_d[8][8];
static float   r_dct_d2[8][16];
static uint8_t r_dct_at[8][8];

static void ref_init(void) {
    for (int k = 0; k < 8; k++) {
        double norm = sqrt(2.0 / 8.0) / (k ? 1.0 : sqrt(2.0));
        for (int n = 0; n < 8; n++)
            r_dct_d[k][n] = (float)(norm * cos(M_PI * (n + 0.5) * k / 8.0));
        for (int m = 0; m < 16; m++)
            r_dct_d2[k][m] = (float)(norm * cos(M_PI * (((m - 0.5) / 2.0) + 0.5) * k / 8.0));
    }
    for (int k = 0; k < 64; k++)
        r_dct_at[OFDM_ZIGZAG[k].v][OFDM_ZIGZAG[k].u] = (uint8_t)k;
}

static inline uint64_t ref_bits_from(ref_bits128_t b, int p) {
    return p < 128 ? (uint64_t)((b.x << p) >> 64) : 0ULL;
}

static ref_bits128_t ref_block_bits(const uint8_t *cells, int n) {
    uint64_t s = 0, m = 0;
    for (int c = 0; c < n; c++) {
        uint32_t v = cells[c] & 0x0fu;
        uint32_t swapped = ((v & 0x05u) << 1) | ((v >> 1) & 0x05u);
        s = (s << 2) | (swapped & 3u);
        m = (m << 2) | ((swapped >> 2) & 3u);
    }
    ref_bits128_t res;
    res.x = ((((unsigned __int128)s) << (2 * n)) | (unsigned __int128)m) << (128 - 4 * n);
    return res;
}

/* Inverse of ref_block_bits: packs top 4*n bits of `x` into n cells */
static void pack_block_cells(ref_bits128_t x, uint8_t *cells, int n) {
    unsigned __int128 raw = x.x >> (128 - 4 * n);
    uint64_t s = (uint64_t)(raw >> (2 * n));
    uint64_t m = (uint64_t)(raw & (((unsigned __int128)1 << (2 * n)) - 1u));
    for (int c = n - 1; c >= 0; c--) {
        uint32_t sb = (uint32_t)(s & 3u);
        uint32_t mb = (uint32_t)(m & 3u);
        s >>= 2;
        m >>= 2;
        uint32_t swapped = sb | (mb << 2);
        uint32_t v = ((swapped & 0x05u) << 1) | ((swapped >> 1) & 0x05u);
        cells[c] = (uint8_t)(v & 0x0fu);
    }
}

static inline int32_t ref_dec_val(int neg, int32_t mag, int32_t step, ref_zero_t z) {
    int32_t v = mag ? (mag * step) : (neg ? z.minus : z.plus);
    return neg ? -v : v;
}
static inline int ref_win_at(uint64_t g, int o) { return (int)((g << o) >> 63); }
static inline int ref_win_num(uint64_t g, int o, int w) { return w <= 0 ? 0 : (int)(((g << o) >> 1) >> (63 - w)); }

static int ref_dec_head(ref_bits128_t x, int s, ofdm_lw_t lw, int32_t mean_step, int32_t step, ref_zero_t z, int32_t *out) {
    ref_zero_t znone = { 0, 0 };
    uint64_t g = ref_bits_from(x, s);
    out[0] = ref_dec_val(ref_win_at(g, 0), ref_win_num(g, 4, lw.L), mean_step, znone);
    for (int k = 0; k < 3; k++)
        out[1 + k] = ref_dec_val(ref_win_at(g, 1 + k), ref_win_num(g, 4 + lw.L + k * lw.w, lw.w), step, z);
    return s + 4 + lw.L + 3 * lw.w;
}

static int ref_dec_group(ref_bits128_t x, int p, int32_t *out, int cnt, int a, int b, int32_t step, ref_zero_t z) {
    if (a + b == 0) { memset(out, 0, (size_t)cnt * sizeof(int32_t)); return p; }
    uint64_t g = ref_bits_from(x, p);
    int h = cnt / 2;
    uint64_t m = g << cnt;
    for (int k = 0; k < h; k++) {
        int32_t mag = a > 0 ? (int32_t)((m >> 1) >> (63 - a)) : 0;
        out[k] = ref_dec_val((int)((g >> (63 - k)) & 1ULL), mag, step, z);
        m <<= a;
    }
    for (int k = h; k < cnt; k++) {
        int32_t mag = b > 0 ? (int32_t)((m >> 1) >> (63 - b)) : 0;
        out[k] = ref_dec_val((int)((g >> (63 - k)) & 1ULL), mag, step, z);
        m <<= b;
    }
    return p + cnt + h * (a + b);
}

#define R_LOW_1    256
#define R_LOW      512
#define R_LOW_HIGH 768
#define R_CLOW     40

static int ref_dec_luma(ref_bits128_t x, int32_t out[32]) {
    ref_zero_t z1 = { R_LOW_1 * 3 / 2, R_LOW_1 * 2 };
    ref_zero_t z  = { R_LOW * 3 / 2, R_LOW * 2 };
    ref_zero_t z0 = { 0, 0 };
    uint64_t g = ref_bits_from(x, 0);
    int w4 = ref_win_num(g, 6, 3), w12 = ref_win_num(g, 13, 3), w16 = ref_win_num(g, 16, 3), w24 = ref_win_num(g, 19, 2);
    ofdm_ab_t w8 = OFDM_CFIELD[ref_win_num(g, 9, 4)];
    int max_k = w24 ? 32 : w16 ? 24 : w12 ? 16 : (w8.a + w8.b) ? 12 : w4 ? 8 : 4;
    int p = ref_dec_head(x, 21, OFDM_LUMA_TAB[ref_win_num(g, 0, 6)], OFDM_DC_STEP * 8, R_LOW_1 << 2, z1, out);
    if (max_k > 4)  p = ref_dec_group(x, p, out + 4,  4, w4, w4, R_LOW << 2, z);
    if (max_k > 8)  p = ref_dec_group(x, p, out + 8,  4, w8.a, w8.b, p > 64 ? (R_LOW << 3) : (R_LOW << 2), z);
    if (max_k > 12) p = ref_dec_group(x, p, out + 12, 4, w12, w12, p > 64 ? (R_LOW << 3) : (R_LOW << 2), z);
    if (max_k > 16) p = ref_dec_group(x, p, out + 16, 8, w16, w16, p > 64 ? (R_LOW_HIGH << 2) : (p > 48 ? (R_LOW_HIGH << 1) : R_LOW_HIGH), z0);
    if (max_k > 24) ref_dec_group(x, p, out + 24, 8, w24, w24, R_LOW_HIGH, z0);
    for (int k = max_k; k < 32; k++) out[k] = 0;
    return max_k;
}

static int ref_dec_chroma(ref_bits128_t x, int32_t out[16]) {
    ref_zero_t cz1 = { R_CLOW * 3 / 2, R_CLOW * 2 };
    ref_zero_t cz4 = { R_CLOW / 2, R_CLOW };
    ref_zero_t z0  = { 0, 0 };
    uint64_t g = ref_bits_from(x, 0);
    int code = ref_win_num(g, 0, 5), w4 = ref_win_num(g, 5, 3), w8 = ref_win_num(g, 8, 2);
    int colour = (code != 0);
    int max_k = w8 ? 16 : (w4 ? 8 : 4);
    ofdm_lw_t lw_zero = { 0, 0 };
    int p = ref_dec_head(x, 10, colour ? OFDM_LUMA_TAB[code] : lw_zero, OFDM_CDC_STEP * 8, R_CLOW << 2, colour ? cz1 : z0, out);
    if (max_k > 4) p = ref_dec_group(x, colour ? p : 10, out + 4, 4, w4, w4, R_CLOW << 1, cz4);
    if (max_k > 8) ref_dec_group(x, p, out + 8, 8, w8, w8, R_CLOW, z0);
    for (int k = max_k; k < 16; k++) out[k] = 0;
    return max_k;
}

static inline uint8_t ref_clip_u8(float v) {
    if (v <= 0.0f) return 0;
    if (v >= 255.0f) return 255;
    return (uint8_t)v;
}

static void ref_idct_8x8_u8(const int32_t coef[32], uint8_t *dst, int stride) {
    float c[64];
    for (int k = 0; k < 32; k++) c[k] = (float)coef[k] * (128.0f / 24576.0f);
    for (int k = 32; k < 64; k++) c[k] = 0.0f;
    float sum[7][8];
    for (int v = 0; v <= 6; v++)
        for (int x = 0; x < 8; x++) {
            float acc = r_dct_d[0][x] * c[r_dct_at[v][0]];
            for (int u = 1; u + v <= 7; u++)
                acc += r_dct_d[u][x] * c[r_dct_at[v][u]];
            sum[v][x] = acc;
        }
    for (int i = 0; i < 4; i++)
        for (int x = 0; x < 8; x++) {
            float even = sum[0][x] * r_dct_d[0][i] + sum[2][x] * r_dct_d[2][i]
                       + sum[4][x] * r_dct_d[4][i] + sum[6][x] * r_dct_d[6][i];
            float odd  = sum[1][x] * r_dct_d[1][i] + sum[3][x] * r_dct_d[3][i]
                       + sum[5][x] * r_dct_d[5][i];
            dst[i * stride + x]       = ref_clip_u8(128.0f + even + odd);
            dst[(7 - i) * stride + x] = ref_clip_u8(128.0f + even - odd);
        }
}

static void ref_idct_16x8_sub(const int32_t coef[16], uint8_t *uv_dst, int chan, int stride) {
    float c[64];
    for (int k = 0; k < 16; k++) c[k] = (float)coef[k] * (127.0f / 1920.0f);
    for (int k = 16; k < 64; k++) c[k] = 0.0f;
    float sum[5][16], blk[8][16];
    for (int v = 0; v <= 4; v++)
        for (int x = 0; x < 16; x++) {
            float acc = r_dct_d2[0][x] * c[r_dct_at[v][0]];
            for (int u = 1; u + v <= 5; u++)
                acc += r_dct_d2[u][x] * c[r_dct_at[v][u]];
            sum[v][x] = acc;
        }
    for (int i = 0; i < 4; i++)
        for (int x = 0; x < 16; x++) {
            float even = sum[0][x] * r_dct_d[0][i] + sum[2][x] * r_dct_d[2][i] + sum[4][x] * r_dct_d[4][i];
            float odd  = sum[1][x] * r_dct_d[1][i] + sum[3][x] * r_dct_d[3][i];
            blk[i][x]     = even + odd;
            blk[7 - i][x] = even - odd;
        }
    for (int i = 0; i < 4; i++)
        for (int x = 0; x < 8; x++) {
            float avg = 0.25f * (blk[2 * i][2 * x] + blk[2 * i][2 * x + 1]
                               + blk[2 * i + 1][2 * x] + blk[2 * i + 1][2 * x + 1]);
            uv_dst[i * stride + 2 * x + chan] = ref_clip_u8(128.0f + avg);
        }
}

static void ref_decode_row_nv12(const ofdm_mode_t *mode, const uint8_t *row_cells,
                                uint8_t *y_dst, uint8_t *uv_dst, int stride) {
    int lc = mode->unit.luma, cc = mode->unit.chroma, uc = ofdm_unit_cells(mode->unit);
    int32_t coef[32];
    for (int u = 0; u < mode->units; u++) {
        const uint8_t *unit = row_cells + (size_t)u * (size_t)uc;
        for (int j = 0; j < 2; j++) {
            ref_dec_luma(ref_block_bits(unit + lc * j, lc), coef);
            ref_idct_8x8_u8(coef, y_dst + u * 16 + j * 8, stride);
            ref_dec_chroma(ref_block_bits(unit + 2 * lc + cc * j, cc), coef);
            ref_idct_16x8_sub(coef, uv_dst + u * 16, j, stride);
        }
    }
}

/* Construct a randomized luma block targeting a specific max_k bucket (4, 8, 12, 16, 24, 32) */
static void make_luma_block(uint8_t *cells, int lc, int target_mk) {
    uint32_t code = rnd32() % 48u; /* moderate DC/AC widths to keep typical realistic dynamic range */
    uint32_t w4  = (target_mk >= 8)  ? (target_mk == 8  ? (1u + rnd32() % 4u) : (rnd32() % 5u)) : 0u;
    uint32_t c8  = (target_mk >= 12) ? (target_mk == 12 ? (1u + rnd32() % 15u) : (rnd32() % 16u)) : 0u;
    uint32_t w12 = (target_mk >= 16) ? (target_mk == 16 ? (1u + rnd32() % 4u) : (rnd32() % 5u)) : 0u;
    uint32_t w16 = (target_mk >= 24) ? (target_mk == 24 ? (1u + rnd32() % 3u) : (rnd32() % 4u)) : 0u;
    uint32_t w24 = (target_mk == 32) ? (1u + rnd32() % 3u) : 0u;
    uint32_t hdr = (code << 26) | (w4 << 23) | (c8 << 19) | (w12 << 16) | (w16 << 13) | (w24 << 11);
    uint64_t hi = ((uint64_t)hdr << 32) | ((uint64_t)(rnd32() & 0x7ffu) << 32) | (uint64_t)rnd32();
    uint64_t lo = ((uint64_t)rnd32() << 32) | (uint64_t)rnd32();
    /* Keep header bits intact in top 21 bits */
    hi = ((uint64_t)(hdr & 0xfffff800u) << 32) | (hi & 0x000007ffffffffffull);
    ref_bits128_t x = { ((unsigned __int128)hi << 64) | (unsigned __int128)lo };
    pack_block_cells(x, cells, lc);
}

static void make_chroma_block(uint8_t *cells, int cc, int target_mk) {
    uint32_t code = (target_mk == 4 && (rnd32() & 3) == 0) ? 0u : (1u + rnd32() % 24u);
    uint32_t w4 = (target_mk >= 8)  ? (target_mk == 8  ? (1u + rnd32() % 3u) : (rnd32() % 4u)) : 0u;
    uint32_t w8 = (target_mk == 16) ? (1u + rnd32() % 3u) : 0u;
    uint32_t hdr = (code << 27) | (w4 << 24) | (w8 << 22);
    uint64_t hi = ((uint64_t)(hdr & 0xffc00000u) << 32) | (((uint64_t)rnd32() << 22) & 0x003fffffffffffffull) | (uint64_t)rnd32();
    uint64_t lo = ((uint64_t)rnd32() << 32) | (uint64_t)rnd32();
    ref_bits128_t x = { ((unsigned __int128)hi << 64) | (unsigned __int128)lo };
    pack_block_cells(x, cells, cc);
}

static void fill_row_for_bucket(const ofdm_mode_t *m, uint8_t *row_cells, int target_mk) {
    int lc = m->unit.luma, cc = m->unit.chroma, uc = ofdm_unit_cells(m->unit);
    int cmk = target_mk <= 4 ? 4 : (target_mk <= 8 ? 8 : 16);
    for (int u = 0; u < m->units; u++) {
        uint8_t *unit = row_cells + (size_t)u * (size_t)uc;
        make_luma_block(unit, lc, target_mk);
        make_luma_block(unit + lc, lc, target_mk);
        make_chroma_block(unit + 2 * lc, cc, cmk);
        make_chroma_block(unit + 2 * lc + cc, cc, cmk);
    }
}

typedef struct {
    int max_diff;
    uint64_t exact, le1, total;
    double sse;
} stats_t;

static void stats_add(stats_t *st, const uint8_t *a, const uint8_t *b, int stride, int w, int h) {
    for (int r = 0; r < h; r++) {
        for (int x = 0; x < w; x++) {
            int d = abs((int)a[r * stride + x] - (int)b[r * stride + x]);
            if (d > st->max_diff) st->max_diff = d;
            if (d == 0) st->exact++;
            if (d <= 1) st->le1++;
            st->sse += (double)(d * d);
            st->total++;
        }
    }
}

static double stats_psnr(const stats_t *st) {
    if (st->sse <= 0.0) return 999.0;
    return 10.0 * log10(255.0 * 255.0 * (double)st->total / st->sse);
}

static int test_idct_parity(void) {
    static uint8_t cells[90 * 66 + 64];
    static uint8_t y_ref[8 * 1472], uv_ref[4 * 1472];
    static uint8_t y_s0[8 * 1472], uv_s0[4 * 1472];
    static uint8_t y_s1[8 * 1472], uv_s1[4 * 1472];
    static const int BUCKETS[6] = { 4, 8, 12, 16, 24, 32 };
    stats_t y_b[6], uv_b[6], y_all = {0}, uv_all = {0};
    memset(y_b, 0, sizeof y_b);
    memset(uv_b, 0, sizeof uv_b);

    int total_luma_blocks = 0, split_mismatches = 0, fail = 0;
    /* 6 modes x 6 max_k buckets = 36 rows (~4,000+ luma blocks, well over 2,000!) */
    for (int mi = 0; mi < OFDM_NUM_MODES; mi++) {
        const ofdm_mode_t *m = OFDM_MODES[mi];
        const size_t rc = ofdm_mode_row_cells(m);
        for (int bi = 0; bi < 6; bi++) {
            fill_row_for_bucket(m, cells, BUCKETS[bi]);
            memset(y_ref, 0, sizeof y_ref); memset(uv_ref, 0, sizeof uv_ref);
            memset(y_s0,  0, sizeof y_s0);  memset(uv_s0,  0, sizeof uv_s0);
            memset(y_s1,  0, sizeof y_s1);  memset(uv_s1,  0, sizeof uv_s1);

            ref_decode_row_nv12(m, cells, y_ref, uv_ref, 1472);
            ofdm_blocks_split = 0;
            ofdm_decode_row_nv12_hide(m, cells, rc, 0, 0, y_s0, uv_s0, 1472, NULL);
            ofdm_blocks_split = 1;
            ofdm_decode_row_nv12_hide(m, cells, rc, 0, 0, y_s1, uv_s1, 1472, NULL);

            if (memcmp(y_s0, y_s1, sizeof y_s0) != 0 || memcmp(uv_s0, uv_s1, sizeof uv_s0) != 0)
                split_mismatches++;

            stats_add(&y_b[bi], y_s0, y_ref, 1472, m->w, 8);
            stats_add(&uv_b[bi], uv_s0, uv_ref, 1472, m->w, 4);
            stats_add(&y_all, y_s0, y_ref, 1472, m->w, 8);
            stats_add(&uv_all, uv_s0, uv_ref, 1472, m->w, 4);
            total_luma_blocks += m->units * 2;
        }
    }

    printf("=== IDCT Parity vs Scalar Float32 Reference (%d luma blocks across %d modes) ===\n",
           total_luma_blocks, OFDM_NUM_MODES);
    for (int bi = 0; bi < 6; bi++) {
        printf("  max_k=%2d: Y[max=%d exact=%.2f%% <=1=%.3f%% PSNR=%.2fdB] | UV[max=%d exact=%.2f%% <=1=%.3f%% PSNR=%.2fdB]\n",
               BUCKETS[bi],
               y_b[bi].max_diff, 100.0 * (double)y_b[bi].exact / (double)y_b[bi].total,
               100.0 * (double)y_b[bi].le1 / (double)y_b[bi].total, stats_psnr(&y_b[bi]),
               uv_b[bi].max_diff, 100.0 * (double)uv_b[bi].exact / (double)uv_b[bi].total,
               100.0 * (double)uv_b[bi].le1 / (double)uv_b[bi].total, stats_psnr(&uv_b[bi]));
    }
    printf("  OVERALL : Y[max=%d exact=%.2f%% <=1=%.3f%% PSNR=%.2fdB] | UV[max=%d exact=%.2f%% <=1=%.3f%% PSNR=%.2fdB]\n",
           y_all.max_diff, 100.0 * (double)y_all.exact / (double)y_all.total,
           100.0 * (double)y_all.le1 / (double)y_all.total, stats_psnr(&y_all),
           uv_all.max_diff, 100.0 * (double)uv_all.exact / (double)uv_all.total,
           100.0 * (double)uv_all.le1 / (double)uv_all.total, stats_psnr(&uv_all));
    printf("  split=0 vs split=1 byte mismatches: %d\n", split_mismatches);

    if (split_mismatches != 0) { fprintf(stderr, "FAIL: split mismatch\n"); fail++; }
    if (y_all.max_diff > 1)    { fprintf(stderr, "FAIL: Y max_diff=%d > 1\n", y_all.max_diff); fail++; }
    if (uv_all.max_diff > 1)   { fprintf(stderr, "FAIL: UV max_diff=%d > 1\n", uv_all.max_diff); fail++; }
    return fail;
}

static int test_look_parity(void) {
    static uint8_t y0[8 * 1472], uv0[4 * 1472], y1[8 * 1472], uv1[4 * 1472];
    static const int WIDTHS[] = { 14, 30, 32, 47, 64, 718, 720, 960, 1440 };
    int cases = 0, mode_cnt[3] = {0}, max_diff = 0, fail = 0;

    /* 1. All built-in presets */
    for (int p = 0; p < LOOK_CUSTOM; p++) {
        look_t l;
        look_build(&l, &LOOK_PRESET[p]);
        if (l.luma) mode_cnt[l.y_mode]++;
        for (size_t wi = 0; wi < sizeof WIDTHS / sizeof *WIDTHS; wi++) {
            int w = WIDTHS[wi];
            for (int r = 0; r < 8; r++)
                for (int x = 0; x < 1472; x++) y0[r * 1472 + x] = (uint8_t)((x + r * 37) & 255);
            for (int r = 0; r < 4; r++)
                for (int x = 0; x < 1472; x++) uv0[r * 1472 + x] = (uint8_t)((x * 3 + r * 53) & 255);
            memcpy(y1, y0, sizeof y0); memcpy(uv1, uv0, sizeof uv0);
            look_rows(&l, y0, uv0, 1472, w, 8);
            if (l.luma) for (int r = 0; r < 8; r++) look_luma_c(&l, y1 + r * 1472, w);
            if (l.colour) for (int r = 0; r < 4; r++) look_colour_c(&l, uv1 + r * 1472, w);
            for (size_t i = 0; i < sizeof y0; i++) {
                int d = abs((int)y0[i] - (int)y1[i]);
                if (d > max_diff) max_diff = d;
            }
            for (size_t i = 0; i < sizeof uv0; i++) {
                int d = abs((int)uv0[i] - (int)uv1[i]);
                if (d > max_diff) max_diff = d;
            }
            cases++;
        }
    }

    /* 2. Exhaustive slider extremes & grid across brightness/contrast/gamma/saturation/warmth */
    static const int BS[] = { -40, -20, -2, 0, 2, 20, 40 };
    static const int CS[] = { 50, 75, 95, 100, 105, 110, 135, 150 };
    static const int GS[] = { 60, 75, 100, 110, 160 };
    static const int SS[] = { 0, 100, 200 };
    static const int WS[] = { -10, 0, 10 };
    for (size_t bi = 0; bi < sizeof BS / sizeof *BS; bi++)
    for (size_t ci = 0; ci < sizeof CS / sizeof *CS; ci++)
    for (size_t gi = 0; gi < sizeof GS / sizeof *GS; gi++) {
        look_set_t s = {{ BS[bi], CS[ci], SS[(bi + ci) % 3], GS[gi], WS[(bi + gi) % 3] }};
        look_t l;
        look_build(&l, &s);
        if (l.luma) mode_cnt[l.y_mode]++;
        int w = WIDTHS[(bi + ci + gi) % (sizeof WIDTHS / sizeof *WIDTHS)];
        for (int r = 0; r < 8; r++)
            for (int x = 0; x < 1472; x++) y0[r * 1472 + x] = (uint8_t)((x + r * 31) & 255);
        for (int r = 0; r < 4; r++)
            for (int x = 0; x < 1472; x++) uv0[r * 1472 + x] = (uint8_t)((x + r * 61) & 255);
        memcpy(y1, y0, sizeof y0); memcpy(uv1, uv0, sizeof uv0);
        look_rows(&l, y0, uv0, 1472, w, 8);
        if (l.luma) for (int r = 0; r < 8; r++) look_luma_c(&l, y1 + r * 1472, w);
        if (l.colour) for (int r = 0; r < 4; r++) look_colour_c(&l, uv1 + r * 1472, w);
        if (memcmp(y0, y1, sizeof y0) != 0 || memcmp(uv0, uv1, sizeof uv0) != 0) {
            fprintf(stderr, "FAIL look parity b=%d c=%d g=%d mode=%d w=%d\n", BS[bi], CS[ci], GS[gi], l.y_mode, w);
            fail++;
            max_diff = 99;
        }
        cases++;
    }

    printf("=== look_rows() Parity (%d preset/extreme/width tests) ===\n", cases);
    printf("  max_diff=%d LSB (0 = 100%% bit-exact) | luma modes hit: lut=%d bias=%d linear=%d\n",
           max_diff, mode_cnt[0], mode_cnt[1], mode_cnt[2]);
    if (max_diff != 0) fail++;
    return fail;
}

static void run_benchmarks(void) {
    static uint8_t cells_dark[90 * 66 + 64], cells_mid[90 * 66 + 64], cells_dense[90 * 66 + 64];
    static uint8_t y[8 * 1472], uv[4 * 1472];
    const ofdm_mode_t *m = &OFDM_MODE_720P60;
    const size_t rc = ofdm_mode_row_cells(m);
    fill_row_for_bucket(m, cells_dark, 4);
    fill_row_for_bucket(m, cells_mid, 16);
    fill_row_for_bucket(m, cells_dense, 32);

    const int iters = 90 * 10; /* 10 full 720p60 frames (900 rows = 108,000 luma 8x8 blocks) */
    printf("=== QEMU Timing Benchmark (720p60, %d rows = 10 frames each) ===\n", iters);
    const struct { const char *name; const uint8_t *c; int split; } B[] = {
        { "dark  (max_k<=4)  split=0", cells_dark,  0 },
        { "dark  (max_k<=4)  split=1", cells_dark,  1 },
        { "mid   (max_k<=16) split=0", cells_mid,   0 },
        { "mid   (max_k<=16) split=1", cells_mid,   1 },
        { "dense (max_k=32)  split=0", cells_dense, 0 },
        { "dense (max_k=32)  split=1", cells_dense, 1 },
    };
    for (size_t i = 0; i < sizeof B / sizeof *B; i++) {
        ofdm_blocks_split = B[i].split;
        double t0 = now_ms();
        for (int k = 0; k < iters; k++)
            ofdm_decode_row_nv12_hide(m, B[i].c, rc, 0, 0, y, uv, 1472, NULL);
        double dt = now_ms() - t0;
        printf("  IDCT %-27s: %7.2f ms total (%5.3f ms/frame, %6.2f us/row)\n",
               B[i].name, dt, dt / 10.0, dt * 1000.0 / iters);
    }

    const struct { const char *name; look_set_t set; } LB[] = {
        { "Brightness+10 (y_mode=1 bias)  ", {{ 10, 100, 100, 100, 0 }} },
        { "Vivid         (y_mode=2 linear)", LOOK_PRESET[LOOK_VIVID] },
        { "Night         (y_mode=0 lut)   ", LOOK_PRESET[LOOK_NIGHT] },
        { "Sun           (y_mode=0 lut)   ", LOOK_PRESET[LOOK_SUN] },
    };
    for (size_t i = 0; i < sizeof LB / sizeof *LB; i++) {
        look_t l;
        look_build(&l, &LB[i].set);
        double t0 = now_ms();
        for (int k = 0; k < iters; k++)
            look_rows(&l, y, uv, 1472, 960, 8);
        double dt = now_ms() - t0;
        printf("  LOOK %-31s: %7.2f ms total (%5.3f ms/frame, %6.2f us/row)\n",
               LB[i].name, dt, dt / 10.0, dt * 1000.0 / iters);
    }
}

int main(void) {
    ofdm_blocks_init();
    ref_init();
    int fail = 0;
    fail += test_idct_parity();
    fail += test_look_parity();
    run_benchmarks();
    if (fail == 0) printf("PASS: idct_2al_test (0 failures)\n");
    else printf("FAIL: idct_2al_test (%d failures)\n", fail);
    return fail != 0;
}
