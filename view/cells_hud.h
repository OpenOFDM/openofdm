/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* cells_hud.h: the screen a picture was flown with, as a block of its record in a lossless recording (.cells): how the flight
 * controller's OSD was drawn (osd.conf's text, the characters) and what the HUD over it showed. The player, the export and
 * tools/cells.c draw that (hud_flown.h), not what the settings say today.
 *
 * It lies right behind the record's head, before the OSD: osd_at and cells_at step over it, so a reader that does not know it
 * finds all as before. Older recordings have none, and one that is of another version, cut short or damaged is as if it were
 * not there. Little-endian, every field of a fixed width and in its natural place; the text comes last and only as long as
 * it is. */
#ifndef OFDM_CELLS_HUD_H
#define OFDM_CELLS_HUD_H
#include "cells_file.h"

#define CELLS_HUD_MAGIC   0x4455484fu    /* "OHUD" */
#define CELLS_HUD_VERSION 1
#define CELLS_HUD_TEXT    1536
enum { CELLS_HUD_NONE, CELLS_HUD_STRIP, CELLS_HUD_BLADES, CELLS_HUD_KINDS };    /* over the picture: nothing; the strip and
                                          * the warnings (hud_warn.h's card); a layout of hud_canopy.h */
typedef struct {
    uint32_t magic;
    uint16_t version, size;              /* of the block, with the text; a multiple of 4 */
    uint32_t sum;                        /* of all behind this word (cells_hud_sum) */
    uint32_t fc;                         /* the flight controller's four letters (osd_font_file.h osd_fc_of), 0: not told */
    uint8_t  shown;                      /* CELLS_HUD_* */
    uint8_t  osd, osd_font, sign;        /* 1: the OSD was in the picture; OSD_FONT_*; 1: without the record switch's sign */
    uint8_t  hud_size, telem, locked, lost;     /* telem 1: t_* are known and fresh */
    int8_t   armed, rec, batt_pct;       /* armed, batt_pct -1: not known */
    uint8_t  batt_charging, ants, pad;
    uint16_t freq;                       /* MHz, 0: not known */
    int32_t  evm10, signal_db;           /* 1000 (HC_EVM_NONE); below -900: not known */
    uint32_t turn;
    uint32_t t_have;                     /* osd_telem_t */
    float    t_v[16], cell_avg;
    char     t_mode[8], channel[8], tag[8];
    struct { char name[4]; uint8_t bars, used, pad[2]; } ant[4];
    struct {                             /* g3h_params_t */
        uint8_t  side, vpos, size, is_4_3, shown, used, headband, all, all_bars, quality, cvbs_ok, bars[4];
        char     channel[3], tag[8], pad[2];
        int32_t  sig_db;
    } strip;
    uint32_t warn;                       /* WARN_* */
    int32_t  held_s;
    char     toast[48];
    uint32_t text_n;                     /* without the 0 behind it */
    char     text[CELLS_HUD_TEXT];       /* osd.conf */
} cells_hud_t;
#define CELLS_HUD_FIXED offsetof(cells_hud_t, text)
_Static_assert(offsetof(cells_hud_t, t_v) == 48 && offsetof(cells_hud_t, ant) == 140 && offsetof(cells_hud_t, strip) == 172 &&
               CELLS_HUD_FIXED == 264 && sizeof(cells_hud_t) <= CELLS_HUD_MAX, "cells_hud_t");

static inline uint32_t cells_hud_sum(const cells_hud_t *b) {
    const uint8_t *p = (const uint8_t *)b;
    uint32_t s = 2166136261u;
    for (size_t i = offsetof(cells_hud_t, fc); i < b->size; i++) s = (s ^ p[i]) * 16777619u;
    return s;
}
/* Its head, when all else is in it. A text too long for it: 0, and there is no block (size 0) */
static inline int cells_hud_seal(cells_hud_t *b, const char *text) {
    const size_t n = strlen(text);
    b->size = 0;
    if (n >= CELLS_HUD_TEXT) return 0;
    memset(b->text, 0, sizeof b->text);
    memcpy(b->text, text, n);
    b->text_n = (uint32_t)n;
    b->magic = CELLS_HUD_MAGIC; b->version = CELLS_HUD_VERSION;
    b->size = (uint16_t)((CELLS_HUD_FIXED + n + 1u + 3u) & ~(size_t)3u);
    b->sum = cells_hud_sum(b);
    return 1;
}
static inline int cells_hud_number(float v) {      /* not infinite nor beyond what an int holds (-ffast-math has no isfinite) */
    uint32_t u;
    memcpy(&u, &v, 4);
    return (u >> 23 & 255u) < 127u + 30u;
}
/* A record's block (the record is whole: cells_head_ok, h->size bytes) into b; 0: it has none that can be read */
static inline int cells_hud(const cells_rec_t *h, cells_hud_t *b) {
    const uint8_t *const p = (const uint8_t *)h + sizeof *h;
    size_t room = h->osd_at && h->osd_at < h->cells_at ? h->osd_at : h->cells_at;      /* what is behind it */
    if (room > h->size) room = h->size;
    room = room > sizeof *h ? room - sizeof *h : 0u;
    memset(b, 0, sizeof *b);
    if (room <= CELLS_HUD_FIXED) return 0;
    memcpy(b, p, CELLS_HUD_FIXED);
    const int ok = b->magic == CELLS_HUD_MAGIC && b->version == CELLS_HUD_VERSION && b->size <= room && b->size <= sizeof *b &&
                   b->size > CELLS_HUD_FIXED && b->text_n < b->size - CELLS_HUD_FIXED;
    if (ok) memcpy(b, p, b->size);
    if (!ok || cells_hud_sum(b) != b->sum) { memset(b, 0, sizeof *b); return 0; }
    /* the sum is right, the values may still be anybody's */
    b->text[b->text_n] = 0;
    b->t_mode[7] = b->channel[7] = b->tag[7] = b->strip.channel[2] = b->strip.tag[7] = b->toast[sizeof b->toast - 1] = 0;
    for (int i = 0; i < 16; i++) if (!cells_hud_number(b->t_v[i])) { b->t_v[i] = 0.0f; b->t_have &= ~(1u << i); }
    if (!cells_hud_number(b->cell_avg)) b->cell_avg = 0.0f;
    if (b->batt_pct < -1 || b->batt_pct > 100) b->batt_pct = -1;
    if (b->ants > 4) b->ants = 4;
    for (int i = 0; i < 4; i++) {
        b->ant[i].name[3] = 0;
        if (b->ant[i].bars > 4) b->ant[i].bars = 4;
        if (b->strip.bars[i] > 4) b->strip.bars[i] = 4;
    }
    if (b->strip.all_bars > 4) b->strip.all_bars = 4;
    if (b->evm10 < -1000 || b->evm10 > 1000) b->evm10 = 1000;
    if (b->signal_db < -1000 || b->signal_db > 1000) b->signal_db = -1000;
    if (b->strip.sig_db < -1000 || b->strip.sig_db > 1000) b->strip.sig_db = -1000;
    if (b->shown >= CELLS_HUD_KINDS) b->shown = CELLS_HUD_NONE;
    return 1;
}
#endif /* OFDM_CELLS_HUD_H */
