/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* H.264 through the goggles' encoder (VC8000E) by DJI's OpenMAX IL core, in this process: the standard interface only.
 *
 * Goggles 3: runs beside DJI's media server, tried with tools/venc_probe from the USB shell (2026-12-24); not yet out of
 * the mod itself. N3: not tried; its core lists this component, and the JPEG sibling was run the same way from the USB
 * shell (docs/N3-DEBUG-ACCESS.md, docs/CONVERT.md). Whatever a component answers that does not fit the standard's structures ends the attempt before a picture goes in. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "venc_omx.h"
#include "venc.h"
#include "venc_hal.h"
#include "mov_write.h"
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

const omx_core_t *venc_omx_core;
int venc_omx_talk;

#define BUFS    16                      /* of a port at most */
#ifndef WAIT_MS
#define WAIT_MS 3000                    /* for an answer of the component, then it is given up */
#endif
#define TALK(...) do { if (venc_omx_talk) { fprintf(stderr, "omx: " __VA_ARGS__); fputc('\n', stderr); } } while (0)

typedef struct {
    venc_cfg_t c;
    const omx_core_t *core;
    omx_comp_t *comp;
    omx_calls_t calls;
    int        inited, state;           /* state: asked for and reached */
    omx_port_t port[2];                 /* 0 in, 1 out: also their numbers, checked by their direction */
    omx_buf_t *buf[2][BUFS];
    int        n[2];
    /* the component's threads give, ours takes */
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    omx_buf_t *free_in[BUFS], *full[BUFS];
    int        n_free, n_full, reached, eos;
    int32_t    error;
    /* ours */
    int        hevc;                    /* 1: H.265 / HEVC (dual-core codec_h265e), 0: H.264 / AVC */
    uint32_t   given, came;             /* pictures */
    uint32_t   told_1000;               /* the rate the component was told */
    int        marks_end;               /* the component marks where a picture ends */
    uint8_t   *acc;                     /* what came, out of the component's memory: a picture, or its pieces so far */
    size_t     acc_n, acc_room;
    /* where the time goes, for the log (us) */
    uint64_t   us_wait, us_in, us_empty, us_copy, us_out, us_hw, cpu0, out_bytes;
    uint64_t   sent[BUFS];              /* when a picture went in; with mu */
    uint32_t   n_sent, n_hw;
} omx_t;

static uint64_t us_of(clockid_t c) {
    struct timespec t;
    clock_gettime(c, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}
static uint64_t us_now(void) { return us_of(CLOCK_MONOTONIC); }

static int32_t on_event(void *c, void *app, uint32_t ev, uint32_t a, uint32_t b, void *data) {
    omx_t *t = app;
    (void)c; (void)data;
    TALK("event %u: 0x%x 0x%x", ev, a, b);
    pthread_mutex_lock(&t->mu);
    if (ev == OMX_EV_DONE && a == OMX_CMD_STATE) t->reached = (int)b;
    if (ev == OMX_EV_ERROR && !t->error) t->error = (int32_t)a ? (int32_t)a : -1;
    if (ev == OMX_EV_FLAG && (b & OMX_FLAG_EOS)) t->eos = 1;
    pthread_cond_broadcast(&t->cv);
    pthread_mutex_unlock(&t->mu);
    return 0;
}
static int32_t on_emptied(void *c, void *app, omx_buf_t *b) {
    omx_t *t = app;
    (void)c;
    pthread_mutex_lock(&t->mu);
    if (t->n_free < BUFS) t->free_in[t->n_free++] = b;
    pthread_cond_broadcast(&t->cv);
    pthread_mutex_unlock(&t->mu);
    return 0;
}
static int32_t on_filled(void *c, void *app, omx_buf_t *b) {
    omx_t *t = app;
    (void)c;
    pthread_mutex_lock(&t->mu);
    if (b->filled && t->n_hw < t->n_sent) t->us_hw += us_now() - t->sent[t->n_hw++ % BUFS];     /* (a buffer a picture) */
    if (t->n_full < BUFS) t->full[t->n_full++] = b;
    pthread_cond_broadcast(&t->cv);
    pthread_mutex_unlock(&t->mu);
    return 0;
}

static struct timespec until(int ms) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += ms / 1000; t.tv_nsec += (long)(ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    return t;
}
static int go(omx_t *t, uint32_t state) {
    pthread_mutex_lock(&t->mu);
    t->reached = -1;
    pthread_mutex_unlock(&t->mu);
    const int32_t r = t->comp->command(t->comp, OMX_CMD_STATE, state, NULL);
    TALK("to state %u: 0x%x", state, (unsigned)r);
    return r ? -1 : 0;
}
static int reached(omx_t *t, uint32_t state, int ms, int mind_errors) {
    const struct timespec end = until(ms);
    int r = 0;
    pthread_mutex_lock(&t->mu);
    while (t->reached != (int)state && !(mind_errors && t->error) && !r) r = pthread_cond_timedwait(&t->cv, &t->mu, &end);
    const int ok = t->reached == (int)state;
    pthread_mutex_unlock(&t->mu);
    if (ok) t->state = (int)state;
    else TALK("state %u not reached (error 0x%x)", state, (unsigned)t->error);
    return ok ? 0 : -1;
}

static void shut(void *e) {
    omx_t *t = e;
    if (!t) return;
    if (t->given) {
        const double k = 1e-3 / t->given;
        fprintf(stderr, "venc: h264, told %.0f a second, %d in and %d out buffers, %u pictures of %.1f KB; each: wait %.2f, copy in %.2f, hand over %.2f, copy out %.2f, "
                "write %.2f ms; in to out %.2f ms; process CPU %.2f ms\n", t->told_1000 * 1e-3, t->n[0], t->n[1], t->given, t->out_bytes * 1e-3 / t->given,
                t->us_wait * k, t->us_in * k, t->us_empty * k, t->us_copy * k, t->us_out * k, t->n_hw ? t->us_hw * 1e-3 / t->n_hw : 0.0,
                (us_of(CLOCK_PROCESS_CPUTIME_ID) - t->cpu0) * k);
    }
    int left = 0;                                              /* it did not answer: it may still call back */
    if (t->comp) {
        if (t->state == OMX_ST_EXECUTING) left |= go(t, OMX_ST_IDLE) < 0 || reached(t, OMX_ST_IDLE, WAIT_MS, 0) < 0;
        const int had = t->n[0] + t->n[1] > 0 || t->state == OMX_ST_IDLE;
        const int asked = had ? go(t, OMX_ST_LOADED) : -1;
        for (int p = 0; p < 2; p++) for (int i = 0; i < t->n[p]; i++) t->comp->free(t->comp, (uint32_t)p, t->buf[p][i]);
        if (had) left |= asked < 0 || reached(t, OMX_ST_LOADED, WAIT_MS, 0) < 0;
        const int32_t r = t->core->free(t->comp);
        TALK("component given back: 0x%x", (unsigned)r);
    }
    if (t->inited) t->core->deinit();
    if (left) { TALK("the component did not end as it should"); return; }
    pthread_mutex_destroy(&t->mu); pthread_cond_destroy(&t->cv);
    free(t->acc);
    free(t);
}

static const omx_core_t *core(const char **why) {
    static omx_core_t C;
    if (venc_omx_core) return venc_omx_core;
    if (C.init) return &C;
    if (!venc_hal(0, why)) return NULL;                        /* without it no buffer could be had (N3, 2026-12-23) */
    void *h = dlopen("libOmxCore.so", RTLD_NOW | RTLD_GLOBAL);
    if (!h) { TALK("%s", dlerror()); *why = "no libOmxCore.so"; return NULL; }
    omx_core_t c;
    *(void **)&c.init = dlsym(h, "OMX_Init"); *(void **)&c.deinit = dlsym(h, "OMX_Deinit");
    *(void **)&c.get = dlsym(h, "OMX_GetHandle"); *(void **)&c.free = dlsym(h, "OMX_FreeHandle");
    if (!c.init || !c.deinit || !c.get || !c.free) { *why = "libOmxCore.so is another one"; return NULL; }
    C = c;
    return &C;
}

static int32_t port_get(omx_t *t, int p) {
    memset(&t->port[p], 0, sizeof t->port[p]);
    t->port[p].size = sizeof t->port[p]; t->port[p].version = OMX_VERSION; t->port[p].port = (uint32_t)p;
    const int32_t r = t->comp->get(t->comp, OMX_IX_PORT, &t->port[p]);
    const omx_port_t *q = &t->port[p];
    TALK("port %d: 0x%x dir %u, buffers %u (at least %u) of %u, domain %u, %ux%u stride %d slice %u, %u bit/s, rate 0x%x, coding %u, colour %u, aligned %u",
         p, (unsigned)r, q->dir, q->count, q->count_min, q->bytes, q->domain, q->v.w, q->v.h, q->v.stride, q->v.slice, q->v.bitrate, q->v.rate_q16,
         q->v.coding, q->v.color, q->alignment);
    return r;
}

/* Both ports for pictures of c, `more` input buffers over the component's own number, told a rate of told_1000. The number of bits
 * a picture stays: the bit rate goes with it. 0, or -1 with *why */
static int ports(omx_t *t, const venc_cfg_t *c, uint32_t told_1000, uint32_t more, const char **why) {
    omx_port_t *in = &t->port[0], *out = &t->port[1];
    const uint32_t rate = (uint32_t)(((uint64_t)told_1000 << 16) / 1000u), bits = (uint32_t)((uint64_t)c->bitrate * told_1000 / c->rate_1000);
    if (port_get(t, 0)) { *why = "the encoder's ports are gone"; return -1; }
    in->count += more;
    in->v.w = (uint32_t)c->w; in->v.h = (uint32_t)c->h;
    in->v.stride = (c->w + 1023) & ~1023; in->v.slice = (uint32_t)c->h;     /* 1024: the JPEG sibling's, N3 */
    in->v.color = OMX_COLOR_NV12; in->v.coding = 0; in->v.rate_q16 = rate;
    const uint32_t need = (uint32_t)in->v.stride * in->v.slice * 3u / 2u;
    if (in->bytes < need) in->bytes = need;
    int32_t r = t->comp->set(t->comp, OMX_IX_PORT, in);
    TALK("input port set: 0x%x", (unsigned)r);
    if (r || port_get(t, 1)) { *why = "the encoder does not take this picture size"; return -1; }
    out->v.w = (uint32_t)c->w; out->v.h = (uint32_t)c->h; out->v.coding = t->hevc ? OMX_CODING_HEVC : OMX_CODING_AVC; out->v.color = 0;
    out->v.bitrate = bits; out->v.rate_q16 = rate;
    if (out->bytes < 1u << 20) out->bytes = 1u << 20;
    r = t->comp->set(t->comp, OMX_IX_PORT, out);
    TALK("output port set: 0x%x", (unsigned)r);
    if (r) { *why = "the encoder does not take this rate"; return -1; }
    t->told_1000 = told_1000;
    return 0;
}

static int begin_codec(void **e, const venc_cfg_t *c, int hevc, const char **why) {
    omx_t *t = calloc(1, sizeof *t);
    *e = t;
#define FAIL(s) do { *why = s; return -1; } while (0)
    if (!t) FAIL("no memory");
    t->c = *c;
    t->hevc = hevc;
    t->cpu0 = us_of(CLOCK_PROCESS_CPUTIME_ID);
    pthread_mutex_init(&t->mu, NULL); pthread_cond_init(&t->cv, NULL);
    if (!(t->core = core(why))) return -1;
    int32_t r = t->core->init();
    TALK("OMX_Init: 0x%x", (unsigned)r);
    if (r) FAIL("DJI's OpenMAX core does not start");
    t->inited = 1;
    t->calls = (omx_calls_t){ on_event, on_emptied, on_filled };
    char name[64];
    snprintf(name, sizeof name, "%s", hevc ? VENC_OMX_HEVC_NAME : VENC_OMX_NAME);
    void *h = NULL;
    r = t->core->get(&h, name, t, &t->calls);
    TALK("OMX_GetHandle(%s): 0x%x", name, (unsigned)r);
    if (r || !h) FAIL(hevc ? "the H.265 encoder cannot be had" : "the H.264 encoder cannot be had");
    t->comp = h;
    t->state = OMX_ST_LOADED;
    const omx_comp_t *o = t->comp;
    TALK("component: %u bytes, version 0x%x (the standard's: %zu to its last function here)", o->size, o->version, sizeof *o);
    if (o->size < sizeof *o || o->size > 4096 || !o->command || !o->get || !o->set || !o->alloc || !o->free || !o->empty || !o->fill)
        FAIL("the H.264 encoder's interface is not the standard's");

    if (port_get(t, 0) || port_get(t, 1) || t->port[0].dir != 0 || t->port[1].dir != 1 || t->port[0].domain != 1 || t->port[1].domain != 1)
        FAIL("the H.264 encoder's ports are not as expected");
    omx_port_t *in = &t->port[0], *out = &t->port[1];
    /* The encoder's clock goes by the rate it is told: 60 a second 200 MHz and 9.9 ms a picture, 120 280 MHz and 6.1 ms (720p,
     * Goggles 3, 2026-12-30); 240 is refused. The file has its own times. A second input buffer keeps it busy while we copy */
    const uint32_t fast = c->rate_1000 >= 120000u ? c->rate_1000 : c->rate_1000 > 60000u ? 120000u : 2u * c->rate_1000;
    if (ports(t, c, fast, 1, why) < 0 && ports(t, c, fast, 0, why) < 0 && ports(t, c, c->rate_1000, 0, why) < 0) return -1;
    omx_bitrate_t b = { sizeof b, OMX_VERSION, 1, OMX_RATE_VARIABLE, out->v.bitrate };
    r = o->set(t->comp, OMX_IX_BITRATE, &b);                   /* the rate is in the port too: these two may be refused */
    TALK("bitrate set: 0x%x", (unsigned)r);
    if (!hevc) {
        omx_avc_t a;
        memset(&a, 0, sizeof a);
        a.size = sizeof a; a.version = OMX_VERSION; a.port = 1;
        if (o->get(t->comp, OMX_IX_AVC, &a) == 0) {
            TALK("AVC: profile 0x%x level 0x%x, P %u, B %u, references %u, CABAC %u", a.profile, a.level, a.p_frames, a.b_frames, a.refs, a.cabac);
            a.p_frames = c->gop > 1 ? (uint32_t)c->gop - 1u : 0u; a.b_frames = 0;
            r = o->set(t->comp, OMX_IX_AVC, &a);
            TALK("AVC set: 0x%x", (unsigned)r);
        }
    }
    if (port_get(t, 0) || port_get(t, 1)) FAIL("the H.264 encoder's ports are gone");
    if (in->v.w != (uint32_t)c->w || in->v.h != (uint32_t)c->h) FAIL("the H.264 encoder does not take this picture size");
    if (in->v.stride < c->w) in->v.stride = (c->w + 1023) & ~1023;
    if (in->v.slice < (uint32_t)c->h) in->v.slice = (uint32_t)c->h;
    if ((uint64_t)in->v.stride * in->v.slice * 3u / 2u > in->bytes) FAIL("the H.264 encoder's buffers are too small");
    if (!in->count || !out->count || in->count > BUFS || out->count > BUFS) FAIL("the H.264 encoder wants too many buffers");

    if (go(t, OMX_ST_IDLE) < 0) FAIL("the H.264 encoder does not begin");
    for (int p = 0; p < 2; p++) for (uint32_t i = 0; i < t->port[p].count; i++) {
        omx_buf_t *q = NULL;
        r = o->alloc(t->comp, &q, (uint32_t)p, t, t->port[p].bytes);
        if (r || !q) { TALK("buffer %u of port %d: 0x%x", i, p, (unsigned)r); FAIL("no memory for the H.264 encoder"); }
        t->buf[p][t->n[p]++] = q;
        if (!i) TALK("port %d's buffer: %u bytes header (the standard's: %zu), data %p, room %u, ours back %d", p, q->size, sizeof *q, (void *)q->data, q->room, q->app == t);
        if (q->app != t || !q->data || q->room < t->port[p].bytes) FAIL("the H.264 encoder's buffers are not the standard's");
        if (!p) t->free_in[t->n_free++] = q;
    }
    if (reached(t, OMX_ST_IDLE, WAIT_MS, 1) < 0) FAIL("the H.264 encoder does not begin");
    if (go(t, OMX_ST_EXECUTING) < 0 || reached(t, OMX_ST_EXECUTING, WAIT_MS, 1) < 0) FAIL("the H.264 encoder does not run");
    for (int i = 0; i < t->n[1]; i++) if (o->fill(t->comp, t->buf[1][i])) FAIL("the H.264 encoder takes no buffer");
    return 0;
}

/* DJI's component does not put the SPS/PPS (or HEVC VPS/SPS/PPS) into the stream: they come behind the first picture
 * as extra data, a chain of size, version, port, type, bytes and the bytes themselves, at a multiple of 4. */
static const uint8_t *extra_head(const omx_buf_t *b, int hevc, size_t *n) {
    size_t at = ((size_t)b->offset + b->filled + 3u) & ~(size_t)3;
    while (at + 20 <= b->room) {
        uint32_t x[5];
        memcpy(x, b->data + at, sizeof x);
        if (x[0] < 20 || x[0] > b->room - at || x[4] > x[0] - 20 || !x[3]) return NULL;       /* type 0 ends it */
        const uint8_t *p = b->data + at + 20;
        if (x[4] > 5 && !p[0] && !p[1] && !p[2] && p[3] == 1) {
            const int nal = hevc ? ((p[4] >> 1) & 63) : (p[4] & 31);
            if (hevc ? (nal == 32 || nal == 33) : (nal == 7)) { *n = x[4]; return p; }
        }
        at += ((size_t)x[0] + 3u) & ~(size_t)3;
    }
    return NULL;
}

static int hevc_has_vcl(const uint8_t *p, size_t n) {
    for (size_t i = 0; i + 4 < n; i++) {
        if (!p[i] && !p[i + 1] && p[i + 2] == 1) {
            const int nal = (p[i + 3] >> 1) & 63;
            if (nal <= 21) return 1; /* VCL slice (TRAIL/TSA/STSA/RADL/RASL/BLA/IDR/CRA) */
        }
    }
    return 0;
}

static int out(omx_t *t, const uint8_t *p, size_t n) {
    const uint64_t t0 = us_now();
    const int r = t->c.out(t->c.user, p, n);
    t->us_out += us_now() - t0;
    return r;
}

/* One full buffer of the component's to the file; b is ours alone meanwhile. Its memory is most likely not cached: whoever
 * looks for start codes there waits for every byte. So it is copied once, given back, and only the copy is looked at */
static int take(omx_t *t, omx_buf_t *b, const char **why) {
    const size_t n = b->filled;
    const uint32_t flags = b->flags;
    if ((uint64_t)b->offset + b->filled > b->room) FAIL("the encoder gave more than it has room for");
    if (flags & OMX_FLAG_EOS) t->eos = 1;
    if (t->given <= 2) TALK("out: %zu bytes, flags 0x%x, at %lld us", n, flags, (long long)b->t_us);
    const uint64_t t0 = us_now();
    uint8_t head[2 * MOV_PS_MAX + 64];
    size_t head_n = 0;
    const uint8_t *h = flags & OMX_FLAG_EXTRA ? extra_head(b, t->hevc, &head_n) : NULL;
    if (h && head_n > sizeof head) FAIL("the encoder's SPS and PPS are too long");
    if (h) memcpy(head, h, head_n);
    if (flags & OMX_FLAG_ENDOFFRAME) t->marks_end = 1;
    const int piece = n && (t->acc_n || (t->marks_end && !(flags & (OMX_FLAG_ENDOFFRAME | OMX_FLAG_CONFIG))));
    if (t->acc_n + n > t->acc_room) {
        const size_t room = 2 * (t->acc_n + n);
        uint8_t *q = room > 16u << 20 ? NULL : realloc(t->acc, room);
        if (!q) FAIL("no memory");
        t->acc = q; t->acc_room = room;
    }
    if (n) memcpy(t->acc + t->acc_n, b->data + b->offset, n);
    t->acc_n += n; t->out_bytes += n;
    b->filled = 0; b->offset = 0; b->flags = 0;
    t->us_copy += us_now() - t0;
    if (!t->eos && t->comp->fill(t->comp, b)) FAIL("the encoder takes no buffer");
    if (h && out(t, head, head_n) < 0) FAIL("the file");
    if (n && (!piece || (flags & (OMX_FLAG_ENDOFFRAME | OMX_FLAG_EOS)))) {      /* whole */
        const size_t all = t->acc_n;
        t->acc_n = 0;
        if (t->hevc ? hevc_has_vcl(t->acc, all) : (mov_avc_key(t->acc, all) >= 0)) t->came++;
        if (out(t, t->acc, all) < 0) FAIL("the file");
    }
    return 0;
}

/* Everything that came; until want() holds or nothing happened for WAIT_MS */
enum { WANT_NOTHING, WANT_INPUT, WANT_ALL };
static int pump(omx_t *t, int want, const char **why) {
    for (;;) {
        const struct timespec end = until(WAIT_MS);
        int r = 0;
        omx_buf_t *b = NULL;
        pthread_mutex_lock(&t->mu);
        for (;;) {
            if (t->n_full) { b = t->full[0]; memmove(t->full, t->full + 1, (size_t)--t->n_full * sizeof *t->full); break; }
            if (t->error || r || want == WANT_NOTHING || (want == WANT_INPUT && t->n_free) || (want == WANT_ALL && (t->came >= t->given || t->eos))) break;
            r = pthread_cond_timedwait(&t->cv, &t->mu, &end);
        }
        const int32_t bad = t->error;
        pthread_mutex_unlock(&t->mu);
        if (b) { if (take(t, b, why) < 0) return -1; continue; }
        if (bad) { fprintf(stderr, "venc: H.264 encoder: 0x%x\n", (unsigned)bad); FAIL("the H.264 encoder reported an error"); }
        if (r) FAIL("the H.264 encoder does not answer");
        return 0;
    }
}

static int picture(void *e, const uint8_t *y, const uint8_t *uv, int stride, const char **why) {
    omx_t *t = e;
    const uint64_t t0 = us_now(), took = t->us_copy + t->us_out;
    if (pump(t, WANT_INPUT, why) < 0) return -1;
    const uint64_t t1 = us_now();
    t->us_wait += t1 - t0 - (t->us_copy + t->us_out - took);   /* without what it did meanwhile */
    pthread_mutex_lock(&t->mu);
    omx_buf_t *b = t->free_in[--t->n_free];
    pthread_mutex_unlock(&t->mu);
    const size_t s = (size_t)t->port[0].v.stride, slice = t->port[0].v.slice;
    for (int l = 0; l < t->c.h; l++) memcpy(b->data + (size_t)l * s, y + (size_t)l * (size_t)stride, (size_t)t->c.w);
    for (int l = 0; l < t->c.h / 2; l++) memcpy(b->data + (slice + (size_t)l) * s, uv + (size_t)l * (size_t)stride, (size_t)t->c.w);
    b->offset = 0; b->filled = (uint32_t)(s * slice * 3u / 2u); b->flags = OMX_FLAG_ENDOFFRAME;
    b->t_us = (int64_t)(t->given * 1e9 / t->told_1000);
    const uint64_t t2 = us_now();
    t->us_in += t2 - t1;
    pthread_mutex_lock(&t->mu);
    t->sent[t->n_sent++ % BUFS] = t2;
    pthread_mutex_unlock(&t->mu);
    if (t->comp->empty(t->comp, b)) FAIL("the H.264 encoder takes no picture");
    t->us_empty += us_now() - t2;
    t->given++;
    return pump(t, WANT_NOTHING, why);
}

static int finish(void *e, const char **why) {
    omx_t *t = e;
    if (pump(t, WANT_INPUT, why) < 0) return -1;
    pthread_mutex_lock(&t->mu);
    omx_buf_t *b = t->free_in[--t->n_free];
    pthread_mutex_unlock(&t->mu);
    b->offset = b->filled = 0; b->flags = OMX_FLAG_EOS;
    b->t_us = (int64_t)(t->given * 1e9 / t->told_1000);
    if (t->comp->empty(t->comp, b)) FAIL("the H.264 encoder takes no end");
    if (pump(t, WANT_ALL, why) < 0) return -1;
    TALK("%u pictures in, %u out", t->given, t->came);
    if (t->came != t->given) FAIL("the H.264 encoder left pictures out");
    return 0;
#undef FAIL
}

static int begin_avc(void **e, const venc_cfg_t *c, const char **why) { return begin_codec(e, c, 0, why); }
static int begin_hevc(void **e, const venc_cfg_t *c, const char **why) { return begin_codec(e, c, 1, why); }

const venc_ops_t venc_omx      = { "h264", MOV_AVC, 1, begin_avc,  picture, finish, shut };
const venc_ops_t venc_omx_hevc = { "h265", MOV_HEVC, 1, begin_hevc, picture, finish, shut };
