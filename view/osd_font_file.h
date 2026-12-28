/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * osd_font_file — a font of the pilot's own, in the format of the HDZero goggles: a BMP of 24 bits a dot, 16 characters
 * a row and 32 rows (character 0 top left; 256 on are the second page), each 24x36 or 36x54, with or without a line of 6
 * dots between and around them. RGB 127,127,127 is clear. A font with any coloured character is drawn in its colours, all of it: its
 * white letters are white, not tinted by the picture behind. A font without colour leaves the picture's colour alone.
 *
 * Also read: the same sheet with 32 bits a dot, the fourth byte how solid the dot is (0 clear, 255 solid), for smooth edges
 * and soft shadows. HDZero's goggles do not take that one.
 *
 * And with 8 bits a dot and a table of up to 256 colours, a quarter of that size, or less run-length coded (RLE8). The fourth byte of a colour is how solid it
 * is; a table where that is 0 everywhere (as image programs write it) is a font with RGB 127,127,127 clear.
 *
 * The file is checked before anything of it is used, and refused as a whole. Pure C: the caller reads the file.
 */
#ifndef OFDM_OSD_FONT_FILE_H
#define OFDM_OSD_FONT_FILE_H
#include <stdio.h>
#include "osd_font.h"

#define OSD_FILE_MAX   (6u << 20)       /* the largest, 678x1926, is 3.9 MB */
#define OSD_NAME_MAX   64
#define OSD_FILE_CLEAR 2                /* so far from 127 is still clear: some fonts are not exact */
#define OSD_FILE_TINT  48               /* its strongest and weakest colour so far apart: a coloured dot */
#define OSD_FILE_DOTS  8                /* so many coloured dots: a coloured character */

static inline uint32_t osd_le(const uint8_t *b, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint32_t)b[i] << (8 * i);
    return v;
}

/* BMP's run-length coding of 8 bits a dot (RLE8), p[0..n), into out: h lines of stride bytes, the lowest first, all 0
 * before; a line holds w dots. 0, or -1: cut short, without its end, or dots outside the picture */
static inline int osd_rle8(const uint8_t *p, size_t n, uint8_t *out, size_t stride, uint32_t w, uint32_t h) {
    const uint8_t *const end = p + n;
    uint32_t x = 0, y = 0;                                  /* never past w and h */
    while (end - p >= 2) {
        const uint32_t k = p[0], v = p[1];
        p += 2;
        if (k) {                                            /* k dots of v */
            if (y >= h || k > w - x) return -1;
            memset(out + y * stride + x, (int)v, k);
            x += k;
        } else if (v == 0) {                                /* the next line */
            if (y >= h) return -1;
            x = 0; y++;
        } else if (v == 1) {                                /* the end */
            return 0;
        } else if (v == 2) {                                /* a jump right and up */
            if (end - p < 2 || p[0] > w - x || p[1] > h - y) return -1;
            x += p[0]; y += p[1]; p += 2;
        } else {                                            /* v dots as they are, then to an even count */
            if (y >= h || v > w - x || (size_t)(end - p) < v + (v & 1u)) return -1;
            memcpy(out + y * stride + x, p, v);
            x += v; p += v + (v & 1u);
        }
    }
    return -1;
}

/* The file b[0..n) as a source. 0, or -1 with why in words */
static inline int osd_bmp_parse(const uint8_t *b, size_t n, osd_src_t *s, const char **why) {
    static const char *const no_memory = "no memory";
    memset(s, 0, sizeof *s);
    *why = "not a BMP";
    if (n < 54 || n > OSD_FILE_MAX || b[0] != 'B' || b[1] != 'M' || osd_le(b + 14, 4) < 40) return -1;
    *why = "not a BMP of 8, 24 or 32 bits a dot without compression (8 may be run-length)";
    const uint32_t bits = osd_le(b + 28, 2), how = osd_le(b + 30, 4);
    const int rle = bits == 8 && how == 1;
    if (osd_le(b + 26, 2) != 1 || (bits != 8 && bits != 24 && bits != 32) || (how && !rle)) return -1;
    const size_t dot = bits / 8u;
    const uint32_t w = osd_le(b + 18, 4), h = osd_le(b + 22, 4), from = osd_le(b + 10, 4);  /* (top-down files: h is huge) */
    int rim = -1;
    for (int k = 0; k < 4 && rim < 0; k++) {
        const uint32_t gw = k & 1 ? 24 : 36, gh = k & 1 ? 36 : 54, line = k & 2 ? 6 : 0;
        if (w == 16 * gw + 17 * line && h == 32 * gh + 33 * line) { s->gw = (int)gw; s->gh = (int)gh; rim = (int)line; }
    }
    *why = "not 16 x 32 characters of 24x36 or 36x54 (384x1152, 576x1728, with lines 486x1350, 678x1926)";
    if (rim < 0) return -1;
    const size_t stride = (w * dot + 3u) & ~3u;
    *why = "cut short";
    if (from < 54 || from > n || (!rle && n - from < stride * h)) return -1;
    uint8_t table[256 * 4] = { 0 };         /* 8 bits a dot: blue, green, red, how solid; a number past its end is all 0 */
    int table_solid = 0;                    /* it says how solid its colours are */
    if (dot == 1) {
        const uint32_t head = osd_le(b + 14, 4), said = osd_le(b + 46, 4), colours = said ? said : 256u;
        *why = "its table of colours is cut short";
        if (colours > 256 || head > from - 14u || from - 14u - head < colours * 4u) return -1;
        memcpy(table, b + 14 + head, colours * 4u);
        for (int i = 0; i < 256; i++) table_solid |= table[4 * i + 3];
    }
    uint8_t *plain = NULL;                  /* run-length: the dots unpacked */
    if (rle) {
        plain = (uint8_t *)calloc(h, stride);
        if (!plain) { *why = no_memory; return -1; }
        *why = "cut short or not run-length as BMP has it";
        if (osd_rle8(b + from, n - from, plain, stride, w, h)) { free(plain); return -1; }
    }
    const uint8_t *const dots = plain ? plain : b + from;
    const size_t one = (size_t)(s->gw * s->gh);
    uint8_t *lum = (uint8_t *)malloc(OSD_CHARS * one), *ink = (uint8_t *)malloc(OSD_CHARS * one);
    if (!lum || !ink) { free(lum); free(ink); free(plain); *why = no_memory; return -1; }
    s->lum = lum; s->ink = ink;
    s->rgb = (uint8_t *)malloc(OSD_CHARS * one * 3u);                                  /* without it: grey */
    int coloured = 0;
    for (int v = 0; v < OSD_CHARS; v++) {
        const size_t x0 = (size_t)(rim + (v % 16) * (s->gw + rim)), y0 = (size_t)(rim + (v / 16) * (s->gh + rim));
        uint8_t *l = lum + (size_t)s->n * one, *k = ink + (size_t)s->n * one;
        uint8_t *c = s->rgb ? s->rgb + (size_t)s->n * one * 3u : NULL;
        uint8_t strong[36 * 54];                /* three quarters of each dot's strongest colour */
        int any = 0, tinted = 0;
        for (int y = 0; y < s->gh; y++) {
            const uint8_t *p = dots + (h - 1u - y0 - (size_t)y) * stride + dot * x0;    /* the lowest line comes first */
            for (int x = 0; x < s->gw; x++, p += dot, l++, k++) {
                const uint8_t *q = dot == 1 ? table + 4 * *p : p;                       /* blue, green, red, how solid */
                const int solid = dot == 4 || table_solid ? q[3]
                                  : abs(q[0] - 127) <= OSD_FILE_CLEAR && abs(q[1] - 127) <= OSD_FILE_CLEAR && abs(q[2] - 127) <= OSD_FILE_CLEAR ? 0 : 255;
                const int clear = !solid;
                const int grey = (29 * q[0] + 150 * q[1] + 77 * q[2] + 128) >> 8;
                const int hi = q[0] > q[1] ? q[0] > q[2] ? q[0] : q[2] : q[1] > q[2] ? q[1] : q[2];
                const int lo = q[0] < q[1] ? q[0] < q[2] ? q[0] : q[2] : q[1] < q[2] ? q[1] : q[2];
                tinted += solid >= 128 && hi - lo >= OSD_FILE_TINT;
                strong[y * s->gw + x] = (uint8_t)(3 * hi / 4 * solid / 255);
                *l = (uint8_t)((grey * solid + 127) / 255);                             /* white in it, times how solid */
                *k = (uint8_t)solid;
                if (c) { *c++ = q[2]; *c++ = q[1]; *c++ = q[0]; }                      /* a BMP has blue first */
                any |= !clear;
            }
        }
        /* without colour, never less than three quarters of its strongest one, or a red symbol would be nearly black */
        if (s->rgb && tinted >= OSD_FILE_DOTS) { s->colour[s->n] = 1; coloured++; }
        else
            for (size_t i = 0; i < one; i++)
                if (strong[i] > lum[(size_t)s->n * one + i]) lum[(size_t)s->n * one + i] = strong[i];
        s->at[v] = any ? (int16_t)s->n++ : (int16_t)-1;
    }
    free(plain);
    /* a background that is not the clear one would put a box round every character; a sheet of nothing shows nothing */
    *why = s->at[' '] >= 0 ? "the background is not RGB 127,127,127 (the space is not empty)" : s->at['0'] < 0 ? "there is no character 0" : NULL;
    if (*why) { osd_src_free(s); return -1; }
    uint8_t *less;                                              /* what the empty characters left over */
    if (!coloured) { free(s->rgb); s->rgb = NULL; }
    else memset(s->colour, 1, (size_t)s->n);                   /* the white ones too, or they take the picture's colour */
    if (s->rgb && (less = (uint8_t *)realloc(s->rgb, (size_t)s->n * one * 3u))) s->rgb = less;
    if ((less = (uint8_t *)realloc(s->lum, (size_t)s->n * one))) s->lum = less;
    if ((less = (uint8_t *)realloc(s->ink, (size_t)s->n * one))) s->ink = less;
    return 0;
}

/* The flight controller as the VTX names it (status bytes 1 to 4: "BTFL", "INAV", "ARDU", "QUIC", ...) as a number, 0: not
 * named. Only capitals and digits: it becomes part of a file's name */
static inline uint32_t osd_fc_of(const uint8_t *status, int have) {
    if (!have) return 0;
    for (int i = 1; i <= 4; i++) if (!((status[i] >= 'A' && status[i] <= 'Z') || (status[i] >= '0' && status[i] <= '9'))) return 0;
    return osd_le(status + 1, 4);
}
#define OSD_FC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
/* Does it use Betaflight's symbols, so that the built-in font has the right ones? (not named: as if) */
static inline int osd_fc_bf(uint32_t fc) {
    return !fc || fc == OSD_FC('B','T','F','L') || fc == OSD_FC('E','M','U','F') || fc == OSD_FC('Q','U','I','C');
}

/* A name in the fonts' folder: *.bmp, no path, nothing hidden (a Mac leaves "._" files) */
static inline int osd_font_name_ok(const char *s) {
    const size_t n = strlen(s);
    if (n < 5 || n >= OSD_NAME_MAX || s[0] == '.' || strpbrk(s, "/\\\r\n=")) return 0;
    const char *e = s + n - 4;
    return e[0] == '.' && (e[1] | 32) == 'b' && (e[2] | 32) == 'm' && (e[3] | 32) == 'p';
}

/* The files to try, in this order, as HDZero's goggles name them: the one asked for, <FC>_FHD_000.bmp, <FC>_000.bmp, and
 * font.bmp for any. EmuFlight's symbols are Betaflight's. Never another flight controller's: its symbols are others.
 * Returns how many */
#define OSD_FONT_TRIES 6
static inline int osd_font_names(uint32_t fc, const char *asked, char out[OSD_FONT_TRIES][OSD_NAME_MAX]) {
    int n = 0;
    if (asked && osd_font_name_ok(asked)) snprintf(out[n++], OSD_NAME_MAX, "%s", asked);
    for (int k = 0; k < 2 && fc; k++) {
        const char c[5] = { (char)fc, (char)(fc >> 8), (char)(fc >> 16), (char)(fc >> 24), 0 };
        snprintf(out[n++], OSD_NAME_MAX, "%s_FHD_000.bmp", c);
        snprintf(out[n++], OSD_NAME_MAX, "%s_000.bmp", c);
        if (fc != OSD_FC('E','M','U','F')) break;
        fc = OSD_FC('B','T','F','L');
    }
    snprintf(out[n++], OSD_NAME_MAX, "font.bmp");
    return n;
}
#endif /* OFDM_OSD_FONT_FILE_H */
