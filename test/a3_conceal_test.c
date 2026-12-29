// SPDX-License-Identifier: AGPL-3.0-or-later
/* Differential test for A3 (ofdm_conceal_fast: linear `was` + lazy `edge_was`).
 * Verifies 0 byte mismatches between fast=0 (reference) and fast=1 across all 6 modes,
 * all 4 doubt kinds (SIGNS, GRADED, SYMBOLS, CELLS), whole_rows=0/1, odd_rows=0/1,
 * clean->damaged, damaged->damaged, damaged->whole->damaged, missing top row (top==NULL),
 * truncated n_cells, and >45ms frame gaps. */
#include "ofdm_conceal.h"
#include "ofdm_blocks.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t seed = 0x123456789abcdef0ull;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 16); }

static void fill_cells(uint8_t *buf, size_t n, int kind, int dmg_pct) {
    for (size_t i = 0; i < n; i++) {
        uint8_t v = (uint8_t)(rnd() & 15u);
        if ((int)(rnd() % 100u) < dmg_pct) {
            if (kind == OFDM_CONCEAL_SIGNS) v |= (uint8_t)((rnd() & 3u) << 4);
            else if (kind == OFDM_CONCEAL_GRADED) v |= (uint8_t)((rnd() & 15u) << 4);
            else if (kind == OFDM_CONCEAL_SYMBOLS) v |= (uint8_t)(((rnd() % 7u) + 1u) << OFDM_SYMBOL_SHIFT);
            else v |= (uint8_t)(((rnd() % 8u) << OFDM_SYMBOL_SHIFT) | ((rnd() & 1u) ? OFDM_DOUBT_CELL : 0u));
        }
        buf[i] = v;
    }
}

static void fill_pixels(uint8_t *y, uint8_t *uv, int stride, int w, int spike_pct) {
    /* Smooth gradient with occasional sharp broken-looking blocks to trigger stand_out & old/flat replacement */
    const uint8_t base_y = (uint8_t)(40 + (rnd() & 127));
    const uint8_t base_u = (uint8_t)(90 + (rnd() & 63)), base_v = (uint8_t)(90 + (rnd() & 63));
    for (int l = 0; l < 8; l++) {
        for (int x = 0; x < w; x++) {
            int v = (int)base_y + (x >> 4) + l + (int)(rnd() % 24u);
            y[l * stride + x] = (uint8_t)(v > 255 ? 255 : v);
        }
    }
    for (int l = 0; l < 4; l++) {
        for (int x = 0; x < w; x += 2) {
            uv[l * stride + x] = (uint8_t)((base_u + (rnd() % 16u)) & 255u);
            uv[l * stride + x + 1] = (uint8_t)((base_v + (rnd() % 16u)) & 255u);
        }
    }
    for (int bx = 0; bx < w / 8; bx++) {
        if ((int)(rnd() % 100u) < spike_pct) {
            const uint8_t sv = (rnd() & 1u) ? 250u : 5u;
            for (int l = 0; l < 8; l++) memset(y + l * stride + bx * 8, sv, 8);
        }
    }
    for (int ux = 0; ux < w / 16; ux++) {
        if ((int)(rnd() % 100u) < spike_pct) {
            const uint8_t su = (rnd() & 1u) ? 240u : 16u;
            for (int l = 0; l < 4; l++) memset(uv + l * stride + ux * 16, su, 16);
        }
    }
}

int main(void) {
    ofdm_blocks_init();
    static uint8_t cells[90 * 66 + 16];
    static uint8_t y0[8 * 1472], uv0[4 * 1472], y1[8 * 1472], uv1[4 * 1472];
    const int kinds[4] = { OFDM_CONCEAL_SIGNS, OFDM_CONCEAL_GRADED, OFDM_CONCEAL_SYMBOLS, OFDM_CONCEAL_CELLS };
    int total_rows = 0;
    uint32_t total_hidden = 0, total_coloured = 0, total_whole = 0, total_reused = 0;

    for (int mi = 0; mi < OFDM_NUM_MODES; mi++) {
        const ofdm_mode_t *const m = OFDM_MODES[mi];
        const size_t rc = ofdm_mode_row_cells(m);
        for (int ki = 0; ki < 4; ki++) {
            for (int whole_on = 0; whole_on < 2; whole_on++) {
                for (int odd_on = 0; odd_on < 2; odd_on++) {
                    ofdm_conceal_t c0, c1;
                    if (ofdm_conceal_init(&c0) < 0 || ofdm_conceal_init(&c1) < 0) return 2;
                    c0.whole_rows = c1.whole_rows = whole_on;
                    c0.odd_rows = c1.odd_rows = odd_on;

                    /* Sequence of 10 pictures:
                     * 0: clean (builds was/edges lazily)
                     * 1: damaged (tests clean->damaged edge_was + missing top rows)
                     * 2: heavily damaged (triggers whole_rows + old + flat)
                     * 3: damaged after whole_rows (tests whole->damaged edge_was)
                     * 4: clean (resets age & row_age)
                     * 5: damaged with truncated n_cells
                     * 6: >45ms gap (old=0) + damaged
                     * 7: clean -> 8: damaged (stride != OC_STRIDE) -> 9: heavily damaged */
                    const int dmg_seq[10]   = { 0, 25, 65, 35, 0, 30, 40, 0, 35, 60 };
                    const int spike_seq[10] = { 0, 35, 45, 35, 0, 35, 35, 0, 35, 45 };
                    uint64_t t = 100000u;
                    for (int p = 0; p < 10; p++) {
                        t += (p == 6) ? 60000u : 16667u;
                        ofdm_conceal_fast = 0;
                        ofdm_conceal_begin(&c0, m, kinds[ki], t);
                        ofdm_conceal_fast = 1;
                        ofdm_conceal_begin(&c1, m, kinds[ki], t);

                        const int stride = (p == 8) ? 1440 : 1472;
                        const int n_rows = m->rows < 8 ? m->rows : 8;
                        for (int r = 0; r < n_rows; r++) {
                            /* Skip some rows on pic 1 & 3 so the row below sees top == NULL (missing top row!) */
                            if ((p == 1 && r == 2) || (p == 3 && r == 4)) continue;
                            fill_cells(cells, rc, kinds[ki], dmg_seq[p]);
                            fill_pixels(y0, uv0, stride, m->w, spike_seq[p]);
                            memcpy(y1, y0, sizeof y0);
                            memcpy(uv1, uv0, sizeof uv0);
                            const size_t nc = (p == 5 && (r & 1)) ? (rc / 2u) : rc;

                            ofdm_conceal_row(&c0, cells, nc, r, y0, uv0, stride);
                            ofdm_conceal_row(&c1, cells, nc, r, y1, uv1, stride);
                            total_rows++;

                            if (memcmp(y0, y1, (size_t)(8 * stride)) != 0 ||
                                memcmp(uv0, uv1, (size_t)(4 * stride)) != 0 ||
                                c0.hidden != c1.hidden || c0.coloured != c1.coloured || c0.rows != c1.rows) {
                                fprintf(stderr, "FAIL: mode=%s kind=%d whole=%d odd=%d pic=%d row=%d (h %u/%u c %u/%u r %u/%u)\n",
                                        m->name, ki, whole_on, odd_on, p, r, c0.hidden, c1.hidden, c0.coloured, c1.coloured, c0.rows, c1.rows);
                                return 1;
                            }
                        }
                    }
                    total_hidden += c0.hidden;
                    total_coloured += c0.coloured;
                    total_whole += c0.rows;
                    total_reused += c1.edge_reused;
                    ofdm_conceal_free(&c0);
                    ofdm_conceal_free(&c1);
                }
            }
        }
    }
    if (total_reused == 0) { fprintf(stderr, "FAIL: A3 fast mode never reused cached edge_was (total_reused=0)\n"); return 1; }
    printf("PASS: a3_conceal_test (%d rows across 6 modes x 4 kinds x whole/odd x 10-pic sequences; hidden=%u coloured=%u whole=%u reused=%u; 0 mismatches!)\n",
           total_rows, total_hidden, total_coloured, total_whole, total_reused);
    return 0;
}
