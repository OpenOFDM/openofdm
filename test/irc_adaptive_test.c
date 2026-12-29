/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Mode 3 (Long Range) test: verifies SNR- & coherence-adaptive diagonal loading in s2_cp_irc.h:
 *  1) High SNR (NSR <= 0.05) OR strong jammer (rho2 >= 0.60, even at low SINR): keeps sharp 0.001 loading;
 *  2) Low SNR with weak/uncertain spatial coherence (rho2 in (0.06, 0.60)): ramps loading up to 0.08;
 *  3) End-to-end s2_cp_irc_prepare() produces deep null for strong jammer and conservative regularization
 *     for low-SNR weakly-coherent noise.
 * clang -O2 -Wall -Wextra -Ifw/ant4/hook/s2 -o t test/irc_adaptive_test.c -lm && ./t */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "s2_cp_irc.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void) {
    /* 1. Curve checks */
    const float hi_snr  = s2_irc_adaptive_load_rel(0.01f, 1.0f, 0.20f);  /* +20 dB SNR -> 0.001 */
    const float jammer  = s2_irc_adaptive_load_rel(4.00f, 1.0f, 1.20f);  /* -6 dB SINR strong jammer -> 0.001! */
    const float mid_lr  = s2_irc_adaptive_load_rel(0.275f, 1.0f, 0.33f); /* mid NSR + mid coherence */
    const float weak_lr = s2_irc_adaptive_load_rel(2.00f, 1.0f, 0.12f);  /* -3 dB SNR weak coherence -> high load */
    CHECK(fabsf(hi_snr - S2_IRC_LOAD_REL) < 1e-6f);
    CHECK(fabsf(jammer - S2_IRC_LOAD_REL) < 1e-6f);
    CHECK(mid_lr > 0.015f && mid_lr < 0.030f);
    CHECK(weak_lr > 0.060f && weak_lr <= S2_IRC_LOAD_REL_MAX + 1e-6f);

    /* 2. End-to-end prepare: strong jammer (rho2 ~ 2.94) vs weak-coherence low-SNR (rho2 ~ 0.18) */
    struct s2_cp_irc irc_jam, irc_lr;
    memset(&irc_jam, 0, sizeof irc_jam);
    memset(&irc_lr,  0, sizeof irc_lr);
    irc_jam.ready = irc_lr.ready = 1u;

    for (uint32_t b = 0; b < S2_IRC_BANDS; b++) {
        irc_jam.sig[b] = 0.04f; /* low SINR (-3 dB) strong jammer */
        irc_lr.sig[b]  = 0.04f; /* low SNR (-3 dB) weak coherence */
        for (int a = 0; a < 4; a++) {
            irc_jam.r[b].d[a] = 0.02f;
            irc_lr.r[b].d[a]  = 0.02f;
        }
        for (int k = 0; k < 6; k++) {
            irc_jam.r[b].or_[k] = 0.0198f; /* rho2 = 2.94 -> strong jammer -> full 30 dB null! */
            irc_lr.r[b].or_[k]  = 0.0050f; /* rho2 = 0.1875 -> weak coherence -> adaptive load */
        }
    }
    const float n_in[4] = { 0.02f, 0.02f, 0.02f, 0.02f };
    s2_cp_irc_prepare(&irc_jam, 0x0fu, n_in);
    s2_cp_irc_prepare(&irc_lr,  0x0fu, n_in);
    CHECK(irc_jam.active_irc == 1u && irc_lr.active_irc == 1u);

    const float h_int[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, zero[4] = { 0 };
    float ur1[4], ui1[4], ur2[4], ui2[4];
    const float g_jam = s2_cp_irc_apply(&irc_jam.p[0], h_int, zero, ur1, ui1);
    const float g_lr  = s2_cp_irc_apply(&irc_lr.p[0],  h_int, zero, ur2, ui2);
    CHECK(g_jam > 0.0f && g_jam < 0.05f);   /* sharp null preserved even at -3 dB SINR */
    CHECK(g_lr > 0.50f && g_lr < 4.0f);     /* gentle near-MRC regularization at low SNR */

    if (fails) {
        printf("irc_adaptive_test: FAILED (%d)\n", fails);
        return 1;
    }
    printf("irc_adaptive_test: PASS (hi=%.4f jam=%.4f mid=%.4f weak_lr=%.4f; g_jam=%.5f g_lr=%.4f)\n",
           hi_snr, jammer, mid_lr, weak_lr, g_jam, g_lr);
    return 0;
}
