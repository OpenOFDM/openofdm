// SPDX-License-Identifier: AGPL-3.0-or-later
/* Differential bit-exactness test for A1 (ofdm_blocks_split=1 vs 0) across all OFDM_MODES,
 * whole & short blocks, truncated rows, NULL rows, split [u0,u1) calls, and hide (kept/soft/mend) with doubts. */
#include "ofdm_blocks.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t seed = 0x123456789abcdef0ull;
static uint32_t rnd(void) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return (uint32_t)(seed >> 16);
}

int main(void) {
    static uint8_t cells[90 * 66 + 64];
    static uint8_t y0[8 * 1472], uv0[4 * 1472];
    static uint8_t y1[8 * 1472], uv1[4 * 1472];
    int fail = 0;

    ofdm_blocks_init();

    // 1. 500 randomized rows with !hide across all modes (whole, short, zeroed, truncated, NULL, split [u0,u1))
    for (int k = 0; k < 500; k++) {
        const ofdm_mode_t *m = OFDM_MODES[k % OFDM_NUM_MODES];
        const size_t rc = ofdm_mode_row_cells(m);
        for (size_t i = 0; i < rc + 32; i++) cells[i] = (uint8_t)(rnd() & 0xffu);
        // Force occasional short blocks (zero header tail) and occasional clean nibbles
        if (k % 3 == 0) {
            for (size_t i = 0; i < rc; i++) cells[i] &= 0x0fu;
        } else if (k % 3 == 1) {
            for (int u = 0; u < m->units; u++) {
                size_t uc = (size_t)ofdm_unit_cells(m->unit);
                if (rnd() & 1) memset(cells + (size_t)u * uc, (int)(rnd() & 15), rnd() % 18u);
            }
        }
        const uint8_t *src = (k % 25 == 24) ? NULL : cells;
        const size_t n = (k % 7 == 6) ? (rnd() % (rc + 1)) : rc;

        memset(y0, 0x5a, sizeof y0); memset(uv0, 0x5a, sizeof uv0);
        memset(y1, 0x5a, sizeof y1); memset(uv1, 0x5a, sizeof uv1);

        if (k % 5 == 4) {
            int mid = m->units / 2, done = 1;
            ofdm_blocks_split = 0;
            ofdm_decode_row_nv12_hide_units(m, src, n, 0, 0, y0, uv0, 1472, NULL, 0, mid, NULL);
            ofdm_decode_row_nv12_hide_units(m, src, n, 0, 0, y0, uv0, 1472, NULL, mid, m->units, &done);
            ofdm_blocks_split = 1;
            ofdm_decode_row_nv12_hide_units(m, src, n, 0, 0, y1, uv1, 1472, NULL, 0, mid, NULL);
            ofdm_decode_row_nv12_hide_units(m, src, n, 0, 0, y1, uv1, 1472, NULL, mid, m->units, &done);
        } else {
            ofdm_blocks_split = 0;
            ofdm_decode_row_nv12_hide(m, src, n, 0, 0, y0, uv0, 1472, NULL);
            ofdm_blocks_split = 1;
            ofdm_decode_row_nv12_hide(m, src, n, 0, 0, y1, uv1, 1472, NULL);
        }

        if (memcmp(y0, y1, sizeof y0) != 0 || memcmp(uv0, uv1, sizeof uv0) != 0) {
            fprintf(stderr, "FAIL !hide round=%d mode=%s n=%zu/%zu\n", k, m->name, n, rc);
            fail++;
            if (fail >= 5) return 1;
        }
    }

    // 2. Verify hide != NULL (kept, soft, graded/mend) with damaged cells & doubt flags
    for (int hmode = 0; hmode < 3; hmode++) {
        ofdm_hide_t h0, h1;
        if (ofdm_hide_init(&h0) < 0 || ofdm_hide_init(&h1) < 0) return 2;
        h0.soft = h1.soft = (hmode >= 1);
        h0.graded = h1.graded = (hmode == 2);
        const ofdm_mode_t *m = &OFDM_MODE_720P60;
        const size_t rc = ofdm_mode_row_cells(m);
        for (int pic = 0; pic < 4; pic++) {
            ofdm_hide_mode(&h0, m);
            ofdm_hide_mode(&h1, m);
            for (int r = 0; r < 6; r++) {
                for (size_t i = 0; i < rc + 32; i++) {
                    uint8_t v = (uint8_t)(rnd() & 0x0fu);
                    if ((rnd() & 15) == 0) v |= (uint8_t)((rnd() & 0xf0u));
                    cells[i] = v;
                }
                memset(y0, 0x3c, sizeof y0); memset(uv0, 0x3c, sizeof uv0);
                memset(y1, 0x3c, sizeof y1); memset(uv1, 0x3c, sizeof uv1);
                ofdm_blocks_split = 0;
                ofdm_decode_row_nv12_hide(m, cells, rc, r, 0, y0, uv0, 1472, &h0);
                ofdm_blocks_split = 1;
                ofdm_decode_row_nv12_hide(m, cells, rc, r, 0, y1, uv1, 1472, &h1);
                if (memcmp(y0, y1, sizeof y0) != 0 || memcmp(uv0, uv1, sizeof uv0) != 0) {
                    fprintf(stderr, "FAIL hide mode=%d pic=%d row=%d\n", hmode, pic, r);
                    fail++;
                }
            }
        }
        ofdm_hide_free(&h0);
        ofdm_hide_free(&h1);
    }

    if (fail == 0) printf("PASS: a1_decode_test (500 !hide rounds across %d modes + 3 hide modes x 4 pics x 6 rows = 0 byte mismatches!)\n", OFDM_NUM_MODES);
    return fail != 0;
}
