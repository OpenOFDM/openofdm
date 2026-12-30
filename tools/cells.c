/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* cells - the goggles' lossless recordings (.cells, view/cells_file.h) to video, on a computer.
 *
 *   cc -O3 -D_GNU_SOURCE -Iview -o cells tools/cells.c view/ofdm_blocks.c view/ofdm_tables.c view/ofdm_conceal.c -lm      (in the mod's folder)
 *
 *   cells info OFDM_0001.cells [OFDM_0001_2.cells ...]
 *   cells video [options] -o out.mp4 OFDM_0001.cells [OFDM_0001_2.cells ...]
 *     -o FILE     made by ffmpeg (in the PATH); "-": y4m to the standard output instead, for a program of your own
 *     --osd       draw the OSD and the HUD as they were on the screen in flight, where the recording says it (view/cells_hud.h);
 *                 of an older one only the flight controller's letters and digits
 *     --layout F  with an older one: F is the osd.conf of the flight, and the OSD is drawn by it, with a layout's blades (the
 *                 strip not: what it shows was not kept). What is not known is not drawn, or stands as "--"
 *     --osd-font NAME, --hud-size small|medium|large|xlarge, --channel R5   with --layout: the settings then ("Betaflight
 *                 font", medium, not known)
 *     --battery F with --layout: health.csv of the goggles, for their battery at the time of each picture
 *     --native    the picture's own pixels (720p60: 960x720, 540p: 720x536, with wide pixels) instead of 16:9
 *     --crf N     quality of the video, lower is better (default 16)
 *     --soften    draw doubted blocks softer, as the goggles' setting does (needs its marks in the recording)
 *     --hide      replace broken blocks as "Broken blocks: Hide" does; --hide-rows as "Hide rows" (by the sign marks kept;
 *                 a recording of "Hide (cells)" by its grades and the slicer's doubts, as it was hidden live)
 *     --marks M   with --hide: signs (as before), cells (as recorded), symbols (of a "Hide (cells)" recording: the grades only,
 *                 bit 4 where a symbol was worse than -9 dB, as "Hide" with DSP 4 antennas does at about -10 dB)
 *     --odd-rows  with --hide: a row's impossibly coded blocks raise the doubt of all its blocks (dev.conf hide_odd=1)
 *     --look L    the goggles' "Picture look": natural (default: as received, whatever the goggles showed), vivid, night, sun
 *     --brightness -40..40, --contrast 50..150, --saturation 0..200, --gamma 60..160, --warmth -10..10
 *                 single values of "Custom", over the look's (view/look.h); the OSD is drawn after and not tinted
 * Every picture gets the place its time asks for, at the camera's rate (60 pictures a second, 90 for 540p90, 30 for
 * 1080p30: what the record says, else its mode's); where one is missing the last one stands. */
#include "cells_read.h"
#include "cells_scale.h"
#include "ofdm_channels.h"
#include "osd_burn.h"
#include "settings.h"
#include "look.h"
#include "ofdm_blocks.h"
#include "ofdm_conceal.h"
#include "ofdm_datalink.h"
#include "ofdm_hud.h"
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>

static cells_in_t I;

/* as the viewer's draw_osd_rows */
static void draw_osd(uint8_t *y, int w, int hh, const cells_rec_t *h) {
    if (!h->osd_cols || !h->osd_rows) return;
    const int cw = w / h->osd_cols, ch = hh / h->osd_rows;
    int s = cw / 6 < ch / 8 ? cw / 6 : ch / 8;
    if (s < 1) s = 1;
    for (int r = 0; r < h->osd_rows; r++)
        for (int c = 0; c < h->osd_cols; c++) {
            uint16_t v;
            memcpy(&v, (const uint8_t *)h + h->osd_at + 2u * ((size_t)r * h->osd_cols + (size_t)c), 2);
            if (!((v >= '0' && v <= '9') || (v >= 'A' && v <= 'Z') || (v && v < 128 && strchr(".:-/%()+=", v)))) continue;
            const char t[2] = { (char)v, 0 };
            hud_text_rim(y, w, hh, w, c * cw + (cw - 5 * s) / 2, r * ch + (ch - 7 * s) / 2, s, t, 235);
        }
}

/* ---- the OSD as it was flown ---- */
static struct {
    const char *conf, *channel, *battery;           /* the options; conf NULL: only what the recording says */
    int font, size;
    char text[OSD_CONF_MAX];
    osd_look_t look;
    struct { uint64_t us; int pct; } *batt;
    int n_batt;
    osd_telem_hold_t telem;
    armed_t armed;
    float avg;
    uint64_t avg_at, step_at, packets;
    cells_hud_t hud;
} F = { .font = OSD_FONT_ALL, .size = 1 };

static int flown_open(void) {
    size_t n = 0;
    uint8_t *t = osd_read_whole(F.conf, &n);
    if (!t || n >= CELLS_HUD_TEXT) { fprintf(stderr, "cells: %s cannot be read\n", F.conf); free(t); return -1; }
    memcpy(F.text, t, n);
    free(t);
    F.look = OSD_LOOK_DEFAULT;
    osd_look_read(&F.look, F.text);
    if (!F.battery) return 0;
    FILE *f = fopen(F.battery, "r");
    if (!f) { perror(F.battery); return -1; }
    char l[600];
    while (fgets(l, sizeof l, f)) {
        unsigned long long s;
        int pct;
        if (sscanf(l, "%llu,%*[^,],tick,%d,", &s, &pct) != 2) continue;
        void *const more = realloc(F.batt, (size_t)(F.n_batt + 1) * sizeof *F.batt);
        if (!more) break;
        F.batt = more;
        F.batt[F.n_batt].us = s * 1000000u; F.batt[F.n_batt++].pct = pct;
    }
    fclose(f);
    return 0;
}
/* A block for a record that has none, by --layout: from its OSD and its times, five times a second as on the goggles */
static void flown_step(const cells_rec_t *h) {
    const uint64_t now = h->t_us;
    ofdm_osd_t o;
    cells_osd(h, &o);
    o.packets = ++F.packets;
    const int armed = armed_step(&F.armed, &o, 1, now);
    if (F.hud.size && now >= F.step_at && now - F.step_at < 200000u) return;
    F.step_at = now;
    osd_telem_step(&F.telem, &o, now);
    const osd_telem_t *const t = &F.telem.t;
    if (!bt_has(t, BT_CELL)) F.avg_at = 0;
    else {                                          /* as hud.c */
        if (!F.avg_at || now - F.avg_at > 5000000u) F.avg = t->v[BT_CELL];
        else F.avg += (1.0f - expf(-(float)(now - F.avg_at) * 1e-7f)) * (t->v[BT_CELL] - F.avg);
        F.avg_at = now;
    }
    int pct = -1;                                   /* a line every 30 s */
    for (int i = 0; i < F.n_batt; i++) if (F.batt[i].us <= h->unix_us && h->unix_us - F.batt[i].us < 45000000u) pct = F.batt[i].pct;
    hc_in_t c = { .look = &F.look, .size = F.size, .t = t, .cell_avg = F.avg_at ? F.avg : 0.0f, .locked = 1, .evm10 = HC_EVM_NONE, .signal_db = -1000,
                  .channel = F.channel, .tag = !h->engine ? "" : h->engine == 1 + OFDM_ENGINE_E3T ? "E3T" : "DSP", .batt_pct = pct,
                  .armed = armed, .rec = 1, .turn = (unsigned)(now / 1200000u) };
    for (int i = 0; F.channel && i < OFDM_NUM_CH; i++) if (!strcmp(OFDM_CH[i].label, F.channel)) c.freq = OFDM_CH[i].freq_mhz;
    memset(&F.hud, 0, sizeof F.hud);
    cells_hud_of_blades(&F.hud, &c);
    F.hud.shown = OSD_BLADES(F.look.layout) ? CELLS_HUD_BLADES : CELLS_HUD_NONE;
    F.hud.osd = 1; F.hud.osd_font = (uint8_t)F.font; F.hud.sign = 1;
    (void)cells_hud_seal(&F.hud, F.text);
}

static int info(void) {
    const cells_rec_t *h;
    const ofdm_mode_t *m = NULL;
    cells_grid_t g = { 0 };
    unsigned long long n = 0, slow = 0, air = 0, doubted = 0, bytes = 0;
    uint32_t seq = 0;
    double first = 0, last = 0;
    while ((h = cells_next(&I))) {
        const ofdm_mode_t *is = cells_mode_of(h);
        if (!is) { fprintf(stderr, "cells: a picture of a mode this program does not know\n"); continue; }
        if (is != m) {
            m = is;
            g.have = 0; g.T = cells_period_us(h, m);
            printf("%s, %dx%d, %.3f pictures/s\n", m->name, m->w, m->h, 1e6 / g.T);
            static const char *const MARKS[] = { "not told", "signs", "graded (v4)", "symbols", "cells (slicer)" };
            if (h->marks || h->engine || h->image[0])
                printf("version %u, doubts: %s, engine %d, AP image %.27s\n", h->version, h->marks < 5 ? MARKS[h->marks] : "?",
                       h->engine - 1, h->image[0] ? h->image : "-");
        }
        const long long was = g.n;
        const int had = g.have;
        const long long at = cells_place(&g, (double)h->t_us);
        const uint32_t step = n ? h->seq - seq - 1u : 0u;
        if (had) { slow += step; if ((unsigned long long)(at - was - 1) > step) air += (unsigned long long)(at - was - 1) - step; }
        if (!n) first = (double)h->t_us;
        last = (double)h->t_us;
        seq = h->seq; n++; bytes += h->size; doubted += h->doubt_at != 0;
    }
    printf("%llu pictures in %.2f s, %.1f MB (%.2f MB/s)\n", n, (last - first) * 1e-6, (double)bytes * 1e-6, last > first ? (double)bytes / (last - first) : 0.0);
    printf("missing: %llu not received, %llu the card was too slow for; %llu with doubted cells; %llu bytes unreadable\n", air, slow, doubted,
           (unsigned long long)I.skipped);
    return n ? 0 : 1;
}

static FILE *to_ffmpeg(const char *out, const ofdm_mode_t *m, int native, int square, const char *crf, pid_t *pid) {
    int p[2];
    char vf[160];
    if (square) snprintf(vf, sizeof vf, "setsar=1");
    else if (native) snprintf(vf, sizeof vf, "setsar=%d/%d", 16 * m->h, 9 * m->w);
    else snprintf(vf, sizeof vf, "scale=%d:%d:flags=lanczos:in_range=full:out_range=full,setsar=1", (m->h * 16 / 9 + 1) & ~1, m->h);
    if (pipe(p)) return NULL;
    *pid = fork();
    if (!*pid) {
        dup2(p[0], 0); close(p[0]); close(p[1]);
        execlp("ffmpeg", "ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "yuv4mpegpipe", "-i", "-", "-vf", vf, "-c:v", "libx264",
               "-preset", "medium", "-crf", crf, "-pix_fmt", "yuvj420p", "-color_range", "pc", "-colorspace", "bt470bg", "-movflags", "+faststart",
               out, (char *)NULL);
        perror("ffmpeg");
        _exit(127);
    }
    close(p[0]);
    return *pid < 0 ? NULL : fdopen(p[1], "wb");
}

/* --look NAME or --<value> N; 0: neither, or not one there is */
static int look_option(const char *opt, const char *v, look_set_t *base, int own[LOOK_VALUES]) {
    if (!strcmp(opt, "--look")) {
        for (int i = 0; i < LOOK_CUSTOM; i++) if (!strcasecmp(v, LOOK_NAME[i])) { *base = LOOK_PRESET[i]; return 1; }
        return 0;
    }
    for (int i = 0; i < LOOK_VALUES; i++) {
        if (strncmp(opt, "--", 2) || strcmp(opt + 2, LOOK_FIELD[i].key)) continue;
        char *end;
        const long n = strtol(v, &end, 10);
        if (end == v || *end || n < LOOK_FIELD[i].min || n > LOOK_FIELD[i].max) return 0;
        own[i] = (int)n;
        return 1;
    }
    return 0;
}

/* --marks symbols: the slicer's doubts off, the sign doubt of the whole symbol in their place */
static void symbols_only(uint8_t *c, size_t n) {
    for (size_t i = 0; i < n; i++) c[i] = (uint8_t)((c[i] & ~OFDM_DOUBT_SIGN) | ((c[i] >> OFDM_SYMBOL_SHIFT) == 7 ? OFDM_DOUBT_SIGN : 0));
}

static int video(const char *out, int osd, int native, int soften, int conceal, const char *crf, int plain, int odd_rows, const look_t *look) {
    static uint8_t cells[OFDM_MAX_STREAM + 64], YO[CELLS_SCALE_W * OFDM_MAX_H], UVO[CELLS_SCALE_W * OFDM_MAX_H / 2], Y[OFDM_MAX_W * OFDM_MAX_H], UV[OFDM_MAX_W * OFDM_MAX_H / 2], P[CELLS_SCALE_W * OFDM_MAX_H / 2];
    const cells_rec_t *h;
    const ofdm_mode_t *m = NULL;
    cells_grid_t g = { 0 };
    FILE *f = NULL;
    pid_t pid = 0;
    size_t ny = 0;
    int ow = 0;                         /* the width written: square dots already where the OSD is drawn as flown, unless --native */
    static osd_burn_t burn;
    static cells_hud_t hud;
    const uint8_t *y = Y, *uv = UV;
    long long want, made = 0, real = 0;
    ofdm_hide_t hide;
    if (ofdm_hide_init(&hide) < 0) return 1;
    hide.soft = 1;
    ofdm_conceal_t cc;
    if (conceal && ofdm_conceal_init(&cc) < 0) return 1;
    cc.whole_rows = conceal > 1;
    cc.odd_rows = odd_rows;
    while ((h = cells_next(&I))) {
        const ofdm_mode_t *is = cells_mode_of(h);
        if (!is || (m && is != m)) { fprintf(stderr, "cells: another video mode: not in this video\n"); continue; }
        if (!m) {
            m = is;
            g.T = cells_period_us(h, m);
            const int square = osd && !native && (F.conf || cells_hud(h, &hud));
            ow = square ? cells_scale_w(m->w) : m->w;
            if (square) { y = YO; uv = UVO; }
            ny = (size_t)ow * (size_t)m->h;
            f = strcmp(out, "-") ? to_ffmpeg(out, m, native, square, crf, &pid) : stdout;
            if (!f) { perror(out); return 1; }
            fprintf(f, "YUV4MPEG2 W%d H%d F%u:1000 Ip A%d:%d C420jpeg XCOLORRANGE=FULL\n", ow, m->h, cells_rate_1000(g.T), square ? 1 : 16 * m->h, square ? 1 : 9 * m->w);
        }
        want = cells_place(&g, (double)h->t_us);
        for (; made < want && !ferror(f); made++) { fprintf(f, "FRAME\n"); fwrite(y, 1, ny, f); fwrite(P, 1, ny / 2, f); }     /* the last one stands */
        cells_back(h, m, cells, soften || conceal);
        const int marks = cells_marks_of(h, plain);
        if (marks == OFDM_CONCEAL_SYMBOLS) symbols_only(cells, h->n_cells);
        if (conceal) ofdm_conceal_begin(&cc, m, marks, h->t_us);
        if (soften) ofdm_hide_mode(&hide, m);
        const size_t rc = ofdm_mode_row_cells(m);
        for (int r = 0; r < m->rows; r++) {
            const size_t at = (size_t)r * rc, left = at < h->n_cells ? h->n_cells - at : 0u;
            ofdm_decode_row_nv12_hide(m, cells + at, left < rc ? left : rc, r, r, Y, UV, m->w, soften ? &hide : NULL);
            if (conceal) ofdm_conceal_row(&cc, cells + at, left < rc ? left : rc, r, Y + (size_t)(8 * r) * (size_t)m->w, UV + (size_t)(4 * r) * (size_t)m->w, m->w);
            if (look && look->on) look_rows(look, Y + (size_t)(8 * r) * (size_t)m->w, UV + (size_t)(4 * r) * (size_t)m->w, m->w, m->w, 8);
        }
        const int wide = y == YO;
        if (wide) cells_scale(Y, UV, m->w, m->w, 0, m->h, YO, UVO, ow, 0);
        if (osd) {
            const int has = cells_hud(h, &hud);
            uint8_t *const dy = wide ? YO : Y, *const duv = wide ? UVO : UV;
            if (!has && F.conf) { flown_step(h); hud = F.hud; }
            if (has || F.conf) {
                ofdm_osd_t o;
                cells_osd(h, &o);
                if (osd_burn_begin_flown(&burn, ow, m->h, &o, F.conf, &hud)) osd_burn_rows(&burn, dy, duv, ow, &o, 0, m->h);
                if (osd_burn_hud(&burn, &hud, ow, m->h, FLOWN_FULL_601)) flown_rows(&burn.over, dy, duv, ow, 0, m->h);
            } else draw_osd(dy, ow, m->h, h);
        }
        for (size_t i = 0; i < ny / 4; i++) { P[i] = uv[2 * i]; P[ny / 4 + i] = uv[2 * i + 1]; }
        fprintf(f, "FRAME\n"); fwrite(y, 1, ny, f); fwrite(P, 1, ny / 2, f);
        made++; real++;
        if (ferror(f)) { fprintf(stderr, "cells: cannot write the video\n"); break; }
    }
    ofdm_hide_free(&hide);
    if (conceal) ofdm_conceal_free(&cc);
    int bad = !real;
    if (f && (ferror(f) | fclose(f))) bad = 1;
    if (pid) { int st = 1; waitpid(pid, &st, 0); if (st) bad = 1; }
    fprintf(stderr, "cells: %lld pictures, %lld of them repeated, %llu bytes unreadable%s\n", made, made - real, (unsigned long long)I.skipped, bad ? ", FAILED" : "");
    return bad;
}

int main(int argc, char **argv) {
    const char *out = NULL, *crf = "16";
    look_set_t set = LOOK_PRESET[LOOK_NATURAL];
    int own[LOOK_VALUES];
    for (int k = 0; k < LOOK_VALUES; k++) own[k] = INT_MIN;
    int osd = 0, native = 0, soften = 0, hide = 0, odd_rows = 0, marks = CELLS_MARKS_AS_RECORDED, i = 2;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--crf") && i + 1 < argc) crf = argv[++i];
        else if (!strcmp(argv[i], "--osd")) osd = 1;
        else if (!strcmp(argv[i], "--layout") && i + 1 < argc) { F.conf = argv[++i]; osd = 1; }
        else if (!strcmp(argv[i], "--channel") && i + 1 < argc) F.channel = argv[++i];
        else if (!strcmp(argv[i], "--battery") && i + 1 < argc) F.battery = argv[++i];
        else if ((!strcmp(argv[i], "--osd-font") || !strcmp(argv[i], "--hud-size")) && i + 1 < argc) {
            static const char *const FONT[] = { OSD_FONT_LABELS }, *const SIZE[] = { "small", "medium", "large", "xlarge" };
            const int font = argv[i][2] == 'o', n = font ? (int)(sizeof FONT / sizeof *FONT) : 4;
            int k = 0;
            for (i++; k < n && strcasecmp(argv[i], font ? FONT[k] : SIZE[k]); k++) {}
            if (k == n) i = argc;
            else if (font) F.font = k;
            else F.size = k;
        }
        else if (!strcmp(argv[i], "--native")) native = 1;
        else if (!strcmp(argv[i], "--soften")) soften = 1;
        else if (!strcmp(argv[i], "--hide")) hide = 1;
        else if (!strcmp(argv[i], "--hide-rows")) hide = 2;
        else if (!strcmp(argv[i], "--odd-rows")) odd_rows = 1;
        else if (!strcmp(argv[i], "--marks") && i + 1 < argc) {
            const char *v = argv[++i];
            marks = !strcmp(v, "signs") ? OFDM_CONCEAL_SIGNS : !strcmp(v, "symbols") ? OFDM_CONCEAL_SYMBOLS
                  : !strcmp(v, "cells") ? CELLS_MARKS_AS_RECORDED : -2;
            if (marks == -2) i = argc;
        }
        else if (i + 1 < argc && look_option(argv[i], argv[i + 1], &set, own)) i++;
        else i = argc;
    }
    const int do_info = argc > 1 && !strcmp(argv[1], "info"), do_video = argc > 1 && !strcmp(argv[1], "video") && out;
    if (i >= argc || (!do_info && !do_video)) {
        fprintf(stderr, "cells info FILE...\ncells video [--osd] [--native] [--soften] [--hide|--hide-rows] [--odd-rows] [--marks signs|symbols|cells] [--crf 16]\n"
                        "            [--layout osd.conf [--osd-font NAME] [--hud-size small|medium|large|xlarge] [--channel R5] [--battery health.csv]]\n"
                        "            [--look natural|vivid|night|sun] [--brightness -40..40] [--contrast 50..150] [--saturation 0..200] [--gamma 60..160] [--warmth -10..10] -o out.mp4 FILE...\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    if (F.conf && flown_open() < 0) return 1;
    if (cells_in_open(&I, argv + i, argc - i) < 0) return 1;
    ofdm_blocks_init();
    look_t look;
    for (int k = 0; k < LOOK_VALUES; k++) if (own[k] != INT_MIN) set.v[k] = own[k];
    look_build(&look, &set);
    return do_info ? info() : video(out, osd, native, soften, hide, crf, marks, odd_rows, &look);
}
