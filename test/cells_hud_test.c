/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* What was on the screen, in a lossless recording (view/cells_hud.h, hud_flown.h): from the HUD's thread through the recorder
 * into the file, and out of it into a picture; a recording without it, a damaged block, a recorder that does not wait.
 *   cc -O1 -g -fsanitize=address,undefined -Wall -Wextra -std=gnu11 -D_GNU_SOURCE -I. -Iview -Igen -Itest/host -I<tinkerglass>/device/sdk -I<tinkerglass>/device/lib/ui -I<tinkerglass>/device/runtime/common -o t test/cells_hud_test.c view/cells_convert.c view/mov_write.c view/settings.c view/ofdm_blocks.c view/ofdm_tables.c view/ofdm_conceal.c -lm -lpthread */
#include <pthread.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#define st_mtim st_mtimespec
#define pthread_setname_np(t, n) ((void)(t), pthread_setname_np(n))
#define posix_fallocate(fd, at, n) ftruncate(fd, (at) + (n))
static int g_quit[2];                                          /* no eventfd here: a pipe */
static int quit_open(void) { return pipe(g_quit) ? -1 : g_quit[0]; }
#define eventfd(v, f) quit_open()
#define eventfd_write(fd, v) ((void)!write(g_quit[1], "x", 1))
#endif
#include "../view/cells_rec.c"
#undef CARD
#include "../view/hud.c"
#include "../view/osd_burn.h"
#include "../view/cells_read.h"
#include "../view/cells_convert.h"
#include "../view/mov_write.h"
#include "../view/ofdm_blocks.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
int screen_is_away(void) { return 0; }
static char g_dir[200];
static const ofdm_mode_t *const M = &OFDM_MODE_720P60;
static uint8_t g_cells[OFDM_MAX_STREAM + 64], g_rec[CELLS_REC_MAX];

static void put(ofdm_osd_t *o, int r, int c, const char *s) { for (; *s; s++) o->cell[r][c++] = (uint8_t)*s; }
static void screen(ofdm_osd_t *o) {
    memset(o, 0, sizeof *o);
    o->cols = 53; o->rows = 20;
    memcpy(o->status, "\0BTFL", 5); o->have_status = 1;
    o->packets = 1;
    put(o, 1, 20, "HELLO");
    put(o, 18, 2, "ANGL");
}
static void write_conf(const char *name, const char *text) {
    char p[300];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "w");
    CHECK(f && fputs(text, f) >= 0);
    if (f) fclose(f);
}

/* ---- the HUD's thread ---- */
static const char LOOK[] = "layout=canopy\ncolour=ember\nplace=mode:2.3\nleft=cell,current|cell,sag|mode,pack|goggles\nright=signal|link,quality|channel,frequency,video|antennas\n";
static void sample(hud_in_t *in) {
    memset(in, 0, sizeof *in);
    in->ants = 15; in->locked = in->video = 1; in->signal_db = -61; in->evm_db_x10 = -205; in->armed = 1; in->rec_switch = -1;
    for (int a = 0; a < 4; a++) { in->ant_dbm[a] = -60 - 4 * a; in->ant_pwr[a] = 1000; }
#if TG_TUNE_LAYOUT == 2
    in->snr_best = -1;
#endif
    snprintf(in->channel, sizeof in->channel, "R5");
    snprintf(in->mode_tag, sizeof in->mode_tag, "DSP");
}
static cells_hud_t g_live;              /* as the record has it */
static int record(cells_rec_t *head) {  /* one picture through the recorder; how the block comes out */
    static ofdm_osd_t o;
    char p[300];
    screen(&o);
    CHECK(cells_rec_begin(g_dir, 1) == 0);
    for (int i = 0; i < 500 && !__atomic_load_n(&C.on, __ATOMIC_ACQUIRE); i++) usleep(10000);
    cells_rec_picture(g_cells, ofdm_mode_stream(M), M, &o);
    cells_rec_stop();
    snprintf(p, sizeof p, "%s/OFDM_%04d.cells", g_dir, next_number(g_dir) - 1);
    char *one = p;
    cells_in_t in;
    CHECK(cells_in_open(&in, &one, 1) == 0);
    const cells_rec_t *h = cells_next(&in);
    CHECK(h != NULL);
    int has = 0;
    if (h) {
        ofdm_osd_t back;
        *head = *h;
        memcpy(g_rec, h, h->size);
        cells_osd(h, &back);
        CHECK(back.cols == 53 && !memcmp(back.cell, o.cell, sizeof o.cell));
        has = cells_hud(h, &g_live);
    }
    cells_in_close(&in);
    unlink(p);
    return has;
}
static void from_the_thread(void) {
    char config[300];
    cells_rec_t h;
    osd_look_t want = OSD_LOOK_DEFAULT, got = OSD_LOOK_DEFAULT;
    CHECK(!record(&h) && h.osd_at == 128);                      /* no HUD yet: a record as before */
    write_conf("open_ofdm.conf", "osd_font=Impact\nosd=1\nhud_size=Small\nhud_side=Center\n");
    write_conf(OSD_CONF_FILE, LOOK);
    snprintf(config, sizeof config, "%s/open_ofdm.conf", g_dir);
    char sub[300];
    snprintf(sub, sizeof sub, "%s/display", g_dir); mkdir(sub, 0755);
    setenv("TG_RUN_ROOT", g_dir, 1); setenv("TG_RUN_DIR", g_dir, 1); setenv("TG_DATA_DIR", g_dir, 1);
    hud_start(sample, config, NULL);
    CHECK(R.on);
    static ofdm_osd_t o;
    screen(&o);
    for (int i = 0; i < 12; i++) { usleep(100000); o.packets++; hud_osd(&o, mono_us()); }
    CHECK(hud_canopy_size() == 0);
    CHECK(record(&h) && h.osd_at == 128u + g_live.size && h.cells_at > h.osd_at);
    osd_look_read(&want, LOOK); osd_look_read(&got, g_live.text);
    CHECK(!memcmp(&want, &got, sizeof want));
    CHECK(g_live.shown == CELLS_HUD_BLADES && g_live.osd == 1 && g_live.osd_font == OSD_FONT_ALL + 5 && g_live.hud_size == 0);
    CHECK(g_live.fc == OSD_FC('B', 'T', 'F', 'L') && g_live.signal_db == -61 && g_live.freq == 5806 && !strcmp(g_live.channel, "R5") && g_live.ants == 4);
    CHECK(g_live.telem && !strcmp(g_live.t_mode, "ANGL") && !strcmp(g_live.tag, "DSP") && g_live.armed == 1);
    /* the same blades as on the screen (the turn of its words aside: none is due) */
    static hc_view_t v;
    cells_hud_view(&g_live, &got, &v);
    CHECK(!memcmp(&v, &K.shown, sizeof v));
    /* the HUD's thread is writing: the recorder has what it had */
    pthread_mutex_lock(&hud_mu);
    __atomic_fetch_add(&g_hud_n, 1u, __ATOMIC_RELEASE);
    CHECK(record(&h) && g_live.shown == CELLS_HUD_BLADES);
    pthread_mutex_unlock(&hud_mu);
    /* the strip, and the whole menu as it is then */
    write_conf(OSD_CONF_FILE, "layout=classic\n");
    usleep(1500000);
    CHECK(record(&h) && g_live.shown == CELLS_HUD_STRIP);
    g3h_params_t p;
    cells_hud_strip(&g_live, &p);
    CHECK(!memcmp(&p, &g_cache.last_main, sizeof p) && p.side == G3H_SIDE_CENTER);
    hud_stop();
}

/* ---- the block ---- */
static osd_look_t g_look;
static void block(cells_hud_t *b, int font) {
    static osd_telem_t t = { .have = 1u << BT_CELL | 1u << BT_AMPS | 1u << BT_LQ | 1u << BT_MODE, .v = { [BT_CELL] = 3.87f, [BT_AMPS] = 12.3f, [BT_LQ] = 99 }, .mode = "ANGL" };
    hc_in_t in = { .look = &g_look, .size = 1, .t = &t, .cell_avg = 4.0f, .locked = 1, .evm10 = -200, .signal_db = -60, .channel = "R5", .tag = "DSP", .freq = 5806,
                   .ants = 2, .ant = { { "A2", 3, 1 }, { "R0", 1, 0 } }, .batt_pct = 74, .armed = 1, .rec = 1, .turn = 1 };
    static hc_view_t v, w;
    memset(b, 0, sizeof *b);
    cells_hud_of_blades(b, &in);
    b->shown = CELLS_HUD_BLADES; b->osd = 1; b->osd_font = (uint8_t)font; b->sign = 1;
    CHECK(cells_hud_seal(b, LOOK) && b->size % 4 == 0);
    hc_view(&v, &in); cells_hud_view(b, &g_look, &w);
    CHECK(!memcmp(&v, &w, sizeof v));
}
static uint32_t rec_with(const cells_hud_t *b, const ofdm_osd_t *o, uint32_t k) {
    const cells_meta_t m = { .marks = -1, .engine = -1, .hud = b, .hud_n = b ? b->size : 0u };
    return cells_put(g_rec, M, g_cells, ofdm_mode_stream(M), &o->cell[0][0], OFDM_OSD_COLS, o->cols, o->rows, k, 5000000u + k * 16667u, 0, &m);
}
static void damage(void) {
    static cells_hud_t b, back;
    static ofdm_osd_t o;
    cells_rec_t *const h = (cells_rec_t *)(void *)g_rec;
    screen(&o);
    block(&b, OSD_FONT_ALL);
    CHECK(rec_with(&b, &o, 1) <= cells_room(M, 53 * 20) && cells_head_ok(h));
    CHECK(cells_hud(h, &back) && !memcmp(&b, &back, sizeof b));
    for (size_t i = 128; i < 128u + b.size; i++) {              /* any byte wrong: none */
        g_rec[i] ^= 0x41; CHECK(!cells_hud(h, &back) && !back.size); g_rec[i] ^= 0x41;
    }
    const uint32_t at = h->osd_at;
    for (uint32_t cut = 0; cut < at; cut += 7) { h->osd_at = cut; if (cut) CHECK(!cells_hud(h, &back)); }      /* cut short */
    h->osd_at = 0; h->cells_at = 200; CHECK(!cells_hud(h, &back));
    rec_with(NULL, &o, 1);
    CHECK(h->osd_at == 128 && !cells_hud(h, &back));
    /* right sums over anything: it is drawn or not, but nothing breaks */
    static uint8_t y[640 * 360], uv[640 * 180];
    osd_burn_t *burn = calloc(1, sizeof *burn);
    uint32_t s = 7;
    int drawn = 0;
    for (int n = 0; n < 60; n++) {
        cells_hud_t bad = b;
        for (size_t i = 12; i < CELLS_HUD_FIXED - 4; i++) { s = s * 1664525u + 1013904223u; if (s >> 29 < 3) ((uint8_t *)&bad)[i] = (uint8_t)(s >> 16); }
        bad.shown = (uint8_t)(n % 4);
        if (n % 3) for (size_t i = 0; i < b.text_n; i += 9) { s = s * 1664525u + 1013904223u; bad.text[i] = (char)(s >> 24 ? s >> 24 : 1); }
        bad.sum = cells_hud_sum(&bad);
        rec_with(&bad, &o, 1);
        if (!cells_hud(h, &back)) { CHECK(0); continue; }
        ofdm_osd_t c = o;
        if (osd_burn_begin_flown(burn, 640, 360, &c, NULL, &back)) osd_burn_rows(burn, y, uv, 640, &c, 0, 360);
        if (osd_burn_hud(burn, &back, 640, 360, n % 3)) { flown_rows(&burn->over, y, uv, 640, 0, 360); drawn++; }
    }
    CHECK(drawn > 20);
    osd_burn_free(burn);
}

/* ---- the picture ---- */
#define PW 1920
#define PH 1080
static void picture(void) {
    static uint8_t y[PW * PH], uv[PW * PH / 2], y2[PW * PH], uv2[PW * PH / 2];
    static uint32_t px[HC_W * HC_CARD_H];
    static cells_hud_t b;
    static hc_view_t v;
    osd_burn_t *burn = calloc(1, sizeof *burn);
    block(&b, OSD_FONT_ALL);
    /* as large as the screen: dot for dot what the goggles show */
    CHECK(osd_burn_hud(burn, &b, PW, PH, FLOWN_FULL_601));
    memset(y, 100, sizeof y); memset(uv, 128, sizeof uv);
    flown_rows(&burn->over, y, uv, PW, 0, PH);
    cells_hud_view(&b, &g_look, &v);
    const int h = hc_card_h(v.layout, v.scale);
    hc_draw(px, h, &v, 0); hc_draw(px, h, &v, 1);
    int worst = 0, lit = 0;
    for (int l = 0; l < PH; l++) for (int x = 0; x < PW; x++) {
        const uint32_t p = l >= PH - h ? px[(size_t)(l - PH + h) * HC_W + (size_t)x] : 0u;
        const float want = 0.299f * (float)(p >> 16 & 255u) + 0.587f * (float)(p >> 8 & 255u) + 0.114f * (float)(p & 255u) + 100.0f * (float)(255u - (p >> 24)) / 255.0f;
        const int e = abs((int)lrintf(want) - y[l * PW + x]);
        if (e > worst) worst = e;
        lit += p != 0;
    }
    CHECK(worst <= 2 && lit > 50000);
    /* in bands, as the player does: the same */
    memset(y2, 100, sizeof y2); memset(uv2, 128, sizeof uv2);
    for (int t = 0; t < PH; t += 24) flown_rows(&burn->over, y2 + t * PW, uv2 + t / 2 * PW, PW, t, 24);
    CHECK(!memcmp(y, y2, sizeof y) && !memcmp(uv, uv2, sizeof uv));
    /* drawn anew only where something changed */
    const unsigned was = burn->over.drawn;
    CHECK(osd_burn_hud(burn, &b, PW, PH, FLOWN_FULL_601) && burn->over.drawn == was);
    b.t_v[BT_AMPS] = 20.0f; cells_hud_seal(&b, LOOK);
    CHECK(osd_burn_hud(burn, &b, PW, PH, FLOWN_FULL_601) && burn->over.drawn == was + 1);
    /* a warning between the blades, and gone */
    cells_hud_of_pills(&b, WARN_LOST, 0, "");
    CHECK(osd_burn_hud(burn, &b, PW, PH, FLOWN_FULL_601) && burn->over.part[2].on && burn->over.part[2].y > PH - 100);
    cells_hud_of_pills(&b, 0, 0, "");
    CHECK(osd_burn_hud(burn, &b, PW, PH, FLOWN_FULL_601) && !burn->over.part[2].on);
    /* the strip where the goggles have it */
    static g3h_cache_t cache;
    g3h_params_t p = { .side = G3H_SIDE_CENTER, .vpos = G3H_VPOS_TOP, .size = 1, .shown = 15, .used = 15, .bars = { 4, 3, 2, 1 }, .quality = 3, .cvbs_ok = 1, .channel = "R5", .tag = "DSP", .sig_db = -60, .batt_pct = 74 };
    g3h_update_cache(&cache, &p);
    cells_hud_of_strip(&b, &p);
    b.shown = CELLS_HUD_STRIP;
    CHECK(osd_burn_hud(burn, &b, PW, PH, FLOWN_TV_601) && !burn->over.part[0].on && burn->over.part[2].on);
    CHECK(abs(burn->over.part[2].x - cache.main_x) < 2 && abs(burn->over.part[2].y - cache.main_y) < 2 && abs(burn->over.part[2].w - cache.main_w) <= 2);
    b.shown = CELLS_HUD_NONE;
    CHECK(!osd_burn_hud(burn, &b, PW, PH, FLOWN_TV_601));
    /* the flight controller's OSD: moved as osd.conf says, what the blades show taken out */
    ofdm_osd_t o, raw;
    screen(&o); raw = o;
    b.shown = CELLS_HUD_BLADES; b.fc = OSD_FC('B', 'T', 'F', 'L');
    CHECK(osd_burn_begin_flown(burn, 1280, 720, &o, NULL, &b) && o.cell[1][20] == 'H' && !osd_has(&o, "ANGL") && osd_has(&raw, "ANGL"));
    screen(&o); b.shown = CELLS_HUD_NONE;                       /* the blades were not up: all of it */
    CHECK(osd_burn_begin_flown(burn, 1280, 720, &o, NULL, &b) && osd_has(&o, "ANGL") && o.cell[2][3] == 'A');
    b.osd = 0; CHECK(!osd_burn_begin_flown(burn, 1280, 720, &o, NULL, &b));
    osd_burn_free(burn);
}

/* ---- the export ---- */
static uint8_t g_first[1280 * 720 * 3 / 2];
static int g_n;
static int e_open(void **e, const venc_cfg_t *c, const char **why) { (void)why; *e = (void *)c; g_n = 0; CHECK(c->w == 1280 && c->h == 720); return 0; }
static int e_picture(void *e, const uint8_t *y, const uint8_t *uv, int stride, const char **why) {
    (void)e; (void)why;
    if (!g_n++) { for (int l = 0; l < 720; l++) memcpy(g_first + l * 1280, y + l * stride, 1280); for (int l = 0; l < 360; l++) memcpy(g_first + (720 + l) * 1280, uv + l * stride, 1280); }
    return 0;
}
static int e_finish(void *e, const char **why) { (void)e; (void)why; return 0; }
static void e_close(void *e) { (void)e; }
static const venc_ops_t ENC = { "test", MOV_JPEG, 1, e_open, e_picture, e_finish, e_close };
static uint32_t export(const cells_hud_t *b, int osd, int font) {
    char p[300], made[400];
    char *files[1] = { p };
    static ofdm_osd_t o;
    conv_now_t now;
    const char *why = NULL;
    screen(&o);
    snprintf(p, sizeof p, "%s/OFDM_0900.cells", g_dir);
    FILE *f = fopen(p, "wb");
    for (uint32_t k = 0; f && k < 3; k++) { const uint32_t n = rec_with(b, &o, k); CHECK(fwrite(g_rec, 1, n, f) == n); }
    if (f) fclose(f);
    memset(&now, 0, sizeof now); memset(g_first, 0, sizeof g_first);
    const conv_t c = { .files = files, .n_files = 1, .dir = g_dir, .name = "x", .enc = &ENC, .threads = 2, .osd = osd, .osd_font = font, .osd_sign = 1 };
    (void)cells_convert(&c, &now, made, sizeof made, &why);
    unlink(p); snprintf(p, sizeof p, "%s/x.mov", g_dir); unlink(p);
    CHECK(g_n == 3);
    uint32_t s = 2166136261u;
    for (size_t i = 0; i < sizeof g_first; i++) s = (s ^ g_first[i]) * 16777619u;
    return s;
}
static void exported(void) {
    static cells_hud_t b;
    block(&b, OSD_FONT_ALL);
    const uint32_t flown = export(&b, 1, OSD_FONT_NONE), old = export(NULL, 1, OSD_FONT_NONE), bare = export(NULL, 0, OSD_FONT_NONE);
    CHECK(flown != old && flown != bare && old != bare);
    CHECK(export(&b, 1, OSD_FONT_SYMBOLS) == flown && export(&b, -1, OSD_FONT_ALL) == flown);      /* what is set now does not count */
    CHECK(export(&b, 0, OSD_FONT_ALL) == bare && export(NULL, -1, OSD_FONT_ALL) == bare);
}

int main(void) {
    snprintf(g_dir, sizeof g_dir, "/tmp/cells_hud_testXXXXXX");
    if (!mkdtemp(g_dir)) return 1;
    ofdm_blocks_init();
    g_look = OSD_LOOK_DEFAULT;
    osd_look_read(&g_look, LOOK);
    from_the_thread();
    damage();
    picture();
    exported();
    static const char *const LEFT[] = { "open_ofdm.conf", OSD_CONF_FILE, "display/overlay.lock", "display/overlay", "display", "" };
    for (size_t i = 0; i < sizeof LEFT / sizeof *LEFT; i++) { char p[300]; snprintf(p, sizeof p, "%s/%s", g_dir, LEFT[i]); (void)remove(p); }
    CHECK(access(g_dir, F_OK) != 0);
    printf("cells_hud: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
