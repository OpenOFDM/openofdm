/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* osd_burn.h: the flight controller's OSD into a whole picture, for the converter, drawn as the viewer does (osd_draw.h):
 * with osd.conf's size, place, font and hidden elements. One a thread. A recording that says what the screen looked like
 * (cells_hud.h) is drawn so, the HUD over it too (osd_burn_hud); an older one as the settings are now. Which flight controller
 * it was an older one does not say, so of the fonts (the data folder's beside osd.conf, then the card's) only the one named in
 * osd.conf (or font.bmp) can be meant. */
#ifndef OFDM_OSD_BURN_H
#define OFDM_OSD_BURN_H
#include "osd_card.h"
#include "osd_draw.h"
#include "hud_flown.h"

typedef struct {
    osd_skin_t skin;
    int      w, h, cols, rows, made;
    int      flown;                     /* made for a block: these three are its */
    uint32_t fc;
    char     text[CELLS_HUD_TEXT];
    osd_look_t look;                    /* text's */
    int      look_read;
    flown_t  over;
} osd_burn_t;                           /* zeroed at first */

static inline void osd_burn_free(osd_burn_t *b) { if (b) { osd_sheet_free(&b->skin.sheet); flown_free(&b->over); free(b); } }

/* The characters for this size of picture and grid: made once, and again when a recording changes its grid. look NULL: conf's;
 * fc: osd_fc_of(), 0 not told */
static inline void osd_burn_make_as(osd_burn_t *b, int w, int h, int cols, int rows, int chars, const char *conf, const osd_look_t *look, uint32_t fc) {
    osd_sheet_free(&b->skin.sheet);
    b->skin.look = look ? *look : OSD_LOOK_DEFAULT;
    b->skin.chars = chars;
    size_t n = 0;
    uint8_t *t = !look && conf && *conf ? osd_read_whole(conf, &n) : NULL;
    if (t) {
        char text[OSD_CONF_MAX] = "";
        memcpy(text, t, n < sizeof text - 1 ? n : sizeof text - 1);
        osd_look_read(&b->skin.look, text);
        free(t);
    }
    b->w = w; b->h = h; b->cols = cols; b->rows = rows; b->made = 1;
    if (!chars) return;
    osd_src_t src = { 0 };
    if (chars == OSD_FONT_FILE) {
        char names[OSD_FONT_TRIES][OSD_NAME_MAX], data[300];
        const char *const card = osd_card_there(OSD_CARD) ? OSD_CARD : NULL;
        const int tries = osd_font_names(fc, b->skin.look.font, names);
        osd_dir_of(data, sizeof data, conf);
        for (int i = 0; i < tries * OSD_FONT_PLACES && !src.lum; i++) {
            char path[400];
            const char *why = NULL;
            if (osd_font_path(path, sizeof path, data, card, names[i / OSD_FONT_PLACES], i % OSD_FONT_PLACES)) continue;
            if (!(t = osd_read_whole(path, &n))) continue;
            if (osd_bmp_parse(t, n, &src, &why)) { fprintf(stderr, "convert: OSD font %s not used: %s\n", path, why); osd_src_free(&src); }
            free(t);
        }
    }
    if (chars == OSD_FONT_COLOUR) (void)osd_colour_src(&src, getenv(OSD_COLOUR_ENV), 0);
    if (!src.lum && osd_src_builtin(&src, chars, 0) < 0) return;               /* the plain letters */
    const osd_geom_t g = osd_geom(w, h, cols, rows, &b->skin.look);
    (void)osd_sheet_make(&b->skin.sheet, &src, g.cw, g.ch, osd_luma(&b->skin.look), b->skin.look.outline);
    osd_src_free(&src);
}
static inline void osd_burn_make(osd_burn_t *b, int w, int h, int cols, int rows, int chars, const char *conf) {
    osd_burn_make_as(b, w, h, cols, rows, chars, conf, NULL, 0);
    b->flown = 0;
}

/* chars: OSD_FONT_*; sign: 1 leaves the record switch's "&0".."&9" out; conf: osd.conf's path or NULL. o is changed.
 * 1: osd_burn_rows() may be called, by several threads too */
static inline int osd_burn_begin(osd_burn_t *b, int w, int h, ofdm_osd_t *o, int chars, int sign, const char *conf) {
    if (o->cols <= 0 || o->rows <= 0) return 0;
    if (!b->made || b->flown || b->w != w || b->h != h || b->cols != o->cols || b->rows != o->rows) osd_burn_make(b, w, h, o->cols, o->rows, chars, conf);
    osd_prepare(o, sign, &b->skin.look);
    return 1;
}
/* The same for a record with a block: all as it was flown. w x h: the picture. conf: only for the fonts' folder beside it */
static inline const osd_look_t *osd_burn_look(osd_burn_t *b, const cells_hud_t *hud) {
    if (!b->look_read || strcmp(b->text, hud->text)) {
        snprintf(b->text, sizeof b->text, "%s", hud->text);
        b->look = OSD_LOOK_DEFAULT;
        osd_look_read(&b->look, b->text);
        b->look_read = 1; b->made = 0;
    }
    return &b->look;
}
static inline int osd_burn_begin_flown(osd_burn_t *b, int w, int h, ofdm_osd_t *o, const char *conf, const cells_hud_t *hud) {
    const osd_look_t *const look = osd_burn_look(b, hud);
    if (!hud->osd || o->cols <= 0 || o->rows <= 0) return 0;
    const int chars = hud->osd_font <= OSD_FONT_COLOUR ? hud->osd_font : OSD_FONT_ALL;
    if (!b->made || !b->flown || b->w != w || b->h != h || b->cols != o->cols || b->rows != o->rows || b->fc != hud->fc || b->skin.chars != chars) {
        osd_burn_make_as(b, w, h, o->cols, o->rows, chars, conf, look, hud->fc);
        b->flown = 1; b->fc = hud->fc;
    }
    osd_prepare(o, hud->sign, look);
    if (hud->shown == CELLS_HUD_BLADES && osd_fc_bf(hud->fc)) hc_make_room(o, look, hud->hud_size, w, h);      /* as view.c does */
    return 1;
}
/* The HUD over it, on a screen of w x h (as large as the picture or larger). 1: flown_rows(&b->over, ...) */
static inline int osd_burn_hud(osd_burn_t *b, const cells_hud_t *hud, int w, int h, int colours) {
    return flown_begin(&b->over, hud, osd_burn_look(b, hud), w, h, colours);
}
/* The lines top..top+n of the picture, y = the first of them, uv = their chroma */
static inline void osd_burn_rows(const osd_burn_t *b, uint8_t *y, uint8_t *uv, int stride, const ofdm_osd_t *o, int top, int n) {
    (void)osd_draw_rows(y, stride, b->w, b->h, o, &b->skin, top, n, 1);
    osd_colour_rows(uv, stride, b->w, b->h, o, &b->skin, top, n);
}
static inline void osd_burn(osd_burn_t *b, uint8_t *y, uint8_t *uv, int stride, int w, int h, ofdm_osd_t *o, int chars, int sign, const char *conf) {
    if (osd_burn_begin(b, w, h, o, chars, sign, conf)) osd_burn_rows(b, y, uv, stride, o, 0, h);
}
#endif
