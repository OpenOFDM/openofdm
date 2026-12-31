/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* hud_flown.h: the HUD between the screen and a lossless recording: what it shows into a record's block (cells_hud.h; hud.c,
 * the HUD's thread), and from there over a picture again (the player, the export, tools/cells.c). Drawn by the same code as on
 * the goggles, for 1920x1080, then scaled to the picture; kept until something on it changes. One thread draws, several may
 * lay it over a picture. */
#ifndef OFDM_HUD_FLOWN_H
#define OFDM_HUD_FLOWN_H
#include <stdlib.h>
#include "cells_hud.h"
#include "hud_canopy.h"
#include "hud_warn.h"

_Static_assert(BT_COUNT <= 16 && HC_ANTS == 4 && G3H_ANTS == 4, "cells_hud_t has room for them");

/* ---- into the block ---- */
static inline void cells_hud_of_blades(cells_hud_t *b, const hc_in_t *in) {
    b->hud_size = (uint8_t)in->size;
    b->locked = in->locked != 0; b->lost = in->lost != 0;
    b->armed = (int8_t)in->armed; b->rec = in->rec > 0;
    b->batt_pct = (int8_t)in->batt_pct; b->batt_charging = in->batt_charging != 0;
    b->freq = (uint16_t)in->freq; b->evm10 = in->evm10; b->signal_db = in->signal_db; b->turn = in->turn;
    b->cell_avg = in->cell_avg;
    if (in->t) {
        b->telem = 1; b->t_have = in->t->have;
        memcpy(b->t_v, in->t->v, sizeof in->t->v);
        memcpy(b->t_mode, in->t->mode, sizeof b->t_mode);
    }
    snprintf(b->channel, sizeof b->channel, "%s", in->channel ? in->channel : "");
    snprintf(b->tag, sizeof b->tag, "%s", in->tag ? in->tag : "");
    b->ants = (uint8_t)in->ants;
    for (int i = 0; i < in->ants && i < HC_ANTS; i++) {
        memcpy(b->ant[i].name, in->ant[i].name, sizeof b->ant[i].name);
        b->ant[i].bars = (uint8_t)in->ant[i].bars; b->ant[i].used = in->ant[i].used != 0;
    }
}
static inline void cells_hud_of_strip(cells_hud_t *b, const g3h_params_t *p) {
    b->strip.side = (uint8_t)p->side; b->strip.vpos = (uint8_t)p->vpos; b->strip.size = (uint8_t)p->size; b->strip.is_4_3 = p->is_4_3 != 0;
    b->strip.shown = (uint8_t)p->shown; b->strip.used = (uint8_t)p->used; b->strip.headband = (uint8_t)p->headband;
    b->strip.all = p->all != 0; b->strip.all_bars = (uint8_t)p->all_bars; b->strip.quality = (uint8_t)p->quality; b->strip.cvbs_ok = p->cvbs_ok != 0;
    for (int a = 0; a < G3H_ANTS; a++) b->strip.bars[a] = (uint8_t)p->bars[a];
    memcpy(b->strip.channel, p->channel, sizeof b->strip.channel);
    memcpy(b->strip.tag, p->tag, sizeof b->strip.tag);
    b->strip.sig_db = p->sig_db;
    b->batt_pct = (int8_t)p->batt_pct; b->batt_charging = p->batt_charging != 0;
}
static inline void cells_hud_of_pills(cells_hud_t *b, unsigned warn, int held_s, const char *toast) {
    b->warn = warn & ~(unsigned)WARN_SIGNAL; b->held_s = b->warn & WARN_HELD ? held_s : 0;
    snprintf(b->toast, sizeof b->toast, "%s", toast);
}

/* ---- and out of it ---- */
static inline void cells_hud_view(const cells_hud_t *b, const osd_look_t *look, hc_view_t *v) {
    osd_telem_t t = { .have = b->t_have & ((1u << BT_COUNT) - 1u) };
    memcpy(t.v, b->t_v, sizeof t.v);
    memcpy(t.mode, b->t_mode, sizeof t.mode);
    hc_in_t in = { .look = look, .size = b->hud_size, .t = b->telem ? &t : NULL, .cell_avg = b->cell_avg, .locked = b->locked, .lost = b->lost,
                   .evm10 = b->evm10, .signal_db = b->signal_db, .channel = b->channel, .tag = b->tag, .freq = b->freq, .ants = b->ants,
                   .batt_pct = b->batt_pct, .batt_charging = b->batt_charging, .armed = b->armed, .rec = b->rec, .turn = b->turn };
    for (int i = 0; i < b->ants; i++) {
        memcpy(in.ant[i].name, b->ant[i].name, sizeof in.ant[i].name);
        in.ant[i].bars = b->ant[i].bars; in.ant[i].used = b->ant[i].used;
    }
    hc_view(v, &in);
}
static inline void cells_hud_strip(const cells_hud_t *b, g3h_params_t *p) {
    memset(p, 0, sizeof *p);
    p->side = b->strip.side <= G3H_SIDE_CENTER ? b->strip.side : G3H_SIDE_OFF;
    p->vpos = b->strip.vpos <= G3H_VPOS_TOP ? b->strip.vpos : G3H_VPOS_BOTTOM;
    p->size = b->strip.size < G3H_SIZE_COUNT ? b->strip.size : G3H_SIZE_MEDIUM;
    p->is_4_3 = b->strip.is_4_3;
    p->shown = b->strip.shown & 15u; p->used = b->strip.used & 15u; p->headband = b->strip.headband & 3u;
    p->all = b->strip.all; p->all_bars = b->strip.all_bars; p->quality = b->strip.quality; p->cvbs_ok = b->strip.cvbs_ok;
    for (int a = 0; a < G3H_ANTS; a++) p->bars[a] = b->strip.bars[a];
    memcpy(p->channel, b->strip.channel, sizeof p->channel);
    memcpy(p->tag, b->strip.tag, sizeof p->tag);
    p->sig_db = b->strip.sig_db; p->batt_pct = b->batt_pct; p->batt_charging = b->batt_charging;
}

/* ---- over a picture ---- */
#define FLOWN_PILLS ((unsigned)(WARN_HELD | WARN_LOST | WARN_RANGE | WARN_RANGE_BAD | WARN_NO_REC | WARN_DJI_STOPPED | WARN_NO_CARD | WARN_FULL | WARN_NEARLY_FULL | WARN_BATTERY))
enum { FLOWN_FULL_601, FLOWN_TV_601, FLOWN_TV_709 };            /* the picture's colours */
/* A piece of the HUD at the picture's size: in place of each luma or chroma sample v comes add + v * keep / 256 */
typedef struct { int on, x, y, w, h; size_t room; uint8_t *add, *add_uv; uint16_t *keep, *keep_uv; } flown_part_t;
typedef struct { int blades, held_s; unsigned warn; char toast[48]; g3h_params_t strip; } flown_card_t;      /* zeroed whole first */
typedef struct {
    int w, h, colours;
    hc_view_t view;                     /* as it is in part[0], [1] */
    flown_card_t card;                  /* as it is in part[2]: the strip and the warnings */
    int have[3];
    flown_part_t part[3];
    uint32_t *px;                       /* HC_W x HC_CARD_H */
    g3h_cache_t *strip;
    unsigned drawn;                     /* parts made so far, for the tests */
} flown_t;                              /* zeroed at first */

static inline void flown_free(flown_t *f) {
    for (int i = 0; i < 3; i++) free(f->part[i].keep);
    free(f->px); free(f->strip);
    memset(f, 0, sizeof *f);
}

/* The dots px (premultiplied, sw x sh, the first at sx, sy of 1920x1080) as part k: each of the picture's dots the mean of
 * what it covers. 0: no memory */
static inline int flown_make(flown_t *f, int k, const uint32_t *px, int stride, int sx, int sy, int sw, int sh) {
    flown_part_t *const p = &f->part[k];
    const float fx = (float)HC_W / (float)f->w, fy = (float)HC_H / (float)f->h;
    int x0 = sx * f->w / HC_W & ~1, y0 = sy * f->h / HC_H & ~1, x1 = ((sx + sw) * f->w + HC_W - 1) / HC_W, y1 = ((sy + sh) * f->h + HC_H - 1) / HC_H;
    x1 = (x1 + 1) & ~1; y1 = (y1 + 1) & ~1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > f->w) x1 = f->w;
    if (y1 > f->h) y1 = f->h;
    p->on = 0;
    if (x1 <= x0 || y1 <= y0) return 1;
    p->x = x0; p->y = y0; p->w = x1 - x0; p->h = y1 - y0;
    const size_t w = (size_t)p->w, n = w * (size_t)p->h, room = n + n / 2;
    if (room > p->room) {
        free(p->keep);
        p->room = 0;
        if (!(p->keep = malloc(room * 3u))) return 0;
        p->room = room;
    }
    p->keep_uv = p->keep + n; p->add = (uint8_t *)(p->keep + room); p->add_uv = p->add + n;
    float *const line = malloc(w * 8u * sizeof *line);          /* b, g, r, a of two lines, for the chroma */
    if (!line) return 0;
    const int tv = f->colours != FLOWN_FULL_601, hd = f->colours == FLOWN_TV_709;
    const float kr = hd ? 0.2126f : 0.299f, kb = hd ? 0.0722f : 0.114f, black = tv ? 16.0f / 255.0f : 0.0f;
    const float ky = tv ? 219.0f / 255.0f : 1.0f, kc = (tv ? 224.0f / 255.0f : 1.0f) * 0.5f, mid = 128.0f / 255.0f;
    for (int y = 0; y < p->h; y++) {
        float *const l = line + (size_t)(y & 1) * w * 4u;
        const float a0 = (float)(y0 + y) * fy - (float)sy, a1 = a0 + fy;
        memset(l, 0, w * 4u * sizeof *l);
        for (int j = a0 > 0.0f ? (int)a0 : 0; j < sh && (float)j < a1 - 1e-3f; j++) {
            const float wy = (a1 < (float)(j + 1) ? a1 : (float)(j + 1)) - (a0 > (float)j ? a0 : (float)j);
            if (wy <= 1e-3f) continue;
            const uint32_t *const s = px + (size_t)j * (size_t)stride;
            for (int x = 0; x < p->w; x++) {
                const float b0 = (float)(x0 + x) * fx - (float)sx, b1 = b0 + fx;
                for (int i = b0 > 0.0f ? (int)b0 : 0; i < sw && (float)i < b1 - 1e-3f; i++) {
                    if (!s[i]) continue;
                    const float q = wy * ((b1 < (float)(i + 1) ? b1 : (float)(i + 1)) - (b0 > (float)i ? b0 : (float)i)) / (fx * fy);
                    for (int c = 0; c < 4; c++) l[x * 4 + c] += q * (float)(s[i] >> (8 * c) & 255u);
                }
            }
        }
        for (int x = 0; x < p->w; x++) {
            const float *const d = l + x * 4, v = black * d[3] + ky * (kr * d[2] + (1.0f - kr - kb) * d[1] + kb * d[0]);
            p->add[(size_t)y * w + (size_t)x] = (uint8_t)(v + 0.5f);
            p->keep[(size_t)y * w + (size_t)x] = (uint16_t)(256.0f - d[3] * (256.0f / 255.0f) + 0.5f);
        }
        if (!(y & 1)) continue;
        for (int x = 0; x + 1 < p->w; x += 2) {
            float q[4];
            for (int c = 0; c < 4; c++) q[c] = (line[x * 4 + c] + line[x * 4 + 4 + c] + line[(w + (size_t)x) * 4u + (size_t)c] + line[(w + (size_t)x) * 4u + 4u + (size_t)c]) * 0.25f;
            const float v = kr * q[2] + (1.0f - kr - kb) * q[1] + kb * q[0];
            const size_t at = (size_t)(y / 2) * w + (size_t)x;
            p->add_uv[at] = (uint8_t)(mid * q[3] + kc * (q[0] - v) / (1.0f - kb) + 0.5f);
            p->add_uv[at + 1] = (uint8_t)(mid * q[3] + kc * (q[2] - v) / (1.0f - kr) + 0.5f);
            p->keep_uv[at] = p->keep_uv[at + 1] = (uint16_t)(256.0f - q[3] * (256.0f / 255.0f) + 0.5f);
        }
    }
    free(line);
    p->on = 1;
    f->drawn++;
    return 1;
}

/* The HUD of block b for a picture that fills a w x h screen; look: osd.conf's of the block. 1: flown_rows() has something */
static inline int flown_begin(flown_t *f, const cells_hud_t *b, const osd_look_t *look, int w, int h, int colours) {
    const int blades = b->shown == CELLS_HUD_BLADES && OSD_BLADES(look->layout);
    if (f->w != w || f->h != h || f->colours != colours) {
        memset(f->have, 0, sizeof f->have);
        f->w = w; f->h = h; f->colours = colours;
    }
    if (b->shown == CELLS_HUD_NONE || (!f->px && !(f->px = calloc((size_t)HC_W * HC_CARD_H, 4u))) || (!f->strip && !(f->strip = calloc(1, sizeof *f->strip)))) {
        for (int i = 0; i < 3; i++) f->part[i].on = f->have[i] = 0;
        return 0;
    }
    if (blades) {
        static hc_view_t v;             /* (compared whole) */
        cells_hud_view(b, look, &v);
        const int same = v.layout == f->view.layout && v.colour == f->view.colour && v.scale == f->view.scale;
        const int ch = hc_card_h(v.layout, v.scale), cw = hc_side_w(v.scale);
        for (int s = 0; s < 2; s++) {
            if (f->have[s] && same && !memcmp(&v.side[s], &f->view.side[s], sizeof v.side[s])) continue;
            hc_draw(f->px, ch, &v, s);
            const int x = s ? HC_W - cw : 0;
            f->have[s] = flown_make(f, s, f->px + x, HC_W, x, HC_H - ch, cw, ch);
        }
        f->view = v;
    } else f->part[0].on = f->part[1].on = f->have[0] = f->have[1] = 0;
    static flown_card_t c;
    memset(&c, 0, sizeof c);
    c.blades = blades; c.warn = b->warn & FLOWN_PILLS; c.held_s = b->held_s;
    memcpy(c.toast, b->toast, sizeof c.toast);
    if (!blades) cells_hud_strip(b, &c.strip);
    if (!f->have[2] || memcmp(&c, &f->card, sizeof c)) {
        g3h_update_cache(f->strip, &c.strip);
        const hud_card_t k = warn_card_draw_held(f->strip, c.warn, c.toast, NULL, c.held_s);
        f->part[2].on = 0; f->have[2] = 1;
        /* under a layout the warnings are between the blades, at the bottom (hud.c, canopy_show) */
        if (k.valid) f->have[2] = flown_make(f, 2, k.px, k.w, blades ? (HC_W - k.w) / 2 : k.x, blades ? HC_H - 16 - k.h : k.y, k.w, k.h);
        f->card = c;
    }
    return f->part[0].on || f->part[1].on || f->part[2].on;
}

static inline void flown_mix(uint8_t *restrict d, const uint8_t *restrict add, const uint16_t *restrict keep, int n) {
    for (int i = 0; i < n; i++) {
        const unsigned v = add[i] + ((unsigned)d[i] * keep[i] + 128u) / 256u;
        d[i] = (uint8_t)(v > 255u ? 255u : v);
    }
}
/* The lines top..top+n (even) of the picture, y = the first of them, uv = their chroma. Any thread */
static inline void flown_rows(const flown_t *f, uint8_t *y, uint8_t *uv, int stride, int top, int n) {
    for (int i = 0; i < 3; i++) {
        const flown_part_t *const p = &f->part[i];
        if (!p->on) continue;
        for (int l = top > p->y ? top : p->y; l < top + n && l < p->y + p->h; l++) {
            const size_t at = (size_t)(l - p->y) * (size_t)p->w;
            flown_mix(y + (size_t)(l - top) * (size_t)stride + p->x, p->add + at, p->keep + at, p->w);
            if (l & 1) continue;
            const size_t c = (size_t)((l - p->y) / 2) * (size_t)p->w;
            flown_mix(uv + (size_t)((l - top) / 2) * (size_t)stride + p->x, p->add_uv + c, p->keep_uv + c, p->w);
        }
    }
}
#endif /* OFDM_HUD_FLOWN_H */
