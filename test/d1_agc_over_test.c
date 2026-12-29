/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Direct unit test including the REAL fw/ant4/hook/s2/s2_auto_fe.h (#123.2):
 *  1) Asymmetric gains 45/10/45/45 -> 33/10/33/33 (NEVER raises ant1 from 10 to 33)
 *  2) Non-clipping interference floors at S2_AGC_LNA_HI_MIN (9 dB), never walks to -15 dB
 *  3) Real ADC clipping (clip_mask != 0) can step down all the way to S2_AGC_MIN_DB (-15 dB)
 *  4) Triggers under lna=1 cap (39 dB < old 40 dB threshold) */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define S2_AUTO_FE_HOST_TEST 1
static int32_t g_hw_gain[4];
static inline void s2_auto_apply_gain(uint32_t ant_mask, int32_t gain_db) {
    for (int a = 0; a < 4; a++) if (ant_mask & (1u << a)) g_hw_gain[a] = gain_db;
}
#include "../fw/ant4/hook/s2/s2_auto_fe.h"

static void run_win(struct s2_auto_fe *fe, float evm, int lost) {
    for (uint32_t i = 0; i < S2_AGC_OVER_WIN; i++) (void)s2_agc_over_note(fe, evm, lost);
}

int main(void) {
    struct s2_auto_fe fe;
    memset(&fe, 0, sizeof fe);
    fe.ant_mask = 0x0fu; fe.fmt_4x8b = 1u; fe.agc_over_v2 = 1u;
    fe.agc_a0.gain_db = 45; fe.agc_a1.gain_db = 10; fe.agc_a2.gain_db = 45; fe.agc_a3.gain_db = 45;
    fe.rms_a0 = fe.rms_a2 = fe.rms_a3 = S2_AGC_STRONG_RMS + 5u; fe.rms_a1 = 20u;
    g_hw_gain[0] = 45; g_hw_gain[1] = 10; g_hw_gain[2] = 45; g_hw_gain[3] = 45;
    run_win(&fe, 0.25f, 0);
    assert(fe.agc_a0.gain_db == 33 && fe.agc_a1.gain_db == 10 && fe.agc_a2.gain_db == 33 && fe.agc_a3.gain_db == 33);
    assert(g_hw_gain[1] == 10);

    for (int step = 0; step < 10; step++) { fe.over_lock = 0u; run_win(&fe, 0.30f, 0); }
    assert(fe.agc_a0.gain_db == S2_AGC_LNA_HI_MIN && fe.agc_a1.gain_db == S2_AGC_LNA_HI_MIN);

    /* A 1% transient clip glitch must NOT drop floor_g below S2_AGC_LNA_HI_MIN (#131) */
    fe.clip_pct[0] = 1u;
    for (int step = 0; step < 5; step++) { fe.over_lock = 0u; run_win(&fe, 0.35f, 1); }
    assert(fe.agc_a0.gain_db == S2_AGC_LNA_HI_MIN);
    fe.clip_pct[0] = 0u;

    /* Sustained >=5% clipping (or clip_mask != 0) unlocks full step-down to S2_AGC_MIN_DB (-15 dB) */
    fe.clip_pct[0] = 5u;
    for (int step = 0; step < 10; step++) { fe.over_lock = 0u; run_win(&fe, 0.35f, 1); }
    assert(fe.agc_a0.gain_db == S2_AGC_MIN_DB && fe.agc_a1.gain_db == S2_AGC_MIN_DB);

    memset(&fe, 0, sizeof fe);
    fe.ant_mask = 0x0fu; fe.fmt_4x8b = 1u; fe.agc_over_v2 = 1u;
    fe.agc_a0.gain_db = fe.agc_a1.gain_db = fe.agc_a2.gain_db = fe.agc_a3.gain_db = 39;
    fe.rms_a2 = S2_AGC_STRONG_RMS + 5u;
    run_win(&fe, 0.25f, 0);
    assert(fe.agc_a2.gain_db == 27);

    printf("d1_agc_over_test (real s2_auto_fe.h): PASS (45/10/45/45->33/10/33/33, non-clip floor=%ddB, clip floor=%ddB, lna=1 39->27dB)\n",
           S2_AGC_LNA_HI_MIN, S2_AGC_MIN_DB);
    return 0;
}
