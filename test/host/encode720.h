/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* For tests: pictures into the cells of 720p60 (22 cells a luma block, 9 a colour one) as a camera codes them, every size as
 * small as its values allow, and the noise of a radio on them. The way back of view/ofdm_blocks.c; ofdm_blocks_init() first. */
#ifndef ENCODE720_H
#define ENCODE720_H
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "ofdm_mode.h"
#include "ofdm_tables.h"

static int en_size(int v) { int n = 0; while (v >> n) n++; return n; }
typedef struct { unsigned __int128 x; int p; } en_bits;
static void en_put(en_bits *b, unsigned v, int n) { for (int i = n - 1; i >= 0; i--, b->p++) if (b->p < 128) b->x |= (unsigned __int128)(v >> i & 1u) << (127 - b->p); }
/* bits of n cells: first two signs of each, then two of size */
static void en_cells(const en_bits *b, int n, uint8_t *c) {
    for (int i = 0; i < n; i++) {
#define EN_AT(P) ((unsigned)(b->x >> (127 - (P))) & 1u)
        const unsigned s1 = EN_AT(2 * i), s0 = EN_AT(2 * i + 1), m1 = EN_AT(2 * n + 2 * i), m0 = EN_AT(2 * n + 2 * i + 1);
        c[i] = (uint8_t)(s1 | s0 << 1 | m1 << 2 | m0 << 3);
#undef EN_AT
    }
}
static int en_mag(double v, int step) { return (int)(fabs(v) / step + 0.5); }
static int en_most(const int *m, int n) { int o = 0; for (int i = 0; i < n; i++) if (m[i] > o) o = m[i]; return o; }
/* the head's code with room for a mean of L bits and three values of w, exactly w (or the block would be an odd one) */
static int en_code(int L, int w, int most) {
    int at = -1;
    for (int i = 0; i < most; i++) if (OFDM_LUMA_TAB[i].w == w && OFDM_LUMA_TAB[i].L >= L && (at < 0 || OFDM_LUMA_TAB[i].L < OFDM_LUMA_TAB[at].L)) at = i;
    return at;
}
static void en_group(en_bits *b, const double *c, const int *m, int n, int wa, int wb) {
    for (int i = 0; i < n; i++) en_put(b, c[i] < 0, 1);
    for (int i = 0; i < n; i++) en_put(b, (unsigned)m[i], i < n / 2 ? wa : wb);
}
/* c: 32 values as the decoder wants them, in its order */
static void en_luma(const double *c, uint8_t *cells) {
    int m[32], w, code, L;
    for (int i = 0; i < 32; i++) m[i] = 0;
    m[0] = en_mag(c[0], 1024); if (m[0] > 255) m[0] = 255;
    for (int i = 1; i < 4; i++) m[i] = en_mag(c[i], 1024);
    L = en_size(m[0]);
    for (w = en_size(en_most(m + 1, 3)); (code = en_code(L, w, 64)) < 0; w++) {}
    if (w != en_size(en_most(m + 1, 3))) m[1] = 1 << (w - 1);
    int p = 25 + OFDM_LUMA_TAB[code].L + 3 * w, w4 = 0, w8 = 0, w12 = 0, w16 = 0, w24 = 0;
    const int LIM = 88;
#define EN_TAKE(FROM, N, STEP, MAX, W) do { for (int i_ = 0; i_ < (N); i_++) m[(FROM) + i_] = en_mag(c[(FROM) + i_], STEP); \
        W = en_size(en_most(m + (FROM), N)); if (W > (MAX) || ((W) && p + (N) * (1 + (W)) > LIM)) { W = 0; go = 0; } if (W) p += (N) * (1 + (W)); } while (0)
    int go = 1;
    EN_TAKE(4, 4, 2048, 7, w4);
    int f = 0;
    if (go) {
        for (int i = 8; i < 12; i++) m[i] = en_mag(c[i], p > 64 ? 4096 : 2048);
        const int a = en_size(en_most(m + 8, 2)), b = en_size(en_most(m + 10, 2));
        for (int i = 1; i < 16; i++) if (OFDM_CFIELD[i].a >= a && OFDM_CFIELD[i].b >= b && (!f || OFDM_CFIELD[i].a + OFDM_CFIELD[i].b < OFDM_CFIELD[f].a + OFDM_CFIELD[f].b)) f = i;
        if (!(a + b)) f = 0;
        else if (!f || p + 4 + 2 * (OFDM_CFIELD[f].a + OFDM_CFIELD[f].b) > LIM) { f = 0; go = 0; }
        if (f) p += 4 + 2 * (OFDM_CFIELD[f].a + OFDM_CFIELD[f].b);
        w8 = f;
    }
    if (go) EN_TAKE(12, 4, p > 64 ? 4096 : 2048, 7, w12);
    if (go) EN_TAKE(16, 8, p > 64 ? 3072 : p > 48 ? 1536 : 768, 7, w16);
    if (go) EN_TAKE(24, 8, 768, 3, w24);
#undef EN_TAKE
    en_bits b = { 0, 0 };
    en_put(&b, (unsigned)code, 6); en_put(&b, (unsigned)w4, 3); en_put(&b, (unsigned)w8, 4); en_put(&b, (unsigned)w12, 3);
    en_put(&b, (unsigned)w16, 3); en_put(&b, (unsigned)w24, 2);
    for (int i = 0; i < 4; i++) en_put(&b, c[i] < 0, 1);
    en_put(&b, (unsigned)m[0], OFDM_LUMA_TAB[code].L);
    for (int i = 1; i < 4; i++) en_put(&b, (unsigned)m[i], w);
    if (w4) en_group(&b, c + 4, m + 4, 4, w4, w4);
    if (w8) en_group(&b, c + 8, m + 8, 4, OFDM_CFIELD[w8].a, OFDM_CFIELD[w8].b);
    if (w12) en_group(&b, c + 12, m + 12, 4, w12, w12);
    if (w16) en_group(&b, c + 16, m + 16, 8, w16, w16);
    if (w24) en_group(&b, c + 24, m + 24, 8, w24, w24);
    en_cells(&b, 22, cells);
}
/* c: a colour block's mean and three first waves */
static void en_chroma(const double *c, uint8_t *cells) {
    int m[4], w, code;
    m[0] = en_mag(c[0], 256); if (m[0] > 255) m[0] = 255;
    for (int i = 1; i < 4; i++) m[i] = en_mag(c[i], 160);
    int L = en_size(m[0]);
    if (!L && !en_most(m + 1, 3)) { memset(cells, 0, 9); return; }
    for (w = en_size(en_most(m + 1, 3)); w && 14 + L + 3 * w > 36; w--) {}
    while ((code = en_code(L, w, 32)) <= 0 && w) w--;
    if (code <= 0) code = en_code(L > 1 ? L : 1, 0, 32);
    for (int i = 1; i < 4; i++) if (m[i] >> w) m[i] = (1 << w) - 1;
    en_bits b = { 0, 0 };
    en_put(&b, (unsigned)code, 5); en_put(&b, 0, 5);
    for (int i = 0; i < 4; i++) en_put(&b, c[i] < 0, 1);
    en_put(&b, (unsigned)m[0], OFDM_LUMA_TAB[code].L);
    for (int i = 1; i < 4; i++) en_put(&b, (unsigned)m[i], w);
    en_cells(&b, 9, cells);
}
/* a picture of mode m (22 / 9 cells): luma y, colour uv with Cb, Cr by turns, both m->w bytes a line */
static void en_picture(const ofdm_mode_t *m, const uint8_t *y, const uint8_t *uv, uint8_t *cells) {
    static double cs[8][8];
    static int ready;
    if (!ready) { for (int k = 0; k < 8; k++) for (int n = 0; n < 8; n++) cs[k][n] = (k ? 0.5 : sqrt(0.125)) * cos(3.14159265358979 * (n + 0.5) * k / 8); ready = 1; }
    for (int r = 0; r < m->rows; r++) for (int u = 0; u < m->units; u++) {
        uint8_t *const c = cells + ((size_t)r * (size_t)m->units + (size_t)u) * 62u;
        for (int j = 0; j < 2; j++) {
            const uint8_t *const p = y + 8 * r * m->w + 16 * u + 8 * j;
            double t[8][8], z[32];
            for (int i = 0; i < 8; i++) for (int k = 0; k < 8; k++) { t[i][k] = 0; for (int x = 0; x < 8; x++) t[i][k] += (p[i * m->w + x] - 127.5) * cs[k][x]; }
            for (int q = 0; q < 32; q++) { z[q] = 0; for (int i = 0; i < 8; i++) z[q] += t[i][OFDM_ZIGZAG[q].u] * cs[OFDM_ZIGZAG[q].v][i]; z[q] *= 192; }
            en_luma(z, c + 22 * j);
            const uint8_t *const o = uv + 4 * r * m->w + 16 * u + j;
            double e[4] = { 0, 0, 0, 0 };
            for (int i = 0; i < 4; i++) for (int x = 0; x < 8; x++) {
                const double v = o[i * m->w + 2 * x] - 127.5;       /* 8 x 4 samples, twice as high */
                for (int q = 0; q < 4; q++) e[q] += 2 * v * cs[OFDM_ZIGZAG[q].u][x] * (cs[OFDM_ZIGZAG[q].v][2 * i] + cs[OFDM_ZIGZAG[q].v][2 * i + 1]) / 2;
            }
            for (int q = 0; q < 4; q++) e[q] *= 1920.0 / 127;
            en_chroma(e, c + 44 + 9 * j);
        }
    }
}
static double en_gauss(unsigned long long *r) {
    double s = 0;
    for (int i = 0; i < 12; i++) { *r ^= *r << 13; *r ^= *r >> 7; *r ^= *r << 17; s += (double)(*r >> 12) / 4503599627370496.0; }
    return s - 6;
}
/* noise of `sigma` (the points lie at -3, -1, 1, 3) on every cell: 16 points, two signs, two sizes */
static void en_noise(uint8_t *cells, size_t n, double sigma, unsigned long long *rnd) {
    for (size_t i = 0; i < n; i++) for (int q = 0; q < 2; q++) {
        const int s = cells[i] >> q & 1, l = cells[i] >> (2 + q) & 1;
        const double v = (s ? -1 : 1) * (l ? 3 : 1) + sigma * en_gauss(rnd);
        cells[i] = (uint8_t)((cells[i] & ~(5u << q)) | (unsigned)(v < 0) << q | (unsigned)(fabs(v) > 2) << (2 + q));
    }
}
#endif
