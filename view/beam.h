/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* When the panel takes the next picture, from the times it let go of the ones before; and whether a picture that is
 * still being written can go to it already. */
#ifndef OFDM_BEAM_H
#define OFDM_BEAM_H
#include <math.h>
#include <stdint.h>
#ifndef TG_PANEL_FIXED
#include "../gen/tg_open_ofdm_contract.h"
#endif

#define BEAM_LINES   1080
#define BEAM_PIXELS  (TG_PANEL_KHZ / 1000.0) /* pixels per us */
#if TG_PANEL_FIXED
/* The N3 stays in DJI's 60 Hz mode. Budget to the start of the last 16-line band.
 * The latch and writer allowances below are estimates pending bench measurements. */
#define BEAM_ROW     (TG_PANEL_H / BEAM_PIXELS)
#define BEAM_PERIOD  (TG_PANEL_V * BEAM_ROW)
#define BEAM_LAST    ((TG_PANEL_BLANK + BEAM_LINES - 16) * BEAM_ROW)
#else
#define BEAM_ROW     8.986
#define BEAM_PERIOD  10000.0    /* us, the G3's native 100 Hz */
#define BEAM_LAST    9500       /* from the sync until the panel reads the last band of rows */
#endif
#define BEAM_LATCH   1500       /* handed over later than this before the sync, it waits for the next one (seen: 1.2 ms) */
#define BEAM_MARGIN  1500       /* for a writer that is held up; every us of it is latency. With 2500 one picture in 370 was late */
#define BEAM_STEADY  20
#define BEAM_OLD     200000.0   /* us without a reliable refresh */

/* at: a sync, us; own: the refresh we gave the panel (genlock.h), 0: native */
typedef struct { double at, period, own; int steady; } beam_t;

static inline double beam_nominal(const beam_t *b) { return b->own > 0.0 ? b->own : BEAM_PERIOD; }
/* From the sync until the panel reads the last band; a slower panel of `row` us a line takes longer */
static inline double beam_last(double row) { return row > 0.0 ? BEAM_LAST / BEAM_ROW * row : BEAM_LAST; }

/* t: when a picture was let go of, which is at a sync or shortly after */
static inline void beam_seen(beam_t *b, uint64_t t) {
    const double d = (double)t - b->at;
    if (b->period < 1.0 || (TG_PANEL_FIXED && d >= BEAM_OLD)) {
        b->period = beam_nominal(b); b->at = (double)t; b->steady = 0;
        return;
    }
    if (d < 0.5 * b->period) return;
    const double n = (double)(int64_t)(d / b->period + 0.5), err = d - n * b->period;
    if (n > 200.0 || err > 1500.0 || err < -1500.0) {
        if (b->steady > 0 && n <= 200.0) { b->steady -= 5; return; }      /* one late message; several: start again */
        b->at = (double)t; b->period = beam_nominal(b); b->steady = 0;
        return;
    }
    const double k = err < 0.0 ? 0.3 : 0.05;       /* messages come late, never early: lean to the earliest */
    b->at += n * b->period + k * err;
    b->period += (err < 0.0 ? 0.02 : 0.02 * 0.05 / 0.3) * err / n;
    const double T = beam_nominal(b);
    if (b->period < 0.99 * T) b->period = 0.99 * T;
    if (b->period > 1.01 * T) b->period = 1.01 * T;
    if (b->steady < 1000) b->steady++;
}

/* The panel may run at another refresh than the one it was given (seen: while DJI's recorder runs it keeps its 100 Hz). So
 * the one it had before is followed too, and once that fits it holds. Only pictures in a row count: those a quarter of a
 * second apart fit both. 1: changed over */
#define BEAM_OTHER 40
#define BEAM_GAP   45000
typedef struct { beam_t b; uint64_t last; int votes; } beam_other_t;
static inline int beam_swap(beam_t *b, beam_other_t *o) {
    const double own = b->own;
    *b = o->b;
    *o = (beam_other_t){ .b = { .own = own } };
    return 1;
}
static inline int beam_both(beam_t *b, beam_other_t *o, uint64_t t) {
    beam_seen(b, t);
    if (beam_nominal(b) == beam_nominal(&o->b)) return 0;
    if (t - o->last > BEAM_GAP) o->b.steady = 0, o->b.period = 0.0;
    o->last = t;
    beam_seen(&o->b, t);
    return o->b.steady >= BEAM_OTHER ? beam_swap(b, o) : 0;
}
/* How far from a refresh a sync may be to count for it: half way to the other one, at most 2.5 ms (90 and 100 Hz are only
 * 1.1 ms apart, 60 and 100 Hz 6.7 ms) */
static inline double beam_apart(double a, double b) { const double h = 0.5 * fabs(a - b); return h < 2500.0 ? h : 2500.0; }
/* The same from two syncs in a row, `d` us apart, the second at t */
static inline int beam_vote(beam_t *b, beam_other_t *o, uint64_t t, double d) {
    const double e = fabs(d - beam_nominal(b)), x = fabs(d - beam_nominal(&o->b)), w = beam_apart(beam_nominal(b), beam_nominal(&o->b));
    o->votes = x < w && e > w ? o->votes + 1 : 0;
    if (o->votes < BEAM_STEADY / 2) return 0;
    o->b.period = 0.0;
    beam_seen(&o->b, t);
    return beam_swap(b, o);
}
/* The refresh that syncs in a row show, against the one wanted: did the panel take it? `was`: the one before */
#define BEAM_ALIKE 500.0          /* us: refreshes this near cannot be told apart by syncs */
static inline int beam_took(const double *t, int n, double T, double was) {
    int old = 0;
    if (fabs(T - was) < BEAM_ALIKE) return 1;                  /* cannot be told (90 against 100 Hz can: 1.1 ms) */
    for (int i = 1; i < n; i++) old += fabs(t[i] - t[i - 1] - was) < fabs(t[i] - t[i - 1] - T);
    return 2 * old < n - 1;
}

static inline int beam_ready(const beam_t *b, uint64_t now) {
    return b->steady >= BEAM_STEADY && b->period > 0.0 && (!TG_PANEL_FIXED || (double)now - b->at < BEAM_OLD);
}

/* The first sync at least `ahead` us after now; 0: not known */
static inline uint64_t beam_sync(const beam_t *b, uint64_t now, int ahead) {
    if (!beam_ready(b, now)) return 0;
    const double d = (double)now + ahead - b->at;
    if (d > 2e6) return 0;
    const double n = d <= 0.0 ? 0.0 : (double)((int64_t)(d / b->period) + 1);
    return (uint64_t)(b->at + n * b->period);
}

/* The sync at which a picture handed over at `now` goes on the panel; 0: not known */
static inline uint64_t beam_next(const beam_t *b, uint64_t now) { return beam_sync(b, now, BEAM_LATCH); }

/* Hand it over now, with its last row written at about `end`? Just before a sync it may or may not be taken yet: it has
 * to be in time for that one too. */
static inline int beam_go(const beam_t *b, uint64_t now, uint64_t end) {
    const uint64_t v = beam_sync(b, now, 0);
    return v && end + BEAM_MARGIN <= v + BEAM_LAST;
}

/* A picture that is smaller than the panel and in its middle, one line to one (Picture: Native): `top` black lines above it, as
 * screen.c puts the plane, and as many below. The panel is through with it that much sooner. */
static inline int beam_top(int h) { return h < BEAM_LINES ? ((BEAM_LINES - h) / 2) & ~1 : 0; }
static inline double beam_last_of(double row, int h) {
    return beam_last(row) - (BEAM_LINES - h - beam_top(h)) * (row > 0.0 ? row : BEAM_ROW);
}
/* beam_go() with that instead of BEAM_LAST */
static inline int beam_go_by(const beam_t *b, uint64_t now, uint64_t end, double last) {
    const uint64_t v = beam_sync(b, now, 0);
    return v && (double)end + BEAM_MARGIN <= (double)v + last;
}
#endif /* OFDM_BEAM_H */
