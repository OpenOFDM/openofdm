/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * osd_telem — the flight controller's figures, read back out of its OSD's characters: cell voltage, current, timer, link quality,
 * ... The VTX sends characters only, so a figure is known only while the pilot has that element in the OSD; what is not
 * there stays unknown and is never made up. Betaflight's symbols, as osd_filter.h.
 *
 * After msp/msp_osd.cpp (scrape_locked) of fpvOS' goggle application kestrel-gnd by gehee, GPL-3.0
 * (https://github.com/gehee/kestrel-gnd, commit 2e71eae), written anew in C and changed: figures are held while Betaflight
 * blinks them, and what a HUD layout shows itself can be taken out of the grid (osd_telem_take). Pure C, no I/O.
 */
#ifndef OFDM_OSD_TELEM_H
#define OFDM_OSD_TELEM_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "ofdm_datalink.h"

enum { BT_CELL, BT_PACK, BT_AMPS, BT_MAH, BT_SPEED, BT_ALT, BT_HOME, BT_SATS, BT_LQ, BT_DBM, BT_TIMER, BT_MODE, BT_DISARMED,
       BT_LOW, BT_LAND, BT_BATT, BT_COUNT };
/* v: BT_CELL, BT_PACK volt; BT_AMPS A; BT_MAH; BT_SPEED km/h; BT_ALT, BT_HOME m; BT_SATS; BT_LQ 0..100; BT_DBM; BT_TIMER s;
 * BT_BATT: the battery sign's own level, 0 empty .. 6 full. have: a bit each */
typedef struct { uint32_t have; float v[BT_COUNT]; char mode[8]; } osd_telem_t;
typedef struct { osd_telem_t t; uint64_t seen[BT_COUNT]; uint64_t packets, at; } osd_telem_hold_t;    /* all zero: nothing known */

#define BT_HOLD_US 1500000u             /* Betaflight blinks an element by leaving it out for some 200 ms */
#define BT_STALE_US 2000000u            /* no OSD for so long: the figures are old */

static inline int bt_digit(uint16_t v) { return v >= '0' && v <= '9'; }
static inline int bt_blank(uint16_t v) { return !v || v == ' '; }
/* The number in r[b..e], 0 if it is none */
static inline int bt_num(const uint16_t *r, int b, int e, float *to) {
    char s[16], *end;
    const int n = e - b + 1;
    if (n < 1 || n >= (int)sizeof s) return 0;
    for (int i = 0; i < n; i++) s[i] = (char)r[b + i];
    s[n] = 0;
    *to = strtof(s, &end);
    return end != s && !*end;
}
static inline int bt_is(const uint16_t *r, int cols, int c, const char *s) {
    for (; *s; s++, c++) if (c >= cols || r[c] != (uint8_t)*s) return 0;
    return 1;
}
/* s as a word of its own, so that AIR is not found in REPAIR */
static inline int bt_word(const uint16_t *r, int cols, int c, const char *s) {
    const int e = c + (int)strlen(s);
    return bt_is(r, cols, c, s) && (c == 0 || bt_blank(r[c - 1])) && (e >= cols || bt_blank(r[e]));
}

/* What stands on this OSD. mark (may be NULL): 1 + BT_* for every cell of an element that was read */
static inline void osd_telem_read(const ofdm_osd_t *o, osd_telem_t *t, uint8_t mark[OFDM_OSD_ROWS][OFDM_OSD_COLS]) {
    static const char *const MODE[] = { "ACRO", "ANGL", "ANGLE", "STAB", "HORI", "HOR", "AIR", "RESC", "!FS!", "HEAD", "PASS", "ALTH", "POSH", "CHIR" };
    const int cols = o->cols < OFDM_OSD_COLS ? o->cols : OFDM_OSD_COLS, rows = o->rows < OFDM_OSD_ROWS ? o->rows : OFDM_OSD_ROWS;
    memset(t, 0, sizeof *t);
    if (mark) memset(mark, 0, OFDM_OSD_ROWS * OFDM_OSD_COLS);
    for (int r = 0; r < rows; r++) for (int c = 0; c < cols; c++)       /* the page after a flight: no readings */
        if (o->cell[r][c] == 'S' && bt_is(o->cell[r], cols, c, "STATS")) return;
#define BT_SET(k, value, from, to) do { t->have |= 1u << (k); t->v[k] = (value); \
        if (mark) memset(&mark[r][from], 1 + (k), (size_t)((to) - (from) + 1)); } while (0)
    for (int r = 0; r < rows; r++) {
        const uint16_t *const l = o->cell[r];
        for (int c = 0; c < cols; c++) {
            const uint16_t g = l[c];
            float v;
            if (bt_blank(g)) continue;
            /* the number on the left of its unit: 16.4 V */
            if (g == 0x06 || g == 0x9A || g == 0x07 || g == 0x9E || g == 0x9D || g == 0x0C || g == 0x7D) {
                int b = c - 1;
                while (b >= 0 && (bt_digit(l[b]) || l[b] == '.')) b--;
                if (b >= 0 && l[b] == '-') b--;
                b++;
                if (!bt_num(l, b, c - 1, &v)) continue;
                int lead = b - 1;                       /* the element's sign, past its blanks */
                while (lead >= 0 && lead > b - 5 && bt_blank(l[lead])) lead--;
                const uint16_t s = lead >= 0 ? l[lead] : 0;
                if (g == 0x06) {
                    const int batt = s >= 0x90 && s <= 0x97, k = v < 5.0f ? BT_CELL : BT_PACK;     /* one sign for both */
                    if (v <= 0.0f) continue;
                    BT_SET(k, v, batt ? lead : b, c);
                    if (s >= 0x90 && s <= 0x96) { t->have |= 1u << BT_BATT; t->v[BT_BATT] = (float)(0x96 - s); }
                } else if (g == 0x9A) BT_SET(BT_AMPS, v, b, c);
                else if (g == 0x07) BT_SET(BT_MAH, v, b, c);
                else if (g == 0x9E || g == 0x9D) BT_SET(BT_SPEED, g == 0x9D ? v * 1.609344f : v, s == 0x70 ? lead : b, c);
                else if (s == 0x7F && g == 0x0C) BT_SET(BT_ALT, v, lead, c);
                else if (s == 0x11) BT_SET(BT_HOME, g == 0x7D ? v * 1000.0f : v, lead, c);
                continue;
            }
            /* the number on the right of its sign */
            if (g == 0x9C || g == 0x7B || g == 0x01 || (g == 0x1E && c + 1 < cols && l[c + 1] == 0x1F)) {
                int b = c + (g == 0x1E ? 2 : 1);
                while (b < cols && bt_blank(l[b]) && b < c + 5) b++;
                int e = b;
                while (e < cols && (bt_digit(l[e]) || (e == b && l[e] == '-'))) e++;
                e--;
                if (g == 0x9C) {                        /* the time flown, mm:ss */
                    float s;
                    if (e + 3 < cols && l[e + 1] == ':' && bt_digit(l[e + 2]) && bt_digit(l[e + 3]) && bt_num(l, b, e, &v) && bt_num(l, e + 2, e + 3, &s))
                        BT_SET(BT_TIMER, v * 60.0f + s, c, e + 3);
                } else if (g == 0x7B) {                 /* CRSF: mode:quality; others the figure, or one digit: tenths */
                    int crsf = 0;
                    if (e >= b && e + 1 < cols && l[e + 1] == ':') {
                        crsf = 1;
                        b = e + 2;
                        while (b < cols && bt_blank(l[b]) && b < e + 5) b++;
                        for (e = b; e < cols && bt_digit(l[e]); e++) { }
                        e--;
                    }
                    if (!bt_num(l, b, e, &v)) continue;
                    if (!crsf && b == c + 1 && e == b) v = v * 10.0f + 5.0f;
                    if (v >= 0.0f && v <= 100.0f) BT_SET(BT_LQ, v, c, e);
                } else if (g == 0x01) {                 /* the same sign has a percentage and the radio's power (50MW): not those */
                    if (bt_num(l, b, e, &v) && v < 0.0f && v > -200.0f) BT_SET(BT_DBM, v, c, e);
                } else if (bt_num(l, b, e, &v)) BT_SET(BT_SATS, v, c, e);
                continue;
            }
            if (g == 'D' && bt_word(l, cols, c, "DISARMED")) { BT_SET(BT_DISARMED, 1.0f, c, c + 7); c += 7; continue; }
            if (g == 'L' && bt_is(l, cols, c, "LOW BATTERY")) t->have |= 1u << BT_LOW;     /* read, never taken away */
            if (g == 'L' && bt_is(l, cols, c, "LAND NOW")) t->have |= 1u << BT_LAND;
            for (size_t m = 0; !(t->have >> BT_MODE & 1u) && m < sizeof MODE / sizeof MODE[0]; m++)
                if (g == (uint8_t)MODE[m][0] && bt_word(l, cols, c, MODE[m])) {
                    BT_SET(BT_MODE, 1.0f, c, c + (int)strlen(MODE[m]) - 1);
                    memcpy(t->mode, MODE[m], strlen(MODE[m]) + 1);
                }
        }
    }
#undef BT_SET
}

static inline int bt_has(const osd_telem_t *t, int k) { return (int)(t->have >> k & 1u); }

/* The same over time: what is missing for less than BT_HOLD_US is blinking, not gone. Without new packets nothing changes */
static inline void osd_telem_step(osd_telem_hold_t *h, const ofdm_osd_t *o, uint64_t now) {
    osd_telem_t n;
    if (o->packets == h->packets) return;
    h->packets = o->packets;
    h->at = now;
    osd_telem_read(o, &n, NULL);
    for (int k = 0; k < BT_COUNT; k++) {
        if (bt_has(&n, k)) { h->t.have |= 1u << k; h->t.v[k] = n.v[k]; h->seen[k] = now; }
        else if (bt_has(&h->t, k) && now - h->seen[k] >= BT_HOLD_US) h->t.have &= ~(1u << k);
    }
    if (bt_has(&n, BT_MODE)) memcpy(h->t.mode, n.mode, sizeof n.mode);
}
static inline int osd_telem_fresh(const osd_telem_hold_t *h, uint64_t now) { return h->at && now - h->at < BT_STALE_US; }

/* Makes room for a HUD layout: takes the elements of `shown` (bits BT_*) out of the grid, as the layout shows them itself, and
 * moves what else stands in the two lower corners (from row `top` down, `side` columns each) up to the first free rows over
 * them. What finds no room stays where it is: nothing the flight controller says gets lost */
static inline void osd_telem_take(ofdm_osd_t *o, uint32_t shown, int top, int side) {
    uint8_t mark[OFDM_OSD_ROWS][OFDM_OSD_COLS];
    osd_telem_t t;
    const int cols = o->cols < OFDM_OSD_COLS ? o->cols : OFDM_OSD_COLS, rows = o->rows < OFDM_OSD_ROWS ? o->rows : OFDM_OSD_ROWS;
    osd_telem_read(o, &t, mark);
    for (int r = 0; r < rows; r++) for (int c = 0; c < cols; c++) {
        if (mark[r][c] && (shown >> (mark[r][c] - 1) & 1u)) o->cell[r][c] = 0;
        if (o->cell[r][c] == 'S' && bt_is(o->cell[r], cols, c, "STATS")) return;           /* that page stays as it is */
    }
    if (top < 1) return;
    for (int r = rows - 1; r >= top; r--) for (int c = 0; c < cols; c++) {      /* from below: they keep their order */
        if (bt_blank(o->cell[r][c])) continue;
        int e = c;                                  /* one element: to two blanks */
        while (e + 1 < cols && (!bt_blank(o->cell[r][e + 1]) || (e + 2 < cols && !bt_blank(o->cell[r][e + 2])))) e++;
        if (c < side || e >= cols - side) {
            for (int to = top - 1; to > rows / 3; to--) {
                int free = 1;
                for (int x = c ? c - 1 : 0; x <= e + 1 && x < cols; x++) free &= bt_blank(o->cell[to][x]);
                if (!free) continue;
                memcpy(&o->cell[to][c], &o->cell[r][c], (size_t)(e - c + 1) * sizeof o->cell[0][0]);
                memset(&o->cell[r][c], 0, (size_t)(e - c + 1) * sizeof o->cell[0][0]);
                break;
            }
        }
        c = e;
    }
}
#endif /* OFDM_OSD_TELEM_H */
