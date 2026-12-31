/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "cells_convert.h"
#include "cells_read.h"
#include "cells_scale.h"
#include "mov_write.h"
#include "ofdm_blocks.h"
#include "osd_burn.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PART     3900000000ull          /* bytes a file: FAT32 ends at 4 GiB */
#define PARTS    20
#define GAP_S    60                     /* a hole longer than this is not filled: the video goes on behind it */
#define LOOK_US  300000u
#define SYNC_US  2000000u
#define PATH_N   360
#define BANDS    8                      /* a picture's rows in so many shares; the first row of each is hidden without the row above, as in the player */
#define AHEAD    3                      /* records in memory: one being drawn, the others read and unpacked meanwhile */
#define OUTS     3                      /* pictures to go out: one being drawn, one being encoded, the last one (it may stand once more) */
#define QUEUE    8                      /* waiting for the encoder; the same one may be in it several times */

typedef struct { uint8_t *rec, *cells; const ofdm_mode_t *m; uint64_t bytes; } slot_t;    /* bytes: of the recording, to its end */

/* Three things go on at once: the reader fills slots, the caller (with par's threads) decodes and draws, the writer encodes and
 * writes. What two of them touch is under mu; the file and the encoder are the writer's alone until it has ended. */
typedef struct {
    const conv_t *c;
    cells_in_t   in;
    const ofdm_mode_t *m;
    slot_t       slot[AHEAD], *at;      /* at: the caller's */
    uint8_t     *y, *uv;                /* the picture as it came: m->w wide */
    uint8_t     *outs[OUTS], *oy, *ouv; /* as it goes out: ow wide; oy, ouv: the last one drawn, outs[cur] */
    int          cur;
    int          ow;
    par_t        par;
    ofdm_conceal_t cc;
    osd_burn_t  *burn;
    void        *enc;
    int          enc_on;
    /* the file */
    mov_t        mov;
    int          open, parts;           /* parts: made so far, with the open one */
    uint32_t     pictures;              /* in all files */
    uint64_t     done_bytes, synced;
    const char  *file_why;
    conv_now_t   now;
    uint64_t     t0, looked;
    /* the threads */
    pthread_t    reader, writer;
    int          reads, writes;         /* they run */
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    int          quit;
    uint32_t     got, freed, taken;     /* slots: filled, given back, the caller has had */
    int          end;                   /* of the recording */
    uint8_t      queue[QUEUE], waits[OUTS];      /* waits: how often it is in the queue */
    uint32_t     q_in, q_out;           /* q_out: done with */
    int          broke;                 /* the writer ended: broke_why */
    const char  *broke_why;
    uint64_t     out_now, us_encode;
} work_t;

static uint64_t us_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

/* ---- the files ---- */
static void path_of(const work_t *w, int part, int tmp, char p[PATH_N]) {
    char no[16] = "";
    if (part > 1) snprintf(no, sizeof no, "_%d", part);
    snprintf(p, PATH_N, "%s/%s%s.%s%s", w->c->dir, w->c->name, no, w->c->enc->codec != MOV_JPEG ? "mp4" : "mov", tmp ? ".part" : "");
}
static const char *errno_why(int e) {
    return e == ENOSPC ? "the card is full" : e == EPROTO ? "the encoder changed its format on the way" : e == ENODATA ? "the encoder gave no picture"
         : e == ENOMEM ? "no memory" : e == EEXIST ? "there is a file of that name" : e == EROFS ? "the card is write-protected" : "the card cannot be written";
}
static int file_begin(work_t *w) {
    char p[PATH_N];
    if (w->parts == PARTS) { w->file_why = "the video is too long"; return -1; }
    path_of(w, w->parts + 1, 1, p);
    const mov_t last = w->mov;
    if (mov_begin(&w->mov, p, w->c->enc->codec, w->ow, w->m->h, w->now.rate_1000) < 0) {
        fprintf(stderr, "convert: %s: %s\n", p, strerror(errno));
        w->file_why = errno_why(errno);
        return -1;
    }
    if (w->parts) mov_sets(&w->mov, &last);
    w->open = 1; w->parts++;
    w->synced = us_now();
    return 0;
}
static int file_end(work_t *w) {
    if (!w->open) return 0;
    w->open = 0;
    const uint32_t n = w->mov.n;
    w->done_bytes += w->mov.pos;
    if (mov_end(&w->mov) < 0) { w->file_why = errno_why(errno); return -1; }
    w->pictures += n;
    return 0;
}
static int room(work_t *w, int key) {                          /* begins the next file where this one is long enough */
    if (w->open && key && w->mov.pos > (w->c->part ? w->c->part : PART)) if (file_end(w) < 0) return -1;
    return w->open ? 0 : file_begin(w);
}
static int written(work_t *w, int r) {
    if (r < 0) { w->file_why = errno_why(errno); return -1; }
    const uint64_t t = us_now();
    if (t - w->synced > SYNC_US) {                             /* little by little to the card, and out of the memory */
        w->synced = t;
#if defined(__linux__)
        sync_file_range(w->mov.fd, 0, 0, SYNC_FILE_RANGE_WRITE);
        posix_fadvise(w->mov.fd, 0, 0, POSIX_FADV_DONTNEED);
#endif
    }
    return 0;
}
static int from_encoder(void *a, const uint8_t *p, size_t n) {
    work_t *w = a;
    const int codec = w->c->enc->codec;
    const int is_key = codec == MOV_JPEG ? 1 : codec == MOV_HEVC ? mov_hevc_key(p, n) == 1 : mov_avc_key(p, n) == 1;
    if (room(w, is_key) < 0) return -1;
    return written(w, mov_picture(&w->mov, p, n));
}

/* ---- the records ---- */
/* The next one into its slot, unpacked. 0 none left */
static int fill(work_t *w, slot_t *s) {
    uint8_t *own = w->in.rec;
    w->in.rec = s->rec;
    const cells_rec_t *h = cells_next(&w->in);
    w->in.rec = own;
    s->bytes = cells_in_bytes(&w->in);
    if (!h) return 0;
    s->m = cells_mode_of(h);
    if (s->m) cells_back(h, s->m, s->cells, w->c->hide);
#if defined(__linux__)
    if (w->got % 256 == 255 && w->in.f) posix_fadvise(fileno(w->in.f), 0, (off_t)ftell(w->in.f), POSIX_FADV_DONTNEED);
#endif
    return 1;
}
static void *reader(void *a) {
    work_t *w = a;
    pthread_mutex_lock(&w->mu);
    while (!w->quit && !w->end) {
        if (w->got - w->freed == AHEAD) { pthread_cond_wait(&w->cv, &w->mu); continue; }
        slot_t *s = &w->slot[w->got % AHEAD];
        pthread_mutex_unlock(&w->mu);
        const int r = fill(w, s);
        pthread_mutex_lock(&w->mu);
        if (r) w->got++; else w->end = 1;
        pthread_cond_broadcast(&w->cv);
    }
    pthread_mutex_unlock(&w->mu);
    return NULL;
}
/* The next record in w->at, the one before given back. NULL at the end */
static const cells_rec_t *next_record(work_t *w) {
    pthread_mutex_lock(&w->mu);
    w->freed = w->taken;
    pthread_cond_broadcast(&w->cv);
    if (!w->reads && !w->end) { if (fill(w, &w->slot[w->got % AHEAD])) w->got++; else w->end = 1; }
    while (w->got == w->taken && !w->end) pthread_cond_wait(&w->cv, &w->mu);
    const int none = w->got == w->taken;
    w->at = &w->slot[(none ? w->got : w->taken++) % AHEAD];
    pthread_mutex_unlock(&w->mu);
    w->now.bytes = w->at->bytes;
    return none ? NULL : (const cells_rec_t *)(const void *)w->at->rec;
}

/* ---- a picture ---- */
#define BAND 16                         /* lines a share of the drawing */
static void decode_band(void *a, int b) {
    work_t *w = a;
    const ofdm_mode_t *m = w->m;
    const cells_rec_t *h = (const cells_rec_t *)(const void *)w->at->rec;
    const size_t rc = ofdm_mode_row_cells(m), st = (size_t)m->w;
    for (int r = b * m->rows / BANDS; r < (b + 1) * m->rows / BANDS; r++) {
        const size_t at = (size_t)r * rc, left = at < h->n_cells ? h->n_cells - at : 0u, n = left < rc ? left : rc;
        ofdm_decode_row_nv12_hide(m, w->at->cells + at, n, r, r, w->y, w->uv, m->w, NULL);
        if (w->c->hide) ofdm_conceal_row(&w->cc, w->at->cells + at, n, r, w->y + (size_t)(8 * r) * st, w->uv + (size_t)(4 * r) * st, m->w);
    }
}
static void scale_band(void *a, int b) {
    work_t *w = a;
    const int y0 = b * BAND, y1 = y0 + BAND < w->m->h ? y0 + BAND : w->m->h;
    cells_scale(w->y, w->uv, w->m->w, w->m->w, y0, y1, w->oy, w->ouv, w->ow, w->c->enc->limited);
}
/* Room to draw in: neither the last one nor one that waits. -1: the writer broke */
static int out_free(work_t *w) {
    int i = -1;
    pthread_mutex_lock(&w->mu);
    while (!w->broke) {
        for (i = OUTS - 1; i >= 0 && (i == w->cur || w->waits[i]); i--) {}
        if (i >= 0) break;
        pthread_cond_wait(&w->cv, &w->mu);
    }
    if (w->broke) i = -1;
    pthread_mutex_unlock(&w->mu);
    return i;
}
static int picture(work_t *w, const cells_rec_t *h) {
    const ofdm_mode_t *m = w->m;
    const uint64_t t0 = us_now();
    if (w->c->hide) ofdm_conceal_begin(&w->cc, m, cells_marks_of(h, CELLS_MARKS_AS_RECORDED), h->t_us);
    par_run(&w->par, decode_band, w, BANDS);
    w->now.us_decode += us_now() - t0;
    const int i = out_free(w);
    if (i < 0) return -1;
    w->cur = i; w->oy = w->outs[i]; w->ouv = w->oy + (size_t)w->ow * (size_t)m->h;
    const uint64_t t1 = us_now();
    par_run(&w->par, scale_band, w, (m->h + BAND - 1) / BAND);
    if (w->c->osd) {
        ofdm_osd_t o;
        cells_hud_t hud;
        cells_osd(h, &o);
        if (cells_hud(h, &hud)) {       /* as it was flown, whatever is set now */
            if (osd_burn_begin_flown(w->burn, w->ow, m->h, &o, w->c->osd_conf, &hud)) osd_burn_rows(w->burn, w->oy, w->ouv, w->ow, &o, 0, m->h);
            if (osd_burn_hud(w->burn, &hud, w->ow, m->h, w->c->enc->limited ? FLOWN_TV_709 : FLOWN_FULL_601)) flown_rows(&w->burn->over, w->oy, w->ouv, w->ow, 0, m->h);
        } else if (w->c->osd > 0) osd_burn(w->burn, w->oy, w->ouv, w->ow, w->ow, m->h, &o, w->c->osd_font, w->c->osd_sign, w->c->osd_conf);
    }
    w->now.us_draw += us_now() - t1;
    return 0;
}
static int encode_now(work_t *w, const uint8_t *y, const char **why) {
    const uint64_t t = us_now();
    const char *e = NULL;
    const int r = w->c->enc->picture(w->enc, y, y + (size_t)w->ow * (size_t)w->m->h, w->ow, &e);
    if (r < 0) *why = w->file_why ? w->file_why : e;
    pthread_mutex_lock(&w->mu);
    w->us_encode += us_now() - t;
    w->out_now = w->done_bytes + (w->open ? w->mov.pos : 0u);
    pthread_mutex_unlock(&w->mu);
    return r;
}
static void *writer(void *a) {
    work_t *w = a;
    pthread_mutex_lock(&w->mu);
    while (!w->quit) {
        if (w->q_in == w->q_out) { pthread_cond_wait(&w->cv, &w->mu); continue; }
        const int i = w->queue[w->q_out % QUEUE];
        pthread_mutex_unlock(&w->mu);
        const char *why = NULL;
        const int r = encode_now(w, w->outs[i], &why);
        pthread_mutex_lock(&w->mu);
        w->waits[i]--; w->q_out++;
        if (r < 0) { w->broke = 1; w->broke_why = why; }
        pthread_cond_broadcast(&w->cv);
        if (r < 0) break;
    }
    pthread_mutex_unlock(&w->mu);
    return NULL;
}
static int broke(work_t *w, const char **why) {
    pthread_mutex_lock(&w->mu);
    const int r = w->broke;
    if (r) *why = w->broke_why;
    pthread_mutex_unlock(&w->mu);
    return r ? -1 : 0;
}
static int encode(work_t *w, const char **why) {               /* the last one drawn */
    if (!w->writes) return encode_now(w, w->oy, why);
    pthread_mutex_lock(&w->mu);
    while (!w->broke && w->q_in - w->q_out == QUEUE) pthread_cond_wait(&w->cv, &w->mu);
    if (!w->broke) { w->queue[w->q_in++ % QUEUE] = (uint8_t)w->cur; w->waits[w->cur]++; }
    pthread_cond_broadcast(&w->cv);
    pthread_mutex_unlock(&w->mu);
    return broke(w, why);
}
static int written_all(work_t *w, const char **why) {
    pthread_mutex_lock(&w->mu);
    while (w->writes && !w->broke && w->q_in != w->q_out) pthread_cond_wait(&w->cv, &w->mu);
    pthread_mutex_unlock(&w->mu);
    return broke(w, why);
}
static void threads_end(work_t *w) {                           /* what they are at is finished, no more */
    pthread_mutex_lock(&w->mu);
    w->quit = 1;
    pthread_cond_broadcast(&w->cv);
    pthread_mutex_unlock(&w->mu);
    if (w->reads) pthread_join(w->reader, NULL);
    if (w->writes) pthread_join(w->writer, NULL);
    w->reads = w->writes = 0;
}
static int again(work_t *w, const char **why) {                /* the last one stands */
    w->now.repeated++;
    if (w->c->enc->codec != MOV_JPEG) return encode(w, why);    /* (next to nothing in the file) */
    if (room(w, 0) < 0 || written(w, mov_again(&w->mov)) < 0) { *why = w->file_why; return -1; }
    return 0;
}

/* 0 go on, 1 stopped, -1 */
static int look(work_t *w, const char **why, int now) {
    if (w->c->stop && *w->c->stop) return 1;
    const uint64_t t = us_now();
    if (!now && t - w->looked < LOOK_US) return 0;
    for (;;) {
        w->looked = us_now();
        w->now.seconds = (double)(w->looked - w->t0) * 1e-6;
        pthread_mutex_lock(&w->mu);
        w->now.out_bytes = w->out_now;
        w->now.us_encode = w->us_encode;
        pthread_mutex_unlock(&w->mu);
        const int r = w->c->look ? w->c->look(w->c->user, &w->now, why) : CONV_GO;
        if (r == CONV_GO) return 0;
        if (r == CONV_STOP) return -1;
        for (int i = 0; i < 10; i++) { if (w->c->stop && *w->c->stop) return 1; usleep(LOOK_US / 10); }
    }
}

static int first(work_t *w, const cells_rec_t *h, cells_grid_t *g, const char **why) {
    const ofdm_mode_t *m = w->m;
    g->T = cells_period_us(h, m);
    w->now.rate_1000 = cells_rate_1000(g->T);
    w->ow = cells_scale_w(m->w);
    const size_t n = (size_t)m->w * (size_t)m->h, o = (size_t)w->ow * (size_t)m->h;
    w->y = malloc(n + n / 2);
    w->burn = calloc(1, sizeof *w->burn);
    int bad = !w->y || !w->burn;
    for (int i = 0; i < OUTS; i++) bad |= !(w->outs[i] = malloc(o + o / 2));
    if (bad) { *why = "no memory"; return -1; }
    w->uv = w->y + n; w->cur = -1;
    const venc_cfg_t v = { .w = w->ow, .h = m->h, .rate_1000 = w->now.rate_1000, .gop = (int)((w->now.rate_1000 + 500u) / 1000u),
                           .bitrate = w->c->bitrate ? w->c->bitrate : venc_bitrate(w->ow, m->h, w->now.rate_1000), .quality = w->c->quality,
                           .par = &w->par, .out = from_encoder, .user = w };
    w->enc_on = 1;
    if (w->c->enc->open(&w->enc, &v, why) < 0) return -1;
    fprintf(stderr, "convert: %s, %dx%d to %dx%d at %.3f a second, encoder %s\n", m->name, m->w, m->h, w->ow, m->h, w->now.rate_1000 * 1e-3, w->c->enc->name);
    /* (the JPEG encoder on the processor shares par with the drawing: that one stays with the caller) */
    if (w->c->enc->codec == MOV_AVC) w->writes = pthread_create(&w->writer, NULL, writer, w) == 0;
    return 0;
}

static int run(work_t *w, const char **why) {
    const cells_rec_t *h;
    cells_grid_t g = { 0 };
    long long next = 0;
    w->reads = pthread_create(&w->reader, NULL, reader, w) == 0;
    while ((h = next_record(w))) {
        int r = look(w, why, 0);
        if (r) return r;
        const ofdm_mode_t *is = w->at->m;
        if (!is || (w->m && is != w->m)) continue;             /* another video mode: not in this video */
        if (!w->m) { w->m = is; if (first(w, h, &g, why) < 0) return -1; }
        const long long at = cells_place(&g, (double)h->t_us);
        if (at - next > (long long)GAP_S * w->now.rate_1000 / 1000) {
            fprintf(stderr, "convert: %.0f s without a picture: left out\n", (double)(at - next) * g.T * 1e-6);
            next = at;
        }
        for (; next < at; next++) {
            if ((r = look(w, why, 0))) return r;
            if (again(w, why) < 0) return -1;
        }
        if (picture(w, h) < 0) return broke(w, why);
        if (encode(w, why) < 0) return -1;
        next++;
        w->now.pictures++;
    }
    if (w->in.error) { *why = "the recording cannot be read"; return -1; }
    if (!w->now.pictures) { *why = "no picture in the recording"; return -1; }
    if (written_all(w, why) < 0) return -1;
    threads_end(w);                                            /* the file and the encoder are ours again */
    if (w->c->enc->finish(w->enc, why) < 0) { if (w->file_why) *why = w->file_why; return -1; }
    if (file_end(w) < 0) { *why = w->file_why; return -1; }
    w->out_now = w->done_bytes;
    if (w->pictures != w->now.pictures + w->now.repeated) { *why = "the encoder left pictures out"; return -1; }
    return look(w, why, 1);
}

int cells_convert(const conv_t *c, conv_now_t *now, char *made, size_t made_n, const char **why) {
    work_t *w = calloc(1, sizeof *w);
    *why = "no memory";
    if (made_n) made[0] = 0;
    memset(now, 0, sizeof *now);
    if (!w) return -1;
    w->c = c;
    pthread_mutex_init(&w->mu, NULL); pthread_cond_init(&w->cv, NULL);
    int r = cells_in_open(&w->in, c->files, c->n_files);
    for (int i = 0; i < AHEAD; i++) if (!(w->slot[i].rec = malloc(CELLS_REC_MAX)) || !(w->slot[i].cells = malloc(OFDM_MAX_STREAM + 64))) r = -1;
    if (!r && ofdm_conceal_init(&w->cc) < 0) r = -1;
    w->cc.whole_rows = c->hide > 1;
    for (int i = 0; i < c->n_files; i++) { struct stat s; if (stat(c->files[i], &s) == 0) w->now.bytes_all += (uint64_t)s.st_size; }
    par_open(&w->par, c->threads > 0 ? c->threads : PAR_MAX);
    ofdm_blocks_init();
    w->t0 = w->looked = us_now();
    if (!r) { *why = NULL; r = run(w, why); }
    threads_end(w);
    if (w->enc_on) c->enc->close(w->enc);                      /* the hardware first, whatever happened */
    if (w->open) { mov_drop(&w->mov); w->open = 0; }
    char p[PATH_N], q[PATH_N];
    int named = 0;
    for (int i = 1; !r && i <= w->parts; i++) {                /* whole: they get their names, none that is taken */
        path_of(w, i, 1, p); path_of(w, i, 0, q);
        if (access(q, F_OK) == 0 || rename(p, q) < 0) { *why = "the video cannot get its name"; r = -1; break; }
        if (i == 1 && made_n) snprintf(made, made_n, "%s", q);
        named = i;
    }
    if (r) for (int i = 1; i <= w->parts; i++) {
        path_of(w, i, 1, p); unlink(p);
        if (i <= named) { path_of(w, i, 0, q); unlink(q); }
    }
    const int d = open(c->dir, O_RDONLY | O_CLOEXEC);
    if (d >= 0) { fsync(d); close(d); }
    w->now.seconds = (double)(us_now() - w->t0) * 1e-6;
    w->now.out_bytes = w->done_bytes;
    w->now.us_encode = w->us_encode;
    *now = w->now;
    par_close(&w->par);
    ofdm_conceal_free(&w->cc);
    cells_in_close(&w->in);
    for (int i = 0; i < AHEAD; i++) { free(w->slot[i].rec); free(w->slot[i].cells); }
    for (int i = 0; i < OUTS; i++) free(w->outs[i]);
    free(w->y); osd_burn_free(w->burn);
    pthread_mutex_destroy(&w->mu); pthread_cond_destroy(&w->cv);
    if (r == 1) *why = "stopped";
    free(w);
    return r;
}

int cells_convert_sweep(const char *dir) {
    int n = 0, k;
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));) {
        const size_t l = strlen(e->d_name);
        if (sscanf(e->d_name, "OFDM_%d", &k) != 1 || l < 9 || (strcmp(e->d_name + l - 9, ".mp4.part") && strcmp(e->d_name + l - 9, ".mov.part"))) continue;
        char p[PATH_N];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        n += unlink(p) == 0;
    }
    if (d) closedir(d);
    return n;
}
