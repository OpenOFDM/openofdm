// SPDX-License-Identifier: AGPL-3.0-or-later
/*
 * dsi_pll_guard.h — VBLANK-gated media0_pll writes, steady-state deadband/rate-limit,
 * and read-only /proc/interrupts DSI error IRQ counter (for panel_fn, never rx thread).
 *
 * Suspected cause (#264/#267, pending live A-B): Normal/Long Range (`direct=0, vfp_snap=0`) wrote
 * `media0_pll r[2]` after an unsynchronized `usleep()` (~90% mid-active-line), crossing the 21-bit
 * fractional carry `0xE00000 <-> 0xDFFFFF` mid-frame and suspected of triggering
 * `DSI_INT_ST1 0x80000` (`DPI_BUFF_PLD_UNDER`) on `dsi_host0_dsi_irq`.
 */
#ifndef OFDM_DSI_PLL_GUARD_H
#define OFDM_DSI_PLL_GUARD_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "beam.h"

#define DSI_PLL_LOCKED_SLACK_US  80.0
#define DSI_PLL_DEADBAND_PPM     0.5
#define DSI_PLL_ZERO_BAND_PPM    0.25
#define DSI_PLL_RATE_LIMIT_US    100000ULL   /* <= 10 Hz once locked */
#define DSI_PLL_VBLANK_WINDOW_US 700.0       /* safely inside ~2.16 ms 60 Hz VBLANK after VSYNC */
#define DSI_PLL_VBLANK_LEAD_US   300.0       /* panel_fn (FIFO 7) wakes slightly ahead of on_pop() bm.at; still inside ~700 us VFP */
#define DSI_IRQ_NAME             "dsi_host0_dsi_irq"
#define DSI_INTERRUPTS_PATH      "/proc/interrupts"

typedef struct {
    int      valid;
    double   last_ppm;
    uint64_t last_us;
    uint64_t writes;
    uint64_t skips;
    uint64_t late;
} dsi_pll_guard_t;

static inline void dsi_pll_guard_reset(dsi_pll_guard_t *g) {
    g->valid = 0;
    g->last_ppm = 0.0;
    g->last_us = 0;
}

/* Decide whether to issue a media0_pll trim_set(ppm) write now.
 * - First write after open/reset always runs.
 * - With deadband_en=1 and locked=1 (|slack| < 80 us):
 *   * Suppresses 0-crossing chatter (|ppm| < 0.25 && |last_ppm| < 0.25)
 *   * Requires |ppm - last_ppm| >= 0.5 ppm
 *   * Enforces >= 100 ms spacing (<= 10 Hz)
 * - With vblank_en=1 (even when deadband_en=0): skips exact no-op writes (< 1e-4 ppm)
 *   so we never pay a redundant screen_vsync() when trim_set() would not touch r[2]. */
static inline int dsi_pll_guard_should_write(const dsi_pll_guard_t *g, double ppm,
                                             int deadband_en, int locked,
                                             uint64_t now_us, int vblank_en) {
    if (!g->valid) return 1;
    const double dp = fabs(ppm - g->last_ppm);
    if (deadband_en && locked) {
        if (fabs(ppm) < DSI_PLL_ZERO_BAND_PPM && fabs(g->last_ppm) < DSI_PLL_ZERO_BAND_PPM) return 0;
        if (dp < DSI_PLL_DEADBAND_PPM) return 0;
        if (now_us >= g->last_us && (now_us - g->last_us) < DSI_PLL_RATE_LIMIT_US) return 0;
        return 1;
    }
    if (vblank_en && dp < 1e-4) return 0;
    return 1;
}

/* Returns 1 if caller should wait for screen_vsync() before writing media0_pll r[2].
 * If bm.at is fresh and current phase is already within [0, 700 us) after VSYNC, we are
 * already inside VBLANK and can write immediately without waiting a full frame. */
static inline int dsi_pll_guard_need_vsync(int vblank_en, const beam_t *bm, uint64_t now_us) {
    if (!vblank_en) return 0;
    if (bm && bm->at > 0.0 && bm->own > 8000.0 && (double)now_us >= bm->at) {
        const double ph = fmod((double)now_us - bm->at, bm->own);
        if (ph >= 0.0 && ph < DSI_PLL_VBLANK_WINDOW_US) return 0;
    }
    return 1;
}

/* Re-check phase after screen_vsync() returns (#276(1)).
 * Returns:
 *   1 : confirmed inside VBLANK ([0, 700 us) after bm.at, or within 300 us before bm.at/wrap
 *       because FIFO-7 panel_fn wakes ahead of SCHED_OTHER on_pop(), still deep in ~700 us VFP)
 *   0 : confirmed outside VBLANK (spurious early wait_sync or late thread wake -> mid-picture)
 *  -1 : beam not calibrated yet (bm->at <= 0 or period <= 8000 us) -> cannot verify, allow write */
static inline int dsi_pll_guard_post_vsync_ok(const beam_t *bm, uint64_t now_us) {
    if (!bm || bm->at <= 0.0) return -1;
    const double T = (bm->period > 8000.0) ? bm->period : bm->own;
    if (T <= 8000.0) return -1;
    const double dt = (double)now_us - bm->at;
    if (dt < 0.0) return (dt > -DSI_PLL_VBLANK_LEAD_US) ? 1 : 0;
    const double ph = fmod(dt, T);
    if (ph < DSI_PLL_VBLANK_WINDOW_US) return 1;
    if (ph > T - DSI_PLL_VBLANK_LEAD_US) return 1;
    return 0;
}

typedef int (*dsi_pll_vsync_fn)(void *ctx);
typedef void (*dsi_pll_beam_fn)(void *ctx, beam_t *out);
typedef uint64_t (*dsi_pll_now_fn)(void *ctx);

/* Gate a media0_pll write on VBLANK when vblank_en=1 (#276(1)):
 *   - If already inside [0, 700 us) after VSYNC, returns 1 immediately (0 waits).
 *   - Otherwise waits for VSYNC and re-checks phase against fresh beam+now; retries at most once
 *     (max 2 waits total) if wait_sync returned early or thread woke late.
 *   - If still outside VBLANK (or wait_sync failed) after the retry, skips the write, increments
 *     g->late, and returns 0. */
static inline int dsi_pll_guard_wait_vblank(dsi_pll_guard_t *g, int vblank_en, const beam_t *bm,
                                            dsi_pll_vsync_fn wait_vsync, dsi_pll_beam_fn get_beam,
                                            dsi_pll_now_fn get_now, void *ctx) {
    if (!vblank_en) return 1;
    if (!dsi_pll_guard_need_vsync(1, bm, get_now(ctx))) return 1;
    beam_t cur = bm ? *bm : (beam_t){ 0 };
    for (int attempt = 0; attempt < 2; attempt++) {
        const int rc = wait_vsync(ctx);
        if (get_beam) get_beam(ctx, &cur);
        const uint64_t t = get_now(ctx);
        if (rc == 0 && dsi_pll_guard_post_vsync_ok(&cur, t) != 0) return 1;
    }
    if (g) g->late++;
    return 0;
}

static inline void dsi_pll_guard_note_write(dsi_pll_guard_t *g, double ppm, uint64_t now_us) {
    g->valid = 1;
    g->last_ppm = ppm;
    g->last_us = now_us;
    g->writes++;
}

static inline void dsi_pll_guard_note_skip(dsi_pll_guard_t *g) {
    g->skips++;
}

/* Parse /proc/interrupts (or custom path in tests) and sum all per-CPU counts for
 * `dsi_host0_dsi_irq`. Returns 1 if the line was found, 0 otherwise.
 * Call ONLY from panel_fn (low-priority display thread), NEVER from the rx thread. */
static inline int dsi_irq_count_read(const char *path, uint64_t *out) {
    if (!path || !out) return 0;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[512];
    int found = 0;
    uint64_t sum = 0;
    while (fgets(line, (int)sizeof line, f)) {
        if (!strstr(line, DSI_IRQ_NAME)) continue;
        const char *p = strchr(line, ':');
        if (!p) continue;
        p++;
        uint64_t row_sum = 0;
        int cols = 0;
        while (*p) {
            while (*p == ' ' || *p == '\t') p++;
            if (*p < '0' || *p > '9') break;
            uint64_t v = 0;
            while (*p >= '0' && *p <= '9') {
                v = v * 10u + (uint64_t)(*p - '0');
                p++;
            }
            if (*p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '\0') break;
            row_sum += v;
            cols++;
        }
        if (cols > 0) {
            sum += row_sum;
            found = 1;
        }
    }
    fclose(f);
    if (found) *out = sum;
    return found;
}

#endif /* OFDM_DSI_PLL_GUARD_H */
