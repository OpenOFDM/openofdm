// SPDX-License-Identifier: AGPL-3.0-or-later
/* Ticks #s7g verification: bit-exact reference check of all nv12_upscale / nv12_upscale_planes paths
 * (contiguous non-interleaved row_x2 and row_grab streaming passes).
 * Build & run (AArch64 via Android NDK + QEMU):
 *   aarch64-linux-android28-clang -static -Wall -Wextra -O2 -Iview -Igen \
 *     test/s7g_upscale_test.c view/upscale.c -lm -o s7g_upscale_test && qemu-aarch64 ./s7g_upscale_test
 */
#include "upscale.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t g_rng = 0x5767a5a512345678ull;
static uint8_t next_byte(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint8_t)(g_rng >> 24);
}

static void fill_rand(uint8_t *buf, size_t n) {
    for (size_t i = 0; i < n; i++) buf[i] = next_byte();
}

/* Independent pure-scalar reference implementation matching upscale.c's exact semantics. */
static void ref_nv12_upscale_planes(const uint8_t *sy, int sstride, int sw, int sh,
                                    uint8_t *dy, int dstride, int dw, int dh,
                                    const uint8_t *suv, uint8_t *duv) {
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || dw > 1920) return;
    const int x2 = (dw == 2 * sw);

    if (dy) {
        if (x2 && (sh & 1) == 0 && dh * 2 == sh * 3) {
            for (int srow = 0, drow = 0; srow < sh; srow += 2, drow += 3) {
                const uint8_t *s0 = sy + (long)srow * sstride;
                const uint8_t *s1 = s0 + sstride;
                uint8_t *d0 = dy + (long)drow * dstride;
                uint8_t *d1 = dy + (long)(drow + 1) * dstride;
                uint8_t *d2 = dy + (long)(drow + 2) * dstride;
                for (int x = 0; x < sw; x++) {
                    const uint8_t m = (uint8_t)(((unsigned)s0[x] + (unsigned)s1[x] + 1u) >> 1);
                    d0[2 * x] = d0[2 * x + 1] = s0[x];
                    d1[2 * x] = d1[2 * x + 1] = m;
                    d2[2 * x] = d2[2 * x + 1] = s1[x];
                }
            }
        } else {
            for (int y = 0; y < dh; y++) {
                const int src_y = (int)(((long)y * sh) / dh);
                const uint8_t *s = sy + (long)src_y * sstride;
                uint8_t *d = dy + (long)y * dstride;
                for (int x = 0; x < dw; x++) {
                    const int src_x = x2 ? (x / 2) : (int)(((long)x * sw) / dw);
                    d[x] = s[src_x];
                }
            }
        }
    }

    if (duv) {
        const int sch = sh / 2, dch = dh / 2, spairs = sw / 2, dpairs = dw / 2;
        for (int y = 0; y < dch; y++) {
            const int src_y = (int)(((long)y * sch) / dch);
            const uint8_t *s = suv + (long)src_y * sstride;
            uint8_t *d = duv + (long)y * dstride;
            if (x2) {
                for (int p = 0; p < spairs; p++) {
                    const uint8_t u = s[2 * p], v = s[2 * p + 1];
                    d[4 * p + 0] = u;
                    d[4 * p + 1] = v;
                    d[4 * p + 2] = u;
                    d[4 * p + 3] = v;
                }
            } else {
                for (int p = 0; p < dpairs; p++) {
                    const int src_p = (int)(((long)p * spairs) / dpairs);
                    d[2 * p + 0] = s[2 * src_p + 0];
                    d[2 * p + 1] = s[2 * src_p + 1];
                }
            }
        }
    }
}

typedef struct {
    const char *name;
    int sw, sh, dw, dh;
    int sstride, dstride;
    int y_only; /* 1 = test Y-only (allows odd width) */
} case_t;

static int g_cases_run = 0;
static int g_failures = 0;

static void check_case(const case_t *c, int mode /* 0=both, 1=Y-only, 2=UV-only */, int prepare_first) {
    const int guard_rows = 2;
    const size_t sy_rows = (size_t)(c->sh + 2 * guard_rows);
    const size_t suv_rows = (size_t)(c->sh / 2 + 2 * guard_rows);
    const size_t dy_rows = (size_t)(c->dh + 2 * guard_rows);
    const size_t duv_rows = (size_t)(c->dh / 2 + 2 * guard_rows);

    const size_t sy_sz = sy_rows * (size_t)c->sstride + 64;
    const size_t suv_sz = suv_rows * (size_t)c->sstride + 64;
    const size_t dy_sz = dy_rows * (size_t)c->dstride + 64;
    const size_t duv_sz = duv_rows * (size_t)c->dstride + 64;

    uint8_t *sy_buf = malloc(sy_sz);
    uint8_t *suv_buf = malloc(suv_sz);
    uint8_t *dy_got_buf = malloc(dy_sz);
    uint8_t *duv_got_buf = malloc(duv_sz);
    uint8_t *dy_ref_buf = malloc(dy_sz);
    uint8_t *duv_ref_buf = malloc(duv_sz);
    if (!sy_buf || !suv_buf || !dy_got_buf || !duv_got_buf || !dy_ref_buf || !duv_ref_buf) {
        fprintf(stderr, "OOM in case %s\n", c->name);
        exit(2);
    }

    fill_rand(sy_buf, sy_sz);
    fill_rand(suv_buf, suv_sz);
    /* Inject extreme rounding edge patterns in the first two source rows */
    uint8_t *sy = sy_buf + (size_t)guard_rows * (size_t)c->sstride;
    uint8_t *suv = suv_buf + (size_t)guard_rows * (size_t)c->sstride;
    if (c->sh >= 2 && c->sw >= 8) {
        static const uint8_t edge0[8] = { 0, 0, 1, 127, 128, 254, 254, 255 };
        static const uint8_t edge1[8] = { 0, 1, 0, 128, 128, 254, 255, 255 };
        memcpy(sy, edge0, 8);
        memcpy(sy + c->sstride, edge1, 8);
    }

    const uint8_t canary = 0xA5;
    memset(dy_got_buf, canary, dy_sz);
    memset(duv_got_buf, canary, duv_sz);
    memset(dy_ref_buf, canary, dy_sz);
    memset(duv_ref_buf, canary, duv_sz);

    uint8_t *dy_got = dy_got_buf + (size_t)guard_rows * (size_t)c->dstride;
    uint8_t *duv_got = duv_got_buf + (size_t)guard_rows * (size_t)c->dstride;
    uint8_t *dy_ref = dy_ref_buf + (size_t)guard_rows * (size_t)c->dstride;
    uint8_t *duv_ref = duv_ref_buf + (size_t)guard_rows * (size_t)c->dstride;

    if (prepare_first) nv12_upscale_prepare(c->sw, c->dw);

    if (mode == 0) {
        nv12_upscale(sy, suv, c->sstride, c->sw, c->sh, dy_got, duv_got, c->dstride, c->dw, c->dh);
        ref_nv12_upscale_planes(sy, c->sstride, c->sw, c->sh, dy_ref, c->dstride, c->dw, c->dh, suv, duv_ref);
    } else if (mode == 1) {
        nv12_upscale_planes(sy, c->sstride, c->sw, c->sh, dy_got, c->dstride, c->dw, c->dh, NULL, NULL);
        ref_nv12_upscale_planes(sy, c->sstride, c->sw, c->sh, dy_ref, c->dstride, c->dw, c->dh, NULL, NULL);
    } else {
        nv12_upscale_planes(NULL, c->sstride, c->sw, c->sh, NULL, c->dstride, c->dw, c->dh, suv, duv_got);
        ref_nv12_upscale_planes(NULL, c->sstride, c->sw, c->sh, NULL, c->dstride, c->dw, c->dh, suv, duv_ref);
    }

    size_t y_bad = 0, uv_bad = 0;
    size_t first_y = 0, first_uv = 0;
    for (size_t i = 0; i < dy_sz; i++) {
        if (dy_got_buf[i] != dy_ref_buf[i]) {
            if (!y_bad) first_y = i;
            y_bad++;
        }
    }
    for (size_t i = 0; i < duv_sz; i++) {
        if (duv_got_buf[i] != duv_ref_buf[i]) {
            if (!uv_bad) first_uv = i;
            uv_bad++;
        }
    }

    g_cases_run++;
    if (y_bad || uv_bad) {
        g_failures++;
        const char *mstr = mode == 0 ? "Y+UV" : mode == 1 ? "Y-only" : "UV-only";
        fprintf(stderr, "FAIL [%s] (%s prep=%d) %dx%d(s=%d) -> %dx%d(s=%d): y_bad=%zu (first@%zu got=0x%02x ref=0x%02x), uv_bad=%zu (first@%zu got=0x%02x ref=0x%02x)\n",
                c->name, mstr, prepare_first, c->sw, c->sh, c->sstride, c->dw, c->dh, c->dstride,
                y_bad, first_y, dy_got_buf[first_y], dy_ref_buf[first_y],
                uv_bad, first_uv, duv_got_buf[first_uv], duv_ref_buf[first_uv]);
    }

    free(sy_buf);
    free(suv_buf);
    free(dy_got_buf);
    free(duv_got_buf);
    free(dy_ref_buf);
    free(duv_ref_buf);
}

static void check_invalid_args(void) {
    uint8_t src[64], dst[64];
    memset(src, 0x33, sizeof src);
    memset(dst, 0xCC, sizeof dst);
    nv12_upscale_prepare(0, 1920);
    nv12_upscale_prepare(960, 0);
    nv12_upscale_prepare(960, 1922);
    nv12_upscale(src, src, 64, 0, 8, dst, dst, 64, 64, 8);
    nv12_upscale(src, src, 64, 32, 0, dst, dst, 64, 64, 8);
    nv12_upscale(src, src, 64, 32, 8, dst, dst, 64, 0, 8);
    nv12_upscale(src, src, 64, 32, 8, dst, dst, 64, 64, 0);
    nv12_upscale(src, src, 64, 962, 8, dst, dst, 64, 1924, 8);
    for (size_t i = 0; i < sizeof dst; i++) {
        if (dst[i] != 0xCC) {
            fprintf(stderr, "FAIL [invalid_args]: dst[%zu] modified (0x%02x)\n", i, dst[i]);
            g_failures++;
            break;
        }
    }
    g_cases_run++;
}

int main(void) {
    static const case_t CASES[] = {
        /* 720p60 full frame and 8-row bands: 16:9 (960->1920) & 4:3 (960->1440) */
        { "720p60_16x9_full",   960,  720, 1920, 1080, 1024, 2048, 0 },
        { "720p60_16x9_band",   960,    8, 1920,   12, 1024, 2048, 0 },
        { "720p60_4x3_full",    960,  720, 1440, 1080, 1024, 1536, 0 },
        { "720p60_4x3_band",    960,    8, 1440,   12, 1024, 1536, 0 },

        /* 540p90 / 540p60 full frame and bands: 16:9 (720->1920) & 4:3 (720->1440) */
        { "540p_16x9_full",     720,  536, 1920, 1080,  768, 2048, 0 },
        { "540p_16x9_band",     720,    8, 1920,   16,  768, 2048, 0 },
        { "540p_4x3_full",      720,  536, 1440, 1080,  768, 1536, 0 },
        { "540p_4x3_band",      720,    8, 1440,   16,  768, 1536, 0 },

        /* 1080p30 full frame and band: 1440->1920 */
        { "1080p30_16x9_full", 1440, 1080, 1920, 1080, 1536, 2048, 0 },
        { "1080p30_16x9_band", 1440,    8, 1920,    8, 1536, 2048, 0 },

        /* Native 1:1 (all OFDM widths + full panel) */
        { "native_960x720",     960,  720,  960,  720, 1024, 1024, 0 },
        { "native_720x536",     720,  536,  720,  536,  768,  768, 0 },
        { "native_1440x1080",  1440, 1080, 1440, 1080, 1536, 1536, 0 },
        { "native_1920x1080",  1920, 1080, 1920, 1080, 2048, 2048, 0 },

        /* x2 horizontal with varied vertical ratios (exercises row_x2 e!=NULL & e==NULL for both Y and UV) */
        { "x2_vert_1x",         960,    8, 1920,    8,  960, 1920, 0 },
        { "x2_vert_2x",         960,    8, 1920,   16, 1024, 2048, 0 },
        { "x2_vert_3x",         720,    6, 1440,   18,  768, 1536, 0 },
        { "x2_720_2to3",        720,    8, 1440,   12,  768, 1536, 0 },
        { "x2_odd_sh_2to3",     720,    6, 1440,   10,  768, 1536, 0 },

        /* Edge widths for row_x2: pure scalar, 16B NEON tail, 32B NEON + 16B + scalar tails */
        { "x2_w2",                2,    4,    4,    8,    4,    8, 0 },
        { "x2_w14",              14,    4,   28,    6,   16,   32, 0 },
        { "x2_w16",              16,    4,   32,    8,   32,   64, 0 },
        { "x2_w18",              18,    4,   36,    6,   24,   48, 0 },
        { "x2_w30",              30,    4,   60,    8,   32,   64, 0 },
        { "x2_w32",              32,    4,   64,    6,   32,   64, 0 },
        { "x2_w34",              34,    4,   68,    8,   40,   80, 0 },
        { "x2_w48",              48,    4,   96,    8,   64,  128, 0 },
        { "x2_w50",              50,    4,  100,    6,   64,  128, 0 },
        { "x2_w62",              62,    4,  124,    8,   64,  128, 0 },
        { "x2_w64",              64,    4,  128,    8,   64,  128, 0 },
        { "x2_w78",              78,    6,  156,    9,   96,  192, 0 },

        /* Edge widths for row_grab: pure scalar (<16), 16B, 32B, 64B, 64+32+16+tail, downscale */
        { "grab_w14_to_20",      14,    4,   20,    8,   16,   24, 0 },
        { "grab_w18_to_26",      18,    4,   26,    8,   20,   32, 0 },
        { "grab_w36_to_50",      36,    4,   50,    8,   40,   64, 0 },
        { "grab_w52_to_74",      52,    4,   74,    8,   64,   80, 0 },
        { "grab_w68_to_100",     68,    4,  100,    8,   72,  112, 0 },
        { "grab_w84_to_118",     84,    4,  118,    8,   96,  128, 0 },
        { "grab_downscale",     120,    8,   80,   12,  128,   96, 0 },

        /* Odd & tight/padded strides (exercises unaligned stride arithmetic on both x2 and grab) */
        { "odd_stride_x2_960",  960,    8, 1920,   12,  961, 1923, 0 },
        { "odd_stride_x2_720",  720,    8, 1440,   16,  737, 1459, 0 },
        { "odd_stride_x2_50",    50,    4,  100,    8,   53,  107, 0 },
        { "odd_stride_grab_720",720,    8, 1920,   16,  721, 1925, 0 },
        { "odd_stride_grab_960",960,    8, 1440,   12,  977, 1453, 0 },
        { "odd_stride_grab_84",  84,    4,  118,    8,   85,  121, 0 },
        { "tight_stride_x2",    960,    8, 1920,   16,  960, 1920, 0 },
        { "tight_stride_grab",  720,    8, 1920,   16,  720, 1920, 0 },

        /* Odd widths (Y-only) */
        { "odd_w_x2_yonly",      35,    6,   70,   12,   41,   73, 1 },
        { "odd_w_x2_2to3_yonly", 35,    6,   70,    9,   37,   71, 1 },
        { "odd_w_grab_yonly",    35,    6,   53,   12,   39,   57, 1 },
    };

    const size_t n = sizeof CASES / sizeof CASES[0];
    for (size_t i = 0; i < n; i++) {
        if (CASES[i].y_only) {
            check_case(&CASES[i], 1, 0);
            check_case(&CASES[i], 1, 1);
        } else {
            check_case(&CASES[i], 0, 0);
            check_case(&CASES[i], 0, 1);
            check_case(&CASES[i], 1, 0);
            check_case(&CASES[i], 2, 0);
        }
    }
    check_invalid_args();

    printf("s7g_upscale_test: %d checks run, %d failures\n", g_cases_run, g_failures);
    return g_failures ? 1 : 0;
}
