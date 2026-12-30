/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The HUD's layouts: what is read out of a Betaflight OSD (osd_telem.h), what is taken out of it and moved, and what is drawn
 * (hud_canopy.h): inside its card, premultiplied, left the same as right, and the same picture from the same figures.
 *   cc -O1 -g -fsanitize=address,undefined -Wall -Wextra -std=gnu11 -D_GNU_SOURCE -Iview -Igen -o t test/hud_canopy_test.c -lm */
#include <stdio.h>
#include "../view/hud_canopy.h"
#include "../view/osd_place.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static void put(ofdm_osd_t *o, int r, int c, const char *s) { while (*s) o->cell[r][c++] = (uint8_t)*s++; }
static void clear(ofdm_osd_t *o) { const uint64_t n = o->packets; memset(o, 0, sizeof *o); o->cols = 53; o->rows = 20; o->packets = n + 1; }
static int cells(const ofdm_osd_t *o) { int n = 0; for (int r = 0; r < o->rows; r++) for (int c = 0; c < o->cols; c++) n += !bt_blank(o->cell[r][c]); return n; }
static int near(float a, float b) { return fabsf(a - b) < 0.005f; }

int main(void) {
    static ofdm_osd_t o;
    osd_telem_t t;

    /* every element */
    clear(&o);
    put(&o, 1, 2, "\x1e\x1f" "14"); put(&o, 1, 22, "\x7f" "42.5\x0c"); put(&o, 1, 42, "\x7b" "2:98"); put(&o, 3, 42, "\x01" "-61");
    put(&o, 7, 23, "\x11" "128\x0c"); put(&o, 16, 2, "\x70" " 87\x9e"); put(&o, 17, 2, "\x92" "15.2\x06"); put(&o, 17, 12, "\x92" "3.80\x06");
    put(&o, 17, 42, "\x9c" "03:27"); put(&o, 18, 2, "12.4\x9a"); put(&o, 18, 12, "640\x07"); put(&o, 18, 42, "ACRO"); put(&o, 12, 21, "LOW BATTERY");
    osd_telem_read(&o, &t, NULL);
    CHECK(near(t.v[BT_PACK], 15.2f) && near(t.v[BT_CELL], 3.8f) && near(t.v[BT_AMPS], 12.4f) && near(t.v[BT_MAH], 640));
    CHECK(near(t.v[BT_SPEED], 87) && near(t.v[BT_ALT], 42.5f) && near(t.v[BT_HOME], 128) && near(t.v[BT_SATS], 14) && near(t.v[BT_LQ], 98));
    CHECK(near(t.v[BT_DBM], -61) && near(t.v[BT_TIMER], 207) && !strcmp(t.mode, "ACRO") && bt_has(&t, BT_LOW) && !bt_has(&t, BT_LAND) && !bt_has(&t, BT_DISARMED));
    CHECK(near(t.v[BT_BATT], 4));

    /* the layout shows what is there; warnings and what it does not know stay in the OSD */
    static ofdm_osd_t was;
    was = o;
    osd_look_t l = OSD_LOOK_DEFAULT;
    hc_make_room(&o, &l, 1, 1920, 1080); CHECK(!memcmp(&o, &was, sizeof o));        /* the strip: nothing changes */
    l.layout = OSD_LAYOUT_CANOPY; l.bf = OSD_BF_ALL;
    hc_make_room(&o, &l, 1, 1920, 1080); CHECK(!memcmp(&o, &was, sizeof o));
    l.bf = OSD_BF_REST;
    hc_make_room(&o, &l, 1, 1920, 1080);
    CHECK(cells(&o) == 10 + 4 && bt_is(o.cell[12], 53, 21, "LOW BATTERY") && o.cell[3][42] == 0x01);     /* the dBm too */
    l.bf = OSD_BF_OFF;
    hc_make_room(&o, &l, 1, 1920, 1080); CHECK(!cells(&o));

    /* the OSD alone: nothing changes either */
    o = was; l.bf = OSD_BF_REST; l.layout = OSD_LAYOUT_STANDARD;
    hc_make_room(&o, &l, 1, 1920, 1080); CHECK(!memcmp(&o, &was, sizeof o));
    /* what was taken off the layout stays in the OSD; without a place for the cell's voltage its sign stays too */
    l.layout = OSD_LAYOUT_SLIM;
    osd_slots_read("current||mode,pack", l.slot[0]); osd_slots_read("speed||", l.slot[1]);
    CHECK(hc_shows(&l, &t) == (1u << BT_AMPS | 1u << BT_SPEED | 1u << BT_TIMER));                       /* slim has no rows */
    l.layout = OSD_LAYOUT_CANOPY;
    CHECK(hc_shows(&l, &t) == (1u << BT_AMPS | 1u << BT_SPEED | 1u << BT_TIMER | 1u << BT_MODE | 1u << BT_PACK));

    /* the text of the places, there and back; what is wrong is left out */
    char w[300];
    l = OSD_LOOK_DEFAULT;
    osd_slots_write(l.slot[0], w, sizeof w); CHECK(!strcmp(w, "cell,current|cell,sag|mode,pack,mah,satellites|goggles"));
    osd_slots_write(l.slot[1], w, sizeof w); CHECK(!strcmp(w, "speed,signal,home|link,quality|channel,frequency,video,altitude|antennas"));
    uint8_t q[HV_SLOTS + 3];
    osd_slots_read("sag,home,home,x,speed,mah,pack|-,link,sag|-,mode", q);
    osd_slots_write(q, w, sizeof w); CHECK(!strcmp(w, "home,speed,mah|-,link|mode|"));
    osd_slots_read("", q); osd_slots_write(q, w, sizeof w); CHECK(!strcmp(w, "|-,-||"));

    /* elements at places of their own: by their symbol, on both grids, never over what is there, never out of the grid */
    int place[OP_COUNT] = { 0 };
    o = was; osd_place_apply(&o, place); CHECK(!memcmp(&o, &was, sizeof o));
    place[OP_CELL] = 1 + 2 * 64 + 30; place[OP_MAH] = 1 + 5 * 64 + 1; place[OP_PACK] = OP_HIDDEN; place[OP_TIMER] = 1 + 19 * 64 + 52; place[OP_RSSI] = 1 + 12 * 64 + 23;
    osd_place_apply(&o, place);
    CHECK(o.cell[2][30] == 0x92 && bt_is(o.cell[2], 53, 31, "3.80\x06") && !o.cell[17][12] && !o.cell[17][2]);
    CHECK(bt_is(o.cell[5], 53, 0, "640\x07"));                          /* its sign is its end: moved in from the edge */
    CHECK(o.cell[19][47] == 0x9c && bt_is(o.cell[19], 53, 48, "03:27") && bt_is(o.cell[12], 53, 21, "LOW BATTERY") && o.cell[11][23] == 0x01);     /* the row above the warning */
    clear(&o); o.cols = 50; o.rows = 18; put(&o, 1, 1, "\x92" "3.80\x06"); place[OP_CELL] = 1 + 19 * 64 + 52;
    osd_place_apply(&o, place); CHECK(o.cell[17][44] == 0x92 && cells(&o) == 6);
    clear(&o); put(&o, 3, 20, "--- STATS ---"); put(&o, 16, 4, "\x92" "3.41\x06"); was = o; osd_place_apply(&o, place); CHECK(!memcmp(&o, &was, sizeof o));
    l.layout = OSD_LAYOUT_CANOPY;

    /* a name and a number in the corners are moved up, in their order, not lost; the middle stays */
    clear(&o);
    put(&o, 17, 2, "CRAFT ONE"); put(&o, 18, 2, "50MW"); put(&o, 18, 24, "MID"); put(&o, 18, 44, "RIGHT");
    const int n = cells(&o);
    l.bf = OSD_BF_REST;
    hc_make_room(&o, &l, 1, 1920, 1080);
    CHECK(cells(&o) == n && bt_is(o.cell[18], 53, 24, "MID") && !o.cell[17][2] && !o.cell[18][2] && !o.cell[18][44]);
    int name = -1, mw = -1;
    for (int r = 0; r < 20; r++) { if (bt_is(o.cell[r], 53, 2, "CRAFT ONE")) name = r; if (bt_is(o.cell[r], 53, 2, "50MW")) mw = r; }
    CHECK(name > 6 && mw > name && mw < 15);
    /* a full screen has no room: all of it stays */
    clear(&o);
    for (int r = 0; r < 20; r++) for (int c = 0; c < 53; c++) o.cell[r][c] = 'x';
    hc_make_room(&o, &l, 3, 1920, 1080); CHECK(cells(&o) == 20 * 53);
    /* the page after a flight stays as it is */
    clear(&o);
    put(&o, 3, 20, "--- STATS ---"); put(&o, 16, 4, "MIN CELL  3.41\x06");
    was = o;
    hc_make_room(&o, &l, 1, 1920, 1080); CHECK(!memcmp(&o, &was, sizeof o));
    osd_telem_read(&o, &t, NULL); CHECK(!t.have);
    /* words in others, numbers that are none, signs at the edges */
    clear(&o);
    put(&o, 5, 5, "REPAIR"); put(&o, 6, 0, "\x06"); put(&o, 6, 50, "\x9c" "1:"); put(&o, 7, 52, "\x7b"); put(&o, 8, 10, "1.2.3\x06"); put(&o, 9, 4, "\x01" "50MW"); put(&o, 19, 51, "\x1e\x1f");
    osd_telem_read(&o, &t, NULL); CHECK(!t.have);

    /* blinking is held, gone is gone; without new packets nothing is new */
    static osd_telem_hold_t h;
    clear(&o); put(&o, 17, 2, "3.80\x06");
    osd_telem_step(&h, &o, 1000000); CHECK(bt_has(&h.t, BT_CELL) && osd_telem_fresh(&h, 1000000));
    clear(&o); osd_telem_step(&h, &o, 1300000); CHECK(bt_has(&h.t, BT_CELL));
    clear(&o); osd_telem_step(&h, &o, 2600000); CHECK(!bt_has(&h.t, BT_CELL));
    osd_telem_step(&h, &o, 9000000); CHECK(!osd_telem_fresh(&h, 9000000));

    /* the drawing */
    static uint32_t px[HC_W * (HC_CARD_H + 2)], again[HC_W * (HC_CARD_H + 2)];
    static hc_view_t v;
    for (int layout = OSD_LAYOUT_CANOPY; layout < OSD_LAYOUTS; layout++) for (int size = 0; size < 4; size++) for (int full = 0; full < 2; full++) {
        osd_telem_t f;
        memset(&f, 0, sizeof f);
        if (full) {                     /* the longest that can come */
            f.have = (1u << BT_COUNT) - 1; snprintf(f.mode, sizeof f.mode, "ANGLE");
            const float V[BT_COUNT] = { 4.20f, 25.2f, 188.8f, 12345, 288, 1234, 12888, 38, 100, -130, 5999, 1, 0, 1, 1, 6 };
            memcpy(f.v, V, sizeof V);
        }
        osd_look_t k = OSD_LOOK_DEFAULT;
        k.layout = layout; k.colour = (layout + size) % OSD_COLOURS;
        hc_in_t in = { .look = &k, .size = size, .t = full ? &f : NULL, .cell_avg = full ? 4.0f : 0, .locked = full, .lost = !full, .evm10 = -150,
                       .signal_db = full ? -100 : -1000, .channel = "R1", .tag = "540P", .freq = 5658, .ants = 4, .batt_pct = full ? 100 : -1, .batt_charging = full, .armed = full, .rec = full,
                       .ant = { { "A2", 4, 1 }, { "A3", 4, 1 }, { "R0", 4, 0 }, { "R1", 0, 0 } } };
        hc_view(&v, &in);
        const int hh = hc_card_h(layout, v.scale), w = hc_side_w(v.scale);
        CHECK(hh <= HC_CARD_H && 2 * w <= HC_W);
        memset(px, 0, sizeof px);
        for (int x = 0; x < HC_W; x++) px[x] = px[(size_t)(hh + 1) * HC_W + (size_t)x] = 0x12345678u;       /* lines beside the card */
        hc_draw(px + HC_W, hh, &v, 0);
        int bad = 0, seam = 0, top = 0, dots = 0;
        for (int y = 0; y < hh; y++) for (int x = w; x < HC_W; x++) seam += px[(size_t)(y + 1) * HC_W + (size_t)x] != 0;       /* left stays on its side */
        hc_draw(px + HC_W, hh, &v, 1);
        for (int x = 0; x < HC_W; x++) bad += px[x] != 0x12345678u || px[(size_t)(hh + 1) * HC_W + (size_t)x] != 0x12345678u;
        for (int y = 0; y < hh; y++) for (int x = 0; x < HC_W; x++) {
            const uint32_t c = px[(size_t)(y + 1) * HC_W + (size_t)x], a = c >> 24;
            bad += (c & 255u) > a || (c >> 8 & 255u) > a || (c >> 16 & 255u) > a;
            dots += a > 0;
            top += y == 0 && a > 0;
        }
        if (bad || seam || top || dots < 1000) { printf("layout %d size %d full %d: bad %d seam %d top %d dots %d\n", layout, size, full, bad, seam, top, dots); fails++; }
        /* drawn over itself, each side alone: the same */
        memcpy(again, px, sizeof px);
        hc_draw(px + HC_W, hh, &v, 1); hc_draw(px + HC_W, hh, &v, 0);
        CHECK(!memcmp(again, px, sizeof px));
    }
    printf("hud_canopy: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
