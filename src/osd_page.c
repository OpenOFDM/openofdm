/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * osd_page.c — the page "OSD": which layout lies over the picture, its colours and size, with a sample drawn by the viewer's own
 * code (view/osd_draw.h, view/hud_canopy.h). Behind More: the OSD's characters and font, place, brightness, what is not shown.
 *
 * OSD on or off and its characters are the mod's settings `osd` and `osd_font`; all else is data/open_ofdm/osd.conf
 * (view/osd_look.h), which the viewer looks at once a second.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tgc.h"
#include "osd_page.h"
#include "paths.h"
#include "../view/osd_card.h"
#include "../view/osd_draw.h"
#include "../view/hud_canopy.h"
#include "../view/g3_analog_hud.h"

static const char *const CHARS[] = { OSD_FONT_LABELS };
#define NCHARS (OSD_FONT_COLOUR + 1)
#define CHARS_NORMAL OSD_FONT_ALL       /* mod.json's default */
static const char *const EL_LABEL[OSD_EL_COUNT] = { "Satellites", "GPS position", "Altitude", "Home distance", "Home arrow", "Speed",
    "Distance flown", "Battery voltage", "Current", "mAh used", "Timers", "Link quality", "RSSI" };
#define FONTS_MAX 64
static const char *const HUD_SIZE[] = { "Small", "Medium", "Large", "Extra large" };       /* mod.json's hud_size */

typedef struct {
    int         on, chars;
    osd_look_t  look, kept;             /* shown; as the file has it */
    int         unsafe, failed;         /* written without waiting for the flash; the last change could not be stored */
    char        path[TGC_PATH_MAX], data[TGC_PATH_MAX];
    int         nfonts;                 /* in the data folder and on the card */
    char        fonts[FONTS_MAX][OSD_NAME_MAX];
    /* the sample */
    osd_skin_t  skin;
    osd_src_t   src;
    char        src_is[OSD_NAME_MAX + 8];   /* what src was made for */
    char        note[96], bad[96];      /* the font it is drawn with; one that was refused, and why */
    const char *back;                   /* where BACK goes, in a word */
    int         hud_side, hud_vpos, hud_size;       /* the settings HUD, HUD position, HUD size: as G3H_* */
    int         crop_x, crop_y;         /* the part that is shown in full size */
} op_t;

static const char *g_card = OSD_CARD;
static int (*g_card_there)(const char *) = osd_card_there;      /* host tests put theirs */
static uint8_t g_luma[TG_UI_W * TG_UI_H];
static uint8_t g_chroma[TG_UI_W * TG_UI_H / 2];
static uint32_t g_hud[HC_W * HC_CARD_H];       /* the HUD's layout over the sample, g_hud_h lines at the bottom */
static int g_hud_h;
static g3h_cache_t g_strip;                    /* or its strip, where main_valid */
_Static_assert(HC_W == TG_UI_W && HC_H == TG_UI_H, "the sample is as large as the screen");

static uint32_t osd_argb(int x, int y);
/* The sample's dot with the HUD over it */
static uint32_t sample_argb(int x, int y) {
    const int sx = x - g_strip.main_x, sy = y - g_strip.main_y;
    const uint32_t under = osd_argb(x, y), over = y >= TG_UI_H - g_hud_h ? g_hud[(size_t)(y - TG_UI_H + g_hud_h) * HC_W + (size_t)x] :
        g_strip.main_valid && sx >= 0 && sy >= 0 && sx < g_strip.main_w && sy < g_strip.main_h ? g_strip.main_px[sy * g_strip.main_w + sx] : 0, ia = 255u - (over >> 24);
    uint32_t out = 0xff000000u;
    if (!over) return under;
    for (int sh = 0; sh < 24; sh += 8) out |= ((over >> sh & 255u) + ((under >> sh & 255u) * ia + 127u) / 255u) << sh;
    return out;
}

/* The sample's dot at x, y as the screen wants it (BT.601 limited, as osd_font.h's colours; grey as it always was) */
static uint32_t osd_argb(int x, int y) {
    const int l = g_luma[(size_t)y * TG_UI_W + (size_t)x];
    const uint8_t *const c = g_chroma + (size_t)(y / 2) * TG_UI_W + (size_t)(x & ~1);
    const int u = c[0] - 128, v = c[1] - 128;
    if (!u && !v) return 0xff000000u | 0x010101u * (uint32_t)l;
    int r = l + ((409 * v) >> 8), g = l - ((100 * u + 208 * v) >> 8), b = l + ((516 * u) >> 8);
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    return 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

/* ---- the settings ---- */
static const char *mod_id(void) {
    const char *m = getenv("TG_MOD_ID");
    return m && *m ? m : "open_ofdm";
}

static int by_name(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }
/* The fonts of both places, each name once */
static void fonts_list(op_t *p) {
    const char *const card = g_card_there(g_card) ? g_card : NULL;
    p->nfonts = 0;
    for (int at = 0; at < OSD_FONT_PLACES; at++) {
        char dir[TGC_PATH_MAX + 16];
        if (osd_font_path(dir, sizeof dir, p->data, card, ".", at)) continue;
        DIR *d = opendir(dir);
        for (struct dirent *e; d && p->nfonts < FONTS_MAX && (e = readdir(d));) {
            int seen = !osd_font_name_ok(e->d_name);
            for (int i = 0; i < p->nfonts && !seen; i++) seen = !strcmp(p->fonts[i], e->d_name);
            if (!seen) snprintf(p->fonts[p->nfonts++], OSD_NAME_MAX, "%s", e->d_name);
        }
        if (d) closedir(d);
    }
    qsort(p->fonts, (size_t)p->nfonts, OSD_NAME_MAX, by_name);
}

static void op_load(op_t *p, const page_env_t *env) {
    char t[OSD_CONF_MAX] = "", v[TGC_CFG_VALUE];
    memset(p, 0, sizeof *p);
    p->on = 1;
    snprintf(p->path, sizeof p->path, "%s/%s", env->data_dir, OSD_CONF_FILE);
    snprintf(p->data, sizeof p->data, "%s", env->data_dir ? env->data_dir : "");
    if (tgc_read(p->path, t, sizeof t) < 0) t[0] = 0;
    osd_look_read(&p->look, t);
    p->kept = p->look;
    if (tgc_cfg_get(mod_id(), "osd", v, sizeof v) >= 0) p->on = strcmp(v, "0") != 0;
    if (tgc_cfg_get(mod_id(), "osd_font", v, sizeof v) >= 0)
        for (int i = 0; i < NCHARS; i++) if (!strcmp(v, CHARS[i])) p->chars = i;
    static const char *const SIDE[] = { "Off", "Left", "Right", "Center" }, *const VPOS[] = { "Bottom", "Middle", "Top" };
    p->hud_size = G3H_SIZE_MEDIUM; p->hud_side = G3H_SIDE_CENTER; p->hud_vpos = G3H_VPOS_TOP;
    if (tgc_cfg_get(mod_id(), "hud_side", v, sizeof v) >= 0) for (int i = 0; i < 4; i++) if (!strcmp(v, SIDE[i])) p->hud_side = i;
    if (tgc_cfg_get(mod_id(), "hud_vpos", v, sizeof v) >= 0) for (int i = 0; i < 3; i++) if (!strcmp(v, VPOS[i])) p->hud_vpos = i;
    if (tgc_cfg_get(mod_id(), "hud_size", v, sizeof v) >= 0)
        for (int i = 0; i < 4; i++) if (!strcmp(v, HUD_SIZE[i])) p->hud_size = i;
    fonts_list(p);
}

/* While a value is being moved without fsync, a key held down writes some 20 a second; op_done() waits */
static int look_store(op_t *p, int wait) {
    char t[OSD_CONF_MAX], tmp[TGC_PATH_MAX + 16];
    const int n = osd_look_write(&p->look, t, sizeof t);
    if (n < 0 || (size_t)n >= sizeof t) return -1;
    if (wait) return tgc_write_atomic(p->path, t, (size_t)n, 0644);
    snprintf(tmp, sizeof tmp, "%s.new", p->path);
    FILE *f = fopen(tmp, "we");
    if (!f) return -1;
    const int ok = fwrite(t, 1, (size_t)n, f) == (size_t)n;
    if (fclose(f) != 0 || !ok || rename(tmp, p->path) != 0) { remove(tmp); return -1; }
    return 0;
}
static void op_store(op_t *p) {
    if (!memcmp(&p->look, &p->kept, sizeof p->look)) return;
    p->failed = look_store(p, 0) < 0;
    if (p->failed) tgc_log('W', "open_ofdm", "osd: %s not stored", OSD_CONF_FILE);
    else { p->kept = p->look; p->unsafe = 1; }
}
static void op_setting(op_t *p, const char *key, const char *value) {
    p->failed = tgc_cfg_set(mod_id(), 1, &key, &value, NULL, NULL, 0) < 0;
    if (p->failed) tgc_log('W', "open_ofdm", "osd: setting %s not stored", key);
}
static void op_done(op_t *p) {
    if (p->unsafe && look_store(p, 1) < 0) tgc_log('W', "open_ofdm", "osd: %s not stored", OSD_CONF_FILE);
    osd_src_free(&p->src);
    osd_sheet_free(&p->skin.sheet);
}

/* ---- the rows ---- */
enum { R_ON, R_CHARS, R_FONT, R_SIZE, R_X, R_Y, R_BRIGHT, R_OUTLINE, R_ELEMENTS, R_AREAS, R_BF, R_RESET, ROWS };
static const char *const LABEL[ROWS] = { "OSD", "Characters", "Font file", "Size", "Horizontal offset", "Vertical offset", "Brightness", "Black edge",
                                         "Hide elements", "Hide areas", "Beside the HUD", "Reset OSD" };

static const char *const LAYOUT_NAME[OSD_LAYOUTS] = { "Strip", "Standard", "Canopy", "Slim", "Corners" };
static const char *const COLOUR_NAME[OSD_COLOURS] = { "Kestrel", "Ember", "Ice", "Mono", "Violet" };
static const char *const BF_NAME[OSD_BFS] = { "The rest", "All of it", "Nothing" };

/* The sizes in the order LEFT and RIGHT go through them: HDZero's, then percent */
static int size_step(int size, int dir) {
    if (size == OSD_SIZE_HDZERO) return dir > 0 ? OSD_SIZE_MIN : size;
    const int to = size + dir * 5;
    return to < OSD_SIZE_MIN ? OSD_SIZE_HDZERO : to > OSD_SIZE_FULL ? OSD_SIZE_FULL : to;
}
static int within(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void font_step(op_t *p, int dir) {
    int at = 0;                                     /* 0: by the flight controller */
    for (int i = 0; i < p->nfonts; i++) if (!strcmp(p->look.font, p->fonts[i])) at = i + 1;
    const char *const to = (at = (at + dir + p->nfonts + 1) % (p->nfonts + 1)) ? p->fonts[at - 1] : "";
    char name[OSD_NAME_MAX];
    snprintf(name, sizeof name, "%s", to);
    memset(p->look.font, 0, sizeof p->look.font);   /* compared whole */
    snprintf(p->look.font, sizeof p->look.font, "%s", name);
    if (p->look.font[0] && p->chars != OSD_FONT_FILE) op_setting(p, "osd_font", CHARS[p->chars = OSD_FONT_FILE]);   /* or it would not be seen */
}

static void op_step(op_t *p, int row, int dir) {
    osd_look_t *const l = &p->look;
    p->failed = 0;
    switch (row) {
    case R_ON:      p->on = !p->on; op_setting(p, "osd", p->on ? "1" : "0"); return;
    case R_CHARS:   p->chars = (p->chars + dir + NCHARS) % NCHARS; op_setting(p, "osd_font", CHARS[p->chars]); return;
    case R_FONT:    font_step(p, dir); break;
    case R_SIZE:    l->size = size_step(l->size, dir); break;
    case R_X:       l->x = within(l->x + dir * 10, -OSD_X_MAX, OSD_X_MAX); break;
    case R_Y:       l->y = within(l->y + dir * 10, -OSD_Y_MAX, OSD_Y_MAX); break;
    case R_BRIGHT:  l->bright = within(l->bright + dir * 5, OSD_BRIGHT_MIN, 100); break;
    case R_OUTLINE: l->outline = !l->outline; break;
    case R_BF:      l->bf = (l->bf + dir + OSD_BFS) % OSD_BFS; break;
    default: return;
    }
    op_store(p);
}

static void row_text(const op_t *p, int r, char *out, size_t n) {
    const osd_look_t *l = &p->look;
    out[0] = 0;
    if (r == R_BF) snprintf(out, n, "%s", BF_NAME[l->bf]);
    else if (r == R_ON) snprintf(out, n, "%s", p->on ? "On" : "Off");
    else if (r == R_CHARS) snprintf(out, n, "%s", CHARS[p->chars]);
    else if (r == R_FONT) snprintf(out, n, "%s", l->font[0] ? l->font : "Flight controller");
    else if (r == R_SIZE) { if (l->size == OSD_SIZE_HDZERO) snprintf(out, n, "As HDZero"); else snprintf(out, n, l->size == OSD_SIZE_FULL ? "Full" : "%d %%", l->size); }
    else if (r == R_X) snprintf(out, n, l->x ? "%d %s" : "0", abs(l->x), l->x < 0 ? "left" : "right");
    else if (r == R_Y) snprintf(out, n, l->y ? "%d %s" : "0", abs(l->y), l->y < 0 ? "up" : "down");
    else if (r == R_BRIGHT) snprintf(out, n, "%d %%", l->bright);
    else if (r == R_OUTLINE) snprintf(out, n, "%s", l->outline ? "On" : "Off");
    else if (r == R_ELEMENTS || r == R_AREAS) {
        const int k = __builtin_popcount(r == R_ELEMENTS ? l->hide : l->areas);
        if (k) snprintf(out, n, "%d hidden", k); else snprintf(out, n, "None");
    }
}

/* ---- the sample ---- */
static void put(ofdm_osd_t *o, int r, int c, const char *s) { while (*s) o->cell[r][c++] = (uint8_t)*s++; }
/* A Betaflight OSD on 53x20 */
static void sample_grid(ofdm_osd_t *o) {
    memset(o, 0, sizeof *o);
    o->cols = 53; o->rows = 20;
    put(o, 1, 2, "\x1e\x1f" "14"); put(o, 1, 22, "\x7f" "42.5\x0c"); put(o, 1, 42, "\x7b" "9:100");
    put(o, 3, 2, "\x89" " 47.0000000"); put(o, 4, 2, "\x98" "  8.0000000"); put(o, 3, 42, "\x01" "-61");
    put(o, 6, 26, "\x68"); put(o, 7, 23, "\x11" "128\x0c"); put(o, 9, 25, "\x72\x73\x74");
    put(o, 12, 21, "LOW BATTERY"); put(o, 16, 2, "\x70" " 87\x9e"); put(o, 16, 42, "\x71" "1.2\x7d");
    put(o, 17, 2, "\x92" "15.2\x06"); put(o, 17, 12, "\x92" "3.80\x06"); put(o, 17, 42, "\x9c" "03:27");
    put(o, 18, 2, "12.4\x9a"); put(o, 18, 12, "640\x07"); put(o, 18, 42, "ACRO");
}

/* The font the sample is drawn with; read again only when another is asked for */
static void sample_font(op_t *p) {
    char want[sizeof p->src_is], names[OSD_FONT_TRIES][OSD_NAME_MAX];
    snprintf(want, sizeof want, "%d/%s", p->chars, p->chars == OSD_FONT_FILE ? p->look.font : "");
    if (!strcmp(want, p->src_is)) return;
    snprintf(p->src_is, sizeof p->src_is, "%s", want);
    osd_src_free(&p->src);
    osd_sheet_free(&p->skin.sheet);
    p->note[0] = p->bad[0] = 0;
    if (p->chars == OSD_FONT_FILE) {
        const char *const card = g_card_there(g_card) ? g_card : NULL;
        const int tries = osd_font_names(OSD_FC('B', 'T', 'F', 'L'), p->look.font, names);
        for (int i = 0; i < tries * OSD_FONT_PLACES; i++) {
            char path[TGC_PATH_MAX + OSD_NAME_MAX + 16];
            const char *why = NULL;
            size_t n = 0;
            if (osd_font_path(path, sizeof path, p->data, card, names[i / OSD_FONT_PLACES], i % OSD_FONT_PLACES)) continue;
            uint8_t *b = osd_read_whole(path, &n);
            const int ok = b && osd_bmp_parse(b, n, &p->src, &why) == 0;
            free(b);
            if (ok) { snprintf(p->note, sizeof p->note, "%s", names[i / OSD_FONT_PLACES]); return; }
            if (why && !p->bad[0]) snprintf(p->bad, sizeof p->bad, "Refused: %s", why);
        }
        snprintf(p->note, sizeof p->note, card ? "No font for it: built-in" : "No SD card: built-in font");
    }
    if (p->chars == OSD_FONT_COLOUR) {
        char path[300];
        if (osd_colour_src(&p->src, ofdm_file(path, sizeof path, OSD_COLOUR_ASSET), 0) == 0) return;
        snprintf(p->note, sizeof p->note, "Colour font not installed: built-in");
    }
    if (osd_src_builtin(&p->src, p->chars, 0) < 0) p->src_is[0] = 0;
}

/* The HUD's layout with the sample's figures */
static void sample_hud(const op_t *p, const ofdm_osd_t *o) {
    static hc_view_t v;
    osd_telem_t t;
    osd_telem_read(o, &t, NULL);
    const hc_in_t in = { .look = &p->look, .size = p->hud_size, .t = &t, .cell_avg = 3.95f, .locked = 1,
                         .evm10 = -205, .signal_db = -58, .channel = "R1", .tag = "720P", .freq = 5658, .ants = 4,
                         .ant = { { "A2", 3, 1 }, { "A3", 4, 1 }, { "R0", 4, 1 }, { "R1", 2, 1 } }, .batt_pct = 72, .armed = 1, .rec = 1, .turn = 1 };
    hc_view(&v, &in);
    g_hud_h = hc_card_h(v.layout, v.scale);
    memset(g_hud, 0, (size_t)HC_W * (size_t)g_hud_h * 4u);
    hc_draw(g_hud, g_hud_h, &v, 0);
    hc_draw(g_hud, g_hud_h, &v, 1);
}

/* The strip with the same figures; not there with another layout, or with HUD off */
static void sample_strip(const op_t *p) {
    g3h_params_t s;
    memset(&s, 0, sizeof s);                    /* (compared whole) */
    s.side = p->look.layout == OSD_LAYOUT_CLASSIC ? p->hud_side : G3H_SIDE_OFF;
    s.vpos = p->hud_vpos; s.size = p->hud_size; s.shown = s.used = 15; s.quality = 3; s.cvbs_ok = 1; s.all = 1; s.all_bars = 4;
    s.bars[G3H_A2] = 3; s.bars[G3H_A3] = 4; s.bars[G3H_R0] = 4; s.bars[G3H_R1] = 2;
    snprintf(s.channel, sizeof s.channel, "R1"); snprintf(s.tag, sizeof s.tag, "720P");
    s.sig_db = -58; s.batt_pct = 72;
    g3h_update_cache(&g_strip, &s);
}

/* The whole picture with the OSD, w wide; or, large, the part of it that p->crop_* say, as large as in the goggles */
static void draw_sample(tg_ui *ui, op_t *p, int x0, int y0, int w, int large) {
    const int h = w * 9 / 16;
    static uint32_t small[TG_UI_W / 2 * (TG_UI_H / 2)];
    uint32_t *const px = tg_ui_pixels(ui);
    for (int y = 0; y < TG_UI_H; y++) memset(g_luma + (size_t)y * TG_UI_W, y < 480 ? 150 - y / 12 : 60 + (y - 480) / 12, TG_UI_W);
    memset(g_chroma, 128, sizeof g_chroma);
    p->crop_x = 0; p->crop_y = TG_UI_H - h;
    g_hud_h = 0;
    sample_strip(p);
    if (OSD_BLADES(p->look.layout)) {
        static ofdm_osd_t o;
        sample_grid(&o);
        sample_hud(p, &o);
    }
    if (p->on) {
        ofdm_osd_t o;
        sample_grid(&o);
        const osd_geom_t g = osd_geom(TG_UI_W, TG_UI_H, o.cols, o.rows, &p->look);
        p->crop_x = within(g.x0, 0, TG_UI_W - w); p->crop_y = within(g.y0 + 20 * g.ch - h, 0, TG_UI_H - h);      /* down to the last row */
        p->skin.chars = p->chars;
        sample_font(p);
        if (p->chars && p->src.lum && (p->skin.sheet.cw != g.cw || p->skin.sheet.ch != g.ch || !p->skin.sheet.px ||
                                       p->skin.look.bright != p->look.bright || p->skin.look.outline != p->look.outline)) {
            osd_sheet_free(&p->skin.sheet);
            osd_sheet_make(&p->skin.sheet, &p->src, g.cw, g.ch, osd_luma(&p->look), p->look.outline);
        }
        p->skin.look = p->look;
        osd_prepare(&o, 1, &p->look);
        hc_make_room(&o, &p->look, p->hud_size, TG_UI_W, TG_UI_H);
        osd_draw_rows(g_luma, TG_UI_W, TG_UI_W, TG_UI_H, &o, &p->skin, 0, TG_UI_H, 1);
        osd_colour_rows(g_chroma, TG_UI_W, TG_UI_W, TG_UI_H, &o, &p->skin, 0, TG_UI_H);
    }
    if (large) {
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
            px[(size_t)(y0 + y) * TG_UI_W + (size_t)(x0 + x)] = sample_argb(p->crop_x + x, p->crop_y + y);
        return;
    }
    for (int y = 0; y < TG_UI_H / 2; y++) for (int x = 0; x < TG_UI_W / 2; x++) {
        uint32_t sum[3] = { 0, 0, 0 };
        for (int q = 0; q < 4; q++) {
            const uint32_t c = sample_argb(2 * x + (q & 1), 2 * y + (q >> 1));
            sum[0] += c >> 16 & 255; sum[1] += c >> 8 & 255; sum[2] += c & 255;
        }
        small[(size_t)y * (TG_UI_W / 2) + (size_t)x] = 0xff000000u | (sum[0] / 4) << 16 | (sum[1] / 4) << 8 | sum[2] / 4;
    }
    kit_image(ui, x0, y0, w, h, small, TG_UI_W / 2, TG_UI_H / 2, 0);
}

/* ---- the screens ---- */
static void draw_more(tg_ui *ui, op_t *p, int sel, int large) {
    const int w = CH_POPUP ? 640 : 880, gap = 8, rh = (K_END - K_TOP + gap) / ROWS, h = rh - gap, pad = CH_POPUP ? 20 : 28;
    const int sx = K_X + w + (CH_POPUP ? 36 : 56), sw = K_X + K_W - sx;
    kit_page(ui, "OSD: more", "");
    for (int r = 0; r < ROWS; r++) {
        const int y = K_TOP + r * rh, on = r == sel, ty = kit_mid(ui, TG_FONT_STRONG, y, h), right = K_X + w - pad;
        char v[OSD_NAME_MAX];
        row_text(p, r, v, sizeof v);
        kit_row(ui, K_X, y, w, h, on, K_PANEL);
        tg_ui_text(ui, TG_FONT_STRONG, K_X + pad, ty, LABEL[r], on ? K_TEXT : K_MUTED);
        if (r == R_RESET) continue;
        if (r == R_ON || r == R_OUTLINE) { kit_switch(ui, right, y, h, r == R_ON ? p->on : p->look.outline); continue; }
        if (r != R_ELEMENTS && r != R_AREAS) { kit_choice(ui, K_X + pad + (CH_POPUP ? 200 : 260), right, y, h, v, on, (r == R_FONT && p->chars != OSD_FONT_FILE) || (r == R_BF && !OSD_BLADES(p->look.layout)) ? K_OFF : K_TEXT); continue; }
        kit_right(ui, TG_FONT_STRONG, right - 40, ty, v, K_TEXT);
        kit_tri(ui, right - 12, y + h / 2, 13, KIT_RIGHT, on ? K_ACCENT : K_OFF);
    }
    draw_sample(ui, p, sx, K_TOP, sw, large);
    int y = K_TOP + sw * 9 / 16 + 24;
    kit_text(ui, TG_FONT_STRONG, sx, y, sw, large ? "Bottom left, as large as in flight" : "The whole picture", large ? K_WARN : K_TEXT);
    y = kit_wrap(ui, TG_FONT_BODY, sx, y + 50, sw, 2, "A sample, not your quad's OSD.", K_MUTED) + 24;
    if (p->failed) kit_wrap(ui, TG_FONT_BODY, sx, y, sw, 2, "Could not be stored.", K_WARN);
    else if (p->on) {
        if (p->bad[0]) y = kit_wrap(ui, TG_FONT_BODY, sx, y, sw, 3, p->bad, K_WARN) + 8;
        if (p->note[0]) kit_wrap(ui, TG_FONT_BODY, sx, y, sw, 2, p->note, K_MUTED);
    }
    char keys[96];
    snprintf(keys, sizeof keys, "%s|BACK|%s", sel == R_RESET ? "OK|Reset" : sel == R_ELEMENTS || sel == R_AREAS ? "OK|Choose" :
             sel == R_ON || sel == R_OUTLINE ? "OK|On or off" : large ? "<>|Change|OK|Zoom out" : "<>|Change|OK|Zoom in", "OSD");
    kit_keys(ui, keys);
    tg_ui_present(ui);
}

/* What is not shown: the elements in two columns, or the nine areas as they lie on the picture. PAGE_LIST: back */
static int hide_page(tg_ui *ui, op_t *p, int areas) {
    const int n = areas ? 9 : OSD_EL_COUNT, cols = areas ? 3 : 2, lines = (n + cols - 1) / cols, gap = 14, top = K_TOP + 70;
    const int cw = (K_W + gap) / cols, rh = (K_END - top + gap) / lines, h = rh - gap;
    unsigned *const set = areas ? &p->look.areas : &p->look.hide;
    for (int sel = 0;;) {
        kit_page(ui, areas ? "Hide areas" : "Hide elements", p->failed ? "Could not be stored" : "");
        kit_text(ui, TG_FONT_BODY, K_X, K_TOP - 2, K_W, areas ? "Nothing is shown in a hidden area, warnings neither. Works with every flight controller." :
                 "For Betaflight. With INAV or ArduPilot hide areas instead.", K_MUTED);
        for (int i = 0; i < n; i++) {
            static const char *const AREA[9] = { "Top left", "Top", "Top right", "Left", "Middle", "Right", "Bottom left", "Bottom", "Bottom right" };
            const int cx = K_X + i % cols * cw, y = top + i / cols * rh, gone = *set >> i & 1u;
            const char *const s = gone ? "Hidden" : "Shown", *const l = areas ? AREA[i] : EL_LABEL[i];
            kit_row(ui, cx, y, cw - gap, h, i == sel, gone ? 0 : K_PANEL);
            if (areas) {
                kit_centre(ui, TG_FONT_STRONG, cx, cw - gap, y + h / 2 - 50, l, gone ? K_OFF : K_TEXT);
                kit_centre(ui, TG_FONT_BODY, cx, cw - gap, y + h / 2 + 2, s, gone ? K_WARN : K_MUTED);
            } else {
                kit_text(ui, TG_FONT_STRONG, cx + 28, kit_mid(ui, TG_FONT_STRONG, y, h), cw - gap - 200, l, gone ? K_OFF : K_TEXT);
                kit_right(ui, TG_FONT_BODY, cx + cw - gap - 28, kit_mid(ui, TG_FONT_BODY, y, h), s, gone ? K_WARN : K_MUTED);
            }
        }
        kit_keys(ui, *set >> sel & 1u ? "OK|Show it|BACK|OSD" : "OK|Hide it|BACK|OSD");
        tg_ui_present(ui);
        const int k = kit_key(ui, -1);
        if (k == TG_UI_EXIT) return PAGE_EXIT;
        if (k == TG_UI_BACK) return PAGE_LIST;
        if (k == TG_UI_UP && sel >= cols) sel -= cols;
        else if (k == TG_UI_DOWN && sel + cols < n) sel += cols;
        else if (k == TG_UI_LEFT && sel % cols) sel--;
        else if (k == TG_UI_RIGHT && sel % cols < cols - 1 && sel + 1 < n) sel++;
        else if (k == TG_UI_OK) { *set ^= 1u << sel; op_store(p); }
    }
}

/* Everything there is to set by hand, one below the other. PAGE_LIST: back */
static int more_page(tg_ui *ui, op_t *p) {
    int sel = 0, large = 0;
    draw_more(ui, p, sel, large);
    for (;;) {
        const int k = kit_key(ui, -1);
        if (k == TG_UI_EXIT) return PAGE_EXIT;
        if (k == TG_UI_BACK) return PAGE_LIST;
        if (k == TG_UI_NONE) continue;
        if (k == TG_UI_UP && sel > 0) sel--;
        else if (k == TG_UI_DOWN && sel < ROWS - 1) sel++;
        else if (k == TG_UI_OK || k == TG_UI_RIGHT || k == TG_UI_LEFT) {
            if ((sel == R_ELEMENTS || sel == R_AREAS) && k != TG_UI_LEFT) {
                if (hide_page(ui, p, sel == R_AREAS) == PAGE_EXIT) return PAGE_EXIT;
            } else if (sel == R_RESET) {
                if (k == TG_UI_OK) {                         /* osd.conf's, and the characters; on or off stays */
                    p->look = OSD_LOOK_DEFAULT;
                    op_store(p);
                    if (p->chars != CHARS_NORMAL) op_setting(p, "osd_font", CHARS[p->chars = CHARS_NORMAL]);
                }
            } else if (k == TG_UI_OK && sel != R_ON && sel != R_OUTLINE) large = !large;
            else op_step(p, sel, k == TG_UI_LEFT ? -1 : 1);
        }
        draw_more(ui, p, sel, large);
    }
}

/* The page itself: which layout, its colours, how large, and a large sample. The rest is under More, and on openofdm.org */
enum { M_LAYOUT, M_COLOUR, M_SIZE, M_MORE, LINES };
static void draw_page(tg_ui *ui, op_t *p, int sel) {
    static const char *const NAME[LINES] = { "Layout", "Colours", "Size", "More" };
    static const char *const ABOUT[OSD_LAYOUTS] = { "Your flight controller's OSD, and the goggles' strip with antennas, channel and signal.", "Your flight controller's OSD and nothing else.",
        "Two blades in the lower corners: battery and flight on the left, the links on the right.", "The canopy without its rows of text, lower.",
        "Only figures and bars in the corners, without a ground." };
    const osd_look_t *const l = &p->look;
    const int w = CH_POPUP ? 500 : 720, sx = K_X + w + 40, sw = (K_X + K_W - sx) & ~1, h = 88, step = h + 10, pad = 24, blades = OSD_BLADES(l->layout);
    kit_page(ui, "OSD", p->failed ? "Could not be stored" : "");
    for (int i = 0; i < LINES; i++) {
        const int y = K_TOP + i * step, on = i == sel, off = i == M_COLOUR && !blades, right = K_X + w - pad;
        char v[OSD_NAME_MAX] = "";
        if (i == M_LAYOUT) snprintf(v, sizeof v, "%s", LAYOUT_NAME[l->layout]);
        else if (i == M_COLOUR) snprintf(v, sizeof v, "%s", COLOUR_NAME[l->colour]);
        else if (i == M_SIZE && blades) snprintf(v, sizeof v, "%s", HUD_SIZE[p->hud_size]);
        else if (i == M_SIZE) row_text(p, R_SIZE, v, sizeof v);
        kit_row(ui, K_X, y, w, h, on, off ? 0 : K_PANEL);
        kit_text(ui, TG_FONT_STRONG, K_X + pad, kit_mid(ui, TG_FONT_STRONG, y, h), w, NAME[i], off ? K_OFF : on ? K_TEXT : K_MUTED);
        if (i == M_MORE) kit_tri(ui, right - 12, y + h / 2, 13, KIT_RIGHT, on ? K_ACCENT : K_OFF);
        else if (!off) kit_choice(ui, K_X + pad + (CH_POPUP ? 130 : 200), right, y, h, v, on, K_TEXT);
    }
    int y = kit_wrap(ui, TG_FONT_BODY, K_X, K_TOP + LINES * step + 14, w, 4, ABOUT[l->layout], K_TEXT) + 16;
    kit_wrap(ui, TG_FONT_BODY, K_X, y, w, 3, "Drag everything to where you want it: openofdm.org, with the goggles on USB.", K_MUTED);
    draw_sample(ui, p, sx, K_TOP, sw, 0);
    y = K_TOP + sw * 9 / 16 + 24;
    if (blades) for (int i = 0; i < OSD_COLOURS; i++) {             /* the themes, side by side */
        const int cw = sw / OSD_COLOURS, x = sx + i * cw, on = i == l->colour;
        const uint32_t c[3] = { HC_THEME[i].ground, HC_THEME[i].data, HC_THEME[i].accent };
        tg_ui_rect(ui, x, y, cw - 12, 56, K_R, on ? K_ACCENT : K_LINE);
        for (int k = 0; k < 3; k++) kit_fill(ui, x + 6 + k * ((cw - 24) / 3), y + 6, (cw - 24) / 3, 44, 0xff000000u | c[k]);
        kit_centre(ui, TG_FONT_BODY, x, cw - 12, y + 64, COLOUR_NAME[i], on ? K_TEXT : K_MUTED);
    }
    if (blades) y += 124;
    kit_wrap(ui, TG_FONT_BODY, sx, y, sw, 3, !p->on ? "The OSD is off: More, first row." : blades ? "A sample. Its figures come from Betaflight's OSD: only what you have on there." : "A sample, not your quad's OSD.", p->on ? K_MUTED : K_WARN);
    char keys[64];
    snprintf(keys, sizeof keys, "%s|BACK|%s", sel == M_MORE ? "OK|Open" : "<>|Change", p->back);
    kit_keys(ui, keys);
    tg_ui_present(ui);
}

int osd_page(tg_ui *ui, const page_env_t *env) {
    static op_t p;                      /* large */
    int sel = 0, ret = PAGE_LIST;
    op_load(&p, env);
    p.back = page_back(env);
    draw_page(ui, &p, sel);
    for (;;) {
        osd_look_t *const l = &p.look;
        const int k = kit_key(ui, -1), d = k == TG_UI_LEFT ? -1 : 1;
        if (k == TG_UI_EXIT) { ret = PAGE_EXIT; break; }
        if (k == TG_UI_BACK) break;
        if (k == TG_UI_NONE) continue;
        if (k == TG_UI_UP && sel > 0) sel -= sel == M_SIZE && !OSD_BLADES(l->layout) ? 2 : 1;       /* without blades there are no colours */
        else if (k == TG_UI_DOWN && sel < LINES - 1) sel += sel == M_LAYOUT && !OSD_BLADES(l->layout) ? 2 : 1;
        else if (sel == M_MORE && (k == TG_UI_OK || k == TG_UI_RIGHT)) {
            if (more_page(ui, &p) == PAGE_EXIT) { ret = PAGE_EXIT; break; }
        } else if (sel != M_MORE && (k == TG_UI_OK || k == TG_UI_LEFT || k == TG_UI_RIGHT)) {
            p.failed = 0;
            if (sel == M_SIZE && OSD_BLADES(l->layout)) {
                const int to = within(p.hud_size + d, 0, 3);
                if (to != p.hud_size) op_setting(&p, "hud_size", HUD_SIZE[p.hud_size = to]);
            } else if (sel == M_SIZE) op_step(&p, R_SIZE, d);
            else {
                if (sel == M_LAYOUT) {                      /* in the order they are told: the OSD alone first */
                    static const uint8_t ORDER[OSD_LAYOUTS] = { OSD_LAYOUT_STANDARD, OSD_LAYOUT_CLASSIC, OSD_LAYOUT_CANOPY, OSD_LAYOUT_SLIM, OSD_LAYOUT_CORNERS };
                    int at = 0;
                    while (ORDER[at] != l->layout) at++;
                    l->layout = ORDER[(at + d + OSD_LAYOUTS) % OSD_LAYOUTS];
                } else l->colour = (l->colour + d + OSD_COLOURS) % OSD_COLOURS;
                op_store(&p);
            }
        }
        draw_page(ui, &p, sel);
    }
    op_done(&p);
    return ret;
}
