// SPDX-License-Identifier: AGPL-3.0-or-later
#include "upscale.h"
#include <stddef.h>
#include <string.h>

#if defined(__aarch64__) || defined(__ARM_NEON)
#include <arm_neon.h>
#define HAVE_NEON 1
#endif

/* One row of sw bytes (luma) or sw / 2 pairs (chroma) twice as wide into a single contiguous destination row o.
 * Two-row callers run two separate sequential passes (all of d, then all of e) so stores to MT_NORMAL_NC ION
 * framebuffers stay contiguous for Cortex-A55 64-byte write-combining coalescing while s stays hot in L1D.
 * vst1q_u8_x4 emits a single 64-byte post-indexed st1 {v0..v3} and prevents Clang from folding zip1+vst1q into
 * slower st2 interleaving stores. (llvm-mca's A55 takes twice the time for vst2q as for zips and plain stores.) */
static void row_x2_one(const uint8_t *restrict s, uint8_t *restrict o, int sw, int pairs) {
    int x = 0;
#ifdef HAVE_NEON
    if (pairs) {
        for (; x + 32 <= sw; x += 32) {
            const uint16x8_t a = vreinterpretq_u16_u8(vld1q_u8(s + x));
            const uint16x8_t b = vreinterpretq_u16_u8(vld1q_u8(s + x + 16));
            const uint16x8x2_t p = vzipq_u16(a, a);
            const uint16x8x2_t q = vzipq_u16(b, b);
            const uint8x16x4_t out = { {
                vreinterpretq_u8_u16(p.val[0]), vreinterpretq_u8_u16(p.val[1]),
                vreinterpretq_u8_u16(q.val[0]), vreinterpretq_u8_u16(q.val[1])
            } };
            vst1q_u8_x4(o + 2 * x, out);
        }
        if (x + 16 <= sw) {
            const uint16x8_t a = vreinterpretq_u16_u8(vld1q_u8(s + x));
            const uint16x8x2_t p = vzipq_u16(a, a);
            const uint8x16x2_t out = { { vreinterpretq_u8_u16(p.val[0]), vreinterpretq_u8_u16(p.val[1]) } };
            vst1q_u8_x2(o + 2 * x, out);
            x += 16;
        }
    } else {
        for (; x + 32 <= sw; x += 32) {
            const uint8x16_t a = vld1q_u8(s + x);
            const uint8x16_t b = vld1q_u8(s + x + 16);
            const uint8x16x2_t z = vzipq_u8(a, a);
            const uint8x16x2_t w = vzipq_u8(b, b);
            const uint8x16x4_t out = { { z.val[0], z.val[1], w.val[0], w.val[1] } };
            vst1q_u8_x4(o + 2 * x, out);
        }
        if (x + 16 <= sw) {
            const uint8x16_t a = vld1q_u8(s + x);
            const uint8x16x2_t z = vzipq_u8(a, a);
            vst1q_u8_x2(o + 2 * x, z);
            x += 16;
        }
    }
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
#endif
    for (; x < sw; x++) {
        const int at = pairs ? 2 * (x & ~1) + (x & 1) : 2 * x, by = pairs ? 2 : 1;
        o[at] = o[at + by] = s[x];
    }
}

static void row_x2(const uint8_t *s, uint8_t *d, uint8_t *e, int sw, int pairs) {
    row_x2_one(s, d, sw, pairs);
    if (e) row_x2_one(s, e, sw, pairs);
}

/* Column maps for the general case, built once per size */
static int      g_map_sw, g_map_dw;
static uint16_t g_xmap[1920];       /* luma: destination x -> source x */
static uint16_t g_cmap[960];        /* chroma pairs: destination pair -> source pair */
#ifdef HAVE_NEON
/* The same for 16 bytes at once: looked up among the 16 source bytes from `at` on.
 * Writes one contiguous destination row at a time so MT_NORMAL_NC write-combining stays unbroken. */
typedef struct { uint8_t from[16]; uint16_t at; } grab_t;
static grab_t   g_ygrab[120], g_cgrab[120];
static int      g_grabs;            /* so many of them stay inside the source row */

static void row_grab_one(const uint8_t *restrict s, uint8_t *restrict o, const grab_t *restrict g, int n) {
    int i = 0;
    for (; i + 3 < n; i += 4, o += 64) {
        const uint8x16x4_t out = { {
            vqtbl1q_u8(vld1q_u8(s + g[i].at),     vld1q_u8(g[i].from)),
            vqtbl1q_u8(vld1q_u8(s + g[i + 1].at), vld1q_u8(g[i + 1].from)),
            vqtbl1q_u8(vld1q_u8(s + g[i + 2].at), vld1q_u8(g[i + 2].from)),
            vqtbl1q_u8(vld1q_u8(s + g[i + 3].at), vld1q_u8(g[i + 3].from)),
        } };
        vst1q_u8_x4(o, out);
    }
    for (; i + 1 < n; i += 2, o += 32) {
        const uint8x16x2_t out = { {
            vqtbl1q_u8(vld1q_u8(s + g[i].at),     vld1q_u8(g[i].from)),
            vqtbl1q_u8(vld1q_u8(s + g[i + 1].at), vld1q_u8(g[i + 1].from)),
        } };
        vst1q_u8_x2(o, out);
    }
    for (; i < n; i++, o += 16) {
        const uint8x16_t v0 = vqtbl1q_u8(vld1q_u8(s + g[i].at), vld1q_u8(g[i].from));
        vst1q_u8(o, v0);
    }
}
#endif

static void row_map_y(const uint8_t *s, uint8_t *o, int dw) {
    int x = 0;
#ifdef HAVE_NEON
    const int n = g_grabs;
    row_grab_one(s, o, g_ygrab, n);
    x = 16 * n;
#endif
    for (; x < dw; x++) o[x] = s[g_xmap[x]];
}

static void row_map_uv(const uint8_t *s, uint8_t *o, int dpairs) {
    int x = 0;
#ifdef HAVE_NEON
    const int n = g_grabs;
    row_grab_one(s, o, g_cgrab, n);
    x = 8 * n;
#endif
    for (; x < dpairs; x++) {
        uint16_t px;
        memcpy(&px, s + 2 * (size_t)g_cmap[x], 2);
        memcpy(o + 2 * (size_t)x, &px, 2);
    }
}

static void build_maps(int sw, int dw) {
    if (g_map_sw == sw && g_map_dw == dw) return;
    for (int x = 0; x < dw && x < 1920; x++) g_xmap[x] = (uint16_t)((x * sw) / dw);
    for (int x = 0; x < dw / 2 && x < 960; x++) g_cmap[x] = (uint16_t)((x * (sw / 2)) / (dw / 2));
#ifdef HAVE_NEON
    g_grabs = 0;
    for (int b = 0; sw >= 16 && sw <= dw && b < dw / 16; b++) {
        uint16_t yat = g_xmap[16 * b];
        uint16_t cat = (uint16_t)(2 * g_cmap[8 * b]);
        if (yat + 16 > sw) yat = (uint16_t)(sw - 16);
        if (cat + 16 > sw) cat = (uint16_t)(sw - 16);
        if (g_xmap[16 * b] < yat || g_xmap[16 * b + 15] >= yat + 16 ||
            2 * g_cmap[8 * b] < cat || 2 * g_cmap[8 * b + 7] + 1 >= cat + 16) break;
        g_ygrab[b].at = yat;
        g_cgrab[b].at = cat;
        for (int i = 0; i < 16; i++) {
            g_ygrab[b].from[i] = (uint8_t)(g_xmap[16 * b + i] - yat);
            g_cgrab[b].from[i] = (uint8_t)(2 * g_cmap[8 * b + i / 2] + i % 2 - cat);
        }
        g_grabs = b + 1;
    }
#endif
    g_map_sw = sw;
    g_map_dw = dw;
}

void nv12_upscale_prepare(int sw, int dw) {
    if (sw > 0 && dw > 0 && dw <= 1920 && dw != 2 * sw) build_maps(sw, dw);
}

void nv12_upscale(const uint8_t *sy, const uint8_t *suv, int sstride, int sw, int sh,
                  uint8_t *dy, uint8_t *duv, int dstride, int dw, int dh) {
    nv12_upscale_planes(sy, sstride, sw, sh, dy, dstride, dw, dh, suv, duv);
}

static void row_x2_mid(const uint8_t *restrict s0, const uint8_t *restrict s1, uint8_t *restrict d, int sw, int pairs) {
    int x = 0;
#ifdef HAVE_NEON
    if (pairs) {
        for (; x + 32 <= sw; x += 32) {
            const uint16x8_t a = vreinterpretq_u16_u8(vrhaddq_u8(vld1q_u8(s0 + x), vld1q_u8(s1 + x)));
            const uint16x8_t b = vreinterpretq_u16_u8(vrhaddq_u8(vld1q_u8(s0 + x + 16), vld1q_u8(s1 + x + 16)));
            const uint16x8x2_t p = vzipq_u16(a, a);
            const uint16x8x2_t q = vzipq_u16(b, b);
            const uint8x16x4_t out = { {
                vreinterpretq_u8_u16(p.val[0]), vreinterpretq_u8_u16(p.val[1]),
                vreinterpretq_u8_u16(q.val[0]), vreinterpretq_u8_u16(q.val[1])
            } };
            vst1q_u8_x4(d + 2 * x, out);
        }
        if (x + 16 <= sw) {
            const uint16x8_t a = vreinterpretq_u16_u8(vrhaddq_u8(vld1q_u8(s0 + x), vld1q_u8(s1 + x)));
            const uint16x8x2_t p = vzipq_u16(a, a);
            const uint8x16x2_t out = { { vreinterpretq_u8_u16(p.val[0]), vreinterpretq_u8_u16(p.val[1]) } };
            vst1q_u8_x2(d + 2 * x, out);
            x += 16;
        }
    } else {
        for (; x + 32 <= sw; x += 32) {
            const uint8x16_t a = vrhaddq_u8(vld1q_u8(s0 + x), vld1q_u8(s1 + x));
            const uint8x16_t b = vrhaddq_u8(vld1q_u8(s0 + x + 16), vld1q_u8(s1 + x + 16));
            const uint8x16x2_t z = vzipq_u8(a, a);
            const uint8x16x2_t w = vzipq_u8(b, b);
            const uint8x16x4_t out = { { z.val[0], z.val[1], w.val[0], w.val[1] } };
            vst1q_u8_x4(d + 2 * x, out);
        }
        if (x + 16 <= sw) {
            const uint8x16_t a = vrhaddq_u8(vld1q_u8(s0 + x), vld1q_u8(s1 + x));
            const uint8x16x2_t z = vzipq_u8(a, a);
            vst1q_u8_x2(d + 2 * x, z);
            x += 16;
        }
    }
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
#endif
    for (; x < sw; x++) {
        const uint8_t m = (uint8_t)(((unsigned)s0[x] + (unsigned)s1[x] + 1u) >> 1);
        const int at = pairs ? 2 * (x & ~1) + (x & 1) : 2 * x, by = pairs ? 2 : 1;
        d[at] = d[at + by] = m;
    }
}

void nv12_upscale_planes(const uint8_t *sy, int sstride, int sw, int sh, uint8_t *dy, int dstride, int dw, int dh,
                         const uint8_t *suv, uint8_t *duv) {
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || dw > 1920) return;
    const int x2 = (dw == 2 * sw);
    if (!x2) build_maps(sw, dw);

    if (x2 && dy && (sh & 1) == 0 && dh * 2 == sh * 3) {
        for (int srow = 0, drow = 0; srow < sh; srow += 2, drow += 3) {
            const uint8_t *s0 = sy + (long)srow * sstride, *s1 = s0 + sstride;
            row_x2(s0, dy + (long)drow * dstride, NULL, sw, 0);
            row_x2_mid(s0, s1, dy + (long)(drow + 1) * dstride, sw, 0);
            row_x2(s1, dy + (long)(drow + 2) * dstride, NULL, sw, 0);
        }
    } else for (int y = 0; dy && y < dh; y++) {
        const int src = (int)(((long)y * sh) / dh);
        const int twice = y + 1 < dh && (int)(((long)(y + 1) * sh) / dh) == src;
        uint8_t *d = dy + (long)y * dstride, *e = twice ? (d + dstride) : NULL;
        const uint8_t *s = sy + (long)src * sstride;
        if (x2) {
            row_x2(s, d, e, sw, 0);
        } else {
            row_map_y(s, d, dw);
            if (e) row_map_y(s, e, dw);
        }
        y += twice;
    }

    /* Chroma: half the rows, same scheme on U,V pairs */
    const int sch = sh / 2, dch = dh / 2, spairs = sw / 2, dpairs = dw / 2;
    for (int y = 0; duv && y < dch; y++) {
        const int src = (int)(((long)y * sch) / dch);
        const int twice = y + 1 < dch && (int)(((long)(y + 1) * sch) / dch) == src;
        uint8_t *d = duv + (long)y * dstride, *e = twice ? (d + dstride) : NULL;
        const uint8_t *s = suv + (long)src * sstride;
        if (x2) {
            row_x2(s, d, e, 2 * spairs, 1);
        } else {
            row_map_uv(s, d, dpairs);
            if (e) row_map_uv(s, e, dpairs);
        }
        y += twice;
    }
}
