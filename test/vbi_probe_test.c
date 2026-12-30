/* SPDX-License-Identifier: MIT */
/*
 * vbi_probe_test.c — Host verification for Ticket #qqn (F-001) VBI 6-antenna SPDT probing:
 *   1. Hysteresis, instant head-shadow switch, dwell anti-ping-pong, and clipping protection
 *      in both Normal (mode=1) and Racing (mode=2) modes.
 *   2. Exact 0x5200c818 pin polarity round-trip (s2_ant_sides_pins <-> s2_vbi_probe_pins_to_sides).
 *   3. Monte Carlo head-shadow + Rayleigh 6-antenna vs 4-antenna worst-decile (P10) SNR gain.
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../fw/ant4/hook/s2/s2_vbi_probe.h"

static unsigned long long g_rng = 0xfeedfacecafebeefull;
static unsigned rnd_u(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (unsigned)(g_rng >> 20); }
static float rnd_uni(void) { return ((float)(rnd_u() & 0xffffu) + 0.5f) / 65536.0f; }
static float rnd_norm(void) { return sqrtf(-2.0f * logf(rnd_uni())) * cosf(6.2831853f * rnd_uni()); }

static void test_pin_roundtrip(void)
{
    for (uint32_t s = 0u; s < 4u; s++) {
        uint32_t pins = s2_ant_sides_pins(s);
        assert(s2_vbi_probe_pins_to_sides(pins) == s);
    }
}

static void test_hysteresis_and_dwell(void)
{
    struct s2_vbi_probe_state st;
    s2_vbi_probe_reset(&st, S2_ANT_SIDES_FOLD_OUT);
    const uint32_t no_clip[2] = { 0u, 0u };

    /* Small <2.5 dB difference (+1.5 dB = 1.41x) must NOT switch */
    uint32_t cur[2] = { 1000u, 1000u };
    uint32_t alt[2] = { 1410u, 1410u };
    for (int i = 0; i < 6; i++) {
        uint32_t ns = s2_vbi_probe_decide(&st, S2_VBI_PROBE_MODE_NORMAL, cur, no_clip, alt, no_clip);
        assert(ns == S2_ANT_SIDES_FOLD_OUT);
    }
    assert(st.switches == 0u);

    /* +3.0 dB (2.0x) on left ANT2 only: 1st probe arms wins[0]=1 & accelerates cadence (6 frames),
     * 2nd consecutive probe commits S2_ANT_SIDES_LEFT_HB while right stays Fold-out! */
    alt[0] = 2000u; alt[1] = 1000u;
    uint32_t ns1 = s2_vbi_probe_decide(&st, S2_VBI_PROBE_MODE_NORMAL, cur, no_clip, alt, no_clip);
    assert(ns1 == S2_ANT_SIDES_FOLD_OUT && st.wins[0] == 1u && st.until_probe <= 6u);
    uint32_t ns2 = s2_vbi_probe_decide(&st, S2_VBI_PROBE_MODE_NORMAL, cur, no_clip, alt, no_clip);
    assert(ns2 == S2_ANT_SIDES_LEFT_HB && st.switches == 1u && st.dwell[0] == 30u);

    /* During 30-frame dwell, even a huge +10 dB swing on left must NOT ping-pong */
    uint32_t cur_d[2] = { 500u, 1000u }, alt_d[2] = { 5000u, 1000u };
    uint32_t ns3 = s2_vbi_probe_decide(&st, S2_VBI_PROBE_MODE_NORMAL, cur_d, no_clip, alt_d, no_clip);
    assert(ns3 == S2_ANT_SIDES_LEFT_HB && st.switches == 1u);

    /* After 30 VBI ticks dwell expires -> +7 dB (5.0x) instant head-shadow switch commits on 1 probe! */
    for (int f = 0; f < 30; f++) (void)s2_vbi_probe_tick(&st, S2_VBI_PROBE_MODE_NORMAL);
    assert(st.dwell[0] == 0u);
    uint32_t ns4 = s2_vbi_probe_decide(&st, S2_VBI_PROBE_MODE_NORMAL, cur_d, no_clip, alt_d, no_clip);
    assert(ns4 == S2_ANT_SIDES_FOLD_OUT && st.switches == 2u);
}

static void test_racing_and_clip_guard(void)
{
    struct s2_vbi_probe_state st;
    s2_vbi_probe_reset(&st, S2_ANT_SIDES_FOLD_OUT);
    const uint32_t no_clip[2] = { 0u, 0u };
    const uint32_t clip_r[2]  = { 0u, 12u };

    /* Racing mode requires >+4.0 dB (2.51x): +3.2 dB (2.1x) must stay put */
    uint32_t cur[2] = { 1000u, 1000u }, alt[2] = { 2100u, 2100u };
    for (int i = 0; i < 4; i++) {
        assert(s2_vbi_probe_decide(&st, S2_VBI_PROBE_MODE_RACING, cur, no_clip, alt, no_clip) == S2_ANT_SIDES_FOLD_OUT);
    }

    /* Clipping protection: even +10 dB stronger alt on right MUST be rejected if alt clips */
    alt[1] = 10000u;
    assert(s2_vbi_probe_decide(&st, S2_VBI_PROBE_MODE_RACING, cur, no_clip, alt, clip_r) == S2_ANT_SIDES_FOLD_OUT);

    /* Relief switch: if current right clips and alt is clean, switch immediately */
    alt[1] = 800u;
    assert(s2_vbi_probe_decide(&st, S2_VBI_PROBE_MODE_RACING, cur, clip_r, alt, no_clip) == S2_ANT_SIDES_RIGHT_HB);
    assert(st.dwell[1] == 60u);
}

static int cmp_float(const void *a, const void *b)
{
    const float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

static void test_rayleigh_head_shadow_gain(void)
{
    /* Simulate 6,000 frames (100 s @ 60 fps) of correlated Rayleigh fading (complex Gaussian AR(1)
     * with ~1.5 Hz Doppler, E[|h|^2]=1) + head-turn shadow (-9 dB alternating between fold-out and
     * forehead antennas every 5.0 s = 300 frames). Compare worst-decile (P10) combined 4-ant MRC
     * power: static 4-ant vs VBI-probed 6-ant! Also check pure Rayleigh (no head shadow) diversity. */
    enum { N = 6000 };
    static float p_static[N], p_vbi[N];
    const uint32_t nc[2] = { 0u, 0u };
    const float rho = 0.985f, sig = sqrtf(1.0f - rho * rho);

    for (int scen = 0; scen < 2; scen++) {
        struct s2_vbi_probe_state st;
        s2_vbi_probe_reset(&st, S2_ANT_SIDES_FOLD_OUT);
        float hr[6], hi[6];
        for (int a = 0; a < 6; a++) { hr[a] = rnd_norm(); hi[a] = rnd_norm(); }

        for (int f = 0; f < N; f++) {
            float ray[6];
            for (int a = 0; a < 6; a++) {
                hr[a] = rho * hr[a] + sig * rnd_norm();
                hi[a] = rho * hi[a] + sig * rnd_norm();
                ray[a] = 0.5f * (hr[a] * hr[a] + hi[a] * hi[a]); /* exact Rayleigh power, E=1 */
            }
            const int shadow_fold = (scen == 1) && (((f / 300) & 1) != 0);
            const float g_fold = (scen == 0) ? 1.0f : (shadow_fold ? 0.125f : 1.0f);
            const float g_hb   = (scen == 0) ? 1.0f : (shadow_fold ? 1.0f   : 0.125f);
            const float g_ctr  = (scen == 0) ? 1.0f : 0.4f; /* front center partially occluded on head turn */

            const float c0 = g_ctr * ray[0], c1 = g_ctr * ray[1];
            const float lf = g_fold * ray[2], rf = g_fold * ray[3];
            const float lh = g_hb   * ray[4], rh = g_hb   * ray[5];

            p_static[f] = c0 + c1 + lf + rf;
            const float al = (st.sides & 1u) ? lh : lf;
            const float ar = (st.sides & 2u) ? rh : rf;
            p_vbi[f] = c0 + c1 + al + ar;

            if (s2_vbi_probe_tick(&st, S2_VBI_PROBE_MODE_NORMAL)) {
                uint32_t cp[2] = { (uint32_t)(al * 4000.0f) + 1u, (uint32_t)(ar * 4000.0f) + 1u };
                uint32_t ap[2] = { (uint32_t)(((st.sides & 1u) ? lf : lh) * 4000.0f) + 1u,
                                   (uint32_t)(((st.sides & 2u) ? rf : rh) * 4000.0f) + 1u };
                (void)s2_vbi_probe_decide(&st, S2_VBI_PROBE_MODE_NORMAL, cp, nc, ap, nc);
            }
        }
        qsort(p_static, N, sizeof(float), cmp_float);
        qsort(p_vbi,    N, sizeof(float), cmp_float);
        const float p10_gain_db = 10.0f * log10f(p_vbi[N / 10] / (p_static[N / 10] + 1e-12f));
        const float p50_gain_db = 10.0f * log10f(p_vbi[N / 2]  / (p_static[N / 2]  + 1e-12f));
        printf("6-ant VBI probe vs static 4-ant (%s, %d frames): P10=%+.2f dB P50=%+.2f dB (probes=%u switches=%u)\n",
               scen ? "head-shadow Rayleigh" : "pure Rayleigh", N,
               p10_gain_db, p50_gain_db, st.probes, st.switches);
        if (scen == 0) {
            assert(p10_gain_db > 0.7f);
        } else {
            assert(p10_gain_db > 1.5f);
            assert(st.switches >= 15u && st.switches <= 120u);
        }
    }
}

int main(void)
{
    test_pin_roundtrip();
    test_hysteresis_and_dwell();
    test_racing_and_clip_guard();
    test_rayleigh_head_shadow_gain();
    puts("vbi_probe_test: PASS");
    return 0;
}
