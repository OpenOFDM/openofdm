/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Unit test for per-unit lr_grey_chroma (#90.4): a single bad unit in a row must NOT bleach clean units! */
#include "ofdm_conceal.h"
#include "ofdm_blocks.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    ofdm_blocks_init();
    const ofdm_mode_t *m = &OFDM_MODE_720P60;
    const size_t uc = (size_t)ofdm_unit_cells(m->unit);
    const size_t rc = ofdm_mode_row_cells(m);
    const int stride = 1472;
    static uint8_t cells[90 * 66], y[8 * 1472], uv[4 * 1472];
    memset(cells, 0, sizeof cells);
    memset(y, 120, sizeof y);
    memset(uv, 200, sizeof uv); /* strong saturated chroma everywhere */

    /* Mark ONLY unit 3 as lv=7, unit 4 as lv=6, unit 5 as lv=5; all other units clean (lv=0)! */
    for (size_t i = 0; i < uc; i++) {
        cells[3 * uc + i] = (uint8_t)(7u << OFDM_SYMBOL_SHIFT);
        cells[4 * uc + i] = (uint8_t)(6u << OFDM_SYMBOL_SHIFT);
        cells[5 * uc + i] = (uint8_t)(5u << OFDM_SYMBOL_SHIFT);
    }

    ofdm_conceal_t c;
    assert(ofdm_conceal_init(&c) == 0);
    ofdm_conceal_fast = 1;
    ofdm_conceal_grey = 1;
    ofdm_conceal_begin(&c, m, OFDM_CONCEAL_SYMBOLS, 100000u);
    ofdm_conceal_row(&c, cells, rc, 0, y, uv, stride);

    /* Clean unit 0 and unit 10 MUST remain untouched (200) — zero whole-row flicker! */
    assert(uv[0] == 200 && uv[10 * 16] == 200);
    /* Damaged units desaturate smoothly per unit */
    assert(uv[3 * 16] == 128);                                  /* lv=7: 100% neutral */
    assert(uv[4 * 16] == (uint8_t)((200u + 386u) >> 2));        /* lv=6: 75% neutral (146) */
    assert(uv[5 * 16] == (uint8_t)((200u + 129u) >> 1));        /* lv=5: 50% neutral (164) */

    ofdm_conceal_free(&c);
    printf("lr_snow_grey_test: PASS (clean units=200 untouched; unit3/lv7=%u, unit4/lv6=%u, unit5/lv5=%u)\n",
           uv[3 * 16], uv[4 * 16], uv[5 * 16]);
    return 0;
}
