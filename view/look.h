/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The picture's look: brightness, contrast, saturation, gamma and warmth, as presets or the pilot's own (Custom).
 *
 * Applied to a row of the decoded picture (8 lines of luma, 4 of Cb, Cr) while it is in the cache: after broken blocks
 * were replaced, whose memory of the picture before so stays as received, and before the stretch and the OSD, which so is
 * never tinted. Luma goes through one table of 256 (gamma, then contrast around 128, then brightness), colour is linear.
 * Natural changes nothing and is not run at all: `on` is 0, the rows go the way they went before. Natural is the picture as
 * received, on every goggles.
 *
 * The preset is the menu's setting `look`; Custom's five values are in data/open_ofdm/picture.conf (LOOK_FILE), written by
 * the Picture page and the bar over the live picture (picture.c). Pure C: the viewer, the page, tools/cells.c and the tests. */
#ifndef OFDM_LOOK_H
#define OFDM_LOOK_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__ARM_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#endif
#include "dev_conf.h"
#define LOOK_FILE "picture.conf"

enum { LOOK_BRIGHTNESS, LOOK_CONTRAST, LOOK_SATURATION, LOOK_GAMMA, LOOK_WARMTH, LOOK_VALUES };
typedef struct { int v[LOOK_VALUES]; } look_set_t;

/* gamma: ÷100, below 100 lifts the shadows; warmth: Cb -2 and Cr +2 a step; brightness: levels of luma */
typedef struct { const char *key, *label; int min, max, step, neutral; const char *unit; } look_field_t;
static const look_field_t LOOK_FIELD[LOOK_VALUES] = {
    { "brightness", "Brightness", -40, 40, 2, 0, "" },
    { "contrast", "Contrast", 50, 150, 5, 100, "%" },
    { "saturation", "Saturation", 0, 200, 10, 100, "%" },
    { "gamma", "Gamma", 60, 160, 5, 100, "" },
    { "warmth", "Warmth", -10, 10, 1, 0, "" },
};

/* mod.json's options of `look`, in its order */
enum { LOOK_NATURAL, LOOK_VIVID, LOOK_NIGHT, LOOK_SUN, LOOK_CUSTOM, LOOK_PRESETS };
static const char *const LOOK_NAME[LOOK_PRESETS + 1] = { "Natural", "Vivid", "Night", "Sun", "Custom", NULL };
static const look_set_t LOOK_PRESET[LOOK_CUSTOM] = {
    { { 0, 100, 100, 100, 0 } },
    { { 0, 110, 135, 100, 0 } }, { { 6, 95, 90, 75, 0 } }, { { 0, 105, 110, 110, 0 } },
};

static inline int look_clamp(int field, int v) {
    const look_field_t *f = &LOOK_FIELD[field];
    return v < f->min ? f->min : v > f->max ? f->max : v;
}

/* Custom's values out of LOOK_FILE's text: what is missing or no number is neutral, what is out of range its end */
static inline void look_parse(const char *text, look_set_t *s) {
    char v[24], *end;
    for (int i = 0; i < LOOK_VALUES; i++) {
        s->v[i] = LOOK_FIELD[i].neutral;
        if (!text || !ofdm_conf_value(text, LOOK_FIELD[i].key, v, sizeof v)) continue;
        const long n = strtol(v, &end, 10);
        if (end != v) s->v[i] = look_clamp(i, n < -1000 ? -1000 : n > 1000 ? 1000 : (int)n);
    }
}
static inline int look_format(const look_set_t *s, char *out, size_t n) {
    size_t at = 0;
    for (int i = 0; i < LOOK_VALUES; i++) {
        const int k = snprintf(out + at, n - at, "%s=%d\n", LOOK_FIELD[i].key, s->v[i]);
        if (k < 0 || (size_t)k >= n - at) return -1;
        at += (size_t)k;
    }
    return (int)at;
}

/* All five in one word, to hand from thread to thread; never 0 */
static inline uint64_t look_pack(const look_set_t *s) {
    uint64_t w = 1;
    for (int i = 0; i < LOOK_VALUES; i++) w = w << 9 | (uint64_t)(look_clamp(i, s->v[i]) - LOOK_FIELD[i].min);
    return w;
}
static inline look_set_t look_unpack(uint64_t w) {
    look_set_t s;
    for (int i = LOOK_VALUES - 1; i >= 0; i--, w >>= 9) s.v[i] = look_clamp(i, (int)(w & 511u) + LOOK_FIELD[i].min);
    return s;
}

typedef struct {
    int     on;                 /* 0: nothing to do, look_rows() is not to be called */
    int     luma, colour;       /* which of the two it changes */
    uint8_t y[256];
    int16_t gain;               /* of the colour, 128: 1 */
    int16_t off[2];             /* Cb, Cr */
    uint8_t y_mode;             /* 0: 256-byte LUT, 1: brightness-only (+/-y_bias), 2: exact Q14 affine */
    int8_t  y_bias;             /* brightness delta for y_mode == 1 */
    int16_t y_mul;              /* Q14 contrast multiplier for y_mode == 2 */
    int32_t y_add;              /* Q14 fused bias for y_mode == 2 */
} look_t;

static inline void look_build(look_t *l, const look_set_t *set) {
    int v[LOOK_VALUES];
    for (int i = 0; i < LOOK_VALUES; i++) v[i] = look_clamp(i, set->v[i]);
    l->luma = 0;
    for (int i = 0; i < 256; i++) {
        const float g = v[LOOK_GAMMA] == 100 || !i ? (float)i : 255.0f * powf((float)i / 255.0f, (float)v[LOOK_GAMMA] * 0.01f);
        const float o = (g - 128.0f) * (float)v[LOOK_CONTRAST] * 0.01f + 128.0f + (float)v[LOOK_BRIGHTNESS];
        const int k = (int)floorf(o + 0.5f);
        l->y[i] = (uint8_t)(k < 0 ? 0 : k > 255 ? 255 : k);
        if (l->y[i] != i) l->luma = 1;
    }
    l->y_mode = 0;
    l->y_bias = 0;
    l->y_mul = 0;
    l->y_add = 0;
    if (l->luma && v[LOOK_GAMMA] == 100) {
        if (v[LOOK_CONTRAST] == 100) {
            l->y_bias = (int8_t)v[LOOK_BRIGHTNESS];
            l->y_mode = 1;
        } else {
            const int16_t m0 = (int16_t)((v[LOOK_CONTRAST] * 16384 + 50) / 100);
            static const int16_t DM[] = { 0, 1, -1, 2, -2 };
            for (unsigned mi = 0; mi < sizeof DM / sizeof *DM; mi++) {
                const int16_t m = (int16_t)(m0 + DM[mi]);
                int32_t blo = INT32_MIN, bhi = INT32_MAX;
                for (int i = 0; i < 256; i++) {
                    const int32_t im = i * (int32_t)m;
                    if (l->y[i] > 0) {
                        const int32_t lo = (int32_t)l->y[i] * 16384 - im;
                        if (lo > blo) blo = lo;
                    }
                    if (l->y[i] < 255) {
                        const int32_t hi = ((int32_t)l->y[i] + 1) * 16384 - 1 - im;
                        if (hi < bhi) bhi = hi;
                    }
                }
                if (blo <= bhi) {
                    l->y_mul = m;
                    l->y_add = blo + ((bhi - blo) >> 1);
                    l->y_mode = 2;
                    break;
                }
            }
        }
    }
    l->gain = (int16_t)((v[LOOK_SATURATION] * 128 + 50) / 100);
    l->off[0] = (int16_t)(-2 * v[LOOK_WARMTH]);
    l->off[1] = (int16_t)(2 * v[LOOK_WARMTH]);
    l->colour = l->gain != 128 || v[LOOK_WARMTH] != 0;
    l->on = l->luma || l->colour;
}

/* n bytes of one line; the plain ones, which the fast ones below must equal (test/look_test.c) */
static inline void look_luma_c(const look_t *l, uint8_t *y, int n) {
    for (int i = 0; i < n; i++) y[i] = l->y[y[i]];
}
static inline void look_colour_c(const look_t *l, uint8_t *uv, int n) {
    for (int i = 0; i < n; i++) {
        const int k = (((uv[i] - 128) * l->gain + 64) >> 7) + 128 + l->off[i & 1];
        uv[i] = (uint8_t)(k < 0 ? 0 : k > 255 ? 255 : k);
    }
}

#if defined(__ARM_NEON) && defined(__aarch64__)
static inline void look_luma_bias(int8_t bias, uint8_t *y, int n) {
    int i = 0;
    if (bias >= 0) {
        const uint8x16_t b = vdupq_n_u8((uint8_t)bias);
        for (; i + 32 <= n; i += 32) {
            const uint8x16_t x0 = vld1q_u8(y + i), x1 = vld1q_u8(y + i + 16);
            vst1q_u8(y + i, vqaddq_u8(x0, b));
            vst1q_u8(y + i + 16, vqaddq_u8(x1, b));
        }
        for (; i + 16 <= n; i += 16) vst1q_u8(y + i, vqaddq_u8(vld1q_u8(y + i), b));
        for (; i < n; i++) { const int k = (int)y[i] + bias; y[i] = (uint8_t)(k > 255 ? 255 : k); }
    } else {
        const uint8x16_t b = vdupq_n_u8((uint8_t)(-bias));
        for (; i + 32 <= n; i += 32) {
            const uint8x16_t x0 = vld1q_u8(y + i), x1 = vld1q_u8(y + i + 16);
            vst1q_u8(y + i, vqsubq_u8(x0, b));
            vst1q_u8(y + i + 16, vqsubq_u8(x1, b));
        }
        for (; i + 16 <= n; i += 16) vst1q_u8(y + i, vqsubq_u8(vld1q_u8(y + i), b));
        for (; i < n; i++) { const int k = (int)y[i] + bias; y[i] = (uint8_t)(k < 0 ? 0 : k); }
    }
}

static inline void look_luma_linear(const look_t *l, uint8_t *y, int n) {
    const int32x4_t b = vdupq_n_s32(l->y_add);
    const int16_t m = l->y_mul;
    int i = 0;
    for (; i + 16 <= n; i += 16) {
        const uint8x16_t x = vld1q_u8(y + i);
        const int16x8_t lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(x)));
        const int16x8_t hi = vreinterpretq_s16_u16(vmovl_high_u8(x));
        const int16x8_t p0 = vcombine_s16(vshrn_n_s32(vmlal_n_s16(b, vget_low_s16(lo), m), 14),
                                          vshrn_n_s32(vmlal_high_n_s16(b, lo, m), 14));
        const int16x8_t p1 = vcombine_s16(vshrn_n_s32(vmlal_n_s16(b, vget_low_s16(hi), m), 14),
                                          vshrn_n_s32(vmlal_high_n_s16(b, hi, m), 14));
        vst1q_u8(y + i, vcombine_u8(vqmovun_s16(p0), vqmovun_s16(p1)));
    }
    look_luma_c(l, y + i, n - i);
}

static inline void look_luma_lut_line(uint8x16x4_t t0, uint8x16x4_t t1, uint8x16x4_t t2, uint8x16x4_t t3,
                                      const look_t *l, uint8_t *y, int n) {
    const uint8x16_t k = vdupq_n_u8(64);
    int i = 0;
    /* 2x32B unrolled & interleaved to hide 4-reg TBL/TBX latency on in-order Cortex-A55 */
    for (; i + 32 <= n; i += 32) {
        uint8x16_t x0 = vld1q_u8(y + i), x1 = vld1q_u8(y + i + 16);
        uint8x16_t o0 = vqtbl4q_u8(t0, x0), o1 = vqtbl4q_u8(t0, x1);
        x0 = vsubq_u8(x0, k); x1 = vsubq_u8(x1, k);
        o0 = vqtbx4q_u8(o0, t1, x0); o1 = vqtbx4q_u8(o1, t1, x1);
        x0 = vsubq_u8(x0, k); x1 = vsubq_u8(x1, k);
        o0 = vqtbx4q_u8(o0, t2, x0); o1 = vqtbx4q_u8(o1, t2, x1);
        x0 = vsubq_u8(x0, k); x1 = vsubq_u8(x1, k);
        o0 = vqtbx4q_u8(o0, t3, x0); o1 = vqtbx4q_u8(o1, t3, x1);
        vst1q_u8(y + i, o0); vst1q_u8(y + i + 16, o1);
    }
    for (; i + 16 <= n; i += 16) {
        uint8x16_t x = vld1q_u8(y + i), o = vqtbl4q_u8(t0, x);
        x = vsubq_u8(x, k); o = vqtbx4q_u8(o, t1, x);
        x = vsubq_u8(x, k); o = vqtbx4q_u8(o, t2, x);
        x = vsubq_u8(x, k); o = vqtbx4q_u8(o, t3, x);
        vst1q_u8(y + i, o);
    }
    look_luma_c(l, y + i, n - i);
}

static inline void look_luma(const look_t *l, uint8_t *y, int n) {
    if (l->y_mode == 1) { look_luma_bias(l->y_bias, y, n); return; }
    if (l->y_mode == 2) { look_luma_linear(l, y, n); return; }
    const uint8x16x4_t t0 = vld1q_u8_x4(l->y), t1 = vld1q_u8_x4(l->y + 64), t2 = vld1q_u8_x4(l->y + 128), t3 = vld1q_u8_x4(l->y + 192);
    look_luma_lut_line(t0, t1, t2, t3, l, y, n);
}
static inline void look_colour(const look_t *l, uint8_t *uv, int n) {
    const int16x8_t c = vdupq_n_s16(128);
    const int16_t o2[8] = { l->off[0], l->off[1], l->off[0], l->off[1], l->off[0], l->off[1], l->off[0], l->off[1] };
    const int16x8_t off = vaddq_s16(vld1q_s16(o2), c);
    int i = 0;
    for (; i + 16 <= n; i += 16) {
        const uint8x16_t x = vld1q_u8(uv + i);
        const int16x8_t a = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(x))), c);
        const int16x8_t b = vsubq_s16(vreinterpretq_s16_u16(vmovl_high_u8(x)), c);
        /* +-128 times 256 at most: fits 16 bits */
        const int16x8_t p = vaddq_s16(vrshrq_n_s16(vmulq_n_s16(a, l->gain), 7), off);
        const int16x8_t q = vaddq_s16(vrshrq_n_s16(vmulq_n_s16(b, l->gain), 7), off);
        vst1q_u8(uv + i, vcombine_u8(vqmovun_s16(p), vqmovun_s16(q)));
    }
    look_colour_c(l, uv + i, n - i);
}
#else
static inline void look_luma(const look_t *l, uint8_t *y, int n) { look_luma_c(l, y, n); }
static inline void look_colour(const look_t *l, uint8_t *uv, int n) { look_colour_c(l, uv, n); }
#endif

/* h lines of luma (even) and h / 2 of Cb, Cr, in place; nothing beyond w bytes of a line is touched */
static inline void look_rows(const look_t *l, uint8_t *y, uint8_t *uv, int stride, int w, int h) {
    if (l->luma) {
#if defined(__ARM_NEON) && defined(__aarch64__)
        if (l->y_mode == 1) {
            for (int i = 0; i < h; i++) look_luma_bias(l->y_bias, y + (size_t)i * (size_t)stride, w);
        } else if (l->y_mode == 2) {
            for (int i = 0; i < h; i++) look_luma_linear(l, y + (size_t)i * (size_t)stride, w);
        } else {
            const uint8x16x4_t t0 = vld1q_u8_x4(l->y), t1 = vld1q_u8_x4(l->y + 64), t2 = vld1q_u8_x4(l->y + 128), t3 = vld1q_u8_x4(l->y + 192);
            for (int i = 0; i < h; i++) look_luma_lut_line(t0, t1, t2, t3, l, y + (size_t)i * (size_t)stride, w);
        }
#else
        for (int i = 0; i < h; i++) look_luma(l, y + (size_t)i * (size_t)stride, w);
#endif
    }
    if (l->colour) for (int i = 0; i < h / 2; i++) look_colour(l, uv + (size_t)i * (size_t)stride, w);
}
#endif /* OFDM_LOOK_H */
