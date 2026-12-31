/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * s2_rxlog.h: the receiver's state in the stream itself ("Extra reception log").
 *
 * Every symbol packet has a word that nothing uses (s2_ofdm_sym_pkt.reserved, 0). The 32 of a chunk together carry this
 * block: word i in packet i. The host knows it by its id and its sum; an image without it sends zeros. The block is
 * filled when the chunk's first bank is worked on, so it tells what was set when the chunk's symbols came in.
 * Counters run on from the start of the stream: a chunk that gets lost takes nothing with it but its maxima.
 *
 * The layout is for both sides, the rest for the AP image built with -DS2_RXLOG=1 (build_ap_ofdm.py --target ap-log).
 * Without it every S2_RXLOG_* is nothing and the image is the same byte for byte.
 */
#ifndef S2_RXLOG_H
#define S2_RXLOG_H

#include <stdint.h>

#define S2_RXLOG_WORDS    32u
#define S2_RXLOG_MAGIC    0x584cu       /* "XL" */
#define S2_RXLOG_VERSION  1u            /* another one: words have changed their meaning; a spare word put to use is none */
#define S2_RXLOG_ID       ((S2_RXLOG_MAGIC << 16) | (S2_RXLOG_VERSION << 8) | S2_RXLOG_WORDS)

#define S2_RXLOG_FOLLOW_ASKED (1u << 0) /* the stream was started with weights that follow */
#define S2_RXLOG_FOLLOW       (1u << 1) /* and they do: the guard has not taken them back */
#define S2_RXLOG_GUARD        (1u << 2) /* the guard's last window was bad: one more and it acts */
#define S2_RXLOG_WEIGHTS      (1u << 3) /* there are weights */
#define S2_RXLOG_LOCKED       (1u << 4)
#define S2_RXLOG_CP           (1u << 5) /* the CP makes the weights */
#define S2_RXLOG_TRACK_SHIFT  8u        /* 4 bits: S2_DEMOD_TRACK_* now */

/* The parts of the streaming loop the stall words time (words 26..30) */
#define S2_RXLOG_ST_WAIT  0u            /* waiting for the bank's samples (and the host's control poll meanwhile) */
#define S2_RXLOG_ST_AP    1u            /* DSP kicked, the AP's work on the bank before */
#define S2_RXLOG_ST_DSP   2u            /* waiting for the DSP, the first gather */
#define S2_RXLOG_ST_USB   3u            /* handing a finished chunk to USB, with its wait */
#define S2_RXLOG_ST_POST  4u            /* the rest: the end of the chunk (tracking, gain, CP), the next slip */
#define S2_RXLOG_ST_N     5u
#define S2_RXLOG_LATE_US  300u

struct s2_rxlog {
    uint32_t id;                /*  0 */
    uint32_t chunk;             /*  1 */
    uint32_t sym;               /*  2: sym_idx of the chunk's first symbol */
    int8_t   gain_db[4];        /*  3: per antenna, as the next three */
    uint16_t rms[4];            /*  4 */
    uint16_t peak[4];           /*  6 */
    uint8_t  share[4];          /*  8: of the combination, 255 = all */
    uint16_t coh_q10;           /*  9: coherence of the cyclic prefix, 0..1024; measured every 4th chunk */
    uint8_t  clip_mask;
    uint8_t  fe_state;          /*     1 acquiring, 2 tracking */
    uint32_t gain_steps;        /* 10 */
    uint32_t lna_steps;         /* 11: of all antennas together */
    uint32_t time_steps;        /* 12: the window moved */
    int32_t  time_sum;          /* 13: by so many samples in all */
    uint32_t time_sym;          /* 14: sym_idx from which the last move counts */
    int32_t  nco_hz;            /* 15: carrier offset, as followed */
    int16_t  cfo_hz;            /* 16: what was left of it */
    uint16_t age_max;           /*     the oldest the weights got since the last chunk, symbols since they were taken */
    uint32_t builds;            /* 17: weights taken from the CP */
    uint32_t build_us;          /* 18: the time they took the CP, all together */
    uint16_t build_max_us;      /* 19: the longest since the last chunk */
    uint16_t bad_streak;
    uint32_t overruns;          /* 20 */
    uint16_t restarts;          /* 21 */
    uint16_t skips;
    uint32_t flags;             /* 22: S2_RXLOG_* */
    uint32_t proc_us;           /* 23: time spent on chunks, all together: whole, AP, DSP */
    uint32_t ap_us;             /* 24 */
    uint32_t dsp_us;            /* 25 */
    uint16_t lag_max_us;        /* 26: since the last block: the most a bank started behind the ring's write pointer, beyond its own batch */
    uint16_t iter_max_us;       /*     the longest the loop was busy (not waiting for samples) between two bank starts */
    uint16_t late;              /* 27: banks started more than S2_RXLOG_LATE_US behind, from the start of the stream */
    uint16_t gather_max_us;     /*     the longest table gather (after a relock, in the DSP part) */
    uint16_t ap_max_us;         /* 28: the longest single stretch of each part of the loop since the last block (S2_RXLOG_ST_*) */
    uint16_t dsp_max_us;
    uint16_t usb_max_us;        /* 29 */
    uint16_t post_max_us;
    uint16_t ctl_max_us;        /* 30: the longest single poll of USB (s2_dwc3_poll) or of the host's control */
    uint8_t  cause;             /*     S2_RXLOG_ST_* busiest between the two bank starts before lag_max_us */
    uint8_t  late_n;            /*     banks late since the last block, at most 255 */
    uint32_t sum;               /* 31: s2_rxlog_sum() */
};
_Static_assert(sizeof(struct s2_rxlog) == 4u * S2_RXLOG_WORDS, "s2_rxlog size");

/* Over the order as well: packets of two chunks must not pass for one block */
static inline uint32_t s2_rxlog_sum(const uint32_t w[S2_RXLOG_WORDS])
{
    uint32_t s = 0u;
    for (uint32_t i = 0u; i < S2_RXLOG_WORDS - 1u; i++) s = s * 31u + w[i];
    return s;
}

#ifdef S2_RXLOG
/* ---- AP only; included after the state it tells about ---- */
static union { struct s2_rxlog b; uint32_t w[S2_RXLOG_WORDS]; } g_rxlog;
/* What the packets carry: a copy made when the block is complete. Weight builds and window moves count on in g_rxlog
 * while the chunk's banks are sent; written from g_rxlog itself, the words no longer matched their sum. */
static uint32_t g_rxlog_out[S2_RXLOG_WORDS];
static uint32_t g_rxlog_w_sym;          /* sym_in when the weights were taken */
static uint32_t g_rxlog_age, g_rxlog_build_max;
static uint32_t g_rxlog_word_off;       /* 0, 8, 16, 24 across 4x 8-sym micro-chunks (always 0 on 32-sym chunks) */

/* Stalls: each part's time since the last bank start, the maxima since the last block, in CM7 cycles (416 MHz) */
static uint32_t g_st_last, g_st_cur[S2_RXLOG_ST_N], g_st_max[S2_RXLOG_ST_N];
static uint32_t g_st_lag_max, g_st_iter_max, g_st_ctl_max, g_st_ctl_t0, g_st_cause, g_st_late_n, g_st_gather_max, g_st_g0;

static inline void s2_rxlog_reset(void)
{
    for (uint32_t i = 0u; i < S2_RXLOG_WORDS; i++) g_rxlog.w[i] = g_rxlog_out[i] = 0u;
    g_rxlog_w_sym = g_rxlog_age = g_rxlog_build_max = g_rxlog_word_off = 0u;
    for (uint32_t i = 0u; i < S2_RXLOG_ST_N; i++) g_st_cur[i] = g_st_max[i] = 0u;
    g_st_last = g_st_lag_max = g_st_iter_max = g_st_ctl_max = g_st_cause = g_st_late_n = g_st_gather_max = 0u;
}

static inline uint16_t s2_rxlog_us16(uint32_t cyc) { const uint32_t us = cyc / 416u; return (uint16_t)(us > 65535u ? 65535u : us); }

/* The part that ends now */
static inline void s2_rxlog_mark(uint32_t site)
{
    const uint32_t now = cm7_cycles();
    if (g_st_last) {
        const uint32_t d = now - g_st_last;
        g_st_cur[site] += d;
        if (d > g_st_max[site]) g_st_max[site] = d;
    }
    g_st_last = now;
}

/* A bank starts with `lag` samples written that it has not read, `batch` of them its own (27 per us) */
static inline void s2_rxlog_lag(uint32_t lag, uint32_t batch)
{
    const uint32_t behind_us = lag > batch ? (lag - batch) / 27u : 0u;
    uint32_t busy = 0u, top = S2_RXLOG_ST_AP;
    for (uint32_t i = 1u; i < S2_RXLOG_ST_N; i++) {
        busy += g_st_cur[i];
        if (g_st_cur[i] > g_st_cur[top]) top = i;
    }
    if (busy > g_st_iter_max) g_st_iter_max = busy;
    if (behind_us > g_st_lag_max) { g_st_lag_max = behind_us; g_st_cause = top; }
    if (behind_us > S2_RXLOG_LATE_US) { g_rxlog.b.late++; if (g_st_late_n < 255u) g_st_late_n++; }
    for (uint32_t i = 0u; i < S2_RXLOG_ST_N; i++) g_st_cur[i] = 0u;
}

static inline void s2_rxlog_gather(int end)
{
    if (!end) { g_st_g0 = cm7_cycles(); return; }
    const uint32_t d = cm7_cycles() - g_st_g0;
    if (d > g_st_gather_max) g_st_gather_max = d;
}

static inline void s2_rxlog_ctl(int end)
{
    if (!end) { g_st_ctl_t0 = cm7_cycles(); return; }
    const uint32_t d = cm7_cycles() - g_st_ctl_t0;
    if (d > g_st_ctl_max) g_st_ctl_max = d;
}

static inline void s2_rxlog_stall_take(struct s2_rxlog *b)
{
    b->lag_max_us  = (uint16_t)(g_st_lag_max > 65535u ? 65535u : g_st_lag_max);
    b->iter_max_us = s2_rxlog_us16(g_st_iter_max);
    b->ap_max_us   = s2_rxlog_us16(g_st_max[S2_RXLOG_ST_AP]);
    b->dsp_max_us  = s2_rxlog_us16(g_st_max[S2_RXLOG_ST_DSP]);
    b->usb_max_us  = s2_rxlog_us16(g_st_max[S2_RXLOG_ST_USB]);
    b->post_max_us = s2_rxlog_us16(g_st_max[S2_RXLOG_ST_POST]);
    b->ctl_max_us  = s2_rxlog_us16(g_st_ctl_max);
    b->gather_max_us = s2_rxlog_us16(g_st_gather_max);
    b->cause       = (uint8_t)g_st_cause;
    b->late_n      = (uint8_t)g_st_late_n;
    for (uint32_t i = 0u; i < S2_RXLOG_ST_N; i++) g_st_max[i] = 0u;
    g_st_lag_max = g_st_iter_max = g_st_ctl_max = g_st_cause = g_st_late_n = g_st_gather_max = 0u;
}

/* sym_in starts again at 0 with every restart */
static inline void s2_rxlog_aged(uint32_t sym_in)
{
    if (sym_in < g_rxlog_w_sym) g_rxlog_w_sym = 0u;
    const uint32_t age = sym_in - g_rxlog_w_sym;
    if (age > g_rxlog_age) g_rxlog_age = age;
}

static inline void s2_rxlog_built(uint32_t sym_in, uint32_t cyc)
{
    const uint32_t us = cyc / 624u;
    s2_rxlog_aged(sym_in);
    g_rxlog_w_sym = sym_in;
    g_rxlog.b.builds++;
    g_rxlog.b.build_us += us;
    if (us > g_rxlog_build_max) g_rxlog_build_max = us;
}

static inline void s2_rxlog_moved(int32_t d, uint32_t sym)
{
    g_rxlog.b.time_steps++;
    g_rxlog.b.time_sum += d;
    g_rxlog.b.time_sym  = sym;
}

static __attribute__((noinline)) void s2_rxlog_take(const struct s2_ofdm_demod *d, const struct s2_auto_fe *fe, uint32_t k,
                                                    uint32_t idx_off, uint32_t asked, uint32_t track, uint32_t guard,
                                                    uint32_t cp_on, uint32_t share_q8, uint32_t overruns, uint32_t restarts,
                                                    uint32_t skips, uint32_t proc_us, uint32_t ap_us, uint32_t dsp_us)
{
    struct s2_rxlog *b = &g_rxlog.b;
    b->id    = S2_RXLOG_ID;
    b->chunk = k;
    b->sym   = d->sym_in + idx_off;
    if (fe) {
        const struct s2_agc_ch *ch[4] = { &fe->agc_a0, &fe->agc_a1, &fe->agc_a2, &fe->agc_a3 };
        const uint32_t rms[4] = { fe->rms_a0, fe->rms_a1, fe->rms_a2, fe->rms_a3 };
        const uint32_t pk[4]  = { fe->peak_a0, fe->peak_a1, fe->peak_a2, fe->peak_a3 };
        uint32_t lna = 0u;
        for (uint32_t a = 0u; a < 4u; a++) {
            b->gain_db[a] = (int8_t)ch[a]->gain_db;
            b->rms[a]     = (uint16_t)rms[a];
            b->peak[a]    = (uint16_t)pk[a];
            lna          += ch[a]->lna_switches;
        }
        b->coh_q10    = (uint16_t)fe->cp_coh_q10;
        b->clip_mask  = (uint8_t)fe->clip_mask;
        b->fe_state   = (uint8_t)fe->state;
        b->gain_steps = fe->agc_updates;
        b->lna_steps  = lna;
        b->nco_hz     = fe->nco_hz;
        b->cfo_hz     = (int16_t)fe->cfo_resid_hz;
    }
    g_rxlog.w[8] = share_q8;
    s2_rxlog_aged(d->sym_in);
    b->age_max      = (uint16_t)((g_rxlog_age > 65535u) ? 65535u : g_rxlog_age);
    b->build_max_us = (uint16_t)((g_rxlog_build_max > 65535u) ? 65535u : g_rxlog_build_max);
    g_rxlog_age = g_rxlog_build_max = 0u;
    b->bad_streak = (uint16_t)((d->bad_streak > 65535u) ? 65535u : d->bad_streak);
    b->overruns   = overruns;
    b->restarts   = (uint16_t)restarts;
    b->skips      = (uint16_t)skips;
    b->flags      = ((asked & S2_DEMOD_TRACK_FOLLOW) ? S2_RXLOG_FOLLOW_ASKED : 0u) |
                    ((track & S2_DEMOD_TRACK_FOLLOW) ? S2_RXLOG_FOLLOW : 0u) | (guard ? S2_RXLOG_GUARD : 0u) |
                    (d->weights_valid ? S2_RXLOG_WEIGHTS : 0u) | (d->locked ? S2_RXLOG_LOCKED : 0u) |
                    (cp_on ? S2_RXLOG_CP : 0u) | ((track & 15u) << S2_RXLOG_TRACK_SHIFT);
    b->proc_us = proc_us;
    b->ap_us   = ap_us;
    b->dsp_us  = dsp_us;
    s2_rxlog_stall_take(b);
    b->sum     = s2_rxlog_sum(g_rxlog.w);
    for (uint32_t i = 0u; i < S2_RXLOG_WORDS; i++) g_rxlog_out[i] = g_rxlog.w[i];
}

/* The packets of a stream lie in buffers of 8 or 32, each on a DEM_TX_SLOT boundary: the address + sub-chunk offset tells the word */
/* `stride`: the TX slots' spacing, the place of the first packet in its chunk is its offset in the slot (0x1000 with 4-sym
 * ultra chunks, where `& 0x3fff` would add the slot's number times 8.5) */
static inline void s2_rxlog_put(const uint32_t *pkt_axi, uint32_t n, uint32_t stride)
{
    const uint32_t m = stride ? stride : 0x4000u;
    uint32_t i = g_rxlog_word_off + (((pkt_axi[0] & 0xfffffu) % m) / (uint32_t)sizeof(struct s2_ofdm_sym_pkt));
    for (uint32_t f = 0u; f < n; f++, i++)
        ((struct s2_ofdm_sym_pkt *)(uintptr_t)pkt_axi[f])->reserved = g_rxlog_out[i & (S2_RXLOG_WORDS - 1u)];
}
#define S2_RXLOG_RESET()          s2_rxlog_reset()
#define S2_RXLOG_SET_OFF(off)     (g_rxlog_word_off = (off))
#define S2_RXLOG_BUILT(sym, cyc)  s2_rxlog_built(sym, cyc)
#define S2_RXLOG_MOVED(d, sym)    s2_rxlog_moved(d, sym)
#define S2_RXLOG_TAKE(...)        s2_rxlog_take(__VA_ARGS__)
#define S2_RXLOG_PUT(axi, n)      s2_rxlog_put(axi, n, g_dem_slot_stride)
#define S2_RXLOG_MARK(site)       s2_rxlog_mark(site)
#define S2_RXLOG_LAG(lag, batch)  s2_rxlog_lag(lag, batch)
#define S2_RXLOG_CTL(end)         s2_rxlog_ctl(end)
#define S2_RXLOG_GATHER(end)      s2_rxlog_gather(end)
#else
#define S2_RXLOG_RESET()          ((void)0)
#define S2_RXLOG_SET_OFF(off)     ((void)(off))
#define S2_RXLOG_BUILT(sym, cyc)  ((void)0)
#define S2_RXLOG_MOVED(d, sym)    ((void)0)
#define S2_RXLOG_TAKE(...)        ((void)0)
#define S2_RXLOG_PUT(axi, n)      ((void)0)
#define S2_RXLOG_MARK(site)       ((void)0)
#define S2_RXLOG_LAG(lag, batch)  ((void)0)
#define S2_RXLOG_CTL(end)         ((void)0)
#define S2_RXLOG_GATHER(end)      ((void)0)
#endif

#endif /* S2_RXLOG_H */
