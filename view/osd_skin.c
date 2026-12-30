/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "osd_card.h"
#include "osd_skin.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOOK_MS  100u
#define CONF_EVERY 10u                  /* looks: osd.conf once a second */
#define FC_WAIT  20u                    /* looks: so long the VTX has to name the flight controller (it does so with each picture) */
#define CARD_EVERY 20u                  /* looks: a font that is not there is looked for again every 2 s */

static const osd_skin_t k_plain = { .look = { .size = OSD_SIZE_FULL, .bright = 100, .outline = 1, .slot = { HV_LEFT, HV_RIGHT } } };   /* OSD_LOOK_DEFAULT, the plain letters */

static struct {
    int               started;
    char              conf[300];
    char              data[300];        /* the mod's data folder, its fonts/ before the card's */
    const char       *card;             /* host tests put theirs */
    int               chars;            /* atomic, as all below */
    uint64_t          size;             /* w, h, cols, rows; 16 bits each; 0: no OSD yet */
    uint32_t          fc;
    const osd_skin_t *ready, *held;
} S = { .card = OSD_CARD, .ready = &k_plain, .held = &k_plain };

const osd_skin_t *osd_skin_hold(int w, int h, const ofdm_osd_t *o) {
    if (o->cols > 0 && o->rows > 0) {
        __atomic_store_n(&S.size, (uint64_t)w << 48 | (uint64_t)h << 32 | (uint64_t)o->cols << 16 | (uint64_t)o->rows, __ATOMIC_RELAXED);
        __atomic_store_n(&S.fc, osd_fc_of(o->status, o->have_status), __ATOMIC_RELAXED);
    }
    for (;;) {                          /* held first, then a second look: what is held is not freed (hand_over) */
        const osd_skin_t *k = __atomic_load_n(&S.ready, __ATOMIC_SEQ_CST);
        __atomic_store_n(&S.held, k, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&S.ready, __ATOMIC_SEQ_CST) == k) return k;
    }
}

void osd_skin_chars(int chars) { __atomic_store_n(&S.chars, chars, __ATOMIC_RELAXED); }

/* ---- the thread beside the picture ---- */
typedef struct {
    unsigned    n;                      /* looks */
    char        conf[OSD_CONF_MAX];
    osd_look_t  look;
    uint32_t    fc, fc_seen;            /* one look's name could be a broken packet's: taken when seen twice */
    osd_src_t   file;                   /* the font of a file; stays when the card goes */
    char        file_is[OSD_NAME_MAX];  /* its name */
    int         file_card;              /* it came from the card */
    uint64_t    stamp;                  /* of the files it could have been when it was looked for (font_stamp) */
    char        want[OSD_NAME_MAX + 8]; /* font= and flight controller that was looked for */
    int         told;                   /* that there is none */
    unsigned    unnamed;                /* looks with an OSD and no flight controller's name */
    /* what the skin that was handed over last was made of */
    int         made, chars;
    uint64_t    size;
    osd_look_t  made_look;
    int         made_fc_bf, made_file;
    int         file_gen;               /* counts the fonts read */
    osd_skin_t *old;                    /* handed over before, the picture's thread may still have it */
} osd_worker_t;

static int (*g_card_there)(const char *) = osd_card_there;     /* host tests put theirs */

/* What the files that could be the font are now, places as osd_font_path(): another file, one more or one fewer, one
 * replaced (a new one is put in place: another inode) gives another number */
static uint64_t font_stamp(const char *card, char names[OSD_FONT_TRIES][OSD_NAME_MAX], int tries) {
    uint64_t h = 14695981039346656037ull;
    for (int i = 0; i < tries; i++) for (int at = 0; at < OSD_FONT_PLACES; at++) {
        char path[400];
        struct stat st;
        if (osd_font_path(path, sizeof path, S.data, card, names[i], at) || stat(path, &st)) continue;
        const uint64_t v[4] = { (uint64_t)(i * OSD_FONT_PLACES + at + 1), (uint64_t)st.st_size, (uint64_t)st.st_mtime, (uint64_t)st.st_ino };
        for (int j = 0; j < 4; j++) h = (h ^ v[j]) * 1099511628211ull;
    }
    return h;
}

/* The font for this flight controller, from the data folder's fonts/ or the card's, into k->file. Another flight
 * controller's goes; one that is replaced or put before it is read again */
static void font_look(osd_worker_t *k, int colour) {
    char want[sizeof k->want], names[OSD_FONT_TRIES][OSD_NAME_MAX];
    snprintf(want, sizeof want, "%s/%08x", colour ? "*" : k->look.font, k->fc);
    if (strcmp(want, k->want)) {
        snprintf(k->want, sizeof k->want, "%s", want);
        k->told = 0;
        k->stamp = 0;
        if (k->file.lum) { osd_src_free(&k->file); k->file_is[0] = 0; k->file_gen++; }
    } else if (k->n % CARD_EVERY || (colour && k->file.lum)) {
        return;
    }
    if (colour) {                                     /* comes with the mod, no card */
        if (osd_colour_src(&k->file, getenv(OSD_COLOUR_ENV), !osd_fc_bf(k->fc)) == 0) k->file_gen++;
        else if (!k->told) { fprintf(stderr, "open_ofdm: the colour OSD font cannot be read: the built-in one\n"); k->told = 1; }
        return;
    }
    const char *const card = g_card_there(S.card) ? S.card : NULL;
    if (k->file.lum && k->file_card && !card) return;                   /* the card went: its font stays */
    const int tries = osd_font_names(k->fc, k->look.font, names);
    const uint64_t stamp = font_stamp(card, names, tries);
    if (stamp == k->stamp) return;
    k->stamp = stamp;
    if (k->file.lum) { osd_src_free(&k->file); k->file_is[0] = 0; k->file_gen++; k->told = 0; }
    for (int i = 0; i < tries; i++) for (int at = 0; at < OSD_FONT_PLACES; at++) {
        char path[400];
        const char *why = NULL;
        size_t n = 0;
        if (osd_font_path(path, sizeof path, S.data, card, names[i], at)) continue;
        uint8_t *b = osd_read_whole(path, &n);
        if (!b) {
            if (errno != ENOENT && !k->told) fprintf(stderr, "open_ofdm: OSD font %s: %s\n", path, strerror(errno));
            continue;
        }
        const int bad = osd_bmp_parse(b, n, &k->file, &why);
        free(b);
        if (bad) {
            if (!k->told) fprintf(stderr, "open_ofdm: OSD font %s not used: %s\n", path, why);
            continue;
        }
        snprintf(k->file_is, sizeof k->file_is, "%s", names[i]);
        k->file_card = at == 1;
        k->file_gen++;
        fprintf(stderr, "open_ofdm: OSD font %s: %d characters of %dx%d\n", path, k->file.n, k->file.gw, k->file.gh);
        return;
    }
    if (!k->told) fprintf(stderr, "open_ofdm: no OSD font for this flight controller in %s/ or %s/: the built-in one\n", OSD_DATA_FONTS, OSD_FONTS);
    k->told = 1;
}

static void skin_free(osd_skin_t *k) { if (k) { osd_sheet_free(&k->sheet); free(k); } }

/* The old one is freed at a later look, once the picture's thread has taken another */
static void hand_over(osd_worker_t *k, osd_skin_t *fresh) {
    const osd_skin_t *was = __atomic_exchange_n(&S.ready, fresh, __ATOMIC_SEQ_CST);
    if (was != &k_plain) k->old = (osd_skin_t *)(uintptr_t)was;
}

static void look_once(osd_worker_t *k) {
    if (!k->n) k->look = OSD_LOOK_DEFAULT;
    if (k->n % CONF_EVERY == 0 && S.conf[0]) {
        size_t n = 0;
        uint8_t *b = osd_read_whole(S.conf, &n);
        memset(k->conf, 0, sizeof k->conf);
        if (b) memcpy(k->conf, b, n < sizeof k->conf - 1 ? n : sizeof k->conf - 1);
        free(b);
        osd_look_read(&k->look, k->conf);
    }
    const int chars = __atomic_load_n(&S.chars, __ATOMIC_RELAXED);
    const uint64_t size = __atomic_load_n(&S.size, __ATOMIC_RELAXED);
    const uint32_t fc = __atomic_load_n(&S.fc, __ATOMIC_RELAXED);
    if (fc && fc == k->fc_seen) k->fc = fc;                     /* (one that is not named any more is still the same) */
    k->fc_seen = fc;
    const int colour = chars == OSD_FONT_COLOUR, from_file = colour || chars == OSD_FONT_FILE;
    if (from_file && size && (k->fc || ++k->unnamed > FC_WAIT)) font_look(k, colour);
    else if (!from_file && k->file.lum) { osd_src_free(&k->file); k->want[0] = 0; k->file_gen++; }
    k->n++;

    if (k->old) {
        if (__atomic_load_n(&S.held, __ATOMIC_SEQ_CST) == k->old) return;     /* no picture since: later */
        skin_free(k->old);
        k->old = NULL;
    }
    const int bf = osd_fc_bf(k->fc);
    if (k->made && chars == k->chars && size == k->size && bf == k->made_fc_bf && k->file_gen == k->made_file &&
        !memcmp(&k->look, &k->made_look, sizeof k->look)) return;
    osd_skin_t *fresh = (osd_skin_t *)calloc(1, sizeof *fresh);
    if (!fresh) return;
    fresh->look = k->look;
    fresh->chars = chars;
    if (chars && size) {
        const osd_geom_t g = osd_geom((int)(size >> 48), (int)(size >> 32 & 0xffff), (int)(size >> 16 & 0xffff), (int)(size & 0xffff), &k->look);
        osd_src_t own = { 0 };
        const osd_src_t *src = k->file.lum ? &k->file : osd_src_builtin(&own, chars, !bf) == 0 ? &own : NULL;
        if (src && osd_sheet_make(&fresh->sheet, src, g.cw, g.ch, osd_luma(&k->look), k->look.outline) < 0)
            fprintf(stderr, "open_ofdm: OSD characters of %dx%d cannot be made: the plain letters\n", g.cw, g.ch);
        osd_src_free(&own);
    }
    k->made = 1; k->chars = chars; k->size = size; k->made_fc_bf = bf; k->made_file = k->file_gen;
    k->made_look = k->look;
    hand_over(k, fresh);
}

static void *skin_fn(void *arg) {
    static osd_worker_t k;
    (void)arg;
#ifdef __linux__
    pthread_setname_np(pthread_self(), "oo_osd");
#endif
    const struct sched_param sp = { 0 };
    pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
#ifdef __linux__
    setpriority(PRIO_PROCESS, 0, 10);
#endif
    for (;;) { look_once(&k); usleep(LOOK_MS * 1000u); }
    return NULL;
}

void osd_skin_start(const char *data_dir) {
    if (S.started) return;
    S.started = 1;
    if (data_dir && *data_dir) {
        snprintf(S.conf, sizeof S.conf, "%s/%s", data_dir, OSD_CONF_FILE);
        snprintf(S.data, sizeof S.data, "%s", data_dir);
    }
    pthread_t th;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);  /* a card can hang: nobody waits for this thread */
    if (pthread_create(&th, &a, skin_fn, NULL)) fprintf(stderr, "open_ofdm: no thread for the OSD's font: the plain letters\n");
    pthread_attr_destroy(&a);
}
