/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A layout on its way to the UI (hud.c, canopy_show): the frame, what is told to have changed, how often, and the pills.
 *   cc -O1 -g -fsanitize=address,undefined -Wall -Wextra -std=gnu11 -D_GNU_SOURCE -I. -Iview -Igen -Itest/host (without eventfd.h) -I<tinkerglass>/device/sdk -I<tinkerglass>/device/lib/ui -I<tinkerglass>/device/runtime/common -o t test/hud_canopy_show_test.c -lm -lpthread */
#ifdef __APPLE__
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#define st_mtim st_mtimespec
#define pthread_setname_np(t, n) ((void)(t), pthread_setname_np(n))
#define posix_fallocate(fd, at, n) ftruncate(fd, (at) + (n))
#endif
#include "../view/hud.c"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static int same(const hud_out_t *o) { return !memcmp(tg_popup_pixels(o->map), K.px, (size_t)o->map->w * (size_t)o->map->h * 4u); }

int main(void) {
    static hud_out_t out;
    static hc_view_t v;
    snprintf(out.path, sizeof out.path, "hud_canopy_show_test.card");
    unlink(out.path);
    osd_telem_t t = { .have = 1u << BT_CELL | 1u << BT_TIMER, .v = { [BT_CELL] = 3.9f, [BT_TIMER] = 10 } };
    osd_look_t look = OSD_LOOK_DEFAULT;
    look.layout = OSD_LAYOUT_CANOPY;
    hc_in_t in = { .look = &look, .size = 3, .t = &t, .cell_avg = 4.0f, .locked = 1, .evm10 = -200, .signal_db = -60, .channel = "R1", .armed = 1, .turn = 1 };
    const hud_card_t none = { 0 };
    uint64_t now = 1000000;

    /* from a larger card of the strip's to the layout's own frame, and to a smaller one */
    static uint32_t big[1920 * 480];
    CHECK(hud_publish(&out, &(hud_card_t){ .px = big, .x = 0, .y = 600, .w = 1920, .h = 480, .valid = 1 }) >= 0);
    for (int size = 3; size >= 0; size--) {
        in.size = size; hc_view(&v, &in);
        CHECK(canopy_show(&out, &v, &none, 0, now) && out.map->h == hc_card_h(v.layout, v.scale) && out.map->y + out.map->h == HC_H && same(&out));
    }
    /* nothing new: nothing told */
    uint32_t seq = out.map->seq;
    now += 200000; CHECK(canopy_show(&out, &v, &none, 0, now) && out.map->seq == seq && !(seq & 1));
    /* a new second on the left: only that blade */
    t.v[BT_TIMER] = 11; hc_view(&v, &in);
    now += 200000; CHECK(canopy_show(&out, &v, &none, 0, now) && out.map->seq == seq + 2 && out.map->dx0 == 0 && out.map->dx1 == hc_side_w(v.scale) && same(&out));
    /* again at once: it waits; both changed: one a round */
    seq = out.map->seq; t.v[BT_TIMER] = 12; in.signal_db = -70; hc_view(&v, &in);
    now += 200000; CHECK(canopy_show(&out, &v, &none, 0, now) && out.map->seq == seq + 2 && out.map->dx1 == HC_W && same(&out));
    now += 200000; CHECK(canopy_show(&out, &v, &none, 0, now) && out.map->seq == seq + 4 && out.map->dx0 == 0 && same(&out));
    now += 200000; CHECK(canopy_show(&out, &v, &none, 0, now) && out.map->seq == seq + 4);
    /* a pill comes and goes, and stays while a blade changes */
    static uint32_t red[400 * 60];
    for (size_t i = 0; i < 400 * 60; i++) red[i] = 0xffff0000u;
    const hud_card_t pill = { .px = red, .w = 400, .h = 60, .valid = 1 };
    const size_t at = (size_t)(out.map->h - 40) * HC_W + HC_W / 2;
    now += 200000; CHECK(canopy_show(&out, &v, &pill, 7, now) && tg_popup_pixels(out.map)[at] == 0xffff0000u);
    t.v[BT_TIMER] = 13; hc_view(&v, &in);
    now += 300000; CHECK(canopy_show(&out, &v, &pill, 7, now) && tg_popup_pixels(out.map)[at] == 0xffff0000u && same(&out));
    now += 200000; CHECK(canopy_show(&out, &v, &none, 0, now) && !tg_popup_pixels(out.map)[at] && same(&out));
    /* gone, and back */
    K.up = 0; hud_publish(&out, &none); CHECK(!out.map && access(out.path, F_OK) != 0);
    now += 200000; CHECK(canopy_show(&out, &v, &none, 0, now) && out.map && same(&out));
    hud_publish(&out, &none);

    /* the grid's hand-over: nothing with the strip, then at most every 100 ms */
    static ofdm_osd_t o; o.cols = 53; o.rows = 20; o.packets = 5;
    hud_osd(&o, 1000000); CHECK(!g_osd.o.packets);
    g_layout = OSD_LAYOUT_SLIM; hud_osd(&o, 1000000); CHECK(g_osd.o.packets == 5);
    o.packets = 6; hud_osd(&o, 1050000); CHECK(g_osd.o.packets == 5);
    hud_osd(&o, 1100000); CHECK(g_osd.o.packets == 6);
    printf("hud_canopy_show: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
