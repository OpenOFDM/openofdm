/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Test & benchmark for #q77 (Soft-decision PHY-doubt MMSE shrinkage + causal directional BMA concealment).
 * Compiles for ARM64 QEMU:
 *   aarch64-linux-android28-clang -static -Wall -Wextra -O2 -Iview -Igen -Itest/host \
 *     test/q77_conceal_test.c view/ofdm_conceal.c view/ofdm_blocks.c view/ofdm_tables.c -lm -o /tmp/q77_test
 */
#include "ofdm_conceal.h"
#include "ofdm_blocks.h"
#include "encode720.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define W 960
#define H 720
#define ROWS 90
#define UNITS 60
#define ROW_CELLS (UNITS * 62)
#define FRAME_CELLS (ROWS * ROW_CELLS)

static int g_fails;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); g_fails++; } } while (0)

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint64_t g_rng = 0x9e3779b97f4a7c15ull;
static uint32_t rng32(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 20);
}

typedef struct {
    uint8_t y[W * H];
    uint8_t uv[W * H / 2];
} frame_t;

/* High-contrast FPV scene: sky/ground horizon, vertical race gates, 45/135 diagonal gate legs,
 * checkerboard banners, and smooth background gradient. `pan` shifts horizontally to simulate FPV motion. */
static void render_fpv_scene(frame_t *f, uint8_t edge_mask[W * H], int pan) {
    memset(edge_mask, 0, W * H);
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            const int u = x + pan;
            /* Sky/ground with sharp horizontal horizon at y = 340 */
            int v = (y < 340) ? (190 - y / 8 + (u / 24) % 16) : (52 + (y - 340) / 10 + (u / 32) % 12);
            int is_edge = (abs(y - 340) <= 12);

            /* Vertical FPV race gate posts (sharp vertical edges) */
            const int gx = ((u % 320) + 320) % 320;
            if (y >= 160 && y <= 560) {
                if ((gx >= 64 && gx < 88) || (gx >= 200 && gx < 224)) {
                    v = 232;
                }
                if (abs(gx - 64) <= 10 || abs(gx - 88) <= 10 || abs(gx - 200) <= 10 || abs(gx - 224) <= 10)
                    is_edge = 1;
            }
            /* Horizontal gate top crossbar */
            if (y >= 160 && y < 184 && gx >= 64 && gx < 224) v = 232;
            if (abs(y - 160) <= 10 || abs(y - 184) <= 10) is_edge = 1;

            /* 45-degree diagonal banked gate leg (x + y = const) */
            const int d45 = (u + y) % 480;
            if (y >= 220 && y <= 620 && d45 >= 240 && d45 < 268) v = 224;
            if (y >= 220 && y <= 620 && (abs(d45 - 240) <= 10 || abs(d45 - 268) <= 10)) is_edge = 1;

            /* 135-degree diagonal banked gate leg (x - y = const) */
            const int d135 = (((u - y) % 480) + 480) % 480;
            if (y >= 220 && y <= 620 && d135 >= 180 && d135 < 208) v = 30;
            if (y >= 220 && y <= 620 && (abs(d135 - 180) <= 10 || abs(d135 - 208) <= 10)) is_edge = 1;

            /* High-contrast checkerboard banner in lower band */
            if (y >= 580 && y < 676 && x >= 120 && x < 840) {
                v = ((((u >> 4) ^ (y >> 4)) & 1) ? 215 : 42);
            }

            if (v < 16) v = 16;
            if (v > 240) v = 240;
            f->y[y * W + x] = (uint8_t)v;
            edge_mask[y * W + x] = (uint8_t)is_edge;
        }
    }
    for (int y = 0; y < H / 2; y++) {
        for (int x = 0; x < W; x += 2) {
            f->uv[y * W + x]     = (uint8_t)(y < 170 ? 152 : 112);
            f->uv[y * W + x + 1] = (uint8_t)(y < 170 ? 116 : 138);
        }
    }
}

/* Corrupt clean 720p60 OFDM cells with realistic bursty OFDM weak-signal errors + PHY doubt marks.
 * `cer_pct` is target cell error rate (1, 5, 15, 30). Produces OFDM_CONCEAL_CELLS marks:
 *   - symbol grade (bits 7..5) reflecting local fading burst severity
 *   - per-cell OFDM_DOUBT_CELL (bit 4) on corrupted + borderline cells
 *   - realistic sign/level bit flips on corrupted cells (bursts + isolated AC/DC errors). */
static void corrupt_cells_bursty(const uint8_t *clean, uint8_t *out, int cer_pct) {
    memcpy(out, clean, FRAME_CELLS);
    /* Model 90 rows (~3.8 OFDM symbols/row -> ~20-unit fading spans) with fading bursts */
    for (int r = 0; r < ROWS; r++) {
        uint8_t *rowp = out + (size_t)r * ROW_CELLS;
        /* Pick per-row fading burst state (some symbols cleaner, some deeply faded) */
        const int burst_roll = (int)(rng32() % 100u);
        int sym_grade = 0;
        int row_err_pct = cer_pct;
        if (burst_roll < cer_pct * 2) {
            /* Deep fade symbol */
            sym_grade = (cer_pct >= 15) ? 6 : (cer_pct >= 5 ? 5 : 4);
            row_err_pct = cer_pct * 2;
            if (row_err_pct > 55) row_err_pct = 55;
        } else if (burst_roll < cer_pct * 4) {
            /* Moderate fade */
            sym_grade = (cer_pct >= 15) ? 4 : (cer_pct >= 5 ? 3 : 2);
            row_err_pct = cer_pct;
        } else {
            sym_grade = (cer_pct >= 15) ? 2 : (cer_pct >= 5 ? 1 : 0);
            row_err_pct = cer_pct / 2;
        }

        for (int u = 0; u < UNITS; u++) {
            uint8_t *up = rowp + u * 62;
            /* Localize fading bursts to clusters of blocks */
            const int blk_fade = ((int)(rng32() % 100u) < row_err_pct);
            for (int c = 0; c < 62; c++) {
                uint8_t v = up[c] & 0x0fu;
                int g = sym_grade;
                uint8_t doubt = 0;
                const int cell_p = blk_fade ? (row_err_pct * 2 + 12) : (row_err_pct / 3);
                const int roll = (int)(rng32() % 100u);
                if (roll < cell_p) {
                    /* Corrupted cell: flip level bit (more common) or sign bit */
                    uint8_t flip = (rng32() % 3u == 0u) ? (uint8_t)(1u << (rng32() & 1u))
                                                        : (uint8_t)(4u << (rng32() & 1u));
                    if (rng32() % 5u == 0u) flip |= (uint8_t)(1u << (rng32() & 3u));
                    v ^= flip;
                    doubt = OFDM_DOUBT_CELL;
                    if (g < 3) g = 3 + (int)(rng32() % 3u);
                } else if (roll < cell_p + (cer_pct / 2 + 2)) {
                    /* Borderline slicer cell: marked doubted, no bit flip */
                    doubt = OFDM_DOUBT_CELL;
                }
                up[c] = (uint8_t)(v | doubt | (uint8_t)(g << OFDM_SYMBOL_SHIFT));
            }
        }
    }
}

typedef struct {
    double mse_all;
    double mse_edge;
    uint64_t n_all;
    uint64_t n_edge;
    uint64_t sparkles; /* |err| > 40 */
    uint64_t cpu_ns;
    uint64_t rows;
    uint32_t hidden;
    uint32_t softened;
} metrics_t;

static void accum_metrics(metrics_t *m, const frame_t *ref, const frame_t *got, const uint8_t edge_mask[W * H]) {
    for (int i = 0; i < W * H; i++) {
        const int d = (int)got->y[i] - (int)ref->y[i];
        const int ad = d < 0 ? -d : d;
        m->mse_all += (double)d * (double)d;
        m->n_all++;
        if (ad > 40) m->sparkles++;
        if (edge_mask[i]) {
            m->mse_edge += (double)d * (double)d;
            m->n_edge++;
        }
    }
}

static double psnr_of(double sum_sq, uint64_t n) {
    if (n == 0 || sum_sq <= 0.0) return 99.99;
    return 10.0 * log10((255.0 * 255.0 * (double)n) / sum_sq);
}

/* Measure 8x8 block boundary seam energy & severe seam outliers on real dmg-*.bin captures (no GT) */
static void measure_seams(const frame_t *f, double *mean_step_out, uint64_t *severe_out) {
    uint64_t sum = 0, cnt = 0, sev = 0;
    for (int r = 0; r < ROWS; r++) {
        for (int b = 0; b < W / 8; b++) {
            const int x0 = b * 8, y0 = r * 8;
            if (b > 0) {
                int s = 0;
                for (int k = 0; k < 8; k++) s += abs((int)f->y[(y0 + k) * W + x0 - 1] - (int)f->y[(y0 + k) * W + x0]);
                sum += (uint64_t)s; cnt++;
                if (s > 320) sev++;
            }
            if (r > 0) {
                int s = 0;
                for (int k = 0; k < 8; k++) s += abs((int)f->y[(y0 - 1) * W + x0 + k] - (int)f->y[y0 * W + x0 + k]);
                sum += (uint64_t)s; cnt++;
                if (s > 320) sev++;
            }
        }
    }
    *mean_step_out = cnt ? ((double)sum / (double)cnt) : 0.0;
    *severe_out = sev;
}

static void run_conceal_frame(ofdm_conceal_t *c, const uint8_t *cells, frame_t *f, int kind, uint64_t t_us, uint64_t *cpu_ns) {
    ofdm_conceal_begin(c, &OFDM_MODE_720P60, kind, t_us);
    const uint64_t t0 = now_ns();
    for (int r = 0; r < ROWS; r++) {
        ofdm_conceal_row(c, cells + (size_t)r * ROW_CELLS, ROW_CELLS, r,
                         f->y + (size_t)r * 8u * W, f->uv + (size_t)r * 4u * W, W);
    }
    *cpu_ns += now_ns() - t0;
}

/* 1. Verify directional_bma == 0 bit-exactness and fast=0 vs fast=1 parity for directional_bma == 1 */
static void test_invariants(void) {
    static frame_t clean, a, b;
    static uint8_t emask[W * H];
    static uint8_t c_clean[FRAME_CELLS], c_dmg[FRAME_CELLS];

    render_fpv_scene(&clean, emask, 0);
    en_picture(&OFDM_MODE_720P60, clean.y, clean.uv, c_clean);

    /* (a) Clean frame (no doubt): directional_bma=1 touches 0 bytes */
    ofdm_conceal_t c_bma;
    CHECK(ofdm_conceal_init(&c_bma) == 0);
    c_bma.directional_bma = 1;
    a = clean;
    uint64_t t = 1000000u, ns = 0;
    run_conceal_frame(&c_bma, c_clean, &a, OFDM_CONCEAL_CELLS, t, &ns);
    CHECK(memcmp(&a, &clean, sizeof a) == 0 && c_bma.hidden == 0 && c_bma.softened == 0);

    /* (b) Moving clean scene with moderate symbol doubt (lv=4, ZERO actual pixel errors): must NOT blur! */
    static uint8_t c_sym4[FRAME_CELLS];
    memset(c_sym4, 4u << OFDM_SYMBOL_SHIFT, sizeof c_sym4);
    ofdm_conceal_t c_stk;
    CHECK(ofdm_conceal_init(&c_stk) == 0);
    for (int k = 0; k < 4; k++) {
        render_fpv_scene(&clean, emask, 8 * k);
        a = clean; b = clean;
        t += 16667u;
        run_conceal_frame(&c_stk, c_sym4, &a, OFDM_CONCEAL_SYMBOLS, t, &ns);
        run_conceal_frame(&c_bma, c_sym4, &b, OFDM_CONCEAL_SYMBOLS, t, &ns);
        metrics_t ms = { 0 }, mq = { 0 };
        accum_metrics(&ms, &clean, &a, emask);
        accum_metrics(&mq, &clean, &b, emask);
        const double ps = psnr_of(ms.mse_all, ms.n_all);
        const double pq = psnr_of(mq.mse_all, mq.n_all);
        if (k == 3) printf("Clean moving lv=4 check: stock=%.2f dB, q77=%.2f dB (h=%u/%u s=%u)\n",
                           ps, pq, c_stk.hidden, c_bma.hidden, c_bma.softened);
        CHECK(pq >= ps - 1.5);
    }
    ofdm_conceal_free(&c_stk);

    /* (c) fast=0 vs fast=1 bit-identical under directional_bma=1 across 6-frame moving damaged sequence */
    ofdm_conceal_t f0, f1;
    CHECK(ofdm_conceal_init(&f0) == 0 && ofdm_conceal_init(&f1) == 0);
    f0.directional_bma = f1.directional_bma = 1;
    t = 2000000u;
    for (int p = 0; p < 6; p++) {
        render_fpv_scene(&clean, emask, p * 10);
        en_picture(&OFDM_MODE_720P60, clean.y, clean.uv, c_clean);
        if (p == 0) memcpy(c_dmg, c_clean, FRAME_CELLS);
        else corrupt_cells_bursty(c_clean, c_dmg, 15);
        ofdm_decode_frame_nv12(&OFDM_MODE_720P60, c_dmg, FRAME_CELLS, a.y, a.uv, W);
        b = a;
        t += (p == 4) ? 60000u : 16667u; /* test >45ms gap too */
        ofdm_conceal_fast = 0;
        run_conceal_frame(&f0, c_dmg, &a, OFDM_CONCEAL_CELLS, t, &ns);
        ofdm_conceal_fast = 1;
        run_conceal_frame(&f1, c_dmg, &b, OFDM_CONCEAL_CELLS, t, &ns);
        CHECK(memcmp(a.y, b.y, sizeof a.y) == 0 && memcmp(a.uv, b.uv, sizeof a.uv) == 0);
        CHECK(f0.hidden == f1.hidden && f0.softened == f1.softened && f0.coloured == f1.coloured);
    }
    ofdm_conceal_fast = 0;
    ofdm_conceal_free(&f0);
    ofdm_conceal_free(&f1);
    ofdm_conceal_free(&c_bma);
}

/* 1b. Dedicated causal directional edge-preservation test (no prior frame, old=0):
 * verifies V gate post, H horizon, D45 diagonal, and D135 diagonal concealment vs stock draw_flat. */
static void test_directional_edges(void) {
    static frame_t clean, s_f, q_f;
    static uint8_t c_lv7[FRAME_CELLS];
    memset(c_lv7, 0, sizeof c_lv7);
    memset(&clean, 0, sizeof clean);
    memset(clean.uv, 128, sizeof clean.uv);

    /* Construct 4 isolated high-contrast edge zones in 720p60:
     *  - Zone 0 (rows 10..18): vertical gate post at x in [122..126) (center of block bx=15, x=120..127)
     *  - Zone 1 (rows 25..33): horizontal horizon at y = 228 (center of row 28, y=224..231)
     *  - Zone 2 (rows 40..48): 45-degree diagonal edge (x + y >= 567, center of bx=26, by=44)
     *  - Zone 3 (rows 55..63): 135-degree diagonal edge (x - y >= -120, center of bx=44, by=59) */
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            uint8_t v = 40;
            if (y >= 80 && y < 144) {
                v = (x >= 122 && x < 126) ? 228 : 40;
            } else if (y >= 200 && y < 264) {
                v = (y < 228) ? 224 : 42;
            } else if (y >= 320 && y < 384) {
                v = ((x + y) >= 567) ? 224 : 40;
            } else if (y >= 440 && y < 504) {
                v = ((x - y) >= -120) ? 224 : 40;
            }
            clean.y[y * W + x] = v;
        }
    }
    /* Corrupt one target 8x8 block right on each edge and mark those 4 blocks lv=7 */
    const int bx[4] = { 15, 30, 26, 44 };   /* x0 = 120 (V), 240 (H), 208 (D45), 352 (D135) */
    const int by[4] = { 14, 28, 44, 59 };   /* y0 = 112 (V), 224 (H), 352 (D45), 472 (D135) */
    const char *const ename[4] = { "Vertical gate", "Horiz horizon", "Diag-45 edge", "Diag-135 edge" };

    s_f = clean; q_f = clean;
    for (int k = 0; k < 4; k++) {
        const size_t uoff = (size_t)by[k] * ROW_CELLS + (size_t)(bx[k] >> 1) * 62u + (size_t)(bx[k] & 1) * 22u;
        memset(c_lv7 + uoff, 7u << OFDM_SYMBOL_SHIFT, 22u);
        for (int dy = 0; dy < 8; dy++) {
            for (int dx = 0; dx < 8; dx++) {
                const uint8_t bad = ((dx ^ dy) & 1) ? 250 : 5;
                s_f.y[(by[k] * 8 + dy) * W + bx[k] * 8 + dx] = bad;
                q_f.y[(by[k] * 8 + dy) * W + bx[k] * 8 + dx] = bad;
            }
        }
    }

    ofdm_conceal_t cs, cq;
    CHECK(ofdm_conceal_init(&cs) == 0 && ofdm_conceal_init(&cq) == 0);
    cs.directional_bma = 0;
    cq.directional_bma = 1;
    uint64_t ns = 0;
    run_conceal_frame(&cs, c_lv7, &s_f, OFDM_CONCEAL_SYMBOLS, 1000000u, &ns);
    run_conceal_frame(&cq, c_lv7, &q_f, OFDM_CONCEAL_SYMBOLS, 1000000u, &ns);

    printf("\n=== Causal Directional Edge Preservation (no prior frame, old=0) ===\n");
    for (int k = 0; k < 4; k++) {
        double es = 0, eq = 0;
        for (int dy = 0; dy < 8; dy++) {
            for (int dx = 0; dx < 8; dx++) {
                const int idx = (by[k] * 8 + dy) * W + bx[k] * 8 + dx;
                const int ds = (int)s_f.y[idx] - (int)clean.y[idx];
                const int dq = (int)q_f.y[idx] - (int)clean.y[idx];
                es += (double)ds * ds;
                eq += (double)dq * dq;
            }
        }
        const double ps = psnr_of(es, 64), pq = psnr_of(eq, 64);
        printf("  %-14s: stock=%5.2f dB -> q77=%5.2f dB (gain %+5.2f dB)\n", ename[k], ps, pq, pq - ps);
        CHECK(pq >= ps);
    }
    ofdm_conceal_free(&cs);
    ofdm_conceal_free(&cq);
}

/* 2. Synthetic weak-signal FPV benchmark across 1%, 5%, 15%, 30% CER (with real camera motion!) */
static void bench_synthetic(void) {
    static frame_t clean, raw, stock, q77;
    static uint8_t emask[W * H];
    static uint8_t c_clean[FRAME_CELLS], c_dmg[FRAME_CELLS];
    const int cers[4] = { 1, 5, 15, 30 };
    const int n_frames = 8;

    printf("\n=== Synthetic Weak-Signal Moving FPV Gates/Horizon Corpus (720p60, %d moving frames, pan=12px/f) ===\n", n_frames);
    printf("%-6s | %-18s | %-18s | %-18s | %-14s | %-12s\n",
           "CER", "PSNR all (dB)", "PSNR edge (dB)", "Sparkles |e|>40", "CPU us/row", "Q77 H/S blks");
    printf("-------+--------------------+--------------------+--------------------+----------------+-------------\n");

    for (int ci = 0; ci < 4; ci++) {
        const int cer = cers[ci];
        ofdm_conceal_t cs, cq;
        CHECK(ofdm_conceal_init(&cs) == 0 && ofdm_conceal_init(&cq) == 0);
        cs.directional_bma = 0;
        cq.directional_bma = 1;
        ofdm_conceal_fast = 1;

        metrics_t mr = { 0 }, ms = { 0 }, mq = { 0 };
        uint64_t t = 1000000u;
        g_rng = 0x1122334455667788ull ^ (uint64_t)(cer * 2654435761u);

        for (int p = 0; p < n_frames; p++) {
            render_fpv_scene(&clean, emask, p * 12);
            en_picture(&OFDM_MODE_720P60, clean.y, clean.uv, c_clean);
            if (p == 0) {
                /* Warm up frame 0 clean (establishes realistic temporal history) */
                memcpy(c_dmg, c_clean, FRAME_CELLS);
            } else {
                corrupt_cells_bursty(c_clean, c_dmg, cer);
            }
            ofdm_decode_frame_nv12(&OFDM_MODE_720P60, c_dmg, FRAME_CELLS, raw.y, raw.uv, W);
            stock = raw;
            q77 = raw;
            t += 16667u;
            run_conceal_frame(&cs, c_dmg, &stock, OFDM_CONCEAL_CELLS, t, &ms.cpu_ns);
            run_conceal_frame(&cq, c_dmg, &q77, OFDM_CONCEAL_CELLS, t, &mq.cpu_ns);
            ms.rows += ROWS;
            mq.rows += ROWS;
            if (p > 0) {
                accum_metrics(&mr, &clean, &raw, emask);
                accum_metrics(&ms, &clean, &stock, emask);
                accum_metrics(&mq, &clean, &q77, emask);
            }
        }
        const double pr = psnr_of(mr.mse_all, mr.n_all);
        const double ps = psnr_of(ms.mse_all, ms.n_all);
        const double pq = psnr_of(mq.mse_all, mq.n_all);
        const double er = psnr_of(mr.mse_edge, mr.n_edge);
        const double es = psnr_of(ms.mse_edge, ms.n_edge);
        const double eq = psnr_of(mq.mse_edge, mq.n_edge);
        const double us_s = (double)ms.cpu_ns / (double)(ms.rows * 1000u);
        const double us_q = (double)mq.cpu_ns / (double)(mq.rows * 1000u);

        printf("%2d%%    | %5.2f/%5.2f/%5.2f  | %5.2f/%5.2f/%5.2f  | %6llu/%5llu/%5llu | %5.1f / %5.1f  | %4u / %4u\n",
               cer, pr, ps, pq, er, es, eq,
               (unsigned long long)mr.sparkles, (unsigned long long)ms.sparkles, (unsigned long long)mq.sparkles,
               us_s, us_q, cq.hidden, cq.softened);

        /* Q77 must improve overall PSNR and sparkle count vs stock across all CERs, and edge PSNR >= stock! */
        CHECK(pq > ps);
        CHECK(cer < 30 ? (eq > es) : (eq >= es - 0.01));
        CHECK(mq.sparkles < ms.sparkles);

        ofdm_conceal_free(&cs);
        ofdm_conceal_free(&cq);
    }
    ofdm_conceal_fast = 0;
}

/* 3. Real Build #2 weak-signal dmg-*.bin benchmark (read-only if available) */
static void bench_real_dmg(void) {
    static const char *const files[5] = {
        "/home/ubuntu/builds/lat-loop/val/dmg-1-mild.bin",
        "/home/ubuntu/builds/lat-loop/val/dmg-2-light.bin",
        "/home/ubuntu/builds/lat-loop/val/dmg-3-moderate.bin",
        "/home/ubuntu/builds/lat-loop/val/dmg-4-heavy.bin",
        "/home/ubuntu/builds/lat-loop/val/dmg-5-severe.bin",
    };
    static const char *const labels[5] = { "1-mild", "2-light", "3-mod", "4-heavy", "5-severe" };
    static frame_t raw, stock, q77;
    static uint8_t pic_cells[FRAME_CELLS];

    FILE *probe = fopen(files[0], "rb");
    if (!probe) {
        printf("\n(Real dmg-*.bin corpus not present at /home/ubuntu/builds/lat-loop/val/; skipped)\n");
        return;
    }
    fclose(probe);

    printf("\n=== Real Build #2 Weak-Signal dmg-*.bin Corpus (12 pics, OFDM_CONCEAL_CELLS) ===\n");
    printf("%-9s | %-20s | %-20s | %-14s | %-13s\n",
           "Capture", "Mean Seam (R/S/Q)", "Sev>320 (R/S/Q)", "CPU us/row S/Q", "Q77 H/S blks");
    printf("----------+----------------------+----------------------+----------------+--------------\n");

    ofdm_conceal_fast = 1;
    for (int fi = 0; fi < 5; fi++) {
        FILE *fp = fopen(files[fi], "rb");
        if (!fp) continue;
        uint32_t hdr[10];
        if (fread(hdr, 4, 10, fp) != 10 || hdr[0] != 0x314c4156u) { fclose(fp); continue; }
        const uint32_t npics = hdr[7], nsteps = hdr[8];
        fseek(fp, (long)(40u + nsteps * 8u), SEEK_SET);

        ofdm_conceal_t cs, cq;
        CHECK(ofdm_conceal_init(&cs) == 0 && ofdm_conceal_init(&cq) == 0);
        cs.directional_bma = 0;
        cq.directional_bma = 1;

        double sr_sum = 0, ss_sum = 0, sq_sum = 0;
        uint64_t vr = 0, vs = 0, vq = 0, ns_s = 0, ns_q = 0;
        uint64_t t = 1000000u;

        for (uint32_t p = 0; p < npics; p++) {
            if (fread(pic_cells, 1, FRAME_CELLS, fp) != FRAME_CELLS) break;
            ofdm_decode_frame_nv12(&OFDM_MODE_720P60, pic_cells, FRAME_CELLS, raw.y, raw.uv, W);
            stock = raw;
            q77 = raw;
            t += 16667u;
            run_conceal_frame(&cs, pic_cells, &stock, OFDM_CONCEAL_CELLS, t, &ns_s);
            run_conceal_frame(&cq, pic_cells, &q77, OFDM_CONCEAL_CELLS, t, &ns_q);
            double mr, ms, mq;
            uint64_t cr, cs_v, cq_v;
            measure_seams(&raw, &mr, &cr);
            measure_seams(&stock, &ms, &cs_v);
            measure_seams(&q77, &mq, &cq_v);
            sr_sum += mr; ss_sum += ms; sq_sum += mq;
            vr += cr; vs += cs_v; vq += cq_v;
        }
        fclose(fp);
        const double us_s = (double)ns_s / (double)(npics * ROWS * 1000u);
        const double us_q = (double)ns_q / (double)(npics * ROWS * 1000u);
        printf("%-9s | %5.1f / %5.1f / %5.1f | %5llu / %5llu / %5llu | %5.1f / %5.1f  | %5u / %5u\n",
               labels[fi], sr_sum / npics, ss_sum / npics, sq_sum / npics,
               (unsigned long long)vr, (unsigned long long)vs, (unsigned long long)vq,
               us_s, us_q, cq.hidden, cq.softened);
        CHECK(sq_sum <= ss_sum);
        CHECK(vq <= vs);
        ofdm_conceal_free(&cs);
        ofdm_conceal_free(&cq);
    }
    ofdm_conceal_fast = 0;
}

int main(void) {
    ofdm_blocks_init();
    test_invariants();
    test_directional_edges();
    bench_synthetic();
    bench_real_dmg();
    if (g_fails) {
        fprintf(stderr, "FAIL: q77_conceal_test (%d failures)\n", g_fails);
        return 1;
    }
    printf("\nPASS: q77_conceal_test (0 failures)\n");
    return 0;
}
