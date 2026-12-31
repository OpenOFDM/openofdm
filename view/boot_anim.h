/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The opening animation (assets/boot_NN.oob, made by tools/make_boot.py): drawn over a picture of the channel list, which
 * shows wherever the animation lets it through, and is all there is at the end. No screen in here: test/boot_anim_test.c.
 *
 * File: "OOB1", six u16 (w, h, frames, frames per second, step of luma, 0), then a frame each: u32 length (bit 31: added to the frame before,
 * modulo 256), zlib. A frame is four planes: luma w x h, cover w x h (0..85: 85 hides the list), U and V, w/2 x h/2, signed, step 2.
 * Luma and colour are already multiplied by the cover and without the pedestal, so a dot is 16 + luma + (list - 16) x (1 - cover). */
#ifndef OFDM_BOOT_ANIM_H
#define OFDM_BOOT_ANIM_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BA_W 1920                       /* what it is drawn on: twice the file's size */
#define BA_H 1080
#define BA_FW (BA_W / 2)
#define BA_FH (BA_H / 2)
#define BA_COVER 85
#define BA_LIST_BYTES (BA_W * BA_H * 3 / 2)     /* the list's picture: NV12 without padding */
#define BA_RAW (2 * BA_FW * BA_FH + 2 * (BA_FW / 2) * (BA_FH / 2))

/* The list as tg_ui drew it, 0xAARRGGBB: the same sums as tg_ui's own for its video plane */
static inline void ba_from_rgb(const uint32_t *px, uint8_t *out) {
    for (int y = 0; y < BA_H; y += 2)
        for (int x = 0; x < BA_W; x += 2) {
            int r = 0, g = 0, b = 0;
            for (int k = 0; k < 4; k++) {
                const uint32_t q = px[(size_t)(y + k / 2) * BA_W + (size_t)(x + k % 2)];
                const int qr = (q >> 16) & 255, qg = (q >> 8) & 255, qb = q & 255;
                out[(size_t)(y + k / 2) * BA_W + (size_t)(x + k % 2)] = (uint8_t)(16 + ((47 * qr + 157 * qg + 16 * qb + 128) >> 8));
                r += qr; g += qg; b += qb;
            }
            uint8_t *c = out + (size_t)BA_W * BA_H + (size_t)(y / 2) * BA_W + (size_t)x;
            r >>= 2; g >>= 2; b >>= 2;
            c[0] = (uint8_t)(128 + ((-26 * r - 87 * g + 112 * b + 128) >> 8));
            c[1] = (uint8_t)(128 + ((112 * r - 102 * g - 10 * b + 128) >> 8));
        }
}
#ifndef BA_LIST_ONLY                    /* (src/channels.c draws the list and has no use for the rest) */
#include "unpack.h"

typedef struct {
    uint8_t *file, *now, *raw;
    size_t size, at;
    int frames, fps, step, next;        /* next: the frame that ba_step() makes */
} boot_anim_t;

static inline unsigned ba_u16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }
static inline uint32_t ba_u32(const uint8_t *p) { return ba_u16(p) | (uint32_t)ba_u16(p + 2) << 16; }

static inline void ba_close(boot_anim_t *a) {
    free(a->file); free(a->now); free(a->raw);
    memset(a, 0, sizeof *a);
}

static inline uint8_t *ba_read(const char *path, size_t max, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *b = NULL;
    if (fseek(f, 0, SEEK_END) == 0) {
        const long n = ftell(f);
        rewind(f);
        if (n > 0 && (size_t)n <= max && (b = malloc((size_t)n)) != NULL && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
        *size = b ? (size_t)n : 0;
    }
    fclose(f);
    return b;
}

static inline int ba_open(boot_anim_t *a, const char *path) {
    memset(a, 0, sizeof *a);
    a->file = ba_read(path, 16u << 20, &a->size);
    if (!a->file || a->size < 16 || memcmp(a->file, "OOB1", 4) || ba_u16(a->file + 4) != BA_FW || ba_u16(a->file + 6) != BA_FH) { ba_close(a); return -1; }
    a->frames = (int)ba_u16(a->file + 8); a->fps = (int)ba_u16(a->file + 10); a->step = (int)ba_u16(a->file + 12);
    a->at = 16;
    a->now = calloc(1, BA_RAW); a->raw = malloc(BA_RAW);
    if (!a->now || !a->raw || a->frames < 1 || a->fps < 1 || a->step < 1 || a->step > 8) { ba_close(a); return -1; }
    return 0;
}

/* The next frame into a->now. 1: there it is, 0: that was the last, -1: the file is broken */
static inline int ba_step(boot_anim_t *a) {
    if (a->next >= a->frames) return 0;
    if (a->size - a->at < 4) return -1;
    const uint32_t v = ba_u32(a->file + a->at), n = v & 0x7fffffffu;
    if (n > a->size - a->at - 4) return -1;
    if (up_zlib(a->raw, BA_RAW, a->file + a->at + 4, n) < 0) return -1;
    if (v >> 31) for (int i = 0; i < BA_RAW; i++) a->now[i] = (uint8_t)(a->now[i] + a->raw[i]);
    else memcpy(a->now, a->raw, BA_RAW);
    a->at += 4 + n;
    a->next++;
    return 1;
}

/* One line of the file's plane at twice its size, between the lines a and b (b: a quarter of the way): sixteenths in, 16 x the value out */
static inline void ba_line(uint16_t *restrict to, const uint8_t *restrict a, const uint8_t *restrict b) {
    uint16_t m[BA_FW + 2];
    for (int x = 0; x < BA_FW; x++) m[x + 1] = (uint16_t)(3 * a[x] + b[x]);
    m[0] = m[1]; m[BA_FW + 1] = m[BA_FW];
    for (int x = 0; x < BA_FW; x++) {
        to[2 * x] = (uint16_t)(3 * m[x + 1] + m[x]);
        to[2 * x + 1] = (uint16_t)(3 * m[x + 1] + m[x + 2]);
    }
}

/* The frame in a->now over the list into an NV12 picture of BA_W x BA_H, its lines from..to (even). All in 16 bits, for the
 * goggles' small cores: how open a dot is counts to 256 */
static inline void ba_draw(const boot_anim_t *a, const uint8_t *list, uint8_t *restrict y, uint8_t *restrict uv, int stride, int from, int until) {
    const uint8_t *luma = a->now, *cover = luma + BA_FW * BA_FH, *u = cover + BA_FW * BA_FH, *v = u + (BA_FW / 2) * (BA_FH / 2);
    const uint16_t step = (uint16_t)a->step;
    uint16_t l[BA_W], c[BA_W];
    for (int r = from; r < until; r++) {
        const int m = r / 2, other = r & 1 ? (m + 1 < BA_FH ? m + 1 : m) : (m ? m - 1 : m);
        ba_line(l, luma + m * BA_FW, luma + other * BA_FW);
        ba_line(c, cover + m * BA_FW, cover + other * BA_FW);
        const uint8_t *restrict under = list + (size_t)r * BA_W;
        uint8_t *restrict to = y + (size_t)r * (size_t)stride;
        for (int x = 0; x < BA_W; x++) {
            uint16_t open = (uint16_t)((uint16_t)((16 * BA_COVER - c[x]) * 3 + 8) >> 4);       /* 0..255 */
            open = (uint16_t)(open + (open >> 7));
            const uint16_t below = (uint16_t)(under[x] > 16 ? under[x] - 16 : 0);
            const uint16_t s = (uint16_t)(16 + ((uint16_t)(l[x] * step + 8) >> 4) + ((uint16_t)(below * open + 128) >> 8));
            to[x] = (uint8_t)(s > 235 ? 235 : s);
        }
    }
    for (int r = from / 2; r < until / 2; r++) {
        const uint8_t *restrict cu = u + (r / 2) * (BA_FW / 2), *restrict cv = v + (r / 2) * (BA_FW / 2), *restrict cc = cover + r * BA_FW;
        const uint8_t *restrict under = list + (size_t)BA_W * BA_H + (size_t)r * BA_W;
        uint8_t *restrict to = uv + (size_t)r * (size_t)stride;
        for (int x = 0; x < BA_FW; x++) {
            int16_t open = (int16_t)((BA_COVER - cc[x]) * 3);
            open = (int16_t)(open + (open >> 7));
            const int pu = 128 + 2 * (int8_t)cu[x / 2] + (((under[2 * x] - 128) * open + 128) >> 8);
            const int pv = 128 + 2 * (int8_t)cv[x / 2] + (((under[2 * x + 1] - 128) * open + 128) >> 8);
            to[2 * x] = (uint8_t)(pu < 16 ? 16 : pu > 240 ? 240 : pu);
            to[2 * x + 1] = (uint8_t)(pv < 16 ? 16 : pv > 240 ? 240 : pv);
        }
    }
}

/* The list alone */
static inline void ba_list(const uint8_t *list, uint8_t *y, uint8_t *uv, int stride) {
    for (int r = 0; r < BA_H; r++) memcpy(y + (size_t)r * (size_t)stride, list + (size_t)r * BA_W, BA_W);
    for (int r = 0; r < BA_FH; r++) memcpy(uv + (size_t)r * (size_t)stride, list + (size_t)BA_W * BA_H + (size_t)r * BA_W, BA_W);
}

#endif
#endif
