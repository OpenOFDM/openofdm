/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * osd_place — elements of the flight controller's OSD at places of their own (osd.conf place=), whatever is set in the flight
 * controller: made by dragging them on openofdm.org. An element is known by its symbol, as in osd_filter.h: Betaflight only.
 * Pure C, no I/O.
 */
#ifndef OFDM_OSD_PLACE_H
#define OFDM_OSD_PLACE_H
#include <stdint.h>
#include <string.h>
#include "ofdm_datalink.h"
#include "osd_look.h"

static inline int osd_text_at(const uint16_t *r, int cols, int c, const char *s) {
    for (; *s; s++, c++) if (c >= cols || r[c] != (uint8_t)*s) return 0;
    return 1;
}
static inline int osd_word(const uint16_t *r, int cols, int c, const char *s) {
    const int e = c + (int)strlen(s);
    return osd_text_at(r, cols, c, s) && (c == 0 || osd_blank(r[c - 1])) && (e >= cols || osd_blank(r[e]));
}
/* Is r[b..e] a number? */
static inline int osd_number(const uint16_t *r, int b, int e, float *to) {
    float v = 0.0f, part = 0.0f;
    int digits = 0;
    const int minus = b <= e && r[b] == '-';
    for (int i = b + minus; i <= e; i++) {
        if (r[i] == '.' && part == 0.0f) part = 1.0f;
        else if (r[i] >= '0' && r[i] <= '9') { digits++; if (part > 0.0f) v += (float)(r[i] - '0') * (part *= 0.1f); else v = v * 10.0f + (float)(r[i] - '0'); }
        else return 0;
    }
    *to = minus ? -v : v;
    return digits > 0;
}

/* The element of osd_look.h's OP_* whose symbol is at c, its cells c0..c1; -1: none */
static inline int osd_place_at(const uint16_t *r, int cols, int c, int *c0, int *c1) {
    static const char *const MODE[] = { "ACRO", "ANGL", "ANGLE", "STAB", "HORI", "HOR", "AIR", "RESC", "HEAD", "PASS", "ALTH", "POSH", "CHIR" };
    static const int8_t OF[OSD_EL_COUNT] = { OP_SATS, OP_LAT, OP_ALTITUDE, OP_HOME, OP_ARROW, OP_SPEED, OP_DISTANCE, OP_PACK, OP_CURRENT, OP_MAH, OP_TIMER, OP_LINK, OP_RSSI };
    const osd_anchor_t *const a = osd_anchor(r[c]);
    if (!a) {
        for (size_t i = 0; r[c] >= 'A' && r[c] <= 'Z' && i < sizeof MODE / sizeof MODE[0]; i++)
            if (osd_word(r, cols, c, MODE[i])) { *c0 = c; *c1 = c + (int)strlen(MODE[i]) - 1; return OP_MODE; }
        return -1;
    }
    osd_element_at(r, cols, c, a, c0, c1);
    if (r[c] == 0x98) return OP_LON;
    if (r[c] == 0x9B) return OP_ON_TIMER;
    if (a->element == OSD_EL_RSSI) {            /* the same sign has the radio's power (50MW): that is another element */
        float v;
        int b = c + 1;
        while (b < *c1 && osd_blank(r[b])) b++;
        if (!osd_number(r, b, *c1, &v) || *c1 == c) return -1;
    }
    if (a->element == OSD_EL_BATTERY) {
        float v;
        int b = c + 1;
        while (b < *c1 && osd_blank(r[b])) b++;
        if (*c1 > b && r[*c1] == 0x06 && osd_number(r, b, *c1 - 1, &v) && v < 5.0f) return OP_CELL;
    }
    return OF[a->element];
}
/* Puts the elements that have a place there, and takes out what is hidden. place[]: osd_look.h. They keep their symbol where it is
 * asked for, whatever number stands beside it, and never cover what the flight controller has there (a warning, perhaps) */
static inline void osd_place_apply(ofdm_osd_t *o, const int place[OP_COUNT]) {
    struct { int id, sign, n; uint16_t cell[OFDM_OSD_COLS]; } m[OP_COUNT * 2];
    const int cols = o->cols < OFDM_OSD_COLS ? o->cols : OFDM_OSD_COLS, rows = o->rows < OFDM_OSD_ROWS ? o->rows : OFDM_OSD_ROWS;
    int n = 0, any = 0;
    for (int i = 0; i < OP_COUNT; i++) any |= place[i];
    if (!any) return;
    for (int r = 0; r < rows; r++) for (int c = 0; c < cols; c++) if (o->cell[r][c] == 'S' && osd_text_at(o->cell[r], cols, c, "STATS")) return;      /* the page after a flight */
    for (int r = 0; r < rows; r++) {
        uint16_t was[OFDM_OSD_COLS];
        memcpy(was, o->cell[r], sizeof was);
        for (int c = 0; c < cols; c++) {
            int c0, c1;
            const int id = osd_blank(was[c]) ? -1 : osd_place_at(was, cols, c, &c0, &c1);
            if (id < 0 || !place[id]) continue;
            if (place[id] > 0) {
                if (n >= (int)(sizeof m / sizeof m[0])) continue;
                m[n].id = id; m[n].sign = c - c0; m[n].n = c1 - c0 + 1;
                memcpy(m[n++].cell, was + c0, (size_t)(c1 - c0 + 1) * sizeof was[0]);
            }
            memset(o->cell[r] + c0, 0, (size_t)(c1 - c0 + 1) * sizeof was[0]);
        }
    }
    for (int i = 0; i < n; i++) {
        const int at = place[m[i].id] - 1;
        int r = (at / 64 * rows + 10) / 20, c = (at % 64 * cols + 26) / 53 - m[i].sign;
        if (r >= rows) r = rows - 1;
        if (c + m[i].n > cols) c = cols - m[i].n;
        if (c < 0) c = 0;
        for (int k = 0; k < 9; k++) {                           /* taken: the nearest row that is free, above it first; none: not shown */
            const int to = r + (k & 1 ? -(k + 1) / 2 : k / 2);
            int is = to < 0 || to >= rows;
            for (int x = c; !is && x < c + m[i].n; x++) is = !osd_blank(o->cell[to][x]);
            if (is) continue;
            memcpy(o->cell[to] + c, m[i].cell, (size_t)m[i].n * sizeof m[i].cell[0]);
            break;
        }
    }
}
#endif /* OFDM_OSD_PLACE_H */
