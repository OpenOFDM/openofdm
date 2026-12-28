/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * osd_font — the flight controller's OSD with a font of pictures: letters and its symbols, battery, arrows, link quality,
 * horizon, cross hairs. Each fills its cell, as symbols made of several cells need it.
 *
 * A source (osd_src_t) is Betaflight's own font, built in (osd_font_bf.h), or a file of the pilot's (osd_font_file.h).
 * A sheet (osd_sheet_t) is a source smoothed to one size of cell: for every dot "what stays of the picture" and "what is
 * added", so drawing is one multiplication and one addition a dot. Sheets are made by a thread of their own (osd_skin.c)
 * and never change once the picture's thread has them. Pure C, no I/O.
 */
#ifndef OFDM_OSD_FONT_H
#define OFDM_OSD_FONT_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include "osd_font_bf.h"
#include "osd_fonts.h"

#define OSD_CHARS 512                   /* two pages of 256: the data link has 9 bits a character */
#define OSD_CELL_W 64                   /* the largest cell: 1920x1080 in 50x18 is 38x60 */
#define OSD_CELL_H 96

typedef struct {
    int gw, gh;                         /* a character's dots */
    int two_tone;                       /* only black, white and clear: the edges are sharpened when it is enlarged */
    int n;                              /* characters with anything to see */
    int16_t at[OSD_CHARS];              /* which of the n, -1: nothing to see */
    uint8_t *lum, *ink;                 /* n * gw * gh each: white in it (0..255, times ink), and how much it covers */
    uint8_t *rgb;                       /* n * gw * gh * 3, or NULL: a font without colour */
    uint8_t colour[OSD_CHARS];          /* by number of the n: it has colour of its own */
} osd_src_t;

typedef struct {
    int cw, ch;                         /* the cell this is for */
    int n;
    int16_t at[OSD_CHARS];
    uint8_t from[OSD_CHARS], to[OSD_CHARS];     /* by number of the n: the lines from..to-1 have something in them */
    uint8_t *px;                        /* n * (cw * ch of "stays", then cw * ch of "added") */
    uint16_t *uv;                       /* for the coloured characters, cw * ch each: Cb | Cr << 8 of the 2 x 2 dots from
                                           here on, 0: the picture keeps its colour. NULL: none is coloured */
    int16_t uv_at[OSD_CHARS];           /* by number of the n, -1: not coloured */
} osd_sheet_t;

static inline void osd_src_free(osd_src_t *s) { free(s->lum); free(s->ink); free(s->rgb); memset(s, 0, sizeof *s); }
static inline void osd_sheet_free(osd_sheet_t *s) { free(s->px); free(s->uv); memset(s, 0, sizeof *s); }

static inline int osd_font_dot(int f, int c, int x, int y) {       /* 0 black, 2 white, 1 and 3 clear */
    return OSD_FONT_BF[f][c][(y * 12 + x) >> 2] >> (6 - 2 * (x & 3)) & 3;
}

/* Betaflight's font for the setting chars (its first one where that is none of them). It has one page: of the second (256..511) it knows nothing, and the character of the same number on
 * the first is another symbol. text_only: for a flight controller whose symbols are others (INAV, ArduPilot), only what
 * is the same everywhere, ' ' to '_'. 0, or -1 without memory */
static inline int osd_src_builtin(osd_src_t *s, int chars, int text_only) {
    const int f = chars > OSD_FONT_ALL && chars < OSD_FONT_FILE ? chars - OSD_FONT_ALL : 0;
    memset(s, 0, sizeof *s);
    s->gw = 12; s->gh = 18; s->two_tone = 1;
    for (int v = 0; v < OSD_CHARS; v++) s->at[v] = -1;
    s->lum = (uint8_t *)malloc(256u * 216u);
    s->ink = (uint8_t *)malloc(256u * 216u);
    if (!s->lum || !s->ink) { osd_src_free(s); return -1; }
    for (int v = 0; v < 256; v++) {
        if (text_only && (v < ' ' || v > '_')) continue;
        uint8_t *l = s->lum + s->n * 216, *k = s->ink + s->n * 216;
        int any = 0;
        for (int i = 0; i < 216; i++) {
            const int d = osd_font_dot(f, v, i % 12, i / 12);
            l[i] = d == 2 ? 255 : 0;
            k[i] = d == 2 || d == 0 ? 255 : 0;
            any |= k[i];
        }
        if (any) s->at[v] = (int16_t)s->n++;
    }
    return 0;
}

static inline float osd_font_edge(float v, float k) {
    v = (v - 0.5f) * k + 0.5f;
    return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

/* One character of the source in cw x ch dots, white as luma; outline 0: without what is dark in it */
static inline void osd_glyph_make(const osd_src_t *s, int i, int cw, int ch, int luma, int outline, uint8_t *stay, uint8_t *add) {
    const float sx = (float)s->gw / (float)cw, sy = (float)s->gh / (float)ch;
    const float k = s->two_tone && sx < 1.0f ? 0.7f / sx : 1.0f;    /* an edge about 1.4 dots wide */
    const int many = sx > 1.0f || sy > 1.0f ? 3 : 1;                /* made smaller: 3 x 3 looks a dot, or thin lines go */
    const uint8_t *lum = s->lum + (size_t)i * (size_t)(s->gw * s->gh), *ink = s->ink + (size_t)i * (size_t)(s->gw * s->gh);
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            float white = 0.0f, cover = 0.0f;
            for (int m = 0; m < many * many; m++) {
                const float u = ((float)x + ((float)(m % many) + 0.5f) / (float)many) * sx - 0.5f;
                const float v = ((float)y + ((float)(m / many) + 0.5f) / (float)many) * sy - 0.5f;
                const int x0 = (int)(u + 1.0f) - 1, y0 = (int)(v + 1.0f) - 1;
                const float fx = u - (float)x0, fy = v - (float)y0;
                for (int q = 0; q < 4; q++) {
                    int px = x0 + (q & 1), py = y0 + (q >> 1);
                    px = px < 0 ? 0 : px >= s->gw ? s->gw - 1 : px; /* the cell's rim goes on: the next cell's character joins */
                    py = py < 0 ? 0 : py >= s->gh ? s->gh - 1 : py;
                    const float part = (q & 1 ? fx : 1.0f - fx) * (q >> 1 ? fy : 1.0f - fy);
                    white += part * (float)lum[py * s->gw + px];
                    cover += part * (float)ink[py * s->gw + px];
                }
            }
            white = osd_font_edge(white / (255.0f * (float)(many * many)), k);
            cover = osd_font_edge(cover / (255.0f * (float)(many * many)), k);
            if (!outline) {                     /* (a coloured or grey symbol, a third as bright as white or more, stays whole) */
                const float part = s->two_tone || cover <= 0.0f ? 0.0f : 3.0f * white / cover;
                cover = part < 1.0f ? cover * part : cover;
            }
            if (cover < white) cover = white;
            stay[y * cw + x] = (uint8_t)(255.0f * (1.0f - cover) + 0.5f);
            add[y * cw + x] = (uint8_t)((float)luma * white + 16.0f * (cover - white) + 0.5f);
        }
    }
}

/* The colour of one character in cw x ch dots, its saturation as bright as the letters are (luma); BT.601 limited, as
 * ofdm_hud.h's colours. 0, or -1 without memory */
static inline int osd_glyph_colour(const osd_src_t *s, int i, int cw, int ch, int luma, uint16_t *out) {
    float *const t = (float *)malloc((size_t)cw * (size_t)ch * 4u * sizeof *t);    /* R, G, B times ink, and ink */
    if (!t) return -1;
    const float sx = (float)s->gw / (float)cw, sy = (float)s->gh / (float)ch;
    const size_t first = (size_t)i * (size_t)(s->gw * s->gh);
    const uint8_t *const rgb = s->rgb + 3u * first, *const ink = s->ink + first;
    for (int y = 0; y < ch; y++)
        for (int x = 0; x < cw; x++) {
            float *const d = t + 4 * (y * cw + x);
            const float u = ((float)x + 0.5f) * sx - 0.5f, v = ((float)y + 0.5f) * sy - 0.5f;
            const int x0 = (int)(u + 1.0f) - 1, y0 = (int)(v + 1.0f) - 1;
            const float fx = u - (float)x0, fy = v - (float)y0;
            d[0] = d[1] = d[2] = d[3] = 0.0f;
            for (int q = 0; q < 4; q++) {
                int px = x0 + (q & 1), py = y0 + (q >> 1);
                px = px < 0 ? 0 : px >= s->gw ? s->gw - 1 : px;
                py = py < 0 ? 0 : py >= s->gh ? s->gh - 1 : py;
                const int at = py * s->gw + px;
                const float part = (q & 1 ? fx : 1.0f - fx) * (q >> 1 ? fy : 1.0f - fy) * (float)ink[at] / 255.0f;
                d[0] += part * (float)rgb[3 * at]; d[1] += part * (float)rgb[3 * at + 1]; d[2] += part * (float)rgb[3 * at + 2];
                d[3] += part;
            }
        }
    const float full = (float)(luma - 16) / 219.0f / 255.0f;
    for (int y = 0; y < ch; y++)
        for (int x = 0; x < cw; x++) {
            float c[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            for (int q = 0; q < 4; q++) {
                const int px = x + (q & 1) < cw ? x + (q & 1) : x, py = y + (q >> 1) < ch ? y + (q >> 1) : y;
                for (int k = 0; k < 4; k++) c[k] += t[4 * (py * cw + px) + k];
            }
            uint16_t v = 0;
            if (c[3] >= 2.4f) {                                     /* solid enough: a soft shadow keeps the picture's colour */
                const float r = c[0] / c[3] * full, g = c[1] / c[3] * full, b = c[2] / c[3] * full;
                const int cb = (int)(128.5f - 37.797f * r - 74.203f * g + 112.0f * b);
                const int cr = (int)(128.5f + 112.0f * r - 93.786f * g - 18.214f * b);
                v = (uint16_t)(cb | cr << 8);
            }
            out[y * cw + x] = v;
        }
    free(t);
    return 0;
}

/* All of a source for cells of cw x ch; 0, or -1 (no memory, a size there is not) */
static inline int osd_sheet_make(osd_sheet_t *t, const osd_src_t *s, int cw, int ch, int luma, int outline) {
    memset(t, 0, sizeof *t);
    if (cw < 1 || ch < 1 || cw > OSD_CELL_W || ch > OSD_CELL_H || !s->lum) return -1;
    const size_t one = (size_t)cw * (size_t)ch;
    if (!(t->px = (uint8_t *)malloc((size_t)(s->n ? s->n : 1) * one * 2u))) return -1;
    t->cw = cw; t->ch = ch; t->n = s->n;
    memcpy(t->at, s->at, sizeof t->at);
    for (int i = 0; i < s->n; i++) {
        const uint8_t *stay = t->px + (size_t)i * one * 2u;
        osd_glyph_make(s, i, cw, ch, luma, outline, t->px + (size_t)i * one * 2u, t->px + (size_t)i * one * 2u + one);
        int from = ch, to = 0;
        for (int k = 0; k < cw * ch; k++) if (stay[k] != 255) { if (k / cw < from) from = k / cw; to = k / cw + 1; }
        t->from[i] = (uint8_t)from; t->to[i] = (uint8_t)to;
    }
    int coloured = 0;
    for (int i = 0; i < OSD_CHARS; i++) t->uv_at[i] = (int16_t)(s->rgb && i < s->n && s->colour[i] ? coloured++ : -1);
    if (coloured && !(t->uv = (uint16_t *)malloc((size_t)coloured * one * sizeof *t->uv))) coloured = 0;  /* grey then */
    for (int i = 0; coloured && i < s->n; i++)
        if (t->uv_at[i] >= 0 && osd_glyph_colour(s, i, cw, ch, luma, t->uv + (size_t)t->uv_at[i] * one) < 0) t->uv_at[i] = -1;
    return 0;
}

/* Is there anything to see of character v? */
static inline int osd_sheet_shows(const osd_sheet_t *t, uint16_t v) { return v < OSD_CHARS && t->px && t->at[v] >= 0; }

/* Character v into the cell at x0, y0 (which may begin above the rows y[0..n) ) of a picture w wide. Any thread */
static inline void osd_sheet_draw(const osd_sheet_t *t, uint8_t *y, int w, int n, int stride, int x0, int y0, uint16_t v) {
    if (!osd_sheet_shows(t, v) || x0 < 0 || x0 + t->cw > w) return;
    const int cw = t->cw, ch = t->ch;
    const int i = t->at[v], from = t->from[i], to = t->to[i];
    const uint8_t *const g = t->px + (size_t)i * (size_t)cw * (size_t)ch * 2u;
    for (int r = y0 + from < 0 ? -y0 : from; r < to && y0 + r < n; r++) {
        uint8_t *restrict d = y + (long)(y0 + r) * stride + x0;
        const uint8_t *restrict s = g + (long)r * cw, *restrict a = g + (long)(ch + r) * cw;
        int x = 0;                      /* by hand: left to itself the compiler takes 64 at a time, more than a cell has */
#if defined(__aarch64__)
        const uint16x8_t up = vdupq_n_u16(255);
        const int last = cw - 8;        /* the last 8 as they were: what is left over at the end overlaps the 8 before */
        const uint8x8_t end = last >= 0 ? vld1_u8(d + last) : vdup_n_u8(0);
        for (; x + 16 <= cw; x += 16) {
            const uint8x16_t p = vld1q_u8(d + x), q = vld1q_u8(s + x);
            const uint8x8_t lo = vaddhn_u16(vmull_u8(vget_low_u8(p), vget_low_u8(q)), up);
            vst1q_u8(d + x, vaddq_u8(vaddhn_high_u16(lo, vmull_high_u8(p, q), up), vld1q_u8(a + x)));
        }
        for (; x + 8 <= cw; x += 8)
            vst1_u8(d + x, vadd_u8(vaddhn_u16(vmull_u8(vld1_u8(d + x), vld1_u8(s + x)), up), vld1_u8(a + x)));
        if (x < cw && last >= 0) {
            vst1_u8(d + last, vadd_u8(vaddhn_u16(vmull_u8(end, vld1_u8(s + last)), up), vld1_u8(a + last)));
            x = cw;
        }
#endif
        for (; x < cw; x++) d[x] = (uint8_t)(((uint16_t)(d[x] * s[x]) + 255u) >> 8) + a[x];
    }
}

/* The colour of character v into NV12's chroma, where osd_sheet_draw() put it: uv[0] is the chroma of the picture's first
 * two lines of y[0..n) there (which begin at an even line). Only written, never read: the screen's memory is slow to read */
static inline void osd_sheet_colour(const osd_sheet_t *t, uint8_t *uv, int w, int n, int stride, int x0, int y0, uint16_t v) {
    if (!t->uv || !osd_sheet_shows(t, v) || x0 < 0 || x0 + t->cw > w) return;
    const int cw = t->cw, ch = t->ch, at = t->uv_at[t->at[v]];
    if (at < 0) return;
    const uint16_t *const g = t->uv + (size_t)at * (size_t)cw * (size_t)ch;
    const int first = y0 > 0 ? y0 / 2 : 0;
    for (int l = first; 2 * l < y0 + ch && 2 * l < n; l++) {
        const uint16_t *const s = g + (size_t)(2 * l > y0 ? 2 * l - y0 : 0) * (size_t)cw;
        uint8_t *const d = uv + (long)l * stride;
        for (int c = x0 / 2; 2 * c < x0 + cw; c++) {
            const uint16_t p = s[2 * c > x0 ? 2 * c - x0 : 0];
            if (p) { d[2 * c] = (uint8_t)p; d[2 * c + 1] = (uint8_t)(p >> 8); }
        }
    }
}
#endif /* OFDM_OSD_FONT_H */
