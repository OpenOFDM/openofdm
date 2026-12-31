// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "hud.h"
#include "hud_canopy.h"
#include "hud_flown.h"
#include "ofdm_channels.h"
#include "n3_snr.h"
#include "screen.h"
#include "rec_mode.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <poll.h>
#include <unistd.h>
#include <time.h>
#include "cells_rec.h"
#include "tg_contract.h"

#ifndef TG_FILE_OVERLAY
#define TG_FILE_OVERLAY "display/overlay"
#endif
#ifndef TG_FILE_OVERLAY_LOCK
#define TG_FILE_OVERLAY_LOCK "display/overlay.lock"
#endif

/* card (cw x ch, at ox, oy in the overlay's frame) into the overlay, clear around it; only what changed, and that is told */
static int hud_popup_write_card(tg_popup_hdr *h, const uint32_t *card, int stride, int ox, int oy, int cw, int ch, int premultiplied) {
    uint32_t seq = __atomic_load_n(&h->seq, __ATOMIC_RELAXED);
    int first = seq == 0;
    __atomic_store_n(&h->seq, seq + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    int x0 = h->w, y0 = h->h, x1 = 0, y1 = 0;
    uint32_t *o = tg_popup_pixels(h);
    for (int y = 0; y < h->h; y++) {
        const int in_y = y >= oy && y < oy + ch;
        const uint32_t *s = in_y ? card + (size_t)(y - oy) * (size_t)stride : NULL;
        uint32_t *d = o + (size_t)y * (size_t)h->w;
        int lo = -1, hi = -1;
        for (int x = 0; x < h->w; x++) {
            uint32_t p = in_y && x >= ox && x < ox + cw ? s[x - ox] : 0u, a = p >> 24;
            if (a != 255u && !premultiplied) {
                uint32_t r = (((p >> 16) & 255u) * a + 127u) / 255u;
                uint32_t g = (((p >>  8) & 255u) * a + 127u) / 255u;
                uint32_t b = (( p        & 255u) * a + 127u) / 255u;
                p = (a << 24) | (r << 16) | (g << 8) | b;
            }
            if (!first && d[x] == p) continue;
            d[x] = p;
            if (lo < 0) lo = x;
            hi = x;
        }
        if (lo < 0) continue;
        if (lo < x0) x0 = lo;
        if (hi + 1 > x1) x1 = hi + 1;
        if (y < y0) y0 = y;
        y1 = y + 1;
    }
    if (x1 <= x0) {
        __atomic_store_n(&h->seq, seq, __ATOMIC_RELEASE);
        return 0;
    }
    h->dx0 = x0; h->dy0 = y0; h->dx1 = x1; h->dy1 = y1;
    uint32_t next = seq + 2;
    if (next == 0) next = 2;
    __atomic_store_n(&h->seq, next, __ATOMIC_RELEASE);
    return 1;
}

static void settle(int *shown, int now, int by) {
    if (now > *shown + by || now < *shown - by) *shown = now;
}

#define HUD_BATTERY_TAIL (256 * 1024)

int hud_battery_read(const char *path, int *soc, int *charging, long *at) {
    FILE *f = path && *path ? fopen(path, "re") : NULL;
    if (!f) return 0;
    static char buf[HUD_BATTERY_TAIL + 1];
    size_t got = 0;
    long from = 0;
    if (fseek(f, 0, SEEK_END) == 0) {
        const long n = ftell(f), take = n > HUD_BATTERY_TAIL ? HUD_BATTERY_TAIL : n;
        from = n - take;
        if (take > 0 && fseek(f, from, SEEK_SET) == 0) got = fread(buf, 1, (size_t)take, f);
    }
    fclose(f);
    for (size_t i = 0; i < got; i++) if (!buf[i]) buf[i] = ' ';
    while (got && buf[got - 1] != '\n') got--;
    buf[got] = 0;
    const char *last = NULL;
    for (const char *q = strstr(buf, "real_soc:"); q; q = strstr(q + 1, "real_soc:")) last = q;
    int v = 0, ch = 0;
    if (!last || sscanf(last, "real_soc:%d", &v) != 1 || v < 0 || v > 100) return 0;
    const char *c = strstr(last, "bat_on_charge:");
    *soc = v;
    *at = from + (last - buf);
    *charging = c && c < last + strcspn(last, "\n") && sscanf(c, "bat_on_charge:%d", &ch) == 1 && ch != 0;
    return 1;
}

void hud_battery_look(hud_battery_t *b, const char *path) {
    int pct, charging;
    long at;
    if (hud_battery_read(path, &pct, &charging, &at) && at != b->at) *b = (hud_battery_t){ pct, charging, 0, at };
    else if (b->missed < HUD_BATTERY_MISSED && ++b->missed == HUD_BATTERY_MISSED) b->pct = -1, b->charging = 0;
}

static int g_battery;
int hud_battery_known(void) { return __atomic_load_n(&g_battery, __ATOMIC_RELAXED); }

void hud_params(const hud_in_t *in, const ofdm_settings_t *set, hud_shown_t *shown, g3h_params_t *out) {
    /* by mask bit; A2 and R0 are the left ones, which on the N3 come second */
    static const int ROW[4] = { [0 ^ TG_ANTS_HUD_SWAP] = G3H_R0, [1 ^ TG_ANTS_HUD_SWAP] = G3H_R1,
                                [2 ^ TG_ANTS_HUD_SWAP] = G3H_A2, [3 ^ TG_ANTS_HUD_SWAP] = G3H_A3 };
    memset(out, 0, sizeof *out);
    out->side = set->hud_side;
    out->vpos = set->hud_vpos;
    out->size = set->hud_size;
    out->is_4_3 = 0;
    out->batt_pct = in->batt_pct;
    out->batt_charging = in->batt_charging ? 1 : 0;
    for (int a = 0; a < 4; a++) {
        if ((in->ants >> a) & 1u) out->used |= 1u << ROW[a];
    }
    /* every antenna whose meter is read, not only with diversity on: "strongest" still has all four receivers on */
    const int meters = set->diversity || (in->ant_pwr[0] | in->ant_pwr[1] | in->ant_pwr[2] | in->ant_pwr[3]) != 0u;
    out->shown = meters
        ? ((1u << G3H_A2) | (1u << G3H_A3) | (1u << G3H_R0) | (1u << G3H_R1))
        : (out->used ? out->used : (1u << G3H_A2));
    snprintf(out->channel, sizeof out->channel, "%.2s", in->channel[0] ? in->channel : "--");
    snprintf(out->tag, sizeof out->tag, "%.4s", in->mode_tag[0] ? in->mode_tag : "OFDM");
    if (!in->locked) {
        out->cvbs_ok = 0;
        out->quality = 1;
        return;
    }
    out->cvbs_ok = 1;
    if (in->signal_db == HUD_DB_NONE) shown->db = HUD_DB_NONE;
    else settle(&shown->db, in->signal_db, 1);
    settle(&shown->evm10, in->evm_db_x10, 10);
    out->sig_db = shown->db;
    int bars = shown->evm10 < -165 ? 4 : shown->evm10 < -135 ? 3 : shown->evm10 < -105 ? 2 : 1;
    out->quality = shown->evm10 < -135 ? 3 : shown->evm10 < -105 ? 2 : 1;
    if (set->rx == 2 && set->engine == OFDM_ENGINE_E3T) {     /* v4: by how much of the picture is wrong (hud_warn.h) */
        bars = hud_link_bars(shown->evm10);
        out->quality = bars > 2 ? 3 : bars;
    }
    uint32_t active_pwr = 0u;
    for (int a = 0; a < 4; a++) {
        if ((in->ants >> a) & 1u) {
            out->bars[ROW[a]] = bars;
            if (in->ant_pwr[a] > active_pwr) active_pwr = in->ant_pwr[a];
        }
    }
    if (meters && active_pwr > 0u && shown->db != HUD_DB_NONE) {
        for (int a = 0; a < 4; a++) {
            if ((in->ants >> a) & 1u) continue;
            if (in->ant_pwr[a] == 0u) { out->bars[ROW[a]] = 0; continue; }
            float delta_db = 10.0f * log10f((float)in->ant_pwr[a] / (float)active_pwr);
            if (delta_db < -40.0f) delta_db = -40.0f;
            if (delta_db > 20.0f) delta_db = 20.0f;
            const int db = shown->db + (int)lrintf(delta_db);
            settle(&shown->ant_db[a], db, 2);
            const int adb = shown->ant_db[a];
            out->bars[ROW[a]] = adb >= -55 ? 4 : adb >= -65 ? 3 : adb >= -75 ? 2 : adb >= -85 ? 1 : 0;
        }
    }
    /* four combined and each one's signal known: that in its row, as HDZero's goggles do; the link's quality in a row of its own */
    if ((in->ants & 0x0fu) == 0x0fu && (in->ant_dbm[0] | in->ant_dbm[1] | in->ant_dbm[2] | in->ant_dbm[3]) != 0) {
        /* each antenna against its partner, the other of its kind: mask bits 0 and 1 are R (the N3's two middle
         * patches), 2 and 3 are A (the outer ones). Against the strongest of all four a healthy outer antenna looked
         * weak beside a patch. 4 bars within 5 dB, then 10, 16 and 24; strength as a whole is in ALL and the dB figure */
        for (int a = 0; a < 4; a++)
            if (in->ant_dbm[a] != 0) settle(&shown->ant_db[a], in->ant_dbm[a], 2);
        for (int a = 0; a < 4; a++) {
            const int below = in->ant_dbm[a ^ 1] == 0 ? 0 : shown->ant_db[a ^ 1] - shown->ant_db[a];
#if TG_TUNE_LAYOUT == 2
            if (in->ant_snr) { out->bars[ROW[a]] = n3_snr_bars(shown->ant_db[a] - N3_NOISE_DBM); continue; }  /* its own SNR */
#endif
            out->bars[ROW[a]] = in->ant_dbm[a] == 0 ? 0 : below <= 5 ? 4 : below <= 10 ? 3 : below <= 16 ? 2 : below <= 24 ? 1 : 0;
        }
        out->all = 1;
        out->all_bars = bars;
    }
}

static void hud_withdraw(hud_out_t *o) {
    if (unlink(o->path) == 0 || errno == ENOENT) {
        if (o->map) { munmap(o->map, o->len); o->map = NULL; }
    }
}

int hud_publish(hud_out_t *o, const hud_card_t *c) {
    if (!c->valid) {
        const int u = unlink(o->path);
        if (u < 0 && errno != ENOENT) return -1;
        if (o->map) { munmap(o->map, o->len); o->map = NULL; return 1; }
        return u == 0 ? 1 : 0;
    }
    tg_popup_hdr *m = o->map;
    int f[4];       /* the overlay's frame: the same while only the pills or the strip's width change (hud_card_frame) */
    if (hud_card_frame(c, m != NULL, m ? m->x : 0, m ? m->y : 0, m ? m->w : 0, m ? m->h : 0, f))
        return hud_popup_write_card(m, c->px, c->w, c->x - m->x, c->y - m->y, c->w, c->h, 1);
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s.new", o->path);
    const size_t len = sizeof(tg_popup_hdr) + (size_t)f[2] * (size_t)f[3] * 4u;
    const int fd = open(tmp, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        if (o->map && !c->quiet) hud_withdraw(o);
        return -1;
    }
    m = posix_fallocate(fd, 0, (off_t)len) == 0 ? mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    close(fd);
    if (m == MAP_FAILED) {
        unlink(tmp);
        if (o->map && !c->quiet) hud_withdraw(o);
        return -1;
    }
    *m = (tg_popup_hdr){ .magic = TG_POPUP_MAGIC, .x = f[0], .y = f[1], .w = f[2], .h = f[3] };
    hud_popup_write_card(m, c->px, c->w, c->x - f[0], c->y - f[1], c->w, c->h, 1);
    if (rename(tmp, o->path) < 0) {
        munmap(m, len);
        unlink(tmp);
        if (o->map && !c->quiet) hud_withdraw(o);
        return -1;
    }
    if (o->map) munmap(o->map, o->len);
    o->map = m;
    o->len = len;
    return 1;
}

static struct {
    pthread_t th;
    int on, lock;
    int quit;
    hud_sample_fn sample;
    hud_settings_fn on_settings;
    const char *config;
} R = { .quit = -1, .lock = -1 };

static int wait_quit(void) { return poll(&(struct pollfd){ R.quit, POLLIN, 0 }, 1, 200) > 0; }
static g3h_cache_t g_cache;

static int g_ui_adv;
int hud_ui_advanced(void) { return __atomic_load_n(&g_ui_adv, __ATOMIC_RELAXED); }
void hud_ui_read(const char *config) { __atomic_store_n(&g_ui_adv, conf_is(config, "ui_mode", "Advanced") || conf_is(config, "ui_mode", "Full list"), __ATOMIC_RELAXED); }

static uint64_t mono_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}
static struct { pthread_mutex_t mu; char text[48]; uint64_t at; } g_toast = { .mu = PTHREAD_MUTEX_INITIALIZER };
void hud_toast(const char *text) {
    const uint64_t now = mono_us();
    pthread_mutex_lock(&g_toast.mu);
    snprintf(g_toast.text, sizeof g_toast.text, "%s", text ? text : "");
    g_toast.at = g_toast.text[0] ? (now ? now : 1) : 0;
    pthread_mutex_unlock(&g_toast.mu);
}
static void toast_now(char *out, size_t n) {
    const uint64_t now = mono_us();
    pthread_mutex_lock(&g_toast.mu);
    snprintf(out, n, "%s", hud_toast_on(g_toast.at, now) ? g_toast.text : "");
    pthread_mutex_unlock(&g_toast.mu);
}

static void run_path(char *out, size_t n, const char *name) {
    const char *root = getenv("TG_RUN_ROOT");
    snprintf(out, n, "%s/%s", root && *root ? root : TG_PATH_RUN, name);
}

/* The goggles' recorder: its REC_* word, as record.c tells it; -1: not known. *ll: the lossless one is wished for */
static int recorder_word(int *ll) {
    const char *dir = getenv("TG_RUN_DIR");
    char path[300];
    snprintf(path, sizeof path, "%s/" CELLS_WISH, dir && *dir ? dir : "/tmp");
    *ll = access(path, F_OK) == 0;
    snprintf(path, sizeof path, "%s/" RECORDER_FILE, dir && *dir ? dir : "/tmp");
    FILE *f = fopen(path, "re");
    if (!f) return -1;
    const int c = fgetc(f);
    fclose(f);
    return c == EOF ? -1 : c - '0';
}

/* The menu's file, the picture's look or the sparkle switch written anew (each time another file put in place): seen within one round, so that
 * the picture follows while it is adjusted. Everything else of the settings has time until the next second */
static uint64_t written(const char *path) {
    struct stat st;
    if (!path || stat(path, &st) != 0) return 0;
    return (uint64_t)st.st_ino * 1000003u ^ ((uint64_t)st.st_mtim.tv_sec * 1000000000u + (uint64_t)st.st_mtim.tv_nsec);
}

/* ---- the layouts of hud_canopy.h ---- */
static int g_canopy = -1, g_layout;     /* atomic: hud_canopy_size(); osd.conf's layout, for hud_osd() */
int hud_canopy_size(void) { return __atomic_load_n(&g_canopy, __ATOMIC_RELAXED); }
static struct { pthread_mutex_t mu; ofdm_osd_t o; uint64_t at; } g_osd = { .mu = PTHREAD_MUTEX_INITIALIZER };
void hud_osd(const ofdm_osd_t *o, uint64_t now) {
    static uint64_t last;               /* only the receiving thread */
    if (__atomic_load_n(&g_layout, __ATOMIC_RELAXED) < OSD_LAYOUT_CANOPY || (last && now - last < 100000u)) return;
    if (pthread_mutex_trylock(&g_osd.mu) != 0) return;
    last = now;
    g_osd.o = *o;
    g_osd.at = now;
    pthread_mutex_unlock(&g_osd.mu);
}

static struct {
    uint32_t        *px;                /* the card, HC_W x HC_CARD_H; NULL: not needed yet */
    osd_look_t       look;
    osd_telem_hold_t telem;
    float            avg;               /* the cell over some 10 s */
    uint64_t         avg_at, blade_at[2];
    hc_view_t        shown;             /* as it is in px */
    int              up, h;             /* px has a card, of that height */
    unsigned         pills;             /* the pills in it, a number of what they say */
} K;

static void canopy_look(void) {
    char path[300], t[OSD_CONF_MAX] = "";
    const char *d = getenv("TG_DATA_DIR");
    snprintf(path, sizeof path, "%s/%s", d && *d ? d : ".", OSD_CONF_FILE);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        const ssize_t n = read(fd, t, sizeof t - 1);
        t[n > 0 ? n : 0] = 0;
        close(fd);
    }
    osd_look_read(&K.look, t);
    __atomic_store_n(&g_layout, K.look.layout, __ATOMIC_RELAXED);
}

static void canopy_view(const hud_in_t *in, const g3h_params_t *p, int evm10, int size, int rec, uint64_t now, hc_view_t *v, cells_hud_t *b) {
    static ofdm_osd_t o;
    pthread_mutex_lock(&g_osd.mu);
    o = g_osd.o;
    pthread_mutex_unlock(&g_osd.mu);
    if (o.cols > 0 && osd_fc_bf(osd_fc_of(o.status, o.have_status))) osd_telem_step(&K.telem, &o, now);
    const osd_telem_t *const t = &K.telem.t;
    const int fresh = osd_telem_fresh(&K.telem, now);
    if (!fresh || !bt_has(t, BT_CELL)) K.avg_at = 0;
    else {
        if (!K.avg_at || now - K.avg_at > 5000000u) K.avg = t->v[BT_CELL];
        else K.avg += (1.0f - expf(-(float)(now - K.avg_at) * 1e-7f)) * (t->v[BT_CELL] - K.avg);
        K.avg_at = now;
    }
    hc_in_t c = { .look = &K.look, .size = size, .t = fresh ? t : NULL, .cell_avg = K.avg_at ? K.avg : 0.0f,
                  .locked = in->locked, .lost = in->lost || in->held, .evm10 = evm10, .signal_db = p->cvbs_ok ? p->sig_db : HUD_DB_NONE,
                  .channel = in->channel, .tag = in->mode_tag, .batt_pct = in->batt_pct, .batt_charging = in->batt_charging,
                  .armed = fresh ? in->armed : -1, .rec = rec, .turn = (unsigned)(now / 1200000u) };
    for (int i = 0; i < OFDM_NUM_CH; i++) if (!strcmp(OFDM_CH[i].label, in->channel)) c.freq = OFDM_CH[i].freq_mhz;
    for (int a = 0; a < G3H_ANTS; a++) {
        if (!(p->shown >> a & 1u)) continue;
        snprintf(c.ant[c.ants].name, sizeof c.ant[0].name, "%.3s", g3h_ant_name(p, a));
        c.ant[c.ants].bars = p->bars[a];
        c.ant[c.ants++].used = (int)(p->used >> a & 1u);
    }
    hc_view(v, &c);
    cells_hud_of_blades(b, &c);
}

/* The part x0..x1 of the card into the overlay, and only that is told to the UI, which copies no more than that */
static void canopy_part(tg_popup_hdr *m, int x0, int x1) {
    const uint32_t seq = __atomic_load_n(&m->seq, __ATOMIC_RELAXED);
    __atomic_store_n(&m->seq, seq + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    for (int y = 0; y < m->h; y++) memcpy(tg_popup_pixels(m) + (size_t)y * (size_t)m->w + x0, K.px + (size_t)y * HC_W + x0, (size_t)(x1 - x0) * 4u);
    m->dx0 = x0; m->dy0 = 0; m->dx1 = x1; m->dy1 = m->h;
    __atomic_store_n(&m->seq, seq + 2 ? seq + 2 : 2, __ATOMIC_RELEASE);
}

/* The layout on the screen, 0 if that is not possible. A blade is drawn when something on it changed, at most 4 times a
 * second and one a round, so that neither this thread nor the UI has much to do at once. pills: the warnings' card */
#define CANOPY_BLADE_US 250000u
static int canopy_show(hud_out_t *out, const hc_view_t *v, const hud_card_t *pills, unsigned pills_are, uint64_t now) {
    if (!K.px && !(K.px = (uint32_t *)calloc((size_t)HC_W * HC_CARD_H, 4u))) return 0;
    const int h = hc_card_h(v->layout, v->scale), w = hc_side_w(v->scale);
    const tg_popup_hdr *const m = out->map;
    const int fresh = !K.up || !m || m->w != HC_W || m->h != h || m->y != HC_H - h || K.shown.layout != v->layout ||
                      K.shown.colour != v->colour || K.shown.scale != v->scale || K.pills != pills_are;
    if (fresh) {
        memset(K.px, 0, (size_t)HC_W * HC_CARD_H * 4u);
        hc_draw(K.px, h, v, 0);
        hc_draw(K.px, h, v, 1);
        /* the warnings between the blades, at the bottom */
        for (int y = 0, y0 = h - 16 - pills->h; pills->valid && y0 >= 0 && y < pills->h; y++) for (int x = 0, x0 = (HC_W - pills->w) / 2; x < pills->w; x++) {
            const uint32_t s = pills->px[(size_t)y * (size_t)pills->w + (size_t)x];
            uint32_t *const d = K.px + (size_t)(y0 + y) * HC_W + (size_t)(x0 + x), ia = 255u - (s >> 24), was = *d;
            uint32_t sum = 0;
            if (!s) continue;
            for (int sh = 0; sh < 32; sh += 8) sum |= ((s >> sh & 255u) + ((was >> sh & 255u) * ia + 127u) / 255u) << sh;
            *d = sum;
        }
        const hud_card_t card = { .px = K.px, .x = 0, .y = HC_H - h, .w = HC_W, .h = h, .valid = 1, .rx = 0, .ry = HC_H - h, .rw = HC_W, .rh = h };       /* its own frame, never an older one */
        if (hud_publish(out, &card) < 0) { K.up = 0; return 0; }
        K.shown = *v; K.up = 1; K.h = h; K.pills = pills_are;
        K.blade_at[0] = K.blade_at[1] = now;
        return 1;
    }
    static int turn;
    for (int i = 0; i < 2; i++) {
        const int s = (turn + i) & 1;
        if (!memcmp(&K.shown.side[s], &v->side[s], sizeof v->side[s]) || now - K.blade_at[s] < CANOPY_BLADE_US) continue;
        if (pills->valid && (HC_W - pills->w) / 2 < w) { K.up = 0; return 1; }     /* they lie over it: all anew, next round */
        hc_draw(K.px, h, v, s);
        canopy_part(out->map, s ? HC_W - w : 0, s ? HC_W : w);
        K.shown.side[s] = v->side[s];
        K.blade_at[s] = now;
        turn = s + 1;
        break;
    }
    return 1;
}

static void *run(void *arg) {
    (void)arg;
    pthread_setname_np(pthread_self(), "oo_hud");
    const struct sched_param sp = { 0 };
    pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
    setpriority(PRIO_PROCESS, 0, 10);
    hud_out_t out = { .map = NULL };
    run_path(out.path, sizeof out.path, TG_FILE_OVERLAY);
    for (int warned = 0; flock(R.lock, LOCK_EX | LOCK_NB) < 0; warned = 1) {
        if (!warned) fprintf(stderr, "hud: the overlay is taken, trying again\n");
        if (wait_quit()) return NULL;
    }
    unlink(out.path);
    ofdm_settings_t set;
    hud_shown_t shown = { 0 };
    hud_battery_t batt = HUD_BATTERY_NONE;
    warn_t warn = { 0 };
    unsigned warned = 0;
    int held_s = 0;     /* SIGNAL LOST · N S: its last seconds, while it stays after the picture came back (warn_gone) */
    long card_mb = -2;
    canopy_look();
    uint64_t cfg_was = 0, look_was = 0, sparkle_was = 0;
    for (unsigned tick = 0;; tick++) {
        const uint64_t cfg_now = written(R.config), look_now = written(ofdm_settings_look_path), sparkle_now = written(ofdm_settings_sparkle_path);
        if (tick % 5 == 0 || cfg_now != cfg_was || look_now != look_was || sparkle_now != sparkle_was) {
            cfg_was = cfg_now; look_was = look_now; sparkle_was = sparkle_now;
            ofdm_settings_read(R.config, &set);
            hud_ui_read(R.config);
            canopy_look();
            if (R.on_settings) R.on_settings(&set);
        }
        int ll = 0;
        const int word = recorder_word(&ll);
        const unsigned kind = word < 0 ? 0u : rec_kind(word, ll);
        if ((set.warnings == WARNINGS_ALL || kind) && tick % 25 == 0) card_mb = warn_card("/proc/mounts");
        if (tick % 10 == 0) hud_battery_look(&batt, TG_PATH_BLACKBOX_LOG);
        hud_in_t in;
        g3h_params_t p;
        R.sample(&in);
        in.batt_pct = batt.pct;
        in.batt_charging = batt.charging;
        hud_params(&in, &set, &shown, &p);
        const int canopy = OSD_BLADES(K.look.layout);
        if (K.look.layout != OSD_LAYOUT_CLASSIC) p.side = G3H_SIDE_OFF;     /* no strip: the OSD alone, or its figures are on the blades */
        g3h_update_cache(&g_cache, &p);
        /* with DJI's recorder in the setting it is the one that counts: lossless alone is not the recording asked for */
        const int dji_wanted = set.recording == OFDM_REC_DJI || set.recording == OFDM_REC_BOTH, dji = word < 0 || word == REC_WAITS ? -1 : word == REC_RUNS;     /* (waits: for the panel, not stopped) */
        const int rec = set.warnings != WARNINGS_ALL || word < 0 || set.recording == OFDM_REC_OFF ? -1 : dji_wanted && warn_rec(word) >= 0 ? dji : warn_rec(word);
        const warn_in_t wi = { .level = set.warnings, .locked = in.locked, .evm10 = in.evm_db_x10,
#if TG_TUNE_LAYOUT == 2
                               .snr_known = in.snr_best >= 0, .snr = in.snr_best,
#endif
                               .armed = in.armed, .rec_switch = in.rec_switch,
                               .rec = rec, .card_mb = card_mb, .batt_pct = in.batt_pct, .batt_charging = in.batt_charging,
                               .lost = in.lost, .held = in.held, .range = set.weak_show && !in.page, .dji = dji, .dji_wanted = dji_wanted,
                               .ll_no_card = cells_rec_no_card(mono_us()) };
        const unsigned w = warn_step(&warn, &wi);
        if (w != warned) fprintf(stderr, "hud: warnings 0x%02x (evm %.1f, armed %d, switch %d, recorder %d, card %ld MB, battery %d, best antenna %d dB)\n", w,
                                 wi.evm10 * 0.1, wi.armed, wi.rec_switch, wi.rec, wi.card_mb, wi.batt_pct, wi.snr_known ? wi.snr : -1);
        warned = w;
        char toast[48];
        toast_now(toast, sizeof toast);
        if (!*toast && !in.lost && !in.held && !(w & (WARN_LOST | WARN_HELD))) snprintf(toast, sizeof toast, "%s", in.sync);
        /* DJI's camera view has the screen (screen_away): no card over it, and the UI shows its own battery. Nor over a page */
        const int away = screen_is_away() || in.page;
        if (in.held) held_s = in.held_s;
        const hud_card_t card = away ? (hud_card_t){ 0 } : warn_card_draw_held(&g_cache, w, toast, NULL, held_s)   /* no REC line: DJI's own counter runs */;
        static cells_hud_t b;                       /* the same for the lossless recording */
        memset(&b, 0, sizeof b);
        cells_hud_of_strip(&b, &p);
        b.osd = set.osd != 0; b.osd_font = (uint8_t)set.osd_font; b.sign = set.rec_switch != 0; b.hud_size = (uint8_t)set.hud_size;
        cells_hud_of_pills(&b, w, held_s, toast);
        int published;
        if (canopy && !away) {
            static hc_view_t v;                     /* (compared whole) */
            const uint64_t now = mono_us();
            unsigned are = 0;                       /* the pills' words as a number */
            if (card.valid) {
                are = 2166136261u;
                for (const char *q = toast; *q; q++) are = (are ^ (uint8_t)*q) * 16777619u;
                are = ((are ^ (w & ~(unsigned)WARN_SIGNAL)) * 16777619u ^ (unsigned)(w & WARN_HELD ? held_s : 0)) * 16777619u | 1u;
            }
            canopy_view(&in, &p, shown.evm10, set.hud_size, word == REC_RUNS || word == REC_CELLS, now, &v, &b);
            published = canopy_show(&out, &v, &card, are, now);
        } else {
            K.up = 0;
            published = hud_publish(&out, &card) >= 0;
        }
        __atomic_store_n(&g_canopy, canopy && !away && published ? set.hud_size : -1, __ATOMIC_RELAXED);
        __atomic_store_n(&g_battery, !away && published && (g_cache.main_valid || K.look.layout == OSD_LAYOUT_CANOPY) && batt.pct >= 0, __ATOMIC_RELAXED);
        b.shown = away || !published ? CELLS_HUD_NONE : canopy ? CELLS_HUD_BLADES : CELLS_HUD_STRIP;
        char look[OSD_CONF_MAX];
        if (osd_look_write(&K.look, look, sizeof look) >= (int)sizeof look || !cells_hud_seal(&b, look)) b.size = 0;
        cells_rec_hud(&b);
        if (wait_quit()) break;
    }
    __atomic_store_n(&g_battery, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_canopy, -1, __ATOMIC_RELAXED);
    K.up = 0;
    hud_publish(&out, &(hud_card_t){ 0 });
    return NULL;
}

void hud_start(hud_sample_fn sample, const char *config, hud_settings_fn on_settings) {
    char lock[300];
    run_path(lock, sizeof lock, TG_FILE_OVERLAY_LOCK);
    R.lock = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (R.lock < 0) {
        fprintf(stderr, "hud: no overlay (no run directory)\n");
        return;
    }
    R.sample = sample;
    R.on_settings = on_settings;
    R.config = config;
    R.quit = eventfd(0, EFD_CLOEXEC);
    R.on = R.quit >= 0 && pthread_create(&R.th, NULL, run, NULL) == 0;
    if (!R.on) hud_stop();
}

void hud_stop(void) {
    if (R.on) {
        eventfd_write(R.quit, 1);
        pthread_join(R.th, NULL);
        R.on = 0;
    }
    if (R.quit >= 0) close(R.quit);
    if (R.lock >= 0) close(R.lock);
    R.quit = R.lock = -1;
}
