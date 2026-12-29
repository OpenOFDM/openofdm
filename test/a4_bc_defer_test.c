/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* A4 differential test: verifies fe_bc_row inter-frame deferral (ofdm_dsp_set_bc_defer(1)) produces
 * 100% byte-for-byte identical bad_carriers_t state (odd, all, bad, list, looks, found) across
 * 70 realistic 720p60 frames including cut-short frames and a persistent bad carrier.
 * clang -O3 -ffast-math -mcpu=cortex-a55+fp16+dotprod -Wall -Wextra -Iview -o t test/a4_bc_defer_test.c view/ofdm_datalink.c view/ofdm_tables.c view/ofdm_blocks.c -lm && ./t */
#include "../view/ofdm_rx_dsp.c"
#include <stdio.h>

static uint32_t rng = 0x41345678u;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

typedef struct { int rows, frames; uint32_t row_sum; } sink_t;

static void on_row(void *ctx, int row, const uint8_t *cells, size_t n, const ofdm_mode_t *m) {
    (void)m;
    sink_t *s = (sink_t *)ctx;
    if (row >= 0) {
        s->rows++;
        for (size_t i = 0; i < n; i++) s->row_sum = s->row_sum * 33u + cells[i];
    }
}
static void on_frame(void *ctx, const uint8_t *cells, size_t n, const ofdm_mode_t *m) {
    (void)cells; (void)n; (void)m;
    ((sink_t *)ctx)->frames++;
}

int main(void) {
    ofdm_frontend_t *ref = ofdm_dsp_create(OFDM_BAND_WIDE);
    ofdm_frontend_t *def = ofdm_dsp_create(OFDM_BAND_WIDE);
    if (!ref || !def) { fprintf(stderr, "alloc fail\n"); return 1; }

    sink_t s_ref = { 0 }, s_def = { 0 };
    ofdm_dsp_set_row_cb(ref, on_row, &s_ref);
    ofdm_dsp_set_row_cb(def, on_row, &s_def);
    ofdm_dsp_set_doubt(ref, 4);
    ofdm_dsp_set_doubt(def, 4);
    ofdm_dsp_set_carrier_marks(ref, 1);
    ofdm_dsp_set_carrier_marks(def, 1);
    ofdm_dsp_set_bc_defer(ref, 0);
    ofdm_dsp_set_bc_defer(def, 1);

    static uint8_t nib[448], code[896];
    const int16_t dl[6] = { 0 };
    uint32_t idx = 0;
    int ph = 0;
    /* 70 frames = >2 full BC_EVERY=32 cycles; frames 18 and 51 cut short mid-frame */
    for (int p = 0; p < 70; p++) {
        const int full_len = 426 + (p % 7 == 6);
        const int len = (p == 18 || p == 51) ? 260 : full_len;
        for (int k = 0; k < len; k++, idx++, ph = (ph + 3) & 3) {
            const int pic = (k >= 17);
            for (int i = 0; i < OFDM_EQ_NB; i++) code[i] = (uint8_t)(rnd() & 15u);
            if (!pic && k != 2) {
                for (int i = 0; i < OFDM_EQ_NB; i++) {
                    const uint8_t b = (k == 4) ? g_seq_t[SEQ_SYNC][i] : g_seq_t[SEQ_FILL][i];
                    code[i] = (uint8_t)(4u | (b & 1u));
                }
            } else if (pic) {
                /* Inject persistent odd-block trigger around cell position 200 to exercise bc_look() */
                for (int c = 198; c < 206 && c < g_lay.n_cell[ph]; c++)
                    code[g_lay.cell[ph][c] - B0] = g_lay.gx_cell[ph][c];
            }
            memset(nib, 0, sizeof nib);
            for (int i = 0; i < OFDM_EQ_NB; i++) {
                if (i & 1) nib[i >> 1] |= (uint8_t)((code[i] & 15u) << 4);
                else nib[i >> 1] = (uint8_t)(code[i] & 15u);
            }
            const uint16_t inner = pic ? 2000u : 28000u;
            ofdm_dsp_push(ref, idx, (uint8_t)ph, 0x21u, inner, 300u, 100.0f, dl, nib, on_frame, &s_ref);
            ofdm_dsp_push(def, idx, (uint8_t)ph, 0x21u, inner, 300u, 100.0f, dl, nib, on_frame, &s_def);
        }
    }

    int fails = 0;
    if (s_ref.rows != s_def.rows || s_ref.frames != s_def.frames || s_ref.row_sum != s_def.row_sum) {
        fprintf(stderr, "FAIL rows/frames/sum: ref=%d/%d/%08x def=%d/%d/%08x\n",
                s_ref.rows, s_ref.frames, s_ref.row_sum, s_def.rows, s_def.frames, s_def.row_sum);
        fails++;
    }
    if (memcmp(ref->bc.odd, def->bc.odd, sizeof ref->bc.odd) != 0 ||
        memcmp(ref->bc.all, def->bc.all, sizeof ref->bc.all) != 0 ||
        memcmp(ref->bc.bad, def->bc.bad, sizeof ref->bc.bad) != 0 ||
        ref->bc.n_list != def->bc.n_list ||
        memcmp(ref->bc.list, def->bc.list, (size_t)ref->bc.n_list * sizeof ref->bc.list[0]) != 0 ||
        ref->bc.looks != def->bc.looks || ref->bc.found != def->bc.found) {
        fprintf(stderr, "FAIL bad_carriers_t mismatch: ref looks=%u found=%u n_list=%d vs def looks=%u found=%u n_list=%d\n",
                ref->bc.looks, ref->bc.found, ref->bc.n_list, def->bc.looks, def->bc.found, def->bc.n_list);
        fails++;
    }
    if (s_ref.rows < 5000 || ref->bc.looks < 2u) {
        fprintf(stderr, "FAIL insufficient coverage: rows=%d looks=%u\n", s_ref.rows, ref->bc.looks);
        fails++;
    }
    ofdm_dsp_destroy(ref);
    ofdm_dsp_destroy(def);
    printf(fails ? "a4_bc_defer_test: FAILED (%d)\n"
                 : "a4_bc_defer_test: PASS (rows=%d frames=%d looks=%u n_list=%d — 100%% bit-exact bad_carriers_t!)\n",
           fails ? fails : s_ref.rows, s_ref.frames, ref->bc.looks, ref->bc.n_list);
    return fails != 0;
}
