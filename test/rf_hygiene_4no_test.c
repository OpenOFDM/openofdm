/* SPDX-License-Identifier: MIT */
/*
 * rf_hygiene_4no_test.c — Host verification for Ticket #4no (F-004):
 *   1. RXDFE0..3 inter-chain path-skew calibration (4-sample & 8-sample skew -> >1,250 deg ramp)
 *      across s2_cp_follow2, s2_cp_follow, s2_cp_mrc (including sub-band MMSE-IRC nulling under skew).
 *   2. Band-edge phase-turn extrapolation under dispersive analog LPF group-delay rolloff at +-11.7 MHz:
 *      verifies measurable outer-carrier EVM improvement vs naive constant-clamp reference.
 */
#include <assert.h>
#include <complex.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../fw/ant4/hook/s2/s2_cp_follow2.h"

typedef float complex cf;

static struct s2_cp_follow2 g_f2;
static struct s2_cp_follow  g_f1;
static struct s2_cp_mrc_engine g_eng;
static int16_t g_w[4 * 2048];
static uint8_t g_gpre[4 * 4 * S2_DEM_GPRE_ANT_OFF] __attribute__((aligned(8)));

static unsigned long long g_rng = 0x123456789abcdef0ull;
static unsigned rnd_u(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (unsigned)(g_rng >> 20); }
static float rnd_uni(void) { return (float)(rnd_u() & 0xffffu) / 65536.0f; }
static float rnd_gau(void) { return sqrtf(-2.0f * logf(rnd_uni() + 1e-6f)) * cosf(6.2831853f * rnd_uni()); }

struct chan_cfg {
    float delay_a[4];     /* per-antenna path delay (samples) */
    float amp_a[4];
    float edge_disp;      /* band-edge cubic phase dispersion (rad at |k|=444) */
    float noise;
    float jam_amp;        /* spatially coherent interferer passing through SAME RXDFE delays */
    float jam_phase[4];
};

static cf eval_chan(const struct chan_cfg *cfg, int a, int k)
{
    const float twopi = 6.283185307f;
    const float u = (float)k / 444.0f;
    /* Band-edge LPF group-delay dispersion (quartic/cubic steepening near |u| -> 1) */
    const float disp = cfg->edge_disp * (u * u * u * u * u);
    cf h = cexpf(I * (0.7f * (float)a + disp));
    h += 0.25f * cexpf(I * (1.9f * (float)a - twopi * 3.0f * (float)k / 1024.0f));
    return 0.06f * cfg->amp_a[a] * h * cexpf(-I * twopi * cfg->delay_a[a] * (float)k / 1024.0f);
}

static void synth_bank(const struct chan_cfg *cfg, int b, uint8_t uf[4], uint8_t ph[4], uint8_t good[4], float c[4], float g[4])
{
    const float twopi = 6.283185307f;
    for (int f = 0; f < 4; f++) {
        const int sym = 4 * b + f;
        uf[f] = (sym & 31) == 0;
        ph[f] = (uint8_t)((4 - (sym & 3)) & 3);
        good[f] = 1u;
        c[f] = 0.3f * (float)(sym & 7);
        g[f] = 0.002f;
        /* Coherent broadband jammer with random QPSK/Gaussian symbols per (sym, k), traversing SAME RXDFE delays */
        for (int a = 0; a < 4; a++) {
            int16_t *y = (int16_t *)(void *)(g_gpre + (unsigned)f * s2_dem_gpre_sym_stride(4u) + (unsigned)a * S2_DEM_GPRE_ANT_OFF);
            const int n = uf[f] ? 148 : 64;
            for (int i = 0; i < n; i++) {
                int k = 0;
                float s = 0.0f;
                if (i < 24) { k = k_s2_ofdm_pilots[i]; s = (float)k_s2_ofdm_pilot_signs[i]; }
                else if (i < 35) { k = -8 + (i - 24) + (i - 24 >= 8); s = 0.0f; }
                else {
                    const int m = uf[f] ? i - 35 : ph[f] + 4 * (i - 35);
                    k = -444 + 8 * m;
                    s = fo_comb_neg((uint32_t)m) ? -1.3333333f : 1.3333333f;
                    if (m > 111 || m == 55 || m == 56) s = 0.0f;
                    for (int p = 0; p < 24; p++) if (k_s2_ofdm_pilots[p] == k) s = 1.3333333f * (float)k_s2_ofdm_pilot_signs[p];
                }
                cf v = s * eval_chan(cfg, a, k) * cexpf(I * (c[f] + g[f] * (float)k + 0.04908738521f * (float)(k + 1)));
                if (cfg->jam_amp > 0.0f) {
                    /* Deterministic per-(sym, k) jammer symbol so all 4 antennas see the same interferer waveform */
                    unsigned h = (unsigned)(sym * 2654435761u ^ (unsigned)(k + 512) * 2246822519u);
                    float jr = ((h & 1u) ? 1.0f : -1.0f), ji = ((h & 2u) ? 1.0f : -1.0f);
                    cf jv = cfg->jam_amp * (jr + I * ji) * cexpf(I * (cfg->jam_phase[a] - twopi * cfg->delay_a[a] * (float)k / 1024.0f));
                    v += jv * cexpf(I * (c[f] + g[f] * (float)k + 0.04908738521f * (float)(k + 1)));
                }
                if (cfg->noise > 0.0f) v += cfg->noise * (rnd_gau() + I * rnd_gau());
                int32_t re = (int32_t)lrintf(crealf(v) * 32767.0f);
                int32_t im = (int32_t)lrintf(cimagf(v) * 32767.0f);
                y[2 * i]     = s2_clamp_i16(re);
                y[2 * i + 1] = s2_clamp_i16(im);
            }
        }
    }
}

/* Measure EVM (dB) over carrier subset [k_lo..k_hi] (or outer edges when outer_only != 0) */
static float measure_evm_db(const struct chan_cfg *cfg, int sh, float gc, int outer_only)
{
    cf z[889], m = 0;
    int cnt = 0;
    for (int j = 0; j < 889; j++) {
        const int k = j - 444, f = s2_demod_fft_bin(j, sh);
        z[j] = 0;
        if (k > -12 && k < 12) continue;
        for (int a = 0; a < 4; a++) {
            const cf W = (float)g_w[a * 2048 + 2 * f] + I * (float)g_w[a * 2048 + 2 * f + 1];
            z[j] += conjf(W) * eval_chan(cfg, a, k) * cexpf(I * (gc * (float)k + 0.04908738521f * (float)(k + 1)));
        }
        m += z[j];
        cnt++;
    }
    m /= (float)cnt;
    float err = 0.0f;
    int ecnt = 0;
    for (int j = 0; j < 889; j++) {
        const int k = j - 444;
        if (k > -12 && k < 12) continue;
        if (outer_only && (k > -420 && k < 420)) continue;
        err += cabsf(z[j] - m) * cabsf(z[j] - m);
        ecnt++;
    }
    return 10.0f * log10f(err / (float)ecnt / (cabsf(m) * cabsf(m) + 1e-30f));
}

/* Measure jammer SINR (dB) for a spatially coherent jammer traversing the same RXDFE delays */
static float measure_jammer_sinr_db(const struct chan_cfg *cfg, int sh, float gc)
{
    const float twopi = 6.283185307f;
    float sig_p = 0.0f, jam_p = 0.0f;
    int cnt = 0;
    for (int j = 0; j < 889; j++) {
        const int k = j - 444, f = s2_demod_fft_bin(j, sh);
        if (k > -12 && k < 12) continue;
        cf zs = 0, zj = 0;
        for (int a = 0; a < 4; a++) {
            const cf W = (float)g_w[a * 2048 + 2 * f] + I * (float)g_w[a * 2048 + 2 * f + 1];
            const cf rot = cexpf(I * (gc * (float)k + 0.04908738521f * (float)(k + 1)));
            zs += conjf(W) * eval_chan(cfg, a, k) * rot;
            zj += conjf(W) * (cfg->jam_amp * sqrtf(2.0f) * cexpf(I * (cfg->jam_phase[a] - twopi * cfg->delay_a[a] * (float)k / 1024.0f))) * rot;
        }
        sig_p += cabsf(zs) * cabsf(zs);
        jam_p += cabsf(zj) * cabsf(zj);
        cnt++;
    }
    return 10.0f * log10f((sig_p / (float)cnt) / (jam_p / (float)cnt + 1e-30f));
}

static void test_rxdfe_path_skew(void)
{
    static const float k_noise[4] = { 1e-6f, 1e-6f, 1e-6f, 1e-6f };
    const float gc = 0.002f;

    /* 1A. 4-sample RXDFE inter-chain skew (ants 0,1 = 0 samp, ants 2,3 = +4 samp -> >1,250 deg ramp) */
    struct chan_cfg cfg = {
        .delay_a = { 0.0f, 0.0f, 4.0f, 4.0f },
        .amp_a   = { 1.0f, 0.9f, 0.95f, 0.85f },
        .edge_disp = 0.0f, .noise = 0.0005f, .jam_amp = 0.0f,
    };
    s2_cp_follow2_reset(&g_f2);
    s2_cp_mrc_engine_reset(&g_eng, 4u, -1, 12u, 1u, 1u);
    uint8_t uf[4], ph[4], good[4];
    float c[4], g[4];
    for (int b = 0; b < 32; b++) {
        synth_bank(&cfg, b, uf, ph, good, c, g);
        s2_cp_follow2_bank(&g_f2, (uint32_t)b, g_gpre, 4u, uf, ph, ph, good, c, g, 0, 0);
    }
    s2_cp_follow2_weights(&g_f2, &g_eng, gc, 0u, k_noise, g_w, 0, 0);
    const float evm4 = measure_evm_db(&cfg, -1, gc, 0);
    const float d_est_02 = (g_f2.t.dturn[2] - g_f2.t.dturn[0]) * (1024.0f / 6.283185307f);
    printf("RXDFE 4-samp skew (follow2): has_skew=%u est_delta=%.2f samp (true -4.00) EVM=%.2f dB\n",
           g_f2.t.has_skew, d_est_02, evm4);
    assert(g_f2.t.has_skew == 1u);
    assert(fabsf(fabsf(d_est_02) - 4.0f) < 0.35f);
    assert(evm4 < -30.0f);

    /* 1B. Extreme 8-sample heterogeneous skew (-2, 0, +4, +6 samples) on BOTH follow2 and follow1 */
    struct chan_cfg cfg8 = {
        .delay_a = { -2.0f, 0.0f, 4.0f, 6.0f },
        .amp_a   = { 1.0f, 0.85f, 0.9f, 0.8f },
        .edge_disp = 0.0f, .noise = 0.0005f, .jam_amp = 0.0f,
    };
    s2_cp_follow2_reset(&g_f2);
    s2_cp_follow_reset(&g_f1);
    for (int b = 0; b < 32; b++) {
        synth_bank(&cfg8, b, uf, ph, good, c, g);
        s2_cp_follow2_bank(&g_f2, (uint32_t)b, g_gpre, 4u, uf, ph, ph, good, c, g, 0, 0);
        s2_cp_follow_bank(&g_f1, g_gpre, 4u, uf, ph, ph, good, c, g, 0, 0);
    }
    s2_cp_follow2_weights(&g_f2, &g_eng, gc, 0u, k_noise, g_w, 0, 0);
    const float evm8_f2 = measure_evm_db(&cfg8, -1, gc, 0);
    s2_cp_follow_weights(&g_f1, &g_eng, gc, 0u, k_noise, g_w, 0, 0);
    const float evm8_f1 = measure_evm_db(&cfg8, -1, gc, 0);
    printf("RXDFE 8-samp skew (-2,0,+4,+6): follow2=%.2f dB follow1=%.2f dB\n", evm8_f2, evm8_f1);
    assert(g_f2.t.has_skew == 1u && g_f1.has_skew == 1u);
    assert(evm8_f2 < -28.0f && evm8_f1 < -28.0f);

    /* 1C. Sub-band MMSE-IRC jammer nulling MUST remain sharp under 4-sample RXDFE skew! */
    struct chan_cfg cfg_jam = {
        .delay_a   = { 0.0f, 0.0f, 4.0f, 4.0f },
        .amp_a     = { 1.0f, 0.95f, 0.9f, 0.85f },
        .edge_disp = 0.0f, .noise = 0.0005f,
        .jam_amp   = 0.08f, /* strong jammer (~0 dB raw SIR) */
        .jam_phase = { 0.2f, 1.7f, -0.8f, 2.5f },
    };
    s2_cp_follow2_reset(&g_f2);
    for (int b = 0; b < 32; b++) {
        synth_bank(&cfg_jam, b, uf, ph, good, c, g);
        s2_cp_follow2_bank(&g_f2, (uint32_t)b, g_gpre, 4u, uf, ph, ph, good, c, g, 0, 0);
    }
    s2_cp_follow2_weights(&g_f2, &g_eng, gc, 0u, k_noise, g_w, 0, 0);
    const float sinr = measure_jammer_sinr_db(&cfg_jam, -1, gc);
    printf("RXDFE 4-samp skew + 0 dB jammer (IRC): active_irc=%u post-IRC SINR=%.1f dB\n",
           g_f2.irc.active_irc, sinr);
    assert(g_f2.irc.active_irc == 1u);
    assert(sinr > 18.0f);

    /* 1D. Unskewed fast path stays has_skew == 0 (zero overhead), and dead antenna falls back safely */
    struct chan_cfg cfg_flat = {
        .delay_a = { 3.0f, 3.0f, 3.0f, 3.0f },
        .amp_a   = { 1.0f, 0.9f, 0.8f, 0.0f },
        .edge_disp = 0.0f, .noise = 0.0005f, .jam_amp = 0.0f,
    };
    s2_cp_follow2_reset(&g_f2);
    for (int b = 0; b < 16; b++) {
        synth_bank(&cfg_flat, b, uf, ph, good, c, g);
        s2_cp_follow2_bank(&g_f2, (uint32_t)b, g_gpre, 4u, uf, ph, ph, good, c, g, 0, 0);
    }
    s2_cp_follow2_weights(&g_f2, &g_eng, gc, 0u, k_noise, g_w, 0, 0);
    const float evm_dead = measure_evm_db(&cfg_flat, -1, gc, 0);
    printf("Unskewed + dead ant3: has_skew=%u EVM=%.2f dB\n", g_f2.t.has_skew, evm_dead);
    assert(g_f2.t.has_skew == 0u);
    assert(evm_dead < -30.0f);

    /* 1E. s2_cp_mrc.h agree_lin stays high under 16-sample inter-chain skew */
    struct chan_cfg cfg16 = {
        .delay_a = { 0.0f, 0.0f, 16.0f, 16.0f },
        .amp_a   = { 1.0f, 1.0f, 1.0f, 1.0f },
        .edge_disp = 0.0f, .noise = 0.0005f, .jam_amp = 0.0f,
    };
    s2_cp_mrc_engine_reset(&g_eng, 4u, -1, 0u, 1u, 1u);
    for (int b = 0; b < 8; b++) {
        synth_bank(&cfg16, b, uf, ph, good, c, g);
        uint32_t si[4] = { (uint32_t)(4*b), (uint32_t)(4*b+1), (uint32_t)(4*b+2), (uint32_t)(4*b+3) };
        s2_cp_mrc_engine_ingest_bank_g(&g_eng, g_gpre, 4u, si, uf, ph, ph, good, c, g);
    }
    float zref[4][24];
    memset(zref, 0, sizeof zref);
    s2_cp_mrc_engine_build_weights(&g_eng, 0, gc, 0u, k_noise, zref, zref, g_w, 0, 0);
    const float evm16_mrc = measure_evm_db(&cfg16, -1, gc, 0);
    printf("s2_cp_mrc 16-samp skew: known_mode=%u agree_coh=%.3f EVM=%.2f dB\n",
           g_eng.known_mode, g_eng.agree_coh, evm16_mrc);
    assert(g_eng.known_mode == 1u && g_eng.agree_coh > 0.85f);
    assert(evm16_mrc < -25.0f);
}

static void test_band_edge_extrapolation(void)
{
    /* 2A. Direct unit comparison of s2_cp_edge_ghost vs naive constant clamp (h[-1]=h[0])
     *     on a realistic band-edge phase turn (30 deg/comb = steep +-11.7 MHz analog LPF rolloff). */
    uint32_t h[S2_FOLLOW_N];
    const float turn_edge = 0.5235988f; /* 30 deg per comb bin at band edge */
    for (int n = 0; n < S2_FOLLOW_N; n++) {
        float phi = (n < 8) ? (-(float)n * turn_edge)
                  : (n > 103) ? ((float)(n - 103) * turn_edge)
                  : 0.0f;
        h[n] = fo_q15(0.8f * cosf(phi), 0.8f * sinf(phi));
    }
    const uint32_t g_lo = s2_cp_edge_ghost(h, 1);
    const uint32_t g_hi = s2_cp_edge_ghost(h, 0);
    /* 3-tap smoothed value at n=0 and n=111: compare phase error of ghost vs clamp */
    const uint32_t m_new_lo = fo_half(h[0], fo_half(g_lo, h[1]));
    const uint32_t m_old_lo = fo_half(h[0], fo_half(h[0], h[1]));
    const float ph_true_lo = 0.0f;
    const float ph_new_lo = atan2f((float)((int32_t)m_new_lo >> 16), (float)(int16_t)m_new_lo) - ph_true_lo;
    const float ph_old_lo = atan2f((float)((int32_t)m_old_lo >> 16), (float)(int16_t)m_old_lo) - ph_true_lo;
    const uint32_t m_new_hi = fo_half(h[111], fo_half(h[110], g_hi));
    const uint32_t m_old_hi = fo_half(h[111], fo_half(h[110], h[111]));
    const float ph_true_hi = 8.0f * turn_edge;
    const float ph_new_hi = s2_wrapf(atan2f((float)((int32_t)m_new_hi >> 16), (float)(int16_t)m_new_hi) - ph_true_hi);
    const float ph_old_hi = s2_wrapf(atan2f((float)((int32_t)m_old_hi >> 16), (float)(int16_t)m_old_hi) - ph_true_hi);
    printf("Band-edge 30 deg/comb phase error: left %.2f deg (was %.2f deg), right %.2f deg (was %.2f deg)\n",
           fabsf(ph_new_lo) * 57.2958f, fabsf(ph_old_lo) * 57.2958f,
           fabsf(ph_new_hi) * 57.2958f, fabsf(ph_old_hi) * 57.2958f);
    assert(fabsf(ph_new_lo) < 0.02f && fabsf(ph_old_lo) > 0.12f);
    assert(fabsf(ph_new_hi) < 0.02f && fabsf(ph_old_hi) > 0.12f);

    /* 2B. End-to-end outer-carrier EVM on dispersive analog LPF channel (follow2 + s2_cp_mrc) */
    static const float k_noise[4] = { 1e-6f, 1e-6f, 1e-6f, 1e-6f };
    const float gc = 0.002f;
    struct chan_cfg cfg_disp = {
        .delay_a   = { 2.0f, 2.0f, 2.0f, 2.0f },
        .amp_a     = { 1.0f, 0.9f, 0.85f, 0.95f },
        .edge_disp = 3.5f, /* strong analog LPF phase steepening at +-11.7 MHz edges */
        .noise     = 0.0005f,
        .jam_amp   = 0.0f,
    };
    s2_cp_follow2_reset(&g_f2);
    s2_cp_mrc_engine_reset(&g_eng, 4u, -1, 12u, 1u, 1u);
    uint8_t uf[4], ph[4], good[4];
    float c[4], g[4];
    for (int b = 0; b < 32; b++) {
        synth_bank(&cfg_disp, b, uf, ph, good, c, g);
        s2_cp_follow2_bank(&g_f2, (uint32_t)b, g_gpre, 4u, uf, ph, ph, good, c, g, 0, 0);
        if (b < 8) {
            uint32_t si[4] = { (uint32_t)(4*b), (uint32_t)(4*b+1), (uint32_t)(4*b+2), (uint32_t)(4*b+3) };
            s2_cp_mrc_engine_ingest_bank_g(&g_eng, g_gpre, 4u, si, uf, ph, ph, good, c, g);
        }
    }
    s2_cp_follow2_weights(&g_f2, &g_eng, gc, 0u, k_noise, g_w, 0, 0);
    const float evm_f2_outer = measure_evm_db(&cfg_disp, -1, gc, 1);
    const float evm_f2_all   = measure_evm_db(&cfg_disp, -1, gc, 0);

    float zref[4][24];
    memset(zref, 0, sizeof zref);
    s2_cp_mrc_engine_build_weights(&g_eng, 0, gc, 0u, k_noise, zref, zref, g_w, 0, 0);
    const float evm_mrc_outer = measure_evm_db(&cfg_disp, -1, gc, 1);
    const float evm_mrc_all   = measure_evm_db(&cfg_disp, -1, gc, 0);

    printf("Dispersive LPF edge (3.5 rad): follow2 outer=%.2f dB (all=%.2f dB), mrc outer=%.2f dB (all=%.2f dB)\n",
           evm_f2_outer, evm_f2_all, evm_mrc_outer, evm_mrc_all);
    assert(evm_f2_outer < -35.0f && evm_f2_all < -35.0f);
    assert(evm_mrc_outer < -35.0f && evm_mrc_all < -25.0f);
}

int main(void)
{
    test_rxdfe_path_skew();
    test_band_edge_extrapolation();
    puts("rf_hygiene_4no_test: PASS");
    return 0;
}
