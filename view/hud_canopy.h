/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * hud_canopy — the HUD's other layouts (osd.conf layout=): two blades in the lower corners with the flight controller's figures
 * on the left and the video link on the right, instead of the strip.
 *     canopy   fpvOS' canopy: slanted, seen in perspective, with ground, tracks and two rows
 *     slim     the same without the rows, and lower
 *     corners  the figures alone, straight, with a dark edge instead of a ground
 * and five colour themes (colour=) for each. Which figure stands where is osd.conf's left= and right=.
 *
 * Design, geometry, proportions, colours and icons are those of the canopy HUD of fpvOS by gehee, GPL-3.0
 * (https://github.com/gehee/kestrel-gnd, commit 2e71eae: ui/canopy.hpp, ui/hud_theme.cpp, hud/hud_canopy.cpp, hud/vec_icons.cpp,
 * render/canvas_gles.cpp). There a GPU draws it; here it is written anew in C for the overlay card, dot by dot, and shows only
 * what this receiver knows. Without that HUD's animations: the card is drawn a few times a second. Lettering: Chakra Petch (OFL).
 */
#ifndef OFDM_HUD_CANOPY_H
#define OFDM_HUD_CANOPY_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "hud_font.h"
#include "osd_look.h"
#include "osd_telem.h"

#define HC_W 1920
#define HC_H 1080
#define HC_CARD_H 480                   /* the most a card has: the lowest lines of the screen */

/* ---- the themes: roles, not tints (ui/hud_theme.cpp) ---- */
typedef struct { uint32_t text, data, accent, ground, warn, crit; } hc_theme_t;
static const hc_theme_t HC_THEME[OSD_COLOURS] = {
    [OSD_COLOUR_KESTREL] = { 0xffffffu, 0x00e6ffu, 0xb3ff00u, 0x062033u, 0xffb826u, 0xff4d40u },
    [OSD_COLOUR_EMBER]   = { 0xfff5e6u, 0xffb021u, 0xff6b1au, 0x1a0e06u, 0xffe838u, 0xff2424u },
    [OSD_COLOUR_ICE]     = { 0xffffffu, 0x8fd4ffu, 0x00e6ffu, 0x06182bu, 0xffb826u, 0xff4d40u },
    [OSD_COLOUR_MONO]    = { 0xffffffu, 0xcfd9deu, 0xffffffu, 0x101314u, 0xffb826u, 0xff3b30u },
    [OSD_COLOUR_VIOLET]  = { 0xffffffu, 0x7dc4ffu, 0xd46bffu, 0x17082bu, 0xffc42eu, 0xff3838u },
};
#define HC_REST  0xa9b4bdu              /* the state's word and the rails while nothing is armed */
#define HC_AMBER 0xffb826u
#define HC_RED   0xff4d40u

/* ---- what the blades say ---- */
enum { HC_ICON_NONE, HC_ICON_DRONE, HC_ICON_GOGGLES };
#define HC_ANTS 4
#define HC_EVM_NONE 1000                /* hc_in_t evm10: not known (a recording drawn without it): no bar for it */
typedef struct { int is; char value[12], unit[6]; int alert; } hc_figure_t;     /* is: HV_*. alert 1 the theme's warn, 2 its crit */
typedef struct { int is; char name[8]; int lit, segs, accent, alert; } hc_track_t;      /* is 0: none */
typedef struct { int is; char text[20]; int alert; } hc_word_t;
typedef struct {
    int         dim;                            /* 1: the figures are old, or there is no signal */
    hc_figure_t fig[3];                         /* the headline, and smaller ones after it */
    hc_track_t  track[2];
    hc_word_t   row[2][4];                      /* in the order they are read */
    char        state[20];                      /* in the upper rail */
    int         live, state_alert, rec;         /* live: the rails in the accent; rec 1: REC before the state */
    int         ants;                           /* HV_ANTENNAS: that many */
    struct { char name[4]; int bars, used; } ant[HC_ANTS];
} hc_side_t;
typedef struct { int layout, colour; float scale; hc_side_t side[2]; } hc_view_t;     /* zeroed whole first: it is compared */

typedef struct {
    const osd_look_t *look;                     /* the layout, its colours, what stands where */
    int   size;                                 /* the setting HUD size (0..3) */
    const osd_telem_t *t;                       /* NULL: the flight controller says nothing */
    float cell_avg;                             /* the cell's voltage over the last seconds; 0: not known */
    int   locked, lost, evm10, signal_db;       /* signal_db below -900: not known */
    const char *channel, *tag;
    int   freq;
    int   ants;
    struct { char name[4]; int bars, used; } ant[HC_ANTS];
    int   batt_pct, batt_charging;              /* the goggles' */
    int   armed, rec;                           /* armed -1: not known */
    unsigned turn;                              /* counts up about once a second: a warning and the state take turns */
} hc_in_t;

static inline float hc_scale(int size) { static const float S[4] = { 0.95f, 1.12f, 1.30f, 1.42f }; return S[size < 0 || size > 3 ? 1 : size]; }
static inline float hc_clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline int hc_places(int layout) { return layout == OSD_LAYOUT_CANOPY ? HV_SLOTS : HV_ZONE[3]; }      /* the others have no rows */

/* Which figure of the flight controller's a value is, -1: the goggles' own */
static inline int hc_source(int v) {
    static const int8_t OF[HV_COUNT] = { [HV_NONE] = -1, [HV_CELL] = BT_CELL, [HV_PACK] = BT_PACK, [HV_CURRENT] = BT_AMPS, [HV_MAH] = BT_MAH, [HV_SPEED] = BT_SPEED,
        [HV_ALTITUDE] = BT_ALT, [HV_HOME] = BT_HOME, [HV_SATS] = BT_SATS, [HV_LINK] = BT_LQ, [HV_RSSI] = BT_DBM, [HV_TIMER] = BT_TIMER, [HV_MODE] = BT_MODE,
        [HV_SIGNAL] = -1, [HV_CHANNEL] = -1, [HV_FREQ] = -1, [HV_VIDEO] = -1, [HV_GOGGLES] = -1, [HV_ANTENNAS] = -1, [HV_SAG] = -1, [HV_QUALITY] = -1 };
    return OF[v < 0 || v >= HV_COUNT ? 0 : v];
}
/* A cell's voltage that is not there is the pack's instead, if that has no place of its own */
static inline int hc_instead(const osd_look_t *l, const osd_telem_t *t, int v) {
    if (v != HV_CELL || bt_has(t, BT_CELL) || !bt_has(t, BT_PACK)) return v;
    for (int s = 0; s < 2; s++) if (memchr(l->slot[s], HV_PACK, (size_t)hc_places(l->layout))) return v;
    return HV_PACK;
}
/* The OSD's elements that this layout shows itself (bits BT_*), of those that are there */
static inline uint32_t hc_shows(const osd_look_t *l, const osd_telem_t *t) {
    uint32_t m = 1u << BT_TIMER | 1u << BT_DISARMED;
    for (int s = 0; s < 2; s++) for (int i = 0; i < hc_places(l->layout); i++) {
        const int from = hc_source(i == 3 || i == 4 ? l->slot[s][i] : hc_instead(l, t, l->slot[s][i]));
        if (from >= 0) m |= 1u << from;
    }
    return m & t->have;
}

/* A value as text, 0: not known. unit may be "" */
static inline int hc_say(const hc_in_t *in, const osd_telem_t *t, int v, int alert, hc_figure_t *f) {
    const int from = hc_source(v), link = in->locked && !in->lost;
    const double x = from >= 0 ? (double)t->v[from] : 0.0;
    const char *unit = "";
    char s[24] = "";
    if (from >= 0 && !bt_has(t, from)) return 0;
    f->is = v; f->alert = 0;
    switch (v) {
    case HV_CELL:     snprintf(s, sizeof s, "%.2f", x); unit = "V"; f->alert = alert; break;
    case HV_PACK:     snprintf(s, sizeof s, "%.1f", x); unit = "V"; f->alert = alert; break;
    case HV_CURRENT:  snprintf(s, sizeof s, x < 99.95 ? "%.1f" : "%.0f", x); unit = "A"; break;
    case HV_MAH:      snprintf(s, sizeof s, "%.0f", x); unit = "mAh"; break;
    case HV_SPEED:    snprintf(s, sizeof s, "%.0f", x); unit = "km/h"; break;
    case HV_ALTITUDE: snprintf(s, sizeof s, "%.0f", x); unit = "m"; break;
    case HV_HOME:     snprintf(s, sizeof s, x >= 1000.0 ? "%.2f" : "%.0f", x >= 1000.0 ? x / 1000.0 : x); unit = x >= 1000.0 ? "km" : "m"; break;
    case HV_SATS:     snprintf(s, sizeof s, "%.0f", x); unit = "sat"; break;
    case HV_LINK:     snprintf(s, sizeof s, "%.0f", x); unit = "LQ"; break;
    case HV_RSSI:     snprintf(s, sizeof s, "%.0f", x); unit = "dBm"; break;
    case HV_TIMER:    snprintf(s, sizeof s, "%d'%02d\"", (int)x / 60, (int)x % 60); break;
    case HV_MODE:     snprintf(s, sizeof s, "%s", t->mode); break;
    case HV_SIGNAL:   if (link && in->signal_db > -900) snprintf(s, sizeof s, "%d", in->signal_db); else snprintf(s, sizeof s, "--"); unit = "dB"; break;
    case HV_CHANNEL:  snprintf(s, sizeof s, "%.8s", in->channel && in->channel[0] ? in->channel : "--"); break;
    case HV_FREQ:     if (in->freq <= 0) return 0; snprintf(s, sizeof s, "%d", in->freq); unit = "MHz"; break;
    case HV_VIDEO:    if (!in->tag || !in->tag[0]) return 0; snprintf(s, sizeof s, "%.8s", in->tag); break;
    case HV_GOGGLES:
        if (in->batt_pct >= 0) snprintf(s, sizeof s, "%d", in->batt_pct); else snprintf(s, sizeof s, "--");
        unit = "%"; f->alert = in->batt_pct < 0 || in->batt_charging ? 0 : in->batt_pct <= 10 ? 2 : in->batt_pct <= 20 ? 1 : 0;
        break;
    default: return 0;
    }
    snprintf(f->value, sizeof f->value, "%s", s);
    snprintf(f->unit, sizeof f->unit, "%s", unit);
    return 1;
}
static inline int hc_lit(float level, int segs) { return (int)(hc_clamp(level, 0.0f, 1.0f) * (float)segs + 0.5f); }
static inline void hc_bar(const hc_in_t *in, const osd_telem_t *t, int v, int alert, hc_track_t *b) {
    const int cell = bt_has(t, BT_CELL), link = in->locked && !in->lost;
    if (v == HV_CELL && (cell || bt_has(t, BT_BATT))) {     /* 3.3 V empty, 4.2 V full; without the figure the sign's seven steps */
        const float level = cell ? (t->v[BT_CELL] - 3.3f) / 0.9f : t->v[BT_BATT] / 6.0f;
        *b = (hc_track_t){ .is = v, .name = "CELL", .segs = 20, .lit = hc_lit(alert && level < 0.12f ? 0.12f : level, 20), .alert = alert };
    } else if (v == HV_SAG && cell && in->cell_avg > 2.5f)  /* how far it is under its own average: 0.5 V all of it */
        *b = (hc_track_t){ .is = v, .name = "SAG", .segs = 20, .accent = 1, .lit = hc_lit((in->cell_avg - t->v[BT_CELL]) / 0.5f, 20) };
    else if (v == HV_LINK && bt_has(t, BT_LQ)) *b = (hc_track_t){ .is = v, .name = "RC LQ", .segs = 20, .lit = hc_lit(t->v[BT_LQ] / 100.0f, 20) };
    else if (v == HV_QUALITY && in->evm10 < HC_EVM_NONE) {     /* the picture's data, -8 dB (noise) to -24 dB; amber and red where it breaks up (hud_warn.h, hud_link_bars) */
        const float level = link ? ((float)-in->evm10 / 10.0f - 8.0f) / 16.0f : 0.0f;
        *b = (hc_track_t){ .is = v, .name = "VIDEO", .segs = 12, .accent = 1, .lit = hc_lit(level, 12), .alert = !link || in->evm10 < -160 ? 0 : in->evm10 < -140 ? 3 : 4 };
    } else if (v == HV_GOGGLES && in->batt_pct >= 0)
        *b = (hc_track_t){ .is = v, .name = "GOGG", .segs = 20, .lit = hc_lit((float)in->batt_pct / 100.0f, 20), .alert = in->batt_charging || in->batt_pct > 20 ? 0 : in->batt_pct > 10 ? 3 : 4 };
}

static inline void hc_view(hc_view_t *v, const hc_in_t *in) {
    static const osd_telem_t NONE;
    const osd_telem_t *const t = in->t ? in->t : &NONE;
    const osd_look_t *const k = in->look;
    const int link = in->locked && !in->lost;
    memset(v, 0, sizeof *v);
    v->layout = k->layout; v->colour = k->colour; v->scale = hc_scale(in->size);
    int alert = bt_has(t, BT_LAND) ? 2 : bt_has(t, BT_LOW) ? 1 : 0;
    if (bt_has(t, BT_CELL) && in->cell_avg > 2.5f) { const int a = in->cell_avg <= 3.3f ? 2 : in->cell_avg <= 3.5f ? 1 : 0; if (a > alert) alert = a; }
    for (int d = 0; d < 2; d++) {
        hc_side_t *const s = &v->side[d];
        const uint8_t *const slot = k->slot[d];
        int n = 0;
        for (int i = 0; i < 3; i++) if (slot[i] && hc_say(in, t, hc_instead(k, t, slot[i]), alert, &s->fig[n])) n++;
        if (!n && slot[0]) { s->fig[0].is = slot[0]; snprintf(s->fig[0].value, sizeof s->fig[0].value, "--"); }
        for (int i = 0; i < 2; i++) hc_bar(in, t, slot[3 + i], alert, &s->track[i]);
        for (int r = 0; r < 2 && k->layout == OSD_LAYOUT_CANOPY; r++) for (int i = 0, m = 0; i < 4; i++) {
            const int is = slot[HV_ZONE[3 + r] + i];
            hc_word_t *const w = &s->row[r][m];
            hc_figure_t f = { 0 };
            if (is == HV_ANTENNAS) { if (in->ants > 0) { w->is = is; m++; } continue; }
            if (!is || !hc_say(in, t, hc_instead(k, t, is), alert, &f)) continue;
            w->is = f.is; w->alert = f.alert;
            if (is == HV_SATS) snprintf(w->text, sizeof w->text, "SAT %s", f.value);
            else if (is == HV_LINK) snprintf(w->text, sizeof w->text, "LQ %s", f.value);
            else snprintf(w->text, sizeof w->text, "%s%s%s%s", is == HV_ALTITUDE ? "ALT " : is == HV_HOME ? "HOME " : "", f.value, f.unit, is == HV_GOGGLES && in->batt_charging ? " CHG" : "");
            m++;
        }
        s->ants = in->ants;
        for (int i = 0; i < in->ants && i < HC_ANTS; i++) {
            memcpy(s->ant[i].name, in->ant[i].name, sizeof s->ant[i].name);
            s->ant[i].bars = link ? in->ant[i].bars : 0;
            s->ant[i].used = in->ant[i].used;
        }
        s->live = in->armed == 1;
    }
    hc_side_t *const l = &v->side[0], *const r = &v->side[1];
    l->dim = !in->t;
    r->dim = !link;
    /* the upper rails: REC, and what a warning, the arming and the timer have to say; without a picture that on the right */
    l->rec = in->rec > 0;
    const int time = bt_has(t, BT_TIMER) ? (int)t->v[BT_TIMER] : -1;
    if (alert && in->t && in->turn % 2 == 0) { snprintf(l->state, sizeof l->state, "%s", alert == 2 ? "LAND NOW" : "LOW BATT"); l->state_alert = alert; }
    else if (time >= 0 && (in->armed != 0 || (time > 0 && in->turn / 2 % 2))) snprintf(l->state, sizeof l->state, "%d'%02d\"", time / 60, time % 60);
    else if (in->armed >= 0) snprintf(l->state, sizeof l->state, "%s", in->armed ? "ARMED" : "DISARMED");
    if (!link) snprintf(r->state, sizeof r->state, "NO SIGNAL");
}

/* ---- where things are, for a page that lets them be dragged (HC_SPOTS; openofdm.org). zone 0..4 as HV_ZONE, item -1: all of the zone ---- */
#ifdef HC_SPOTS
typedef struct { int32_t side, zone, item, is; float at[8]; } hc_spot_t;       /* four corners on 1920x1080 */
static hc_spot_t hc_spots[96];
static int hc_nspots;
#define HC_SPOT(c, zone, item, is, x0, y0, x1, y1) hc_spot(c, zone, item, is, x0, y0, x1, y1)
#else
#define HC_SPOT(c, zone, item, is, x0, y0, x1, y1) ((void)0)
#endif

/* ---- drawing ---- */
#define HC_DEPTH 3.2f
#define HC_EDGE  14.0f                  /* the content's margin, in dots of the 1200x620 design */
#define HC_RAIL_END 252.0f
/* One blade: from the design's place to the panel's plane, through the slant and the perspective to the screen, and back.
 * Everything on it goes through the same, so ground, rails and letters cannot disagree */
typedef struct {
    uint32_t *px; int oy, h;            /* the card: HC_W wide, its first line on the screen, its lines */
    int left, flat;
    float s, ux, u, lx, rx, by, dy;     /* dy: the design moved down so far */
    float fw, fh, ct, st, ca, sa, cx, cy;
    float sx[HC_W], k[HC_W];            /* of each column: the plane's x before the slant, 1 / its magnification */
} hc_t;

static inline float hc_mx(const hc_t *c, float x) { return c->left ? c->lx + x * c->ux : c->rx - x * c->ux; }
static inline float hc_my(const hc_t *c, float y) { return c->by + (620.0f - 12.0f - y - c->dy) * c->u; }

static inline void hc_begin(hc_t *c, uint32_t *px, int oy, int h, int left, int layout, float s) {
    const float tilt = layout == OSD_LAYOUT_CORNERS ? 0.0f : 0.26f, slant = layout == OSD_LAYOUT_CORNERS ? 0.0f : 0.05934f, over = 0.02f;
    c->px = px; c->oy = oy; c->h = h; c->left = left; c->flat = layout == OSD_LAYOUT_CORNERS;
    c->s = s;
    c->fh = 0.41395f * HC_DEPTH;        /* tan(0.785 / 2) */
    c->fw = c->fh * HC_W / HC_H;
    c->ct = cosf(tilt); c->st = left ? sinf(tilt) : -sinf(tilt);
    const float to = c->fw - over, at = to * HC_DEPTH / (c->ct * HC_DEPTH + to * sinf(tilt)), mag = HC_DEPTH / (HC_DEPTH - sinf(tilt) * at);
    c->ux = 2.0f * c->fw / 1200.0f * s / mag;
    c->u = 2.0f * c->fh / 620.0f * s / mag;
    c->lx = -at; c->rx = at;
    c->by = (over - c->fh) / mag;
    c->dy = layout == OSD_LAYOUT_SLIM ? 44.0f : layout == OSD_LAYOUT_CORNERS ? 52.0f : 0.0f;
    c->ca = cosf(slant); c->sa = left ? sinf(slant) : -sinf(slant);
    c->cx = hc_mx(c, 56.0f); c->cy = c->by + (620.0f - 12.0f - 502.0f) * c->u;
    for (int x = 0; x < HC_W; x++) {
        const float a = (((float)x + 0.5f) / HC_W - 0.5f) * 2.0f * c->fw, d = c->ct * HC_DEPTH - a * c->st;
        c->sx[x] = a * HC_DEPTH / d;
        c->k[x] = c->ct * HC_DEPTH / d;
    }
}
static inline void hc_to_screen(const hc_t *c, float x, float y, float *px, float *py) {
    const float dx = x - c->cx, dy = y - c->cy, sx = c->cx + dx * c->ca - dy * c->sa, sy = c->cy + dx * c->sa + dy * c->ca;
    const float m = HC_DEPTH / (HC_DEPTH + sx * c->st);
    *px = (0.5f + sx * c->ct * m / (2.0f * c->fw)) * HC_W;
    *py = (0.5f - sy * m / (2.0f * c->fh)) * HC_H - (float)c->oy;
}
#ifdef HC_SPOTS
static inline void hc_spot(const hc_t *c, int zone, int item, int is, float x0, float y0, float x1, float y1) {
    if (hc_nspots >= (int)(sizeof hc_spots / sizeof hc_spots[0])) return;
    hc_spot_t *const s = &hc_spots[hc_nspots++];
    if (x0 > x1) { const float x = x0; x0 = x1; x1 = x; }
    s->side = !c->left; s->zone = zone; s->item = item; s->is = is;
    hc_to_screen(c, x0, y1, &s->at[0], &s->at[1]); hc_to_screen(c, x1, y1, &s->at[2], &s->at[3]);
    hc_to_screen(c, x1, y0, &s->at[4], &s->at[5]); hc_to_screen(c, x0, y0, &s->at[6], &s->at[7]);
    for (int i = 1; i < 8; i += 2) s->at[i] += (float)c->oy;
}
#endif
typedef struct { int x0, y0, x1, y1; } hc_box_t;
/* The dots that a rectangle of the plane can touch */
static inline hc_box_t hc_box(const hc_t *c, float x0, float y0, float x1, float y1) {
    float lx = 1e9f, ly = 1e9f, hx = -1e9f, hy = -1e9f;
    for (int i = 0; i < 4; i++) {
        float x, y;
        hc_to_screen(c, i & 1 ? x1 : x0, i & 2 ? y1 : y0, &x, &y);
        lx = x < lx ? x : lx; hx = x > hx ? x : hx; ly = y < ly ? y : ly; hy = y > hy ? y : hy;
    }
    return (hc_box_t){ (int)hc_clamp(lx - 1.0f, 0, HC_W), (int)hc_clamp(ly - 1.0f, 0, (float)c->h), (int)hc_clamp(hx + 2.0f, 0, HC_W), (int)hc_clamp(hy + 2.0f, 0, (float)c->h) };
}
/* The plane's place under a dot; returns how large the dot is there */
static inline float hc_plane(const hc_t *c, int px, int py, float *x, float *y) {
    const float sy = (0.5f - ((float)(py + c->oy) + 0.5f) / HC_H) * 2.0f * c->fh * c->k[px], dx = c->sx[px] - c->cx, dy = sy - c->cy;
    *x = c->cx + dx * c->ca + dy * c->sa;
    *y = c->cy - dx * c->sa + dy * c->ca;
    return 2.0f * c->fh / HC_H * c->k[px];
}
static inline void hc_dot(const hc_t *c, int px, int py, uint32_t rgb, float a) {
    if (a <= 0.004f) return;
    const uint32_t al = (uint32_t)(hc_clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f), ia = 255u - al;
    uint32_t *const d = c->px + (size_t)py * HC_W + (size_t)px, w = *d;
    uint32_t out = 0;
    for (int sh = 0; sh < 24; sh += 8) out |= (((rgb >> sh & 255u) * al + (w >> sh & 255u) * ia + 127u) / 255u) << sh;
    *d = out | (al + ((w >> 24) * ia + 127u) / 255u) << 24;
}
static inline float hc_in(float v, float lo, float hi, float dot) {      /* how much of a dot at v is between lo and hi */
    const float a = hc_clamp((v - lo) / dot + 0.5f, 0.0f, 1.0f), b = hc_clamp((hi - v) / dot + 0.5f, 0.0f, 1.0f);
    return a + b - 1.0f > 0.0f ? a + b - 1.0f : 0.0f;
}

static inline void hc_rect(const hc_t *c, float x0, float y0, float x1, float y1, uint32_t rgb, float a) {
    const hc_box_t b = hc_box(c, x0, y0, x1, y1);
    for (int py = b.y0; py < b.y1; py++) for (int px = b.x0; px < b.x1; px++) {
        float x, y;
        const float d = hc_plane(c, px, py, &x, &y);
        hc_dot(c, px, py, rgb, a * hc_in(x, x0, x1, d) * hc_in(y, y0, y1, d));
    }
}

/* The ground: strong at the screen's edge, gone at its tip */
static inline void hc_ground(const hc_t *c, float bottom, uint32_t rgb, float strength) {
    const float X[4] = { -60.0f, 156.0f, 252.0f, 300.0f }, A[4] = { 0.66f, 0.34f, 0.11f, 0.0f }, top = 462.0f, mid = (top + bottom) / 2.0f;
    const float a0 = hc_mx(c, X[0]), a1 = hc_mx(c, X[3]);
    const hc_box_t b = hc_box(c, a0 < a1 ? a0 : a1, hc_my(c, bottom), a0 < a1 ? a1 : a0, hc_my(c, top));
    for (int py = b.y0; py < b.y1; py++) for (int px = b.x0; px < b.x1; px++) {
        float x, y;
        const float d = hc_plane(c, px, py, &x, &y), e = c->left ? (x - c->lx) / c->ux : (c->rx - x) / c->ux;
        if (e >= X[3]) continue;
        int i = 0;
        while (i < 2 && e >= X[i + 1]) i++;
        const float t = hc_clamp((e - X[i]) / (X[i + 1] - X[i]), 0.0f, 1.0f), close = i == 2 ? t : 0.0f;
        const float hi = hc_my(c, top + (mid - top) * close), lo = hc_my(c, bottom + (mid - bottom) * close);
        hc_dot(c, px, py, rgb, strength * (A[i] + (A[i + 1] - A[i]) * t) * hc_in(y, lo, hi, d));
    }
}

/* A rail at the design's y, from the screen's edge to HC_RAIL_END, thinning out from its middle, open between gap[0] and gap[1] */
static inline void hc_rail(const hc_t *c, float at, const float gap[2], uint32_t rgb, float strength) {
    const float th = 2.2f * c->u, y0 = hc_my(c, at) - th / 2.0f, y1 = y0 + th, a0 = hc_mx(c, -60.0f), a1 = hc_mx(c, HC_RAIL_END);
    const hc_box_t b = hc_box(c, a0 < a1 ? a0 : a1, y0, a0 < a1 ? a1 : a0, y1);
    for (int py = b.y0; py < b.y1; py++) for (int px = b.x0; px < b.x1; px++) {
        float x, y;
        const float d = hc_plane(c, px, py, &x, &y), e = c->left ? (x - c->lx) / c->ux : (c->rx - x) / c->ux, cov = hc_in(y, y0, y1, d);
        if (cov <= 0.0f || e >= HC_RAIL_END) continue;
        const float t = hc_clamp((e - HC_RAIL_END / 2.0f) / (HC_RAIL_END / 2.0f), 0.0f, 1.0f);
        hc_dot(c, px, py, rgb, 0.8f * strength * (1.0f - t * t) * cov * (1.0f - hc_in(e, gap[0], gap[1], d / c->ux)));
    }
}

/* ---- letters. size: the height of a line (64 for an em of 40), as the design counts ---- */
static inline const hf_glyph_t *hc_glyph(char ch) { const int i = (uint8_t)ch - HF_FIRST; return &HF_GLYPH[i < 0 || i >= HF_COUNT ? 0 : i]; }
static inline float hc_width(const char *s, float size) {
    float w = 0.0f;
    for (; *s; s++) w += hc_glyph(*s)->adv;
    return w * size * (40.0f / 64.0f) / HF_EM;
}
static inline float hc_ink(const hf_glyph_t *g, int x, int y) {
    if (x < 0 || y < 0 || x >= g->w || y >= g->h) return 0.0f;
    const uint8_t v = HF_INK[g->at + (uint32_t)(y * g->w + x) / 2u];
    return (float)(x & 1 ? v & 15u : v >> 4);
}
static inline float hc_ink_at(const hf_glyph_t *g, float u, float v) {
    u -= 0.5f; v -= 0.5f;
    const float fu = floorf(u), fv = floorf(v), a = u - fu, b = v - fv;
    const int x = (int)fu, y = (int)fv;
    return ((hc_ink(g, x, y) * (1 - a) + hc_ink(g, x + 1, y) * a) * (1 - b) + (hc_ink(g, x, y + 1) * (1 - a) + hc_ink(g, x + 1, y + 1) * a) * b) / 15.0f;
}
static inline void hc_glyphs(const hc_t *c, const char *s, float x, float base, float size, uint32_t rgb, float a) {
    const float e = size * (40.0f / 64.0f) / HF_EM;             /* one of the font's dots on the plane */
    for (; *s; s++) {
        const hf_glyph_t *const g = hc_glyph(*s);
        const float x0 = x + (float)g->left * e, y1 = base + (float)g->top * e;
        x += g->adv * e;
        if (!g->w) continue;
        const hc_box_t b = hc_box(c, x0, y1 - (float)g->h * e, x0 + (float)g->w * e, y1);
        for (int py = b.y0; py < b.y1; py++) for (int px = b.x0; px < b.x1; px++) {
            float wx, wy;
            const float f = hc_plane(c, px, py, &wx, &wy) / e, u = (wx - x0) / e, v = (y1 - wy) / e;     /* f: the font's dots in one of the screen */
            const int n = f <= 1.0f ? 1 : f >= 7.0f ? 7 : (int)ceilf(f);
            float sum = 0.0f;
            for (int j = 0; j < n; j++) for (int i = 0; i < n; i++)
                sum += hc_ink_at(g, u + (((float)i + 0.5f) / (float)n - 0.5f) * f, v + (((float)j + 0.5f) / (float)n - 0.5f) * f);
            hc_dot(c, px, py, rgb, a * sum / (float)(n * n));
        }
    }
}
/* right 1: s ends at x. base: the line it stands on. Returns its width */
static inline float hc_text(const hc_t *c, const char *s, float x, float base, float size, int right, uint32_t rgb, float a) {
    const float w = hc_width(s, size), o = 1.5f * 2.0f * c->fh / HC_H;
    if (right) x -= w;
    if (c->flat) for (int i = 0; i < 8; i++) {                  /* no ground under it: a dark edge */
        static const float D[8][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { -.7f, -.7f }, { .7f, .7f }, { -.7f, .7f }, { .7f, -.7f } };
        hc_glyphs(c, s, x + D[i][0] * o, base + D[i][1] * o, size, 0x000000u, 0.42f * a);
    }
    hc_glyphs(c, s, x, base, size, rgb, a);
    return w;
}
/* As wide whatever digits it has, so that what follows does not shake */
static inline float hc_steady(const char *s, float size) {
    char z[16];
    size_t i = 0;
    for (; s[i] && i < sizeof z - 1; i++) z[i] = s[i] >= '0' && s[i] <= '9' ? '0' : s[i];
    z[i] = 0;
    return hc_width(z, size);
}

/* ---- the icons, in a box of 32: a quad from above, twin lenses ---- */
static inline float hc_seg_d(float x, float y, float ax, float ay, float bx, float by) {
    const float dx = bx - ax, dy = by - ay, t = hc_clamp(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
    return hypotf(x - ax - t * dx, y - ay - t * dy);
}
static inline float hc_icon_d(int icon, float x, float y) {      /* the distance to its strokes, less half their width */
    if (icon == HC_ICON_DRONE) {
        const float ax = fabsf(x - 16.0f), ay = fabsf(y - 16.0f);
        const float ring = fabsf(hypotf(ax - 8.5f, ay - 8.5f) - 4.2f) - 1.2f, arm = hc_seg_d(ax, ay, 0.0f, 0.0f, 5.5f, 5.5f) - 1.3f;
        return ring < arm ? ring : arm;
    }
    const float qx = fabsf(fabsf(x - 16.0f) - 7.5f) - (6.1f - 4.0f), qy = fabsf(y - 16.0f) - (5.6f - 4.0f);
    const float out = hypotf(qx > 0 ? qx : 0, qy > 0 ? qy : 0) + (qx > qy ? (qx < 0 ? qx : 0) : (qy < 0 ? qy : 0)) - 4.0f;
    const float lens = fabsf(out) - 1.2f, bridge = hc_seg_d(x, y, 14.6f, 16.0f, 17.4f, 16.0f) - 1.2f;
    return lens < bridge ? lens : bridge;
}
/* In a slot of w x h whose left end is x, middle on y */
static inline void hc_icon(const hc_t *c, int icon, float x, float y, float w, float h, uint32_t rgb, float a) {
    const float inkw = icon == HC_ICON_DRONE ? 27.8f : 29.6f, inkh = icon == HC_ICON_DRONE ? 27.8f : 13.6f;
    const float e = w / inkw < h / inkh ? w / inkw : h / inkh, mx = x + w / 2.0f;
    const hc_box_t b = hc_box(c, x, y - h / 2.0f, x + w, y + h / 2.0f);
    for (int py = b.y0; py < b.y1; py++) for (int px = b.x0; px < b.x1; px++) {
        float wx, wy;
        const float d = hc_plane(c, px, py, &wx, &wy) / e;
        hc_dot(c, px, py, rgb, a * hc_clamp(0.5f - hc_icon_d(icon, (wx - mx) / e + 16.0f, (y - wy) / e + 16.0f) / d, 0.0f, 1.0f));
    }
}

/* A track of blocks, tall at the screen's edge and smaller inwards; those that are not lit stay faintly there */
static inline void hc_track(const hc_t *c, const hc_track_t *t, float from, float w, float y, float h, uint32_t rgb, float a, float lo, float hi) {
    const float taper = 0.32f, pitch = w / ((float)t->segs * (1.0f - taper / 2.0f)), dir = c->left ? 1.0f : -1.0f;
    for (int i = 0; i < t->segs; i++) {
        const float q = t->segs > 1 ? (float)i / (float)(t->segs - 1) : 0.0f, sc = 1.0f - taper * q, sw = pitch * (10.0f / 13.0f) * sc, sh = h * sc;
        const float x0 = dir > 0 ? from : from - sw, y0 = y + (h - sh) / 2.0f;
        if (c->flat) hc_rect(c, x0 - c->u * 0.8f, y0 - c->u * 0.8f, x0 + sw + c->u * 0.8f, y0 + sh + c->u * 0.8f, 0x000000u, 0.35f * a);
        hc_rect(c, x0, y0, x0 + sw, y0 + sh, rgb, a * (i < t->lit ? hi - (hi - lo) * q : 0.16f));
        from += dir * (sw + pitch * (3.0f / 13.0f) * sc);
    }
}

static inline void hc_side(const hc_t *c, const hc_view_t *v, const hc_side_t *s) {
    const hc_theme_t *const th = &HC_THEME[v->colour];
    const int left = c->left, full = v->layout == OSD_LAYOUT_CANOPY;
    const float dir = left ? 1.0f : -1.0f, dim = s->dim ? 0.55f : 1.0f, sd = c->s;
    const float big = 0.185f * sd, unit = 0.082f * sd, small = 0.055f * sd, row = 0.058f * sd, label = 0.040f * sd, state = 0.125f * sd;
    const float edge = hc_mx(c, HC_EDGE), bottom = full ? 596.0f : 552.0f;
    if (!c->flat) hc_ground(c, bottom - 6.0f, th->ground, s->dim ? 0.7f : 1.0f);

    /* the figures: one line, the units a step below their figure */
    const float line = hc_my(c, 512.0f) + 0.25f * big;
    float x = edge, state_x = HC_EDGE + 46.0f;
    HC_SPOT(c, 0, -1, 0, edge, line - 0.02f * sd, hc_mx(c, 276.0f), line + 0.55f * big);
    for (int i = 0; i < 3; i++) {
        const hc_figure_t *const f = &s->fig[i];
        if (!f->value[0]) break;
        const float vs = i ? unit : big, us = !i && strlen(f->unit) <= 2 ? unit : small;
        const float wide = hc_steady(f->value, vs) + hc_width(f->unit, us);
        if (i) {
            if (fabsf(x + dir * wide - edge) / c->ux > 262.0f) break;       /* no room: rather none than half of it */
            hc_text(c, "\x7f", x, line, unit, !left, th->text, 0.42f * dim);
            x += dir * (hc_width("\x7f", unit) + 10.0f * c->u);
            if (i == 1) state_x = left ? (x - c->lx) / c->ux : (c->rx - x) / c->ux;
        }
        const uint32_t rgb = f->alert == 2 ? th->crit : f->alert ? th->warn : th->text;
        const float va = dim * (i ? 0.88f : 1.0f), ua = dim * 0.72f;
        if (left) {
            hc_text(c, f->value, x, line, vs, 0, rgb, va);
            hc_text(c, f->unit, x + hc_steady(f->value, vs), line, us, 0, rgb, ua);
        } else {
            hc_text(c, f->unit, x, line, us, 1, rgb, ua);
            hc_text(c, f->value, x - hc_width(f->unit, us), line, vs, 1, rgb, va);
        }
        HC_SPOT(c, 0, i, f->is, x, line - 0.02f * sd, x + dir * wide, line + (i ? 0.62f : 0.55f) * vs);
        x += dir * (wide + 10.0f * c->u);
    }

    /* the rails, the upper one open for REC and the state's word */
    const uint32_t rail = s->live ? th->accent : HC_REST;
    float gap[2] = { 0.0f, 0.0f };
    const float mid = hc_my(c, 456.0f);
    if (s->state[0] || s->rec) {
        const float w = hc_width(s->state, state) / c->ux, rw = s->rec ? 8.4f + 6.0f + hc_width("REC", row) / c->ux + (s->state[0] ? 14.0f : 0.0f) : 0.0f;
        float at = left ? state_x : HC_EDGE + 46.0f;
        if (at + rw + w > 290.0f) at = 290.0f - rw - w;
        gap[0] = at - 8.0f; gap[1] = at + rw + w + 10.0f;
        if (s->rec) {
            const float q = 4.2f, mx = hc_mx(c, at + q), my = mid, rr = q * c->u * 1.1f;
            const hc_box_t b = hc_box(c, mx - rr, my - rr, mx + rr, my + rr);
            for (int py = b.y0; py < b.y1; py++) for (int px = b.x0; px < b.x1; px++) {
                float wx, wy;
                const float d = hc_plane(c, px, py, &wx, &wy);
                hc_dot(c, px, py, HC_RED, hc_clamp((rr - hypotf(wx - mx, wy - my)) / d + 0.5f, 0.0f, 1.0f));
            }
            hc_text(c, "REC", hc_mx(c, at + 14.4f), mid - 0.25f * row, row, 0, s->live ? th->accent : th->text, 1.0f);
        }
        const uint32_t rgb = s->state_alert == 2 ? th->crit : s->state_alert ? th->warn : rail;
        hc_text(c, s->state, hc_mx(c, at + rw), mid - 0.25f * state, state, !left, rgb, 1.0f);
    }
    if (!c->flat) {
        static const float NONE[2] = { -500.0f, -400.0f };
        hc_rail(c, 456.0f, gap[1] > gap[0] ? gap : NONE, rail, s->dim ? 0.7f : 1.0f);
        hc_rail(c, bottom, NONE, rail, s->dim ? 0.7f : 1.0f);
    }

    /* the tracks, both from behind the wider of their names */
    float lw = 0.0f;
    for (int i = 0; i < 2; i++) if (s->track[i].is && hc_width(s->track[i].name, label) > lw) lw = hc_width(s->track[i].name, label);
    for (int i = 0; i < 2; i++) {
        const hc_track_t *const t = &s->track[i];
        HC_SPOT(c, 1 + i, -1, 0, edge, hc_my(c, i ? 540.5f : 531.5f), hc_mx(c, 276.0f), hc_my(c, i ? 532.0f : 521.5f));
        if (!t->is) continue;
        HC_SPOT(c, 1 + i, 0, t->is, edge, hc_my(c, i ? 540.5f : 531.5f), hc_mx(c, 271.0f), hc_my(c, i ? 532.0f : 521.5f));
        const uint32_t own = t->accent ? th->accent : th->data, rgb = t->alert == 4 ? HC_RED : t->alert == 3 ? HC_AMBER : t->alert == 2 ? th->crit : t->alert ? th->warn : own;
        const float from = edge + dir * (lw + 12.0f * c->ux), w = fabsf(hc_mx(c, 271.0f) - from);
        hc_text(c, t->name, edge, hc_my(c, i ? 537.0f : 527.0f) + 0.25f * label, label, !left, t->alert || t->accent ? rgb : th->text, dim);
        hc_track(c, t, from, w, hc_my(c, i ? 534.0f : 525.0f), (i ? 4.0f : 9.0f) * c->u, rgb, dim, i ? 0.60f : 0.70f, 1.0f);
    }

    /* the rows, each with the sign of whose figures they are */
    const float ih = 14.0f * c->u, iw = ih * 1.35f, ig = 8.0f * c->ux;
    for (int i = 0; full && i < 2; i++) {
        const float base = hc_my(c, i ? 584.0f : 560.0f) + 0.25f * row, up = base + 0.25f * row, sep = hc_width(" \x7f ", row);
        const float rd = i && left ? 1.0f : dim;                /* the goggles' own figures are never old */
        float at = edge + dir * (iw + ig);
        HC_SPOT(c, 3 + i, -1, 0, at, base - 0.2f * row, hc_mx(c, 272.0f), base + 0.62f * row);
        int n = 0;
        while (n < 4 && s->row[i][n].is) n++;
        if (n) hc_icon(c, i ? HC_ICON_GOGGLES : HC_ICON_DRONE, left ? edge : edge - iw, up, iw, ih, th->text, rd);
        for (int q = 0, drawn = 0; q < n; q++) {                /* from the edge inwards: on the right the last one first */
            const int k = left ? q : n - 1 - q;
            const hc_word_t *const w = &s->row[i][k];
            const float bw = 2.6f * c->ux, bg = 1.3f * c->ux, one = 4.0f * bw + 3.0f * bg + 3.0f * c->ux;
            float wide = 0.0f;
            if (w->is != HV_ANTENNAS) wide = hc_width(w->text, row);
            else for (int a = 0; a < s->ants; a++) wide += one + hc_width(s->ant[a].name, row) + (a ? 9.0f * c->ux : 0.0f);
            const float from = drawn ? sep : 0.0f;
            if (fabsf(at + dir * (from + wide) - edge) / c->ux > 284.0f) break;         /* no room: rather none than half of it */
            if (drawn++) { hc_text(c, " \x7f ", at, base, row, !left, th->text, rd); at += dir * sep; }
            HC_SPOT(c, 3 + i, k, w->is, at, base - 0.2f * row, at + dir * wide, base + 0.62f * row);
            const float x0 = left ? at : at - wide;
            float xa = x0;
            if (w->is != HV_ANTENNAS) hc_text(c, w->text, x0, base, row, 0, w->alert == 2 ? HC_RED : w->alert ? HC_AMBER : th->text, rd);
            else for (int a = 0; a < s->ants; a++) {     /* each antenna: its name, four bars */
                const float on = s->ant[a].used ? rd : 0.4f * rd;
                xa += hc_text(c, s->ant[a].name, xa, base, row, 0, th->text, on) + 3.0f * c->ux;
                for (int b = 0; b < 4; b++, xa += bw + bg) {
                    const float bh = (3.5f + 2.5f * (float)b) * c->u;
                    hc_rect(c, xa, base, xa + bw, base + bh, b < s->ant[a].bars ? th->data : th->text, on * (b < s->ant[a].bars ? 1.0f : 0.22f));
                }
                xa += 9.0f * c->ux - bg;
            }
            at += dir * wide;
        }
    }
}

/* The lines of the screen that a layout takes at the bottom, and the columns of each blade */
static inline int hc_card_h(int layout, float scale) {
    const int h = (int)((layout == OSD_LAYOUT_CANOPY ? 332.0f : layout == OSD_LAYOUT_SLIM ? 266.0f : 208.0f) * scale) + 8;
    return h > HC_CARD_H ? HC_CARD_H : h;
}
static inline int hc_side_w(float scale) { const int w = (int)(460.0f * scale) + 60; return w > HC_W / 2 ? HC_W / 2 : w; }

/* One blade (0 left, 1 right) into the card px, HC_W wide, whose lines are the screen's from HC_H - h on; premultiplied. Its
 * place is cleared first */
static inline void hc_draw(uint32_t *px, int h, const hc_view_t *v, int side) {
    static hc_t c;                      /* large; one thread draws */
    const int w = hc_side_w(v->scale), x0 = side ? HC_W - w : 0;
    for (int y = 0; y < h; y++) memset(px + (size_t)y * HC_W + (size_t)x0, 0, (size_t)w * 4u);
    hc_begin(&c, px, HC_H - h, h, !side, v->layout, v->scale);
    hc_side(&c, v, &v->side[side]);
}

/* The OSD's grid under a layout: its own elements out, the rest of the corners moved up (osd_telem_take) */
static inline void hc_make_room(ofdm_osd_t *o, const osd_look_t *l, int size, int w, int h) {
    if (!OSD_BLADES(l->layout) || o->cols <= 0 || o->rows <= 0) return;
    if (l->bf == OSD_BF_OFF) { memset(o->cell, 0, sizeof o->cell); return; }
    if (l->bf == OSD_BF_ALL) return;
    const osd_geom_t g = osd_geom(w, h, o->cols, o->rows, l);
    const float s = hc_scale(size);
    osd_telem_t t;
    osd_telem_read(o, &t, NULL);
    const int y = (HC_H - hc_card_h(l->layout, s)) * h / HC_H, x = (int)(440.0f * s) * w / HC_W;
    int top = (y - g.y0) / g.ch, side = (x - g.x0) / g.cw + 1;
    if (side < 0) side = 0;
    if (side > o->cols / 2 - 6) side = o->cols / 2 - 6;         /* the middle stays the flight controller's */
    osd_telem_take(o, hc_shows(l, &t), top, side);
}
#endif /* OFDM_HUD_CANOPY_H */
