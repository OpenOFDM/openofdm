/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * osd_look — the OSD's fine settings: data/open_ofdm/osd.conf, key=value. The mod's menu has room for a few settings only,
 * so they are set on the channel list's OSD page (osd_page.c) or by hand:
 *     font=auto | <name>.bmp      a file of fonts/ beside it or the card's OpenOFDM/fonts (osd_card.h)
 *     size=full | hdzero | 70..99 the grid over the whole picture, as large as on the HDZero goggles, or percent of full
 *     x=-300..300, y=-170..170    moved right and down, in dots of a 1920x1080 picture; never over its edge
 *     bright=40..100              percent; the edge round the characters stays black
 *     outline=1 | 0               that edge
 *     hide=position,altitude,...  elements that are not shown (OSD_EL_KEY in osd_filter.h)
 *     hide_areas=13               ninths of the grid that are not shown, 1 top left, 3 top right, ... 9 bottom right
 *     layout=classic | standard | canopy | slim | corners    what lies over the picture: the flight controller's OSD and the
 *                                 HUD's strip; that OSD alone; or one of hud_canopy.h's
 *     colour=kestrel | ember | ice | mono | violet    the colours of those
 *     bf=rest | all | off         the flight controller's OSD beside them: without what they show, whole, or not at all
 *     left=cell,current|cell,sag|mode,pack|goggles   what those show: three figures, two bars, two rows (OSD_VALUE_KEY); right= too
 *     place=cell:17.12,mah:-,...  an element of the flight controller's OSD (OSD_PLACE_KEY) with its symbol in row 17, column 12 of
 *                                 53x20 instead of where the flight controller has it; -: not shown
 * openofdm.org writes the last three. What is missing or not understood is as without the file. Pure C, no I/O.
 */
#ifndef OFDM_OSD_LOOK_H
#define OFDM_OSD_LOOK_H
#include "dev_conf.h"
#include "osd_filter.h"
#include "osd_font_file.h"

#define OSD_CONF_FILE "osd.conf"
#define OSD_CONF_MAX  2048

enum { OSD_LAYOUT_CLASSIC, OSD_LAYOUT_STANDARD, OSD_LAYOUT_CANOPY, OSD_LAYOUT_SLIM, OSD_LAYOUT_CORNERS, OSD_LAYOUTS };
enum { OSD_COLOUR_KESTREL, OSD_COLOUR_EMBER, OSD_COLOUR_ICE, OSD_COLOUR_MONO, OSD_COLOUR_VIOLET, OSD_COLOURS };
enum { OSD_BF_REST, OSD_BF_ALL, OSD_BF_OFF, OSD_BFS };
static const char *const OSD_LAYOUT_KEY[OSD_LAYOUTS] = { "classic", "standard", "canopy", "slim", "corners" };
static const char *const OSD_COLOUR_KEY[OSD_COLOURS] = { "kestrel", "ember", "ice", "mono", "violet" };
static const char *const OSD_BF_KEY[OSD_BFS] = { "rest", "all", "off" };

/* What a layout can show, by its place: figures 0..2, bars 3..4, the rows 5..8 and 9..12 */
enum { HV_NONE, HV_CELL, HV_PACK, HV_CURRENT, HV_MAH, HV_SPEED, HV_ALTITUDE, HV_HOME, HV_SATS, HV_LINK, HV_RSSI, HV_TIMER, HV_MODE,
       HV_SIGNAL, HV_CHANNEL, HV_FREQ, HV_VIDEO, HV_GOGGLES, HV_ANTENNAS, HV_SAG, HV_QUALITY, HV_COUNT };
static const char *const OSD_VALUE_KEY[HV_COUNT] = { "-", "cell", "pack", "current", "mah", "speed", "altitude", "home", "satellites", "link", "rssi", "timer", "mode",
                                                     "signal", "channel", "frequency", "video", "goggles", "antennas", "sag", "quality" };
#define HV_ZONES 5
#define HV_SLOTS 13
static const uint8_t HV_ZONE[HV_ZONES + 1] = { 0, 3, 4, 5, 9, 13 };     /* the figures, bar, bar, row, row: their first places */
/* May value v stand in zone z? */
static inline int hv_fits(int z, int v) {
    if (v <= HV_NONE || v >= HV_COUNT) return 0;
    if (z == 1 || z == 2) return v == HV_CELL || v == HV_SAG || v == HV_LINK || v == HV_QUALITY || v == HV_GOGGLES;
    return v != HV_SAG && v != HV_QUALITY && (z > 2 || v != HV_ANTENNAS);
}
#define HV_LEFT  { HV_CELL, HV_CURRENT, 0,  HV_CELL, HV_SAG,  HV_MODE, HV_PACK, HV_MAH, HV_SATS,  HV_GOGGLES }
#define HV_RIGHT { HV_SPEED, HV_SIGNAL, HV_HOME,  HV_LINK, HV_QUALITY,  HV_CHANNEL, HV_FREQ, HV_VIDEO, HV_ALTITUDE,  HV_ANTENNAS }

/* The elements that can have a place of their own */
enum { OP_SATS, OP_LAT, OP_LON, OP_ALTITUDE, OP_HOME, OP_ARROW, OP_SPEED, OP_DISTANCE, OP_PACK, OP_CELL, OP_CURRENT, OP_MAH, OP_ON_TIMER,
       OP_TIMER, OP_LINK, OP_RSSI, OP_MODE, OP_COUNT };
static const char *const OSD_PLACE_KEY[OP_COUNT] = { "satellites", "latitude", "longitude", "altitude", "home", "arrow", "speed", "distance", "pack", "cell", "current",
                                                     "mah", "on_timer", "timer", "link", "rssi", "mode" };
#define OP_HIDDEN (-1)

typedef struct {
    char font[OSD_NAME_MAX];            /* "": by the flight controller */
    int  size;                          /* percent, or OSD_SIZE_HDZERO */
    int  x, y, bright, outline;
    unsigned hide, areas;               /* bits OSD_EL_*; bits 0..8 (osd_filter.h) */
    int  layout, colour, bf;            /* OSD_LAYOUT_*, OSD_COLOUR_*, OSD_BF_* */
    uint8_t slot[2][HV_SLOTS + 3];      /* left, right: HV_*; the lists without gaps (+ 3: no padding, it is compared) */
    int  place[OP_COUNT];               /* 1 + row * 64 + column on 53x20; 0: as it comes; OP_HIDDEN */
} osd_look_t;

#define OSD_SIZE_FULL   100
#define OSD_SIZE_MIN    70
#define OSD_SIZE_HDZERO 0
#define OSD_X_MAX       300
#define OSD_Y_MAX       170
#define OSD_BRIGHT_MIN  40
#define OSD_LOOK_DEFAULT ((osd_look_t){ .font = "", .size = OSD_SIZE_FULL, .bright = 100, .outline = 1, .slot = { HV_LEFT, HV_RIGHT } })
#define OSD_BLADES(layout) ((layout) >= OSD_LAYOUT_CANOPY)      /* one of hud_canopy.h's */

/* A whole number of lo..hi, or what was there: a value out of range is a slip, not a wish */
static inline void osd_conf_int(const char *text, const char *key, int lo, int hi, int *to) {
    char v[32], *end;
    if (!ofdm_conf_value(text, key, v, sizeof v) || !v[0]) return;
    const long n = strtol(v, &end, 10);
    if (!*end && n >= lo && n <= hi) *to = (int)n;
}

/* One of n names, or what was there */
static inline void osd_conf_name(const char *text, const char *key, const char *const *names, int n, int *to) {
    char v[32];
    if (!ofdm_conf_value(text, key, v, sizeof v)) return;
    for (int i = 0; i < n; i++) if (!strcmp(v, names[i])) *to = i;
}

/* left=, right=, four parts with | between: figures, bars, row, row. What does not belong there, is there twice or one too
 * many is left out; a bar keeps its place, the others close up */
static inline void osd_slots_read(const char *v, uint8_t to[HV_SLOTS + 3]) {
    static const uint8_t FROM[4] = { 0, 3, 5, 9 }, END[4] = { 3, 5, 9, 13 };
    memset(to, 0, HV_SLOTS + 3);
    for (int part = 0; part < 4; part++) {
        int at = FROM[part];
        for (;; v++) {
            const size_t k = strcspn(v, ",|");
            int is = 0;
            for (int i = 1; i < HV_COUNT; i++) if (strlen(OSD_VALUE_KEY[i]) == k && !strncmp(v, OSD_VALUE_KEY[i], k)) is = i;
            if (!hv_fits(part == 0 ? 0 : part == 1 ? 1 : 3, is) || memchr(to + FROM[part], is, (size_t)(END[part] - FROM[part]))) is = 0;
            if (at < END[part] && (is || part == 1)) to[at++] = (uint8_t)is;
            v += k;
            if (*v != ',') break;
        }
        if (*v == '|') v++;
    }
}
static inline int osd_slots_write(const uint8_t s[HV_SLOTS + 3], char *out, size_t cap) {
    int n = 0;
    out[0] = 0;
    for (int z = 0; z < HV_ZONES; z++) {
        for (int i = HV_ZONE[z], k = 0; i < HV_ZONE[z + 1]; i++)
            if (s[i] || z == 1 || z == 2) n += snprintf(out + n, cap - (size_t)n, "%s%s", k++ ? "," : "", OSD_VALUE_KEY[s[i]]);
        if (z < HV_ZONES - 1) n += snprintf(out + n, cap - (size_t)n, "%s", z == 1 ? "," : "|");
    }
    return n;
}

static inline void osd_look_read(osd_look_t *l, const char *text) {
    char v[320];
    *l = OSD_LOOK_DEFAULT;
    if (ofdm_conf_value(text, "font", v, sizeof v) && osd_font_name_ok(v)) snprintf(l->font, sizeof l->font, "%s", v);
    osd_conf_int(text, "size", OSD_SIZE_MIN, OSD_SIZE_FULL, &l->size);
    if (ofdm_conf_value(text, "size", v, sizeof v) && !strcmp(v, "hdzero")) l->size = OSD_SIZE_HDZERO;
    osd_conf_int(text, "x", -OSD_X_MAX, OSD_X_MAX, &l->x);
    osd_conf_int(text, "y", -OSD_Y_MAX, OSD_Y_MAX, &l->y);
    osd_conf_int(text, "bright", OSD_BRIGHT_MIN, 100, &l->bright);
    osd_conf_int(text, "outline", 0, 1, &l->outline);
    osd_conf_name(text, "layout", OSD_LAYOUT_KEY, OSD_LAYOUTS, &l->layout);
    osd_conf_name(text, "colour", OSD_COLOUR_KEY, OSD_COLOURS, &l->colour);
    osd_conf_name(text, "bf", OSD_BF_KEY, OSD_BFS, &l->bf);
    if (ofdm_conf_value(text, "left", v, sizeof v)) osd_slots_read(v, l->slot[0]);
    if (ofdm_conf_value(text, "right", v, sizeof v)) osd_slots_read(v, l->slot[1]);
    if (ofdm_conf_value(text, "place", v, sizeof v))
        for (const char *p = v; *p; p += strcspn(p, ","), p += *p == ',') {
            const size_t n = strcspn(p, ":,");
            for (int i = 0; i < OP_COUNT && p[n] == ':'; i++) if (strlen(OSD_PLACE_KEY[i]) == n && !strncmp(p, OSD_PLACE_KEY[i], n)) {
                char *end;
                if (p[n + 1] == '-') { l->place[i] = OP_HIDDEN; break; }
                const long r = strtol(p + n + 1, &end, 10), c = *end == '.' ? strtol(end + 1, &end, 10) : -1;
                if (r >= 0 && r < 20 && c >= 0 && c < 53 && (!*end || *end == ',')) l->place[i] = 1 + (int)r * 64 + (int)c;
                break;
            }
        }
    if (ofdm_conf_value(text, "hide", v, sizeof v))
        for (const char *p = v; *p; p += strcspn(p, ","), p += *p == ',') {
            const size_t n = strcspn(p, ",");
            for (int i = 0; i < OSD_EL_COUNT; i++) if (strlen(OSD_EL_KEY[i]) == n && !strncmp(p, OSD_EL_KEY[i], n)) l->hide |= 1u << i;
        }
    if (ofdm_conf_value(text, "hide_areas", v, sizeof v))
        for (const char *p = v; *p; p++) if (*p >= '1' && *p <= '9') l->areas |= 1u << (*p - '1');
}

/* The same as text, for the settings page; what is as without the file is written too, so that all can be seen and
 * changed by hand. Returns its length */
static inline int osd_look_write(const osd_look_t *l, char *out, size_t cap) {
    char size[8], hide[160] = "", areas[10] = "", side[2][200], place[320] = "";
    for (int i = 0; i < 2; i++) osd_slots_write(l->slot[i], side[i], sizeof side[i]);
    for (int i = 0, n = 0; i < OP_COUNT; i++) {
        if (l->place[i] == OP_HIDDEN) n += snprintf(place + n, sizeof place - (size_t)n, "%s%s:-", n ? "," : "", OSD_PLACE_KEY[i]);
        else if (l->place[i] > 0) n += snprintf(place + n, sizeof place - (size_t)n, "%s%s:%d.%d", n ? "," : "", OSD_PLACE_KEY[i], (l->place[i] - 1) / 64, (l->place[i] - 1) % 64);
    }
    if (l->size == OSD_SIZE_FULL) snprintf(size, sizeof size, "full");
    else if (l->size == OSD_SIZE_HDZERO) snprintf(size, sizeof size, "hdzero");
    else snprintf(size, sizeof size, "%d", l->size);
    for (int i = 0, n = 0; i < OSD_EL_COUNT; i++) if (l->hide >> i & 1u) n += snprintf(hide + n, sizeof hide - (size_t)n, "%s%s", n ? "," : "", OSD_EL_KEY[i]);
    for (int i = 0, n = 0; i < 9; i++) if (l->areas >> i & 1u) { areas[n++] = (char)('1' + i); areas[n] = 0; }
    return snprintf(out, cap, "font=%s\nsize=%s\nx=%d\ny=%d\nbright=%d\noutline=%d\nhide=%s\nhide_areas=%s\nlayout=%s\ncolour=%s\nbf=%s\nleft=%s\nright=%s\nplace=%s\n", l->font[0] ? l->font : "auto",
                    size, l->x, l->y, l->bright, l->outline, hide, areas,
                    OSD_LAYOUT_KEY[l->layout], OSD_COLOUR_KEY[l->colour], OSD_BF_KEY[l->bf], side[0], side[1], place);
}

static inline int osd_luma(const osd_look_t *l) { return 16 + 219 * l->bright / 100; }

/* Where the grid lies on a w x h picture: always whole and inside it. HDZero's goggles draw both grids with the same
 * characters, 36x54 on 1920x1080: 53x20 fills their screen, 50x18 has a margin round it */
typedef struct { int cw, ch, x0, y0; } osd_geom_t;
static inline int osd_place(int all, int used, int full, int by) {
    const int left = all - used, at = (full ? 0 : left / 2) + by;
    return at < 0 ? 0 : at > left ? left : at;
}
static inline osd_geom_t osd_geom(int w, int h, int cols, int rows, const osd_look_t *l) {
    osd_geom_t g = { w / cols, h / rows, 0, 0 };
    if (l->size == OSD_SIZE_HDZERO) {
        if (w * 36 / 1920 < g.cw) g.cw = w * 36 / 1920;
        if (h * 54 / 1080 < g.ch) g.ch = h * 54 / 1080;
    } else {
        g.cw = g.cw * l->size / 100;
        g.ch = g.ch * l->size / 100;
    }
    if (g.cw < 1) g.cw = 1;
    if (g.ch < 1) g.ch = 1;
    g.x0 = osd_place(w, cols * g.cw, l->size == OSD_SIZE_FULL, l->x * w / 1920);
    g.y0 = osd_place(h, rows * g.ch, l->size == OSD_SIZE_FULL, l->y * h / 1080);
    return g;
}
#endif /* OFDM_OSD_LOOK_H */
