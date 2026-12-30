/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "ofdm_conceal.h"
#include "ofdm_blocks.h"
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#ifndef OC_TUNE
#define OC_TUNE static const
#endif

/* bench (A3): 1 = linear `was` row copies + lazy `edge_was` (skips steps_of on clean rows) */
int ofdm_conceal_fast;
int ofdm_conceal_grey;

/* All steps are sums over the 8 pixels of an edge: 8 = one level.
 * LIMIT: how much a luma block's edges must exceed what is usual at its place, by how much it is doubted (0: not at all). */
OC_TUNE int OC_LIMIT[8]  = { 0, 250, 220, 180, 140, 120, 100, 80 };
OC_TUNE int OC_COLOUR[8] = { 0, 130, 120, 110, 90, 50, 36, 24 };  /* the same for a unit's colour, over 4 samples of Cb and Cr */
OC_TUNE int OC_USUAL = 8;           /* of 8: how much of the steps at this place before counts as usual */
OC_TUNE int OC_NOISE = 24;          /* the same for a block of level 7, which is hardly ever right */
OC_TUNE int OC_OLD = 12;             /* of 16: the block from before has to have no more than this of the steps */
OC_TUNE int OC_FLAT = 56;           /* of 16: the smooth one is taken from this much of LIMIT on */
OC_TUNE int OC_ODD = 2;             /* the level of a block that is coded impossibly although its symbol and bits seemed sure */
OC_TUNE int OC_SURE = 5;            /* from this level of a symbol on the place before is taken without a closer look */
OC_TUNE int OC_SURE_BITS = 7;       /* the same where the level comes from a block's own bits */
OC_TUNE int OC_FEW = 900;           /* with less than this to spare blocks get no closer look */
OC_TUNE int OC_AGE = 2;
OC_TUNE int OC_SPARE_ROW = 6;       /* blocks a row may look at closely (2 each) or replace (1 each), and what is left over is kept */
OC_TUNE int OC_SPARE_MAX = 1150;    /* up to this, from the start of the picture: so a picture costs a Cortex-A55 1 ms at most */
OC_TUNE int OC_COLOURS = 6;         /* so many of a row's units are looked at even without any to spare */
/* With whole_rows ("Hide rows"): a row with at least 1/OC_ROW_SHARE of its cells in doubt (or cut short) is shown whole as in the picture before, at most
 * OC_ROW_AGE pictures in a row: the doubt marks cover only some of the blocks a bad symbol spoils (lossless flight recording
 * of 21.12.: of the broken blocks of pictures with doubts 26 % were marked, 24 % more lay in a marked row). 0: off. */
OC_TUNE int OC_ROW_SHARE = 8;
OC_TUNE int OC_ROW_AGE = 6;            /* (2: 0,89 % broken, 2,0 % still while it moves; 6: 0,78 %, 1,9 %) */
/* With odd_rows: a row's luma blocks coded as no encoder does (ofdm_row_odd) say how badly its symbols came, also where the
 * receiver's marks do not tell (a recording without marks) or tell the same for every symbol (at range every symbol is
 * doubted alike). From OC_ODD_AT[l - 1] such blocks in the row on, every block of the row has at least level l. Noise
 * alone makes some 24 of a 720p60 row's 120 odd; a good signal 0, rarely 1. 0: that level is never given so. */
OC_TUNE int OC_ODD_AT[7] = { 0, 0, 2, 3, 0, 0, 0 };   /* (higher levels too: worse, see CHANGELOG 0.2.3) */
#define OC_EDGES      ((2u * (OFDM_MAX_W / 16) + 1u) * 16u)         /* bytes of a row's edges (edge_t) */
#define OC_STRIDE     ((OFDM_MAX_W + 63) & ~63)    /* picstream.h's BAND_STRIDE: with a constant the goggles' A55 has no addresses to work out */
#define OC_GAP_US     45000u        /* longer since the picture before began: it is too old */

/* ---- what the receiver thinks of a block: 0 (sure) to 7 ---- */
OC_TUNE float OC_HARM[7] = { 1.0f, 2.5f, 4.0f, 5.5f, 7.0f, 9.0f, 16.0f };
static int harm_level(float h) {
    int l = 0;
    while (l < 7 && h > OC_HARM[l]) l++;
    return l;
}
/* OFDM_CONCEAL_CELLS: the harm of the cells in doubt, as ofdm_blocks.h ofdm_luma_damage reckons it, times OC_CELL_X / 8 */
OC_TUNE int OC_CELL_X = 8;
OC_TUNE int OC_CELL_SIGN = 0;     /* 1: a cell in doubt may have a wrong sign too (most are near a level line) */
/* the highest grade (OFDM_SYMBOL_*) of n cells. A block lies in one symbol, or in two that follow each other, so its first
 * and last cell would tell; but a single cell may have a higher one too (bad_carriers.h) */
static int top_grade(const uint8_t *b, int n) {
    uint8_t o = 0;
    for (int i = 0; i < n; i++) o = b[i] > o ? b[i] : o;
    return o >> OFDM_SYMBOL_SHIFT;
}
static int luma_level(const ofdm_conceal_t *c, const uint8_t *b, int lc) {
    if (c->kind == OFDM_CONCEAL_SYMBOLS || c->kind == OFDM_CONCEAL_CELLS) {
        const int s = top_grade(b, lc);
        if (c->kind == OFDM_CONCEAL_SYMBOLS) return s;
        const int h = harm_level(ofdm_luma_damage(b, lc, OC_CELL_SIGN) * (float)OC_CELL_X * 0.125f);
        return s > h ? s : h;
    }
    return harm_level(ofdm_luma_harm(b, c->kind == OFDM_CONCEAL_GRADED));
}
static int colour_level(const ofdm_conceal_t *c, const uint8_t *b, int cc) {
    if (c->kind == OFDM_CONCEAL_SYMBOLS || c->kind == OFDM_CONCEAL_CELLS) {
        const int s = top_grade(b, 2 * cc);
        if (c->kind == OFDM_CONCEAL_SYMBOLS) return s;
        const float x = ofdm_chroma_damage(b, cc, OC_CELL_SIGN), y = ofdm_chroma_damage(b + cc, cc, OC_CELL_SIGN);
        const int h = harm_level((x > y ? x : y) * (float)OC_CELL_X * 0.125f);
        return s > h ? s : h;
    }
    const int g = c->kind == OFDM_CONCEAL_GRADED;
    const float p = ofdm_chroma_harm(b, g), q = ofdm_chroma_harm(b + cc, g);
    return harm_level(p > q ? p : q);
}
/* the highest level a block of the row may have */
static int row_level(const uint8_t *cells, size_t n, int kind) {
    uint8_t o = 0;
    /* the grade is the same for all of a symbol, but single cells may have a higher one (bad_carriers.h): all are looked at */
    if (kind == OFDM_CONCEAL_SYMBOLS) return top_grade(cells, (int)n);
    if (kind == OFDM_CONCEAL_CELLS) {                       /* (a cell's doubt can be anywhere: then all levels are possible) */
        uint8_t any = 0;
        for (size_t i = 0; i < n; i++) { any |= cells[i]; o = cells[i] > o ? cells[i] : o; }
        if (any & OFDM_DOUBT_CELL) return 7;
        return o >> OFDM_SYMBOL_SHIFT;
    }
#if defined(__aarch64__)
    uint8x16_t v = vdupq_n_u8(0);
    size_t i = 0;
    for (; i + 64 <= n; i += 64) {
        const uint8x16x4_t q = vld1q_u8_x4(cells + i);
        v = vorrq_u8(v, vorrq_u8(vorrq_u8(q.val[0], q.val[1]), vorrq_u8(q.val[2], q.val[3])));
    }
    o = vmaxvq_u8(v);
    for (; i < n; i++) o |= cells[i];
#else
    for (size_t i = 0; i < n; i++) o |= cells[i];
#endif
    return o > 15 ? 7 : 0;
}

/* ---- steps between pixels side by side ---- */
static inline int absdiff(int a, int b) { return a > b ? a - b : b - a; }
static inline int lines8(const uint8_t *a, const uint8_t *b) {
#if defined(__aarch64__)
    return vaddlv_u8(vabd_u8(vld1_u8(a), vld1_u8(b)));
#else
    int s = 0;
    for (int i = 0; i < 8; i++) s += absdiff(a[i], b[i]);
    return s;
#endif
}
/* column a against column b, n lines */
static inline int columns(const uint8_t *a, int sa, const uint8_t *b, int sb, int n) {
    int s = 0;
    for (int i = 0; i < n; i++) s += absdiff(a[i * sa], b[i * sb]);
    return s;
}
/* The pixels on both sides of the edge between luma blocks i - 1 and i, line by line */
typedef struct { uint8_t l[8], r[8]; } edge_t;
static inline int step_at(const edge_t *e) { return lines8(e->l, e->r); }

/* The edges 0 < i < n of a row (n even); side[i]: the step there; over[i]: between the line top and block i */
static inline __attribute__((always_inline)) void steps_of(const uint8_t *y, int stride, const uint8_t *top, int n, edge_t *edge, uint16_t *side, uint16_t *over) {
    side[0] = side[n] = 0;
    int i = 0;
#if defined(__aarch64__)
    if (top) for (; i + 8 <= n; i += 8) {
        const uint8_t *const p = y + 8 * i, *const q = top + 8 * i;
        const uint16x8_t a = vpaddlq_u8(vabdq_u8(vld1q_u8(q), vld1q_u8(p))), b = vpaddlq_u8(vabdq_u8(vld1q_u8(q + 16), vld1q_u8(p + 16)));
        const uint16x8_t d = vpaddlq_u8(vabdq_u8(vld1q_u8(q + 32), vld1q_u8(p + 32))), e = vpaddlq_u8(vabdq_u8(vld1q_u8(q + 48), vld1q_u8(p + 48)));
        vst1q_u16(over + i, vpaddq_u16(vpaddq_u16(a, b), vpaddq_u16(d, e)));
    }
#endif
    if (top) for (; i < n; i++) over[i] = (uint16_t)lines8(top + 8 * i, y + 8 * i);
    i = 1;
#if defined(__aarch64__)
    for (int k = 0; k < 8; k++) { edge[1].l[k] = y[k * stride + 7]; edge[1].r[k] = y[k * stride + 8]; }
    side[1] = (uint16_t)step_at(&edge[1]);
    for (i = 2; i < n; i += 2) {
        /* the pixels left and right of two edges are bytes 0, 1 and 8, 9 of each line: put side by side */
        const uint8_t *const p = y + 8 * i - 1;
#define LINE(L) vreinterpretq_u16_u8(vld1q_u8(p + (L) * stride))
#define FOUR(A, B, C, D) vreinterpretq_u64_u32(vtrn1q_u32(vreinterpretq_u32_u16(vtrn1q_u16(LINE(A), LINE(B))), vreinterpretq_u32_u16(vtrn1q_u16(LINE(C), LINE(D)))))
        const uint64x2_t a = FOUR(0, 1, 2, 3), b = FOUR(4, 5, 6, 7);
        const uint8x16_t e = vreinterpretq_u8_u64(vtrn1q_u64(a, b)), f = vreinterpretq_u8_u64(vtrn2q_u64(a, b));
        const uint8x16_t l = vuzp1q_u8(e, f), q = vuzp2q_u8(e, f);                  /* the two edges' left pixels, their right ones */
        vst1q_u8(edge[i].l, vreinterpretq_u8_u64(vtrn1q_u64(vreinterpretq_u64_u8(l), vreinterpretq_u64_u8(q))));
        vst1q_u8(edge[i + 1].l, vreinterpretq_u8_u64(vtrn2q_u64(vreinterpretq_u64_u8(l), vreinterpretq_u64_u8(q))));
        const uint16x8_t d = vpaddlq_u8(vabdq_u8(l, q)), g = vpaddq_u16(d, d);
        vst1_lane_u32((uint32_t *)(void *)(side + i), vreinterpret_u32_u16(vget_low_u16(vpaddq_u16(g, g))), 0);
#undef FOUR
#undef LINE
    }
#endif
    for (; i < n; i++) {
        for (int k = 0; k < 8; k++) { edge[i].l[k] = y[k * stride + 8 * i - 1]; edge[i].r[k] = y[k * stride + 8 * i]; }
        side[i] = (uint16_t)step_at(&edge[i]);
    }
}
/* the same for the colour of units, both its parts together, 4 samples an edge */
static inline __attribute__((always_inline)) void colour_steps_of(const uint8_t *uv, int stride, const uint8_t *top, int n, uint16_t *side, uint16_t *over) {
    side[0] = side[n] = 0;
    int u = 0;
#if defined(__aarch64__)
#define SUMS(D, E) vpaddq_u16(vpaddlq_u8(D), vpaddlq_u8(E))                         /* D and E: four sums each, to be added up */
    if (top) for (; u + 1 < n; u += 2) {
        const uint16x8_t s = SUMS(vabdq_u8(vld1q_u8(top + 16 * u), vld1q_u8(uv + 16 * u)), vabdq_u8(vld1q_u8(top + 16 * u + 16), vld1q_u8(uv + 16 * u + 16)));
        const uint16x8_t t = vpaddq_u16(s, s);
        vst1_lane_u32((uint32_t *)(void *)(over + u), vreinterpret_u32_u16(vshr_n_u16(vget_low_u16(vpaddq_u16(t, t)), 1)), 0);
    }
#endif
    if (top) for (; u < n; u++) over[u] = (uint16_t)((lines8(top + 16 * u, uv + 16 * u) + lines8(top + 16 * u + 8, uv + 16 * u + 8)) / 2);
    u = 1;
#if defined(__aarch64__)
    for (; u + 1 < n; u += 2) {
        /* the two samples left and right of two edges: the first 4 bytes of 16 and of the next 16 */
        const uint8_t *const p = uv + 16 * u - 2;
#define PAIR(L, OFF) vreinterpretq_u32_u8(vld1q_u8(p + (L) * stride + (OFF)))
        const uint32x4_t a = vzip1q_u32(PAIR(0, 0), PAIR(1, 0)), b = vzip1q_u32(PAIR(2, 0), PAIR(3, 0));
        const uint32x4_t d = vzip1q_u32(PAIR(0, 16), PAIR(1, 16)), e = vzip1q_u32(PAIR(2, 16), PAIR(3, 16));
        const uint16x8_t h = vreinterpretq_u16_u64(vzip1q_u64(vreinterpretq_u64_u32(a), vreinterpretq_u64_u32(b)));
        const uint16x8_t k = vreinterpretq_u16_u64(vzip1q_u64(vreinterpretq_u64_u32(d), vreinterpretq_u64_u32(e)));
        const uint8x16_t l = vreinterpretq_u8_u16(vuzp1q_u16(h, k)), q = vreinterpretq_u8_u16(vuzp2q_u16(h, k));
        const uint16x8_t s = vpaddlq_u8(vabdq_u8(l, q)), t = vpaddq_u16(s, s);
        vst1_lane_u32((uint32_t *)(void *)(side + u), vreinterpret_u32_u16(vget_low_u16(vpaddq_u16(t, t))), 0);
#undef PAIR
    }
#undef SUMS
#endif
    for (; u < n; u++) {
        const uint8_t *const p = uv + 16 * u - 2;
        side[u] = (uint16_t)(columns(p, stride, p + 2, stride, 4) + columns(p + 1, stride, p + 3, stride, 4));
    }
}

/* How badly a block fits: a broken one differs on every side, one next to a broken one or at an edge of the picture's
 * content on one or two of them. So what counts is the middle one of the three steps, or less if the block goes on well from
 * the one above it, as a mast does. < 0: that neighbour is not there. */
static inline int misfit(int top, int left, int right) {
    if (left < 0 && right < 0) return top < 0 ? 0 : top;
    if (left < 0) left = right;
    if (right < 0) right = left;
    const int lo = left < right ? left : right, hi = left < right ? right : left;
    if (top < 0) return lo;
    if (top < lo) return 2 * top < lo ? 2 * top : lo;
    return top > hi ? hi : top;
}

/* bit i of `bits`: block i differs by more than lim on every side but one (as misfit; quick, and all blocks at once) */
static int stand_out(const uint16_t *side, const uint16_t *over, int top, int n, int lim, uint64_t bits[3]) {
    int any = 0;
    bits[0] = bits[1] = bits[2] = 0;
#if defined(__aarch64__)
    static const uint16_t BIT[8] = { 1, 2, 4, 8, 16, 32, 64, 128 };
    const uint16x8_t l8 = vdupq_n_u16((uint16_t)lim), bit = vld1q_u16(BIT);
    for (int i = 0; i + 8 <= n; i += 8) {
        const uint16x8_t a = vcgtq_u16(vld1q_u16(side + i), l8), b = vcgtq_u16(vld1q_u16(side + i + 1), l8);
        const uint16x8_t t = top ? vcgtq_u16(vld1q_u16(over + i), l8) : vdupq_n_u16(0);
        const uint16x8_t m = vorrq_u16(vandq_u16(a, b), vandq_u16(t, vorrq_u16(a, b)));
        const uint64_t v = vaddvq_u16(vandq_u16(m, bit));
        bits[i >> 6] |= v << (i & 63);
        any |= v != 0;
    }
    for (int i = n & ~7; i < n; i++) {
#else
    for (int i = 0; i < n; i++) {
#endif
        const int q = (side[i] > lim) + (side[i + 1] > lim) + (top && over[i] > lim);
        if (q > 1) { bits[i >> 6] |= (uint64_t)1 << (i & 63); any = 1; }
    }
    /* the row's ends have one side only */
    const int ends[2] = { 0, n - 1 };
    for (int e = 0; e < 2; e++) {
        const int i = ends[e], s = e ? side[n - 1] : side[1];
        if (s > lim) { bits[i >> 6] |= (uint64_t)1 << (i & 63); any = 1; }
    }
    return any;
}

static inline int mean8(const uint8_t *p, int step, int n) {
    int s = 0;
    for (int i = 0; i < n; i++) s += p[i * step];
    return (s + n / 2) / n;
}
/* A smooth block: across between the pixels left (l) and right (r) of it, bent to meet the line above it. NULL: not there, or
 * not to be trusted. */
static void draw_flat(uint8_t *p, int stride, const uint8_t *top, const uint8_t *l, const uint8_t *r) {
    if (!l) l = r;
    if (!r) r = l;
    int16_t a[8], b[8], bend[8];
    const int tm = top ? mean8(top, 1, 8) : 128;
    for (int y = 0; y < 8; y++) {                           /* each side softened along the edge */
        const int u = y ? y - 1 : 0, d = y < 7 ? y + 1 : 7;
        a[y] = (int16_t)(l ? (l[u] + 2 * l[y] + l[d] + 2) >> 2 : tm);
        b[y] = (int16_t)(r ? (r[u] + 2 * r[y] + r[d] + 2) >> 2 : tm);
    }
#define ACROSS(Y, X) ((a[Y] * (15 - 2 * (X)) + b[Y] * (2 * (X) + 1) + 8) >> 4)
    for (int x = 0; x < 8; x++) bend[x] = (int16_t)(top ? top[x] - ACROSS(0, x) : 0);
    for (int y = 0; y < 8; y++) {
        uint8_t *const q = p + y * stride;
        const int16_t ay = a[y], by = b[y], k = (int16_t)(7 - y);
#if defined(__aarch64__)
        static const int16_t W[8] = { 1, 3, 5, 7, 9, 11, 13, 15 };
        const int16x8_t w = vld1q_s16(W);
        const int16x8_t h = vshrq_n_s16(vaddq_s16(vmlaq_n_s16(vmulq_n_s16(vsubq_s16(vdupq_n_s16(16), w), ay), w, by), vdupq_n_s16(8)), 4);
        vst1_u8(q, vqmovun_s16(vaddq_s16(h, vshrq_n_s16(vaddq_s16(vmulq_n_s16(vld1q_s16(bend), k), vdupq_n_s16(4)), 3))));
#else
        for (int x = 0; x < 8; x++) {
            const int v = ((ay * (15 - 2 * x) + by * (2 * x + 1) + 8) >> 4) + ((bend[x] * k + 4) >> 3);
            q[x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
#endif
    }
#undef ACROSS
}

/* ---- a row ---- */
typedef struct {
    ofdm_conceal_t *c;
    const uint8_t *cells;
    int got, old, units, stride, spare, row;                /* got: units that came; old: the picture before is there */
    int level;                                              /* no block has a higher one */
    int floor;                                              /* every block has at least this one (odd_rows) */
    const uint8_t *top, *top_uv, *top_came;                 /* the lowest lines of the row above, NULL: not there; the luma's as it came */
    uint8_t *was;
    edge_t *edge;                                           /* this row's, as it is now */
    const edge_t *edge_was;                                 /* as it was shown in the picture before */
    uint8_t *age, *aged;                                    /* as the picture before left it; as this one does */
} row_t;

static inline __attribute__((always_inline)) void edge_was_for_block(const uint8_t *was, int wstride, int has_l, int has_r, edge_t *o0, edge_t *o1) {
    if (has_l && has_r) {
        for (int k = 0; k < 8; k++) {
            const uint8_t *const s = was + k * wstride;
            o0->l[k] = s[-1]; o0->r[k] = s[0];
            o1->l[k] = s[7];  o1->r[k] = s[8];
        }
    } else if (has_l) {
        for (int k = 0; k < 8; k++) { const uint8_t *const s = was + k * wstride; o0->l[k] = s[-1]; o0->r[k] = s[0]; }
    } else if (has_r) {
        for (int k = 0; k < 8; k++) { const uint8_t *const s = was + k * wstride; o1->l[k] = s[7]; o1->r[k] = s[8]; }
    }
}


static unsigned hide_luma(row_t *w, uint8_t *y) {
    ofdm_conceal_t *const c = w->c;
    const ofdm_mode_t *const m = c->mode;
    const int n = 2 * w->units, stride = w->stride, lc = m->unit.luma, noise = c->kind == OFDM_CONCEAL_SYMBOLS || c->kind == OFDM_CONCEAL_CELLS;
    const size_t uc = (size_t)ofdm_unit_cells(m->unit);
    const int was_stride = c->fast ? m->w : 16;
    uint16_t side[2 * (OFDM_MAX_W / 16) + 8], over[2 * (OFDM_MAX_W / 16) + 8];
    uint64_t bits[3];
    unsigned hidden = 0;
    /* Read previous frame's edge_pic BEFORE recording this frame's edges (#120). */
    const int have_ew = !c->fast || (__atomic_load_n(&c->edge_pic[w->row], __ATOMIC_RELAXED) == c->pic - 1u);
    if (stride == OC_STRIDE) steps_of(y, OC_STRIDE, w->top, n, w->edge, side, over);
    else steps_of(y, stride, w->top, n, w->edge, side, over);
    __atomic_store_n(&c->edge_pic[w->row], c->pic, __ATOMIC_RELAXED);
    const int least = OC_LIMIT[w->level > OC_ODD ? w->level : OC_ODD];
    if (!w->level || !stand_out(side, over, w->top != NULL, n, least, bits)) return 0;
    if (c->fast && have_ew && w->old) __atomic_fetch_add(&c->edge_reused, 1u, __ATOMIC_RELAXED);
    for (int word = 0; word < 3; word++) for (uint64_t b = bits[word]; b && w->spare > 0; b &= b - 1u) {
        const int i = 64 * word + __builtin_ctzll(b), more = i + 1 < n;
        uint8_t *const p = y + 8 * i;
        const uint8_t *const was = c->fast ? (w->was + 8 * i) : (w->was + 128 * (i >> 1) + 8 * (i & 1));
        const uint8_t *const top = w->top ? w->top + 8 * i : NULL;
        const uint8_t *const cell = w->cells + (size_t)(i >> 1) * uc + (i & 1) * lc;
        edge_t *const e = w->edge + i;                      /* e[0]: the block's left edge, e[1]: its right one */
        int now = misfit(top ? over[i] : -1, i ? side[i] : -1, more ? side[i + 1] : -1);
        if (now <= least) continue;                         /* (a neighbour was replaced since) */
        int lv = i >> 1 < w->got ? luma_level(c, cell, lc) : 7;
        if (lv < w->floor) lv = w->floor;
        if (!lv) {                                          /* what the receiver was sure of: only if it cannot be */
            if (now <= OC_LIMIT[OC_ODD] || !ofdm_luma_odd(m, cell)) continue;
            lv = OC_ODD;
        }
        if (now <= OC_LIMIT[lv]) continue;
        const int can = w->old && w->age[i] < OC_AGE;       /* the block before may be shown */
        /* a symbol that bad has spoiled many of its blocks: if it fits better above, that is enough */
        /* (and so it is for every block while there is little time left) */
        const int few = w->spare < OC_FEW;
        int old = can && (few || lv >= (noise ? OC_SURE : OC_SURE_BITS)) && (!top || lines8(top, was) * (lv < 7 ? 2 : 1) <= over[i]), right = 0;
        if (!old) {
            if (few && can) { w->spare--; continue; }
            if (top && lv < 6) {        /* going on well from the block above as it came will do too: else one wrongly replaced takes those below along */
                const int came = lines8(w->top_came + 8 * i, p);
                if (came < over[i]) now = misfit(came, i ? side[i] : -1, more ? side[i + 1] : -1);
                if (now <= OC_LIMIT[lv]) continue;
            }
            w->spare -= 2;
            const int lim = OC_LIMIT[lv];
            if (now <= lim) continue;
            /* a block to the right that is as good as noise, or does not fit what follows it either, is no help */
            right = more && !(i + 2 < n && side[i + 2] > lim) && (i + 1) >> 1 < w->got
                    && luma_level(c, w->cells + (size_t)((i + 1) >> 1) * uc + (~i & 1) * lc, lc) < 6;
            edge_t o_local[2];
            const edge_t *o = w->edge_was + i;
            if (!have_ew && w->old && (can || now * 16 > lim * OC_FLAT)) {
                edge_was_for_block(was, was_stride, i != 0, more, &o_local[0], &o_local[1]);
                o = o_local;
            }
            if (can) {                                      /* how the block before would fit here now */
                const int then = misfit(top ? lines8(top, was) : -1, i ? lines8(e[0].l, o[0].r) : -1, right ? lines8(o[1].l, e[1].r) : -1);
                old = then * 16 <= now * (lv < 7 ? OC_OLD : OC_NOISE);
            }
            if (!old && now * 16 <= lim * OC_FLAT) continue;
            if (w->old) {                                   /* less the larger step beside this place before: that is usual here */
                const int l = i ? step_at(o) : 0, r = more ? step_at(o + 1) : 0;
                now -= (l > r ? l : r) * OC_USUAL / 8;
            }
            if (now <= lim || (!old && now * 16 <= lim * OC_FLAT)) continue;
        }
        w->spare--;
        if (old) {
            for (int k = 0; k < 8; k++) {
                uint64_t v;
                memcpy(&v, was + k * was_stride, 8);
                memcpy(p + k * stride, &v, 8);
                if (i) e[0].r[k] = (uint8_t)v;
                if (more) e[1].l[k] = (uint8_t)(v >> 56);
            }
            w->aged[i] = (uint8_t)(w->age[i] + 1);
        } else {
            draw_flat(p, stride, top, i ? e[0].l : NULL, right ? e[1].r : NULL);
            for (int k = 0; k < 8; k++) { e[0].r[k] = p[k * stride]; e[1].l[k] = p[k * stride + 7]; }
            w->aged[i] = 255;                               /* nothing to show again */
        }
        hidden++;
        if (more) side[i + 1] = (uint16_t)step_at(e + 1);
    }
    return hidden;
}

/* ---- #q77: causal directional BMA + soft-decision PHY-doubt MMSE shrinkage (opt-in, directional_bma=1) ---- */
static void bma_smooth_1d(const uint8_t *src, uint8_t *dst, int n) {
    dst[0] = src[0];
    for (int k = 1; k < n - 1; k++)
        dst[k] = (uint8_t)(((int)src[k - 1] + 2 * (int)src[k] + (int)src[k + 1] + 2) >> 2);
    dst[n - 1] = src[n - 1];
}

static void bma_draw_mode(int mode, uint8_t dst[64], const uint8_t *top, const uint8_t *l, const uint8_t *r,
                          const uint8_t d45[16], const uint8_t d135[17]) {
    if (mode == 0) {                                        /* Vertical */
        for (int y = 0; y < 8; y++) memcpy(dst + 8 * y, top, 8);
    } else if (mode == 1) {                                 /* Horizontal */
        const uint8_t *const h = l ? l : r;
        for (int y = 0; y < 8; y++) memset(dst + 8 * y, h[y], 8);
    } else if (mode == 2) {                                 /* Diagonal-45 (down-left) */
        for (int y = 0; y < 8; y++) memcpy(dst + 8 * y, d45 + y + 1, 8);
    } else if (mode == 3) {                                 /* Diagonal-135 (down-right) */
        for (int y = 0; y < 8; y++) memcpy(dst + 8 * y, d135 + 8 - y, 8);
    } else {                                                /* Planar / smooth */
        draw_flat(dst, 8, top, l, r);
    }
}

/* Evaluates causal directional predictors (V, H, D45, D135, Planar) on active boundaries {T, L, R}
 * without materializing all candidates, then renders the lowest-error predictor (or soft top-2 blend
 * when two directions have close boundary cost). Returns the winning BMA boundary score. */
static int bma_spatial_predict(uint8_t pred[64], const uint8_t *top, int has_tl, int has_tr,
                               const uint8_t *l, const uint8_t *r, int allow_blend) {
    uint8_t d45[16], d135[17];
    int cost[5] = { 1 << 20, 1 << 20, 1 << 20, 1 << 20, 1 << 20 };

    /* Mode 0: Vertical (top -> down) */
    if (top) {
        int e = 0;
        if (l) for (int y = 0; y < 8; y++) e += absdiff(l[y], top[0]);
        if (r) for (int y = 0; y < 8; y++) e += absdiff(r[y], top[7]);
        cost[0] = e;
    }

    /* Mode 1: Horizontal (left -> right, or right if col 0) */
    if (l || r) {
        const uint8_t *const h = l ? l : r;
        int e = 0;
        if (top) for (int x = 0; x < 8; x++) e += absdiff(top[x], h[0]);
        if (l && r) e += lines8(l, r);
        cost[1] = e;
    }

    /* Mode 2: Diagonal-45 (down-left from T[0..7] + TR[0..7]) */
    if (top) {
        uint8_t raw45[16];
        memcpy(raw45, top, 8);
        if (has_tr) memcpy(raw45 + 8, top + 8, 8);
        else memset(raw45 + 8, top[7], 8);
        bma_smooth_1d(raw45, d45, 16);
        int e = lines8(top, d45 + 1);
        if (l) e += lines8(l, d45 + 1);
        if (r) e += lines8(r, d45 + 8);
        cost[2] = e;
    }

    /* Mode 3: Diagonal-135 (down-right from L[7..0] + TL + T[0..7]) */
    if (top && l) {
        uint8_t raw135[17];
        for (int y = 0; y < 8; y++) raw135[7 - y] = l[y];
        raw135[8] = has_tl ? top[-1] : (uint8_t)(((int)top[0] + (int)l[0] + 1) >> 1);
        memcpy(raw135 + 9, top, 8);
        bma_smooth_1d(raw135, d135, 17);
        int e = lines8(top, d135 + 8);
        for (int y = 0; y < 8; y++) e += absdiff(l[y], d135[8 - y]);
        if (r) for (int y = 0; y < 8; y++) e += absdiff(r[y], d135[15 - y]);
        cost[3] = e;
    }

    /* Mode 4: Planar / bilinear (draw_flat), penalized by half of |bend| so sharp vertical/diagonal edges prefer V/D45/D135 */
    if (top || l || r) {
        const uint8_t *const ll = l ? l : r, *const rr = r ? r : l;
        const int tm = top ? mean8(top, 1, 8) : 128;
        int16_t a[8], b[8];
        int e = 0;
        for (int y = 0; y < 8; y++) {
            const int u = y ? y - 1 : 0, d = y < 7 ? y + 1 : 7;
            a[y] = (int16_t)(ll ? (ll[u] + 2 * ll[y] + ll[d] + 2) >> 2 : tm);
            b[y] = (int16_t)(rr ? (rr[u] + 2 * rr[y] + rr[d] + 2) >> 2 : tm);
        }
        if (top) {
            int bend_sum = 0;
            for (int x = 0; x < 8; x++) {
                const int across0 = (a[0] * (15 - 2 * x) + b[0] * (2 * x + 1) + 8) >> 4;
                bend_sum += absdiff(top[x], across0);
            }
            e += bend_sum >> 1;
        }
        if (l) for (int y = 0; y < 8; y++) e += absdiff(l[y], a[y]);
        if (r) for (int y = 0; y < 8; y++) e += absdiff(r[y], b[y]);
        cost[4] = e;
    }

    int m0 = 4, m1 = -1;
    int c0 = cost[4], c1 = 1 << 20;
    for (int m = 0; m < 4; m++) {
        if (cost[m] < c0) { c1 = c0; m1 = m0; c0 = cost[m]; m0 = m; }
        else if (cost[m] < c1) { c1 = cost[m]; m1 = m; }
    }

    bma_draw_mode(m0, pred, top, l, r, d45, d135);
    if (allow_blend && m1 >= 0 && c1 < (1 << 19) && c1 < c0 * 2 + 24) {
        uint8_t pred2[64];
        bma_draw_mode(m1, pred2, top, l, r, d45, d135);
        const int den = c0 + c1 + 32;
        const int w1 = ((c0 + 16) * 16 + (den >> 1)) / den;
        const int w0 = 16 - w1;
        if (w1 > 0) {
            for (int k = 0; k < 64; k++)
                pred[k] = (uint8_t)((w0 * (int)pred[k] + w1 * (int)pred2[k] + 8) >> 4);
        }
    }
    return c0;
}

static void bma_soft_blend_block(uint8_t *p, int stride, const uint8_t *pred, int pstride, int w_blk, int boost_outliers) {
    const int w_out = w_blk + 4 > 14 ? 14 : w_blk + 4;
    for (int y = 0; y < 8; y++) {
        uint8_t *const q = p + y * stride;
        const uint8_t *const r = pred + y * pstride;
        for (int x = 0; x < 8; x++) {
            const int diff = (int)q[x] - (int)r[x];
            const int ad = diff < 0 ? -diff : diff;
            const int w = (boost_outliers && ad > 40) ? w_out : w_blk;
            const int v = (int)r[x] + (((16 - w) * diff + 8) >> 4);
            q[x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    }
}

static inline int max3_i(int a, int b, int c) {
    const int ab = a > b ? a : b;
    return ab > c ? ab : c;
}

static unsigned hide_luma_bma(row_t *w, uint8_t *y, unsigned *softened_out) {
    ofdm_conceal_t *const c = w->c;
    const ofdm_mode_t *const m = c->mode;
    const int n = 2 * w->units, stride = w->stride, lc = m->unit.luma;
    const int noise = c->kind == OFDM_CONCEAL_SYMBOLS || c->kind == OFDM_CONCEAL_CELLS;
    const size_t uc = (size_t)ofdm_unit_cells(m->unit);
    const int was_stride = c->fast ? m->w : 16;
    uint16_t side[2 * (OFDM_MAX_W / 16) + 8], over[2 * (OFDM_MAX_W / 16) + 8];
    uint64_t bits[3];
    unsigned hidden = 0, softened = 0;
    const int have_ew = !c->fast || (__atomic_load_n(&c->edge_pic[w->row], __ATOMIC_RELAXED) == c->pic - 1u);
    if (stride == OC_STRIDE) steps_of(y, OC_STRIDE, w->top, n, w->edge, side, over);
    else steps_of(y, stride, w->top, n, w->edge, side, over);
    __atomic_store_n(&c->edge_pic[w->row], c->pic, __ATOMIC_RELAXED);
    const int least_hard = OC_LIMIT[w->level > OC_ODD ? w->level : OC_ODD];
    const int least_soft = (least_hard * 3) >> 2;
    if (!w->level || !stand_out(side, over, w->top != NULL, n, least_soft, bits)) return 0;
    if (c->fast && have_ew && w->old) __atomic_fetch_add(&c->edge_reused, 1u, __ATOMIC_RELAXED);

    for (int word = 0; word < 3; word++) for (uint64_t b = bits[word]; b && w->spare > 0; b &= b - 1u) {
        const int i = 64 * word + __builtin_ctzll(b), more = i + 1 < n;
        uint8_t *const p = y + 8 * i;
        const uint8_t *const was = c->fast ? (w->was + 8 * i) : (w->was + 128 * (i >> 1) + 8 * (i & 1));
        const uint8_t *const top = w->top ? w->top + 8 * i : NULL;
        const uint8_t *const cell = w->cells + (size_t)(i >> 1) * uc + (i & 1) * lc;
        edge_t *const e = w->edge + i;
        int now = misfit(top ? over[i] : -1, i ? side[i] : -1, more ? side[i + 1] : -1);
        if (now <= least_soft) continue;
        int lv = i >> 1 < w->got ? luma_level(c, cell, lc) : 7;
        if (lv < w->floor) lv = w->floor;
        if (!lv) {
            if (now <= OC_LIMIT[OC_ODD] || !ofdm_luma_odd(m, cell)) continue;
            lv = OC_ODD;
        }
        const int lim = OC_LIMIT[lv];
        const int soft_lim = (lim * 3) >> 2;
        if (now <= soft_lim) continue;

        if (top && lv < 6) {
            const int came = lines8(w->top_came + 8 * i, p);
            if (came < over[i]) now = misfit(came, i ? side[i] : -1, more ? side[i + 1] : -1);
            if (now <= soft_lim) continue;
        }

        const int can = w->old && w->age[i] < OC_AGE;
        const int few = w->spare < OC_FEW;
        /* When spare budget is tight (heavy noise), skip soft-only candidates so hard-broken blocks stay covered */
        if (few && now <= lim) continue;

        edge_t o_local[2];
        const edge_t *o = w->edge_was + i;
        if (!have_ew && w->old) {
            edge_was_for_block(was, was_stride, i != 0, more, &o_local[0], &o_local[1]);
            o = o_local;
        }
        int usual = 0;
        if (w->old) {
            const int l = i ? step_at(o) : 0, r = more ? step_at(o + 1) : 0;
            usual = (l > r ? l : r) * OC_USUAL / 8;
        }
        const int now_adj = now - usual;
        const int sure_lv = lv >= (noise ? OC_SURE : OC_SURE_BITS);
        if (now_adj <= soft_lim && !(sure_lv && now > lim)) continue;

        const int right = more && !(i + 2 < n && side[i + 2] > lim) && (i + 1) >> 1 < w->got
                          && luma_level(c, w->cells + (size_t)((i + 1) >> 1) * uc + (~i & 1) * lc, lc) < 6;

        const int cT = top ? (int)over[i] : 0;
        const int cL = i ? (int)side[i] : 0;
        const int cR = right ? (int)side[i + 1] : 0;
        const int cur_sum = cT + cL + cR;
        const int cur_max = max3_i(cT, cL, cR);

        int tmp_misfit = 1 << 20, tmp_sum = 1 << 20, tmp_safe = 0;
        int tT = -1, tL = -1, tR = -1;
        if (can) {
            tT = top ? lines8(top, was) : -1;
            tL = i ? lines8(e[0].l, o[0].r) : -1;
            tR = right ? lines8(o[1].l, e[1].r) : -1;
            tmp_misfit = misfit(tT, tL, tR);
            tmp_sum = (tT >= 0 ? tT : 0) + (tL >= 0 ? tL : 0) + (tR >= 0 ? tR : 0);
            const int tmp_max = max3_i(tT >= 0 ? tT : 0, tL >= 0 ? tL : 0, tR >= 0 ? tR : 0);
            tmp_safe = (tmp_max <= cur_max + (lim >> 1))
                       && (!top || tT <= cT + lim)
                       && (!i || tL <= cL + lim)
                       && (!right || tR <= cR + lim);
            /* Protect coherent right-neighbor pair (e.g. intact checkerboard/gate corner) even when right==0 */
            if (tmp_safe && !right && more && side[i + 1] <= lim) {
                if (lines8(o[1].l, e[1].r) > side[i + 1] + lim) tmp_safe = 0;
            }
        }

        const int tmp_fits = can && tmp_safe && now_adj > lim
                             && tmp_misfit * 16 <= now * (lv < 7 ? OC_OLD : OC_NOISE);
        const int tmp_sure = can && tmp_safe && (few || sure_lv) && now > lim
                             && (!top || tT * (lv < 7 ? 2 : 1) <= cT)
                             && tmp_sum * 16 <= cur_sum * 12;

        /* Fast path: when temporal prior-frame block already fits all active boundaries tightly,
         * skip spatial BMA search completely (zero ghosting risk, cuts heavy-noise CPU time). */
        if ((tmp_fits || tmp_sure) && tmp_sum <= (lim * 3) >> 1) {
            w->spare -= tmp_sure ? 1 : 2;
            for (int k = 0; k < 8; k++) {
                uint64_t v;
                memcpy(&v, was + k * was_stride, 8);
                memcpy(p + k * stride, &v, 8);
                if (i) e[0].r[k] = (uint8_t)v;
                if (more) e[1].l[k] = (uint8_t)(v >> 56);
            }
            w->aged[i] = (uint8_t)(w->age[i] + 1);
            hidden++;
            if (more) side[i + 1] = (uint16_t)step_at(e + 1);
            continue;
        }

        uint8_t spa_pred[64];
        const int spa_cost = bma_spatial_predict(spa_pred, top, top && i > 0, top && more,
                                                 i ? e[0].l : NULL, right ? e[1].r : NULL, !few);
        const int sT = top ? lines8(top, spa_pred) : 0;
        const int sL = i ? columns(e[0].l, 1, spa_pred, 8, 8) : 0;
        const int sR_raw = more ? columns(e[1].r, 1, spa_pred + 7, 8, 8) : 0;
        const int sR = right ? sR_raw : 0;
        const int spa_sum = sT + sL + sR;
        const int spa_max = max3_i(sT, sL, sR);
        const int spa_eval = spa_cost > spa_sum ? spa_cost : spa_sum;
        /* Never create a new cliff on an edge that the received block already matched cleanly */
        int spa_safe = (spa_max < cur_max)
                       && (!top || sT <= cT + lim)
                       && (!i || sL <= cL + lim)
                       && (!right || sR <= cR + lim);
        if (spa_safe && !right && more && side[i + 1] <= lim) {
            if (sR_raw > side[i + 1] + lim) spa_safe = 0;
        }

        const int tmp_motion_divergent = spa_safe && (tmp_sum > spa_eval * 2 + 128) && (spa_sum * 2 <= cur_sum);
        const int use_tmp_hard = (tmp_fits || tmp_sure) && !tmp_motion_divergent;

        const int spa_hard_mult = lv >= 6 ? 24 : 32;
        const int use_spa_hard = !use_tmp_hard && spa_safe
                                 && (now_adj * 16 > lim * spa_hard_mult || (lv >= 6 && now * 16 > lim * 28))
                                 && spa_sum * 16 <= cur_sum * 10;

        if (use_tmp_hard) {
            w->spare -= tmp_sure ? 1 : 2;
            for (int k = 0; k < 8; k++) {
                uint64_t v;
                memcpy(&v, was + k * was_stride, 8);
                memcpy(p + k * stride, &v, 8);
                if (i) e[0].r[k] = (uint8_t)v;
                if (more) e[1].l[k] = (uint8_t)(v >> 56);
            }
            w->aged[i] = (uint8_t)(w->age[i] + 1);
            hidden++;
            if (more) side[i + 1] = (uint16_t)step_at(e + 1);
        } else if (use_spa_hard) {
            w->spare -= few ? 1 : 2;
            for (int k = 0; k < 8; k++) {
                memcpy(p + k * stride, spa_pred + 8 * k, 8);
                e[0].r[k] = spa_pred[8 * k];
                e[1].l[k] = spa_pred[8 * k + 7];
            }
            w->aged[i] = 255;
            hidden++;
            if (more) side[i + 1] = (uint16_t)step_at(e + 1);
        } else if (!few && lv >= 2 && now_adj > soft_lim) {
            const int soft_tmp_ok = can && tmp_safe && tmp_sum * 16 <= cur_sum * 11;
            const int soft_spa_ok = spa_safe && spa_sum * 16 <= cur_sum * 11;
            if (soft_tmp_ok || soft_spa_ok) {
                const int soft_use_tmp = soft_tmp_ok && (!soft_spa_ok || tmp_sum <= spa_eval + 48);
                const int best_sum = soft_use_tmp ? tmp_sum : spa_sum;
                const int gain = cur_sum - best_sum;
                const int imp = (gain * 16) / (cur_sum + 1);
                int w_blk = (imp * lv) / 10;
                if (w_blk < 2) w_blk = 2;
                if (w_blk > 12) w_blk = 12;
                w->spare--;
                if (soft_use_tmp) bma_soft_blend_block(p, stride, was, was_stride, w_blk, lv >= 4);
                else bma_soft_blend_block(p, stride, spa_pred, 8, w_blk, lv >= 4);
                for (int k = 0; k < 8; k++) { e[0].r[k] = p[k * stride]; e[1].l[k] = p[k * stride + 7]; }
                softened++;
                if (more) side[i + 1] = (uint16_t)step_at(e + 1);
            }
        } else if (now > lim) {
            w->spare--;
        }
    }
    if (softened_out) *softened_out = softened;
    return hidden;
}

static unsigned hide_colour(row_t *w, uint8_t *uv) {
    ofdm_conceal_t *const c = w->c;
    const int n = w->units, stride = w->stride, cc = c->mode->unit.chroma;
    const size_t uc = (size_t)ofdm_unit_cells(c->mode->unit);
    uint16_t side[OFDM_MAX_W / 16 + 8], over[OFDM_MAX_W / 16 + 8];
    uint64_t bits[3];
    unsigned hidden = 0;
    if (stride == OC_STRIDE) colour_steps_of(uv, OC_STRIDE, w->top_uv, n, side, over);
    else colour_steps_of(uv, stride, w->top_uv, n, side, over);
    if (!stand_out(side, over, w->top_uv != NULL, n, OC_COLOUR[7], bits)) return 0;
    for (int word = 0; word < 3; word++) for (uint64_t b = bits[word]; b && w->spare > -OC_COLOURS; b &= b - 1u) {
        const int u = 64 * word + __builtin_ctzll(b);
        uint8_t *const p = uv + 16 * u;
        const uint8_t *const top = w->top_uv ? w->top_uv + 16 * u : NULL;
        const int now = misfit(top ? over[u] : -1, u ? side[u] : -1, u + 1 < n ? side[u + 1] : -1);
        int lv = u < w->got ? colour_level(c, w->cells + (size_t)u * uc + 2 * c->mode->unit.luma, cc) : 7;
        if (lv < w->floor) lv = w->floor;
        if (!lv || now <= OC_COLOUR[lv]) continue;
        w->spare--;
        uint8_t flat[2];
        for (int k = 0; k < 2; k++) {
            int v[3], q = 0;
            if (top) v[q++] = mean8(top + k, 2, 8);
            if (u) v[q++] = mean8(p - 2 + k, stride, 4);
            if (u + 1 < n) v[q++] = mean8(p + 16 + k, stride, 4);
            const int lo = v[0] < v[1] ? v[0] : v[1], hi = v[0] < v[1] ? v[1] : v[0];       /* (a row has two units or more) */
            const int f = q < 3 ? (v[0] + v[q - 1] + 1) / 2 : v[2] < lo ? lo : v[2] > hi ? hi : v[2];
            flat[k] = (uint8_t)f;
        }
        uint8_t line[16];
        for (int x = 0; x < 16; x += 2) memcpy(line + x, flat, 2);
        for (int e = 0; e < 4; e++) memcpy(p + e * stride, line, 16);
        hidden++;
        if (u + 1 < n) side[u + 1] = (uint16_t)(columns(p + 14, stride, p + 16, stride, 4) + columns(p + 15, stride, p + 17, stride, 4));
    }
    return hidden;
}

/* at least 1/share of the row's cells in doubt: their sign marks, or with grades a sign bit of the most doubt */
static int row_doubted(const uint8_t *cells, size_t n, int kind, int share) {
    size_t k = 0;
    if (kind == OFDM_CONCEAL_GRADED) {
        for (size_t i = 0; i < n; i++) k += (cells[i] & 0x30u) == 0x30u || (cells[i] & 0xc0u) == 0xc0u;
    } else {
        for (size_t i = 0; i < n; i++) k += (cells[i] >> 4) & 1u;     /* OFDM_DOUBT_SIGN */
    }
    return k * (size_t)share >= n;
}

/* a row's luma, unit by unit */
static inline __attribute__((always_inline)) void keep(uint8_t *to, const uint8_t *y, int stride, size_t units) {
    for (size_t u = 0; u < units; u++, y += 16, to += 128)
        for (int k = 0; k < 8; k++) memcpy(to + 16 * k, y + k * stride, 16);
}

void ofdm_conceal_row(ofdm_conceal_t *c, const uint8_t *cells, size_t n_cells, int row, uint8_t *y, uint8_t *uv, int stride) {
    const ofdm_mode_t *const m = c->mode;
    if (!m || row < 0 || row >= m->rows) return;
    const size_t units = (size_t)m->units, uc = (size_t)ofdm_unit_cells(m->unit), got = n_cells / uc < units ? n_cells / uc : units;
    uint8_t *const low = c->low + 3u * OFDM_MAX_W * (size_t)row;
    const uint8_t *const top = row && __atomic_load_n(&c->drawn[row - 1], __ATOMIC_ACQUIRE) == c->pic ? low - 3u * OFDM_MAX_W : NULL;
    const int fast = c->fast;
    row_t w = { .c = c, .cells = cells, .got = (int)got, .units = m->units, .stride = stride, .row = row,
                .old = __atomic_load_n(&c->drawn[row], __ATOMIC_RELAXED) == c->pic - 1u, .top = top, .top_uv = top ? top + OFDM_MAX_W : NULL, .top_came = top ? top + 2 * OFDM_MAX_W : NULL,
                .was = fast ? (c->was + 8u * (size_t)m->w * (size_t)row) : (c->was + 128u * (size_t)row * units),
                .age = c->age + 2u * (size_t)row * units };
    memcpy(low + 2 * OFDM_MAX_W, y + 7 * stride, (size_t)m->w);
    uint8_t aged[2 * (OFDM_MAX_W / 16)] = { 0 };
    w.aged = aged;
    w.edge = (edge_t *)(void *)(c->edges + ((size_t)(c->pic & 1u) * OFDM_MAX_ROWS + (size_t)row) * OC_EDGES);
    w.edge_was = (const edge_t *)(const void *)(c->edges + ((size_t)(~c->pic & 1u) * OFDM_MAX_ROWS + (size_t)row) * OC_EDGES);
    w.level = got < units ? 7 : row_level(cells, got * uc, c->kind);
    if (c->odd_rows && w.level < 7) {
        const unsigned odd = ofdm_row_odd(m, cells, got * uc);
        for (int l = 7; l > 0; l--)
            if (OC_ODD_AT[l - 1] > 0 && odd >= (unsigned)OC_ODD_AT[l - 1]) { w.floor = l; break; }
        if (w.floor > w.level) w.level = w.floor;
    }
    uint8_t *const uv_was = c->was_uv + 4u * OFDM_MAX_W * (size_t)row;
    const int whole = c->whole_rows && OC_ROW_SHARE > 0 && w.level && w.old && c->row_age[row] < OC_ROW_AGE &&
                      (got < units || row_doubted(cells, got * uc, c->kind, OC_ROW_SHARE));
    if (whole) {                                            /* the row as it was shown: its edges are kept as they are then */
        if (fast) {
            for (int k = 0; k < 8; k++) memcpy(y + k * stride, w.was + k * m->w, (size_t)m->w);
        } else {
            for (size_t u = 0; u < units; u++)
                for (int k = 0; k < 8; k++) memcpy(y + k * stride + 16 * u, w.was + 128 * u + 16 * k, 16);
        }
        for (int k = 0; k < 4; k++) memcpy(uv + k * stride, uv_was + k * OFDM_MAX_W, (size_t)m->w);
        for (size_t i = 0; i < 2 * units; i++) aged[i] = (uint8_t)(w.age[i] < 254 ? w.age[i] + 1 : 254);
        c->row_age[row]++;
        __atomic_fetch_add(&c->rows, 1u, __ATOMIC_RELAXED);
        w.level = 0;
    } else {
        c->row_age[row] = 0;
    }
    if (!w.level) {                                         /* nothing to hide: only its edges are kept (lazily when fast=1) */
        if (!fast) (void)hide_luma(&w, y);
    } else {
        int had = __atomic_add_fetch(&c->spare, OC_SPARE_ROW, __ATOMIC_RELAXED);
        if (had > OC_SPARE_MAX) { __atomic_store_n(&c->spare, OC_SPARE_MAX, __ATOMIC_RELAXED); had = OC_SPARE_MAX; }
        w.spare = had;
        unsigned softened = 0;
        const unsigned hidden = c->directional_bma ? hide_luma_bma(&w, y, &softened) : hide_luma(&w, y);
        const unsigned coloured = hide_colour(&w, uv);
        if (w.spare != had) __atomic_fetch_sub(&c->spare, had - w.spare, __ATOMIC_RELAXED);
        if (hidden) __atomic_fetch_add(&c->hidden, hidden, __ATOMIC_RELAXED);
        if (softened) __atomic_fetch_add(&c->softened, softened, __ATOMIC_RELAXED);
        if (coloured) __atomic_fetch_add(&c->coloured, coloured, __ATOMIC_RELAXED);
    }
    /* Mode 3 Long Range (opt-in, default 0): per-unit progressive chroma suppression (#90.4). */
    if (c->grey_chroma && !whole) {
        const int cc = m->unit.chroma;
        for (size_t u = 0; u < units; u++) {
            int clv = u < got ? colour_level(c, cells + u * uc + 2 * m->unit.luma, cc) : 7;
            if (clv < w.floor) clv = w.floor;
            if (clv < 5) continue;
            if (clv >= 7) {
                for (int k = 0; k < 4; k++) memset(uv + k * stride + 16u * u, 128, 16u);
            } else if (clv == 6) {
                for (int k = 0; k < 4; k++) {
                    uint8_t *q = uv + k * stride + 16u * u;
                    for (int x = 0; x < 16; x++) q[x] = (uint8_t)(((unsigned)q[x] + 386u) >> 2);
                }
            } else {
                for (int k = 0; k < 4; k++) {
                    uint8_t *q = uv + k * stride + 16u * u;
                    for (int x = 0; x < 16; x++) q[x] = (uint8_t)(((unsigned)q[x] + 129u) >> 1);
                }
            }
        }
    }
    /* what was shown, for the picture after this one */
    memcpy(w.age, aged, 2 * units);
    if (fast) {
        if (!whole) for (int k = 0; k < 8; k++) memcpy(w.was + k * m->w, y + k * stride, (size_t)m->w);
    } else {
        if (stride == OC_STRIDE) keep(w.was, y, OC_STRIDE, units); else keep(w.was, y, stride, units);
    }
    memcpy(low, y + 7 * stride, (size_t)m->w);
    memcpy(low + OFDM_MAX_W, uv + 3 * stride, (size_t)m->w);
    if (!whole) for (int k = 0; k < 4; k++) memcpy(uv_was + k * OFDM_MAX_W, uv + k * stride, (size_t)m->w);
    __atomic_store_n(&c->drawn[row], c->pic, __ATOMIC_RELEASE);
}

int ofdm_conceal_init(ofdm_conceal_t *c) {
    const size_t units = (size_t)OFDM_MAX_ROWS * (OFDM_MAX_W / 16);
    memset(c, 0, sizeof *c);
    c->mem = (uint8_t *)calloc(1, 2u * OFDM_MAX_ROWS * sizeof(uint32_t) + units * 130u + 3u * OFDM_MAX_W * OFDM_MAX_ROWS + 2u * OFDM_MAX_ROWS * OC_EDGES
                                  + 4u * OFDM_MAX_W * OFDM_MAX_ROWS + OFDM_MAX_ROWS + 64u);
    if (!c->mem) return -1;
    c->was = c->mem + (64u - ((uintptr_t)c->mem & 63u)) % 64u;
    c->drawn = (uint32_t *)(void *)(c->was + units * 128u);
    c->edge_pic = c->drawn + OFDM_MAX_ROWS;
    c->low = (uint8_t *)(c->edge_pic + OFDM_MAX_ROWS);
    c->age = c->low + 3u * OFDM_MAX_W * OFDM_MAX_ROWS;
    c->edges = c->age + 2u * units;
    c->was_uv = c->edges + 2u * OFDM_MAX_ROWS * OC_EDGES;
    c->row_age = c->was_uv + 4u * OFDM_MAX_W * OFDM_MAX_ROWS;
    c->pic = 1;
    return 0;
}

void ofdm_conceal_free(ofdm_conceal_t *c) {
    free(c->mem);
    memset(c, 0, sizeof *c);
}

void ofdm_conceal_begin(ofdm_conceal_t *c, const ofdm_mode_t *mode, int kind, uint64_t t_us) {
    const int fast = __atomic_load_n(&ofdm_conceal_fast, __ATOMIC_RELAXED);
    c->pic += c->mode == mode && c->kind == kind && c->fast == fast && t_us - c->t_us < OC_GAP_US ? 1u : 2u;     /* 2: nothing is of the picture before */
    if (c->pic < 4u) { c->pic = 4u; memset(c->drawn, 0, OFDM_MAX_ROWS * sizeof(uint32_t)); memset(c->edge_pic, 0, OFDM_MAX_ROWS * sizeof(uint32_t)); }
    c->mode = mode;
    c->kind = kind;
    c->fast = fast;
    c->grey_chroma = __atomic_load_n(&ofdm_conceal_grey, __ATOMIC_RELAXED);
    c->t_us = t_us;
    c->spare = OC_SPARE_MAX - OC_SPARE_ROW;
}
