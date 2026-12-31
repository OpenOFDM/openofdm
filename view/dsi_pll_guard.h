// SPDX-License-Identifier: AGPL-3.0-or-later
/*
 * dsi_pll_guard.h — VBLANK-gated media0_pll writes, steady-state deadband/rate-limit,
 * and read-only /proc/interrupts DSI error IRQ counter (for panel_fn, never rx thread).
 *
 * Root cause (#264/#267): Normal/Long Range (`direct=0, vfp_snap=0`) wrote `media0_pll r[2]`
 * after an unsynchronized `usleep()` (~90% mid-active-line), crossing the 21-bit fractional
 * carry `0xE00000 <-> 0xDFFFFF` mid-frame and triggering `DSI_INT_ST1 0x80000`
 * (`DPI_BUFF_PLD_UNDER`) on `dsi_host0_dsi_irq`, shifting active pixels + wrapping RGB.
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
#define DSI_IRQ_NAME             "dsi_host0_dsi_irq"
#define DSI_INTERRUPTS_PATH      "/proc/interrupts"

typedef struct {
    int      valid;
    double   last_ppm;
    uint64_t last_us;
    uint64_t writes;
    uint64_t skips;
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
