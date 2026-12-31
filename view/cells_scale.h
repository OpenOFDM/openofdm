/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* cells_scale.h: a received picture (960, 720 or 1440 wide with wide pixels) to square ones, 4/3 as wide, for a video file:
 * a cubic of four taps, lines as they are. The camera's colours are full range BT.601 (tools/cells2video.py takes them for
 * that too). For H.264 they become BT.709 in the limited range, which is what a player assumes of a video this size
 * that says nothing; the OSD goes on afterwards, so its white is the video's white. */
#ifndef OFDM_CELLS_SCALE_H
#define OFDM_CELLS_SCALE_H
#include <stdint.h>
#include <string.h>
#ifdef __aarch64__
#include <arm_neon.h>
#endif

#define CELLS_SCALE_W 1920              /* the widest there is */

static inline int cells_scale_w(int w) { return w / 3 * 4; }
static inline uint8_t cs_clamp(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

/* A line of w (a multiple of 3) to w / 3 * 4. in has two more pixels on either side */
static inline void cells_scale_y_c(const uint8_t *restrict in, int w, uint8_t *restrict out) {
    const int n = w / 3;
    for (int i = 0; i < n; i++) {
        const uint8_t *s = in + 3 * i;
        const int a = s[-2], b = s[-1], c = s[0], d = s[1], e = s[2], f = s[3], g = s[4];
        out[4 * i] = cs_clamp((-1 * a + 12 * b + 123 * c - 6 * d + 64) >> 7);
        out[4 * i + 1] = cs_clamp((-6 * b + 50 * c + 93 * d - 9 * e + 64) >> 7);
        out[4 * i + 2] = cs_clamp((-9 * c + 93 * d + 50 * e - 6 * f + 64) >> 7);
        out[4 * i + 3] = cs_clamp((-6 * d + 123 * e + 12 * f - 1 * g + 64) >> 7);
    }
}
/* the same for w / 2 pairs of Cb, Cr (w / 2 a multiple of 3), with two more pairs on either side */
static inline void cells_scale_uv_c(const uint8_t *restrict in, int w, uint8_t *restrict out) {
    const int n = w / 6;
    for (int i = 0; i < n; i++) for (int k = 0; k < 2; k++) {
        const uint8_t *s = in + 6 * i + k;
        const int a = s[-4], b = s[-2], c = s[0], d = s[2], e = s[4], f = s[6], g = s[8];
        out[8 * i + k] = cs_clamp((-1 * a + 12 * b + 123 * c - 6 * d + 64) >> 7);
        out[8 * i + 2 + k] = cs_clamp((-6 * b + 50 * c + 93 * d - 9 * e + 64) >> 7);
        out[8 * i + 4 + k] = cs_clamp((-9 * c + 93 * d + 50 * e - 6 * f + 64) >> 7);
        out[8 * i + 6 + k] = cs_clamp((-6 * d + 123 * e + 12 * f - 1 * g + 64) >> 7);
    }
}

/* Full range BT.601 to limited BT.709, in 1/128: luma takes its pair's colour with it */
static inline void cells_709_y_c(uint8_t *restrict y, const uint8_t *restrict uv, int w) {
    for (int x = 0; x < w / 2; x++) {
        const unsigned c = 9280u - 13u * uv[2 * x] - 23u * uv[2 * x + 1];      /* (never below 0: 20 too much, taken off again) */
        const unsigned a = (110u * y[2 * x] + c) >> 7, b = (110u * y[2 * x + 1] + c) >> 7;
        y[2 * x] = (uint8_t)(a < 21u ? 1u : a > 274u ? 254u : a - 20u);
        y[2 * x + 1] = (uint8_t)(b < 21u ? 1u : b > 274u ? 254u : b - 20u);
    }
}
static inline void cells_709_uv(uint8_t *uv, int w) {
    for (int x = 0; x < w / 2; x++) {
        const unsigned b = uv[2 * x], r = uv[2 * x + 1];
        uv[2 * x] = (uint8_t)((115u * b + 13u * r + 64u) >> 7);
        uv[2 * x + 1] = (uint8_t)((8u * b + 115u * r + 704u) >> 7);
    }
}

/* The same three, bit for bit (test/convert_test.c), many pixels at a time; the plain ones do what is left of the line */
#ifdef __aarch64__
/* (p cp + q cq - n cn - k ck + 64) >> 7, held to 0..255: the sums fit 16 bits, and below 0 is 0 either way */
static inline uint8x16_t cs_f4(uint8x16_t p, int cp, uint8x16_t q, int cq, uint8x16_t n, int cn, uint8x16_t k, int ck) {
    const uint8x16_t P = vdupq_n_u8((uint8_t)cp), Q = vdupq_n_u8((uint8_t)cq), N = vdupq_n_u8((uint8_t)cn), K = vdupq_n_u8((uint8_t)ck);
    const uint16x8_t l = vqsubq_u16(vmlal_u8(vmull_u8(vget_low_u8(p), vget_low_u8(P)), vget_low_u8(q), vget_low_u8(Q)),
                                    vmlal_u8(vmull_u8(vget_low_u8(n), vget_low_u8(N)), vget_low_u8(k), vget_low_u8(K)));
    const uint16x8_t h = vqsubq_u16(vmlal_high_u8(vmull_high_u8(p, P), q, Q), vmlal_high_u8(vmull_high_u8(n, N), k, K));
    return vqrshrn_high_n_u16(vqrshrn_n_u16(l, 7), h, 7);
}
static inline uint16x8_t cs_pair(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return vdupq_n_u16(v); }
#endif
static inline void cells_scale_y(const uint8_t *restrict in, int w, uint8_t *restrict out) {
    int i = 0;
#ifdef __aarch64__
    for (; i + 48 <= w; i += 48, in += 48, out += 64) {
        const uint8x16x3_t m = vld3q_u8(in);
        const uint8x16_t c = m.val[0], d = m.val[1], e = m.val[2];
        const uint8x16_t a = vextq_u8(vdupq_n_u8(in[-2]), d, 15), b = vextq_u8(vdupq_n_u8(in[-1]), e, 15);
        const uint8x16_t f = vextq_u8(c, vdupq_n_u8(in[48]), 1), g = vextq_u8(d, vdupq_n_u8(in[49]), 1);
        const uint8x16x4_t o = { { cs_f4(b, 12, c, 123, a, 1, d, 6), cs_f4(c, 50, d, 93, b, 6, e, 9),
                                   cs_f4(d, 93, e, 50, c, 9, f, 6), cs_f4(e, 123, f, 12, d, 6, g, 1) } };
        vst4q_u8(out, o);
    }
#endif
    cells_scale_y_c(in, w - i, out);
}
static inline void cells_scale_uv(const uint8_t *restrict in, int w, uint8_t *restrict out) {
    int i = 0;
#ifdef __aarch64__
#define U8(x) vreinterpretq_u8_u16(x)
#define U16(x) vreinterpretq_u16_u8(x)
    for (; i + 48 <= w; i += 48, in += 48, out += 64) {
        const uint16x8x3_t m = vld3q_u16((const void *)in);
        const uint8x16_t c = U8(m.val[0]), d = U8(m.val[1]), e = U8(m.val[2]);
        const uint8x16_t a = U8(vextq_u16(cs_pair(in - 4), m.val[1], 7)), b = U8(vextq_u16(cs_pair(in - 2), m.val[2], 7));
        const uint8x16_t f = U8(vextq_u16(m.val[0], cs_pair(in + 48), 1)), g = U8(vextq_u16(m.val[1], cs_pair(in + 50), 1));
        const uint16x8x4_t o = { { U16(cs_f4(b, 12, c, 123, a, 1, d, 6)), U16(cs_f4(c, 50, d, 93, b, 6, e, 9)),
                                   U16(cs_f4(d, 93, e, 50, c, 9, f, 6)), U16(cs_f4(e, 123, f, 12, d, 6, g, 1)) } };
        vst4q_u16((void *)out, o);
    }
#undef U8
#undef U16
#endif
    cells_scale_uv_c(in, w - i, out);
}
static inline void cells_709_y(uint8_t *restrict y, const uint8_t *restrict uv, int w) {
    int x = 0;
#ifdef __aarch64__
    const uint8x8_t k = vdup_n_u8(110);
    for (; x + 16 <= w; x += 16) {
        const uint8x16_t p = vld1q_u8(y + x);
        const uint8x8x2_t c = vld2_u8(uv + x);
        const uint16x8_t s = vmlsl_u8(vmlsl_u8(vdupq_n_u16(9280), c.val[0], vdup_n_u8(13)), c.val[1], vdup_n_u8(23)), t = vdupq_n_u16(20);
        const uint16x8_t l = vshrq_n_u16(vmlal_u8(vzip1q_u16(s, s), vget_low_u8(p), k), 7), h = vshrq_n_u16(vmlal_u8(vzip2q_u16(s, s), vget_high_u8(p), k), 7);
        const uint8x16_t r = vcombine_u8(vqmovn_u16(vqsubq_u16(l, t)), vqmovn_u16(vqsubq_u16(h, t)));
        vst1q_u8(y + x, vminq_u8(vmaxq_u8(r, vdupq_n_u8(1)), vdupq_n_u8(254)));
    }
#endif
    cells_709_y_c(y + x, uv + x, w - x);
}

/* Lines y0..y1 (even) of the picture w x h at y, uv (stride) into the one at dy, duv (dstride). Any thread */
static inline void cells_scale(const uint8_t *y, const uint8_t *uv, int stride, int w, int y0, int y1, uint8_t *dy, uint8_t *duv, int dstride, int to709) {
    uint8_t in[OFDM_MAX_W + 16], c[CELLS_SCALE_W];
    const int dw = cells_scale_w(w);
    for (int l = y0; l < y1; l += 2) {
        const uint8_t *s = uv + (size_t)(l / 2) * (size_t)stride;
        memcpy(in + 4, s, (size_t)w);
        for (int k = 0; k < 4; k++) { in[k] = s[k & 1]; in[4 + w + k] = s[w - 2 + (k & 1)]; }
        cells_scale_uv(in + 4, w, c);
        for (int i = 0; i < 2; i++) {
            const uint8_t *t = y + (size_t)(l + i) * (size_t)stride;
            uint8_t *d = dy + (size_t)(l + i) * (size_t)dstride;
            memcpy(in + 4, t, (size_t)w);
            memset(in, t[0], 4); memset(in + 4 + w, t[w - 1], 4);
            cells_scale_y(in + 4, w, d);
            if (to709) cells_709_y(d, c, dw);
        }
        if (to709) cells_709_uv(c, dw);
        memcpy(duv + (size_t)(l / 2) * (size_t)dstride, c, (size_t)dw);
    }
}
#endif
