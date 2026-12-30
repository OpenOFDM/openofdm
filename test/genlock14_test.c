/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Host unit & closed-loop simulation test for Genlock 1+4 (pre-lock 60Hz + bounded VOP0 VFP snap + media0_pll):
 *   cc -O2 -std=gnu11 -Iview -Igen test/genlock14_test.c view/vfp_snap.c -lm -o /tmp/genlock14_test && /tmp/genlock14_test
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ofdm_mode.h"
#include "genlock.h"
#include "panel_first.h"
#include "vfp_snap.h"

#ifndef OFDM_T
#define OFDM_T 1056
#endif
static double test_panel_cycle_us(const ofdm_mode_t *m) {
    double c = ofdm_mode_cycle(m) * (OFDM_T * 1.0) / ofdm_band_msps(m->band) / m->long_every;
    return c > 30000.0 ? c / 2.0 : c;
}

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

static int test_vfp_registers(void) {
    uint32_t regs[16];
    memset(regs, 0, sizeof regs);

    /* 1. Reject when OUT_EN == 0 */
    regs[0] = 0;
    regs[1] = (1080u << 16) | 1920u;
    regs[3] = (44u << 16) | 3465u;
    regs[4] = (48u << 16) | 14u;
    regs[5] = (2u << 16) | 1144u;
    CHECK(vfp_snap_open_mem(regs, 3465, 1144) < 0);
    CHECK(!vfp_snap_is_open());

    /* 2. Accept exact N encoding, verify bounded write + CFG_DONE + restore */
    regs[0] = 1;
    CHECK(vfp_snap_open_mem(regs, 3465, 1144) == 0);
    CHECK(vfp_snap_is_open());
    vfp_snap_info_t info;
    vfp_snap_get_info(&info);
    CHECK(info.minus1 == 0 && info.base_vfp == 48 && info.base_vtot == 1144 && info.max_dv == (1241 - 1144));

    int dv = vfp_snap_set_delta(32);
    CHECK(dv == 32);
    CHECK(regs[4] == ((uint32_t)(48 + 32) << 16 | 14u));
    CHECK(regs[5] == ((2u << 16) | (uint32_t)(1144 + 32)));
    CHECK(regs[8] == 1u); /* CFG_DONE */
    CHECK(vfp_snap_check_intact() == 0);

    /* 3. Clamp to max_dv (1241 - 1144 = 97) even if asked for 128 */
    dv = vfp_snap_set_delta(128);
    CHECK(dv == 97);
    CHECK((regs[5] & 0xffffu) == 1241u);

    /* 4. Detect kernel overwrite of FMT3 */
    regs[4] = (16u << 16) | 14u;
    CHECK(vfp_snap_check_intact() < 0);
    CHECK(vfp_snap_set_delta(16) < 0);

    /* 5. Restore & close */
    vfp_snap_close();
    CHECK(!vfp_snap_is_open());
    CHECK(regs[4] == ((48u << 16) | 14u));
    CHECK(regs[5] == ((2u << 16) | 1144u));

    /* 6. Accept N-1 encoding & test async-signal-safe crash handler */
    memset(regs, 0, sizeof regs);
    regs[0] = 1;
    regs[1] = (1080u << 16) | 1920u;
    regs[3] = (43u << 16) | 3464u;
    regs[4] = (47u << 16) | 13u;
    regs[5] = (1u << 16) | 1143u;
    CHECK(vfp_snap_open_mem(regs, 3465, 1144) == 0);
    CHECK(vfp_snap_set_delta(32) == 32);
    vfp_snap_crash();
    CHECK(regs[4] == ((47u << 16) | 13u));
    CHECK(regs[5] == ((1u << 16) | 1143u));
    CHECK(!vfp_snap_is_open());
    vfp_snap_close();
    return 0;
}

static int test_phase_snap_and_no_disarmed(double init_offset_ms, int ground_mode, int hw_vfp_works) {
    genlock_t g;
    memset(&g, 0, sizeof g);
    g.fast_mode = 1;
    g.pll_lock = 1;

    /* Stage 1: pre-lock 60 Hz at channel open (3465 x 1144 @ 237.6 MHz -> 16683.333 us) */
    const int h = 3465, v = 1144;
    const double T_nom = (double)h * (double)v / BEAM_PIXELS;
    const double row_us = (double)h / BEAM_PIXELS;
    gl_prelock_done(&g, h, v, T_nom, 130.0);

    uint32_t regs[16];
    memset(regs, 0, sizeof regs);
    regs[0] = 1;
    regs[1] = (1080u << 16) | 1920u;
    regs[3] = (44u << 16) | (uint32_t)h;
    regs[4] = (48u << 16) | 14u;
    regs[5] = (2u << 16) | (uint32_t)v;
    CHECK(vfp_snap_open_mem(regs, h, v) == 0);
    g.vfp_state = VFP_STATE_IDLE;

    /* Camera runs at +15 ppm slower than nominal 60 Hz, starting with random phase offset */
    const double T_cam = T_nom * (1.0 + 15e-6);
    double t_cam = 1000000.0;
    double t_panel = t_cam + init_offset_ms * 1000.0;
    beam_t bm = { .own = T_nom, .at = t_panel, .steady = BEAM_STEADY };

    /* Feed 2.5 seconds of camera frames so gl_begin establishes g.m >= 2 */
    for (int f = 0; f < 150; f++) {
        gl_begin(&g, T_nom, t_cam);
        gl_need(&g, t_cam + 500.0);
        t_cam += T_cam;
        t_panel += T_nom;
        bm.at = t_panel;
    }
    CHECK(g.m >= 2);

    /* Ensure gl_panel NEVER asks for GL_SET even when armed (ground=0) or unknown (ground=-1) */
    CHECK(gl_panel(&g, &bm, 1, ground_mode, t_cam) == GL_HELD);

    /* Now run Stage 2 (VFP snap) + Stage 3 (media0_pll) frame by frame */
    double pll_ppm = 0.0;
    int locked_frame = -1;
    int streak = 0;
    int vfp_prev_dv = 0;
    double vfp_prev_at = 0.0;

    for (int f = 0; f < 1800; f++) { /* up to 30 s */
        gl_begin(&g, T_nom, t_cam);
        gl_need(&g, t_cam + 500.0);
        const double x = gl_slack(&g, &bm);

        /* gl_panel must NEVER trigger a mid-video modeset */
        int act = gl_panel(&g, &bm, 1, ground_mode, t_cam);
        CHECK(act != GL_SET);

        int vfp_active = 0;
        if (g.vfp_state != VFP_STATE_DONE && g.vfp_state != VFP_STATE_FALLBACK_PLL) {
            if (vfp_prev_dv > 0 && vfp_prev_at > 0.0) {
                double dt_v = bm.at - vfp_prev_at;
                double meas = dt_v - floor(dt_v / T_nom + 0.5) * T_nom;
                g.vfp_exp_us += vfp_prev_dv * row_us;
                g.vfp_meas_us += meas;
                if (g.vfp_exp_us >= 1200.0 && g.vfp_meas_us < 0.20 * g.vfp_exp_us) {
                    vfp_snap_restore();
                    vfp_prev_dv = 0;
                    g.vfp_state = VFP_STATE_FALLBACK_PLL;
                    g.vfp_verified = -1;
                } else if (g.vfp_exp_us >= 800.0 && g.vfp_meas_us >= 0.35 * g.vfp_exp_us) {
                    g.vfp_verified = 1;
                }
            }
            if (g.vfp_state != VFP_STATE_FALLBACK_PLL) {
                int dv = gl_vfp_plan(x, T_nom, row_us, 32);
                if (dv > 0) {
                    CHECK(vfp_snap_set_delta(dv) == dv);
                    vfp_active = 1;
                    vfp_prev_dv = dv;
                    vfp_prev_at = bm.at;
                    g.vfp_steps++;
                    g.vfp_lines_total += (uint32_t)dv;
                    g.vfp_state = VFP_STATE_ACTIVE;
                } else {
                    vfp_snap_restore();
                    vfp_prev_dv = 0;
                    g.vfp_state = VFP_STATE_DONE;
                }
            }
        }

        if (!vfp_active) {
            pll_ppm = gl_pll_step(&g, &bm, T_nom * 1e-6);
            if (fabs(x) <= GL_LOCK_BAND_US) {
                if (++streak >= GL_LOCK_STREAK && locked_frame < 0) locked_frame = f;
            } else {
                streak = 0;
            }
        } else {
            pll_ppm = 0.0;
        }

        /* Advance simulated camera & panel clocks by 1 frame */
        t_cam += T_cam;
        double panel_step = T_nom / (1.0 + pll_ppm * 1e-6);
        if (vfp_active && hw_vfp_works) panel_step += (double)vfp_prev_dv * row_us;
        t_panel += panel_step;
        bm.at = t_panel;
    }

    const double final_x = gl_slack(&g, &bm);
    vfp_snap_close();

    printf("  init=%+5.1fms gnd=%2d hw_vfp=%d -> locked_in=%5.0fms final_slack=%+5.0fus vfp=%s(steps=%u,ver=%d) blinks=0\n",
           init_offset_ms, ground_mode, hw_vfp_works,
           locked_frame >= 0 ? locked_frame * T_nom * 1e-3 : -1.0,
           final_x, vfp_snap_state_name(g.vfp_state), g.vfp_steps, g.vfp_verified);

    CHECK(locked_frame >= 0);
    CHECK(fabs(final_x) < 100.0);
    if (hw_vfp_works) {
        CHECK(g.vfp_state == VFP_STATE_DONE);
        /* Worst-case phase offset must lock in < 1.2 s with HW VFP snap! */
        CHECK(locked_frame * T_nom * 1e-3 < 1200.0);
    } else {
        /* If HW ignores VFP, must cleanly detect, restore FMT3, and fall back to PLL! */
        CHECK(g.vfp_state == VFP_STATE_FALLBACK_PLL);
        CHECK(g.vfp_verified == -1);
    }
    return 0;
}

/* #207(d): Real G3 camera-rates.txt keys (16666921, 16666222) and empty fallback to 720p60 panel_cycle_us (NOT NTSC). */
static int test_real_camera_rates_keys(void) {
    const double def720 = test_panel_cycle_us(&OFDM_MODE_720P60);
    CHECK(fabs(def720 - 16666.920635) < 0.01);

    /* 1. Empty rates_t falls back to 720p60 panel_cycle_us (~59.999 Hz), well within +-200 ppm of both real cameras */
    rates_t empty = { .n = 0 };
    double T_pre = rate_prelock_us(&empty, def720);
    CHECK(fabs(T_pre - def720) < 1e-6);
    int h = 0, v = 0;
    gl_timing(T_pre, 16000.0 / 1080.0, &h, &v);
    double P = (double)h * (double)v / BEAM_PIXELS;
    double cam[2] = { 16666.921 * (1.0 - 5.9e-6), 16666.222 * (1.0 + 31.2e-6) };
    for (int i = 0; i < 2; i++) {
        double err = gl_fit(P, cam[i]);
        CHECK(fabs(err) < 80.0); /* easily inside GL_PLL_MAX_PPM=200 */
    }

    /* 2. Real camera-rates.txt with both 16666921 and 16666222 + a 90 Hz key (must ignore 90 Hz and pick latest 60 Hz) */
    const char *path = "/tmp/genlock14_real_rates.txt";
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    fprintf(f, "16666921 -5.9\n16666222 31.2\n11114667 4.0\n");
    fclose(f);
    rates_t r;
    rates_read(&r, path);
    remove(path);
    CHECK(r.n == 3);
    T_pre = rate_prelock_us(&r, def720);
    /* Latest 60 Hz key in 16.60..16.75 ms is 16666222 (+31.2 ppm) */
    CHECK(fabs(T_pre - 16666.222 * (1.0 + 31.2e-6)) < 0.01);

    /* Updating 16666921 moves it to the end -> becomes the new latest */
    rate_put(&r, 16666.921, -5.9);
    T_pre = rate_prelock_us(&r, def720);
    CHECK(fabs(T_pre - 16666.921 * (1.0 - 5.9e-6)) < 0.01);
    printf("  real camera-rates.txt keys + 720p60 fallback: PASS (prelock=%.3f us, both real cams <80 ppm)\n", T_pre);
    return 0;
}

/* #207(d): Prelock at 59.94 Hz (3365x1178) with a 60.00 Hz camera (+993 ppm off):
 *   - Armed (ground=0): must NOT blink in flight (GL_LEAVE).
 *   - Ground (ground=1) or startup (ground=-1): allows ONE corrective modeset to 60.00 Hz, reopens VFP base, locks <1.2 s! */
static int test_prelock_5994_vs_6000_camera(void) {
    genlock_t g;
    memset(&g, 0, sizeof g);
    g.fast_mode = 1;
    g.pll_lock = 1;

    /* Force 59.94 Hz prelock */
    int h = 0, v = 0;
    gl_timing(16683.333, 16000.0 / 1080.0, &h, &v);
    double T_pre = (double)h * (double)v / BEAM_PIXELS;
    gl_prelock_done(&g, h, v, T_pre, 120.0);

    const double T0_cam = test_panel_cycle_us(&OFDM_MODE_720P60);
    const double T_cam  = T0_cam * (1.0 - 5.9e-6); /* real G3 camera #1: 59.9994 Hz */
    double t_cam = 1000000.0;
    double t_panel = t_cam + 5200.0;
    beam_t bm = { .own = T_pre, .at = t_panel, .steady = BEAM_STEADY };

    for (int f = 0; f < 130; f++) {
        gl_begin(&g, T0_cam, t_cam);
        gl_need(&g, t_cam + 500.0);
        if (!g.set || g.due) gl_timing(gl_period(&g) * gl_slower(&g), 16000.0 / 1080.0, &g.h, &g.v);
        t_cam += T_cam; t_panel += bm.own; bm.at = t_panel;
    }
    CHECK(g.m >= 2);
    CHECK(gl_fast_out_of_reach(&g, &bm));
    CHECK(gl_watch(&g, &bm) == 1);

    /* Armed (ground=0): MUST NOT modeset in flight! */
    CHECK(gl_panel(&g, &bm, 1, 0, t_cam) == GL_LEAVE);

    /* Ground (ground=1): allows ONE corrective modeset to the 60.00 Hz timing */
    CHECK(gl_panel(&g, &bm, 1, 1, t_cam) == GL_SET);
    int h2 = g.h, v2 = g.v;
    double T_new = (double)h2 * (double)v2 / BEAM_PIXELS;
    CHECK(fabs(gl_fit(T_new, T_cam)) < 50.0);
    gl_done(&g, 1);
    CHECK(g.fast_corrected == 1);
    bm.own = T_new;

    /* Reopen VFP snap on the new (h2, v2) base and verify lock in <1.2 s with 0 further modesets */
    uint32_t regs[16];
    memset(regs, 0, sizeof regs);
    regs[0] = 1;
    regs[1] = (1080u << 16) | 1920u;
    regs[3] = (44u << 16) | (uint32_t)h2;
    regs[4] = (48u << 16) | 14u;
    regs[5] = (2u << 16) | (uint32_t)v2;
    CHECK(vfp_snap_open_mem(regs, h2, v2) == 0);
    g.vfp_state = VFP_STATE_IDLE;
    g.vfp_steps = 0; g.vfp_lines_total = 0; g.vfp_exp_us = 0.0; g.vfp_meas_us = 0.0;

    const double row_us = (double)h2 / BEAM_PIXELS;
    int locked_frame = -1, streak = 0;
    double pll_ppm = 0.0;
    for (int f = 0; f < 300; f++) {
        gl_begin(&g, T0_cam, t_cam);
        gl_need(&g, t_cam + 500.0);
        CHECK(gl_panel(&g, &bm, 1, 1, t_cam) == GL_HELD); /* never a 2nd modeset */
        double x = gl_slack(&g, &bm);
        int vfp_active = 0;
        if (g.vfp_state != VFP_STATE_DONE) {
            int dv = gl_vfp_plan(x, T_new, row_us, 32);
            if (dv > 0) {
                CHECK(vfp_snap_set_delta(dv) == dv);
                vfp_active = 1;
                g.vfp_state = VFP_STATE_ACTIVE;
                t_panel += dv * row_us;
            } else {
                vfp_snap_restore();
                g.vfp_state = VFP_STATE_DONE;
            }
        }
        if (!vfp_active) {
            pll_ppm = gl_pll_step(&g, &bm, T_new * 1e-6);
            if (fabs(x) <= GL_LOCK_BAND_US) {
                if (++streak >= GL_LOCK_STREAK && locked_frame < 0) locked_frame = f;
            } else streak = 0;
        } else pll_ppm = 0.0;
        t_cam += T_cam;
        t_panel += T_new / (1.0 + pll_ppm * 1e-6);
        bm.at = t_panel;
    }
    double fin_x = gl_slack(&g, &bm);
    vfp_snap_close();
    CHECK(locked_frame >= 0 && locked_frame * T_new * 1e-3 < 1200.0 && fabs(fin_x) < 100.0);
    printf("  prelock 59.94 vs 60.00 camera: PASS (armed=GL_LEAVE, ground=1 modeset %dx%d, locked in %.0f ms, final=%+.0f us)\n",
           h2, v2, locked_frame * T_new * 1e-3, fin_x);
    return 0;
}

/* #207(d): Camera swap after VFP DONE resets snap/lock state (while jumps of same camera keep DONE). */
static int test_camera_swap_after_done(void) {
    genlock_t g;
    memset(&g, 0, sizeof g);
    g.fast_mode = 1; g.pll_lock = 1;
    const double T0 = test_panel_cycle_us(&OFDM_MODE_720P60);
    int h = 0, v = 0;
    gl_timing(T0, 16000.0 / 1080.0, &h, &v);
    double T_nom = (double)h * (double)v / BEAM_PIXELS;
    gl_prelock_done(&g, h, v, T_nom, 110.0);

    /* Simulate locked camera #1 with VFP DONE */
    g.T0 = T0;
    g.vfp_state = VFP_STATE_DONE;
    g.locked_once = 1;
    g.first_video_us = 1234567;
    g.fast_corrected = 1;

    /* 1. Jumps on SAME camera (T0 unchanged, fresh==0): MUST preserve DONE & locked_once */
    g.fresh = 0;
    gl_camera(&g, T0);
    CHECK(g.vfp_state == VFP_STATE_DONE && g.locked_once == 1 && g.first_video_us == 1234567 && g.fast_corrected == 1);

    /* 2. Same-T0 camera swap after >GL_PAUSE (fresh==1): MUST reset VFP to IDLE & locked_once to 0 */
    g.fresh = 1;
    gl_camera(&g, T0);
    CHECK(g.vfp_state == VFP_STATE_IDLE && g.locked_once == 0 && g.first_video_us == 0 && g.fast_corrected == 0);

    /* 3. Different-T0 camera swap (720p60 -> 960x720p60): MUST reset VFP to IDLE & locked_once to 0 */
    g.vfp_state = VFP_STATE_DONE; g.locked_once = 1; g.fresh = 0;
    gl_camera(&g, test_panel_cycle_us(&OFDM_MODE_960X720P60));
    CHECK(g.vfp_state == VFP_STATE_IDLE && g.locked_once == 0);

    /* 4. Hardware UNSUPPORTED/FALLBACK_PLL stays latched across new camera (don't re-probe dead HW) */
    g.vfp_state = VFP_STATE_UNSUPPORTED; g.fresh = 1;
    gl_camera(&g, T0);
    CHECK(g.vfp_state == VFP_STATE_UNSUPPORTED);
    printf("  camera swap after DONE (same-cam jump keeps DONE, new cam resets to IDLE): PASS\n");
    return 0;
}

/* #207(d): 540p90 camera after 60 Hz prelock: out-of-reach triggers 1 modeset on ground (never armed), locks at 90 Hz. */
static int test_540p90_after_60hz_prelock(void) {
    genlock_t g;
    memset(&g, 0, sizeof g);
    g.fast_mode = 1; g.pll_lock = 1;

    /* Stage 1: prelock at 60 Hz */
    int h60 = 0, v60 = 0;
    gl_timing(test_panel_cycle_us(&OFDM_MODE_720P60), 16000.0 / 1080.0, &h60, &v60);
    double T60 = (double)h60 * (double)v60 / BEAM_PIXELS;
    gl_prelock_done(&g, h60, v60, T60, 125.0);

    /* Now a 540p90 camera arrives (11114.667 us = 89.97 Hz) */
    const double T0_90 = test_panel_cycle_us(&OFDM_MODE_540P90);
    CHECK(gl_can(T0_90, 1) && !gl_can(T0_90, 0));
    double t_cam = 2000000.0, t_panel = t_cam + 3000.0;
    beam_t bm = { .own = T60, .at = t_panel, .steady = BEAM_STEADY };

    for (int f = 0; f < 190; f++) {
        gl_begin(&g, T0_90, t_cam);
        gl_need(&g, t_cam + 400.0);
        if (!g.set || g.due) gl_timing(gl_period(&g) * gl_slower(&g), 10600.0 / 1080.0, &g.h, &g.v);
        t_cam += T0_90; t_panel += bm.own; bm.at = t_panel;
    }
    CHECK(g.m >= 2);
    CHECK(gl_fast_out_of_reach(&g, &bm));
    CHECK(gl_watch(&g, &bm) == 1);
    /* Armed: never blink in flight */
    CHECK(gl_panel(&g, &bm, 1, 0, t_cam) == GL_LEAVE);
    /* Ground / startup: ONE corrective modeset to 90 Hz */
    CHECK(gl_panel(&g, &bm, 1, 1, t_cam) == GL_SET);
    double T90 = (double)g.h * (double)g.v / BEAM_PIXELS;
    CHECK(fabs(gl_fit(T90, T0_90)) < 50.0);
    gl_done(&g, 1);
    bm.own = T90;
    CHECK(!gl_fast_out_of_reach(&g, &bm));
    CHECK(gl_panel(&g, &bm, 1, 1, t_cam) == GL_HELD);
    printf("  540p90 after 60Hz prelock: PASS (armed=GL_LEAVE, ground=1 modeset %dx%d %.3f Hz -> GL_HELD)\n",
           g.h, g.v, 1e6 / T90);
    return 0;
}

/* #215 regression test: buffered modes (Normal / Long Range, pll_lock=0, direct=0) with genlock_fast=1
 * MUST learn g.req (~3.63 ms, >= GL_HAND) after prelock so gl_follow locks to t_pic + want (NOT t_pic + 0.00 ms!). */
static int test_buffered_mode_fast_genlock(void) {
    genlock_t g;
    memset(&g, 0, sizeof g);
    g.fast_mode = 1;
    g.pll_lock = 0; /* Normal / Long Range: buffered gl_follow, NOT pll_lock */
    gl_lock(&g, 1);

    const double T0 = test_panel_cycle_us(&OFDM_MODE_720P60);
    const double T_cam = T0 * (1.0 - 5.0e-6);
    int h = 0, v = 0;
    gl_timing_rows(T0, 16000.0 / 1080.0, &h, &v);
    const double T_nom = (double)h * (double)v / BEAM_PIXELS;
    gl_prelock_done(&g, h, v, T_nom, 180.0);
    CHECK(g.set == 1 && g.req == 0.0);

    double t_cam = 1000000.0;
    double t_panel = t_cam + 8000.0;
    beam_t bm = { .own = T_nom, .at = t_panel, .steady = BEAM_STEADY };
    const double row_us = (double)h / BEAM_PIXELS;
    double ppm = 0.0;

    for (int f = 0; f < 300; f++) {
        gl_begin(&g, T0, t_cam);
        /* Buffered mode row 0 hand-over requires at least t_cam + GL_HAND (1750 us) + row decode */
        double need = gl_row(0, 18, row_us, t_cam + 300.0); /* ~t_cam + 2050 us */
        double last_row = gl_row(59, 18, row_us, t_cam + 15800.0);
        if (last_row > need) need = last_row;
        gl_need(&g, need);
        ppm = gl_follow(&g, &bm, 1, t_cam);
        t_cam += T_cam;
        t_panel += T_nom / (1.0 + ppm * 1e-6);
        bm.at = t_panel;
    }
    /* g.req MUST be learnt (>= GL_HAND + GL_AHEAD ~ 2500..4000 us), NEVER stuck at 0.00 ms! */
    CHECK(g.req >= GL_HAND && g.req <= 6000.0);
    CHECK(fabs(g.req - g.would) < 300.0);
    printf("  buffered mode fast_mode (Normal/LR pll_lock=0): PASS (want=%.2f ms, would=%.2f ms, slack=%+.0f us)\n",
           g.req * 1e-3, g.would * 1e-3, gl_slack(&g, &bm));
    return 0;
}

/* Dynamic temporary pull-in cap (pll_pull_ppm): fast tapered pull-in in both Racing (pll_lock=1) and
 * Normal/Long Range (pll_lock=0), zero overshoot, strictly <= 200 ppm steady-state after lock. */
static int test_dynamic_pull_cap(int pll_lock_mode, double init_offset_ms, double cap_ppm) {
    genlock_t g;
    memset(&g, 0, sizeof g);
    g.fast_mode = 1;
    g.pll_lock = pll_lock_mode;
    g.pull_cap_ppm = cap_ppm;
    gl_lock(&g, 1);

    const double T0 = test_panel_cycle_us(&OFDM_MODE_720P60);
    const double T_cam = T0 * (1.0 + 15.0e-6);
    int h = 0, v = 0;
    (pll_lock_mode ? gl_timing : gl_timing_rows)(T0, 16000.0 / 1080.0, &h, &v);
    const double T_nom = (double)h * (double)v / BEAM_PIXELS;
    const double row_us = (double)h / BEAM_PIXELS;
    gl_prelock_done(&g, h, v, T_nom, 120.0);

    double t_cam = 1000000.0;
    double t_panel = t_cam + init_offset_ms * 1000.0;
    beam_t bm = { .own = T_nom, .at = t_panel, .steady = BEAM_STEADY };

    /* 2.2 s warm-up so g.m >= 2 and g.req is established */
    for (int f = 0; f < 135; f++) {
        gl_begin(&g, T0, t_cam);
        double need = pll_lock_mode ? (t_cam + 500.0) : gl_row(0, 18, row_us, t_cam + 300.0);
        gl_need(&g, need);
        t_cam += T_cam;
        t_panel += T_nom;
        bm.at = t_panel;
    }
    CHECK(g.m >= 2 && g.req > 0.0);

    int locked_frame = -1, streak = 0;
    double peak_ppm = 0.0, steady_max_ppm = 0.0;
    for (int f = 0; f < 900; f++) { /* up to 15 s */
        gl_begin(&g, T0, t_cam);
        double need = pll_lock_mode ? (t_cam + 500.0) : gl_row(0, 18, row_us, t_cam + 300.0);
        gl_need(&g, need);
        const double ppm = pll_lock_mode ? gl_pll_step(&g, &bm, T_nom * 1e-6) : gl_follow(&g, &bm, 1, t_cam);
        if (fabs(ppm) > peak_ppm) peak_ppm = fabs(ppm);
        const double x = gl_slack(&g, &bm);
        if (fabs(x) <= GL_LOCK_BAND_US) {
            if (++streak >= GL_LOCK_STREAK && locked_frame < 0) locked_frame = f;
        } else {
            streak = 0;
        }
        /* After lock settles (+1.0 s), applied ppm MUST be strictly inside steady-state +-200 ppm! */
        if (locked_frame >= 0 && f > locked_frame + 60 && fabs(ppm) > steady_max_ppm) steady_max_ppm = fabs(ppm);
        t_cam += T_cam;
        t_panel += T_nom / (1.0 + ppm * 1e-6);
        bm.at = t_panel;
    }
    const double fin_x = gl_slack(&g, &bm);
    const double ttl_ms = locked_frame >= 0 ? locked_frame * T_nom * 1e-3 : -1.0;
    printf("  dynamic pull cap=%.0fppm mode=%s init=%+5.1fms -> lock=%5.0fms peak=%6.1fppm steady_max=%5.1fppm final=%+4.0fus\n",
           cap_ppm, pll_lock_mode ? "racing" : "normal", init_offset_ms, ttl_ms, peak_ppm, steady_max_ppm, fin_x);
    CHECK(locked_frame >= 0);
    CHECK(ttl_ms < 7500.0);                /* worst-case +-8.33 ms must lock in < 7.5 s at 1500 ppm */
    CHECK(peak_ppm <= cap_ppm + 0.5);
    CHECK(steady_max_ppm <= GL_PLL_MAX_PPM);
    CHECK(fabs(fin_x) < 100.0);
    return 0;
}

/* #224/#226 regression test: gl_timing_prelock picks fast-scan buffered timing (never slow 3558x1113 +0.75 ms
 * penalty in Long Range / Normal) and matches 720p60 row arrival speed in Racing (3555x1114 / 3558x1113, not 3517x1126). */
static int test_prelock_geometry_matches_profiles(void) {
    const double T0 = test_panel_cycle_us(&OFDM_MODE_720P60);
    const double in_direct = (double)((OFDM_MODE_720P60.frame - OFDM_MODE_720P60.picture_from) * 40 / OFDM_MODE_720P60.rows + 1)
                           / (1080.0 / OFDM_MODE_720P60.rows);
    const double in_buf = 16000.0 / 1080.0;
    const double rates[4] = { T0, T0 * (1.0 - 4.9e-6), 16666.222 * (1.0 + 31.2e-6), T0 * (1.0 + 25.0e-6) };

    gl_match_in = 1;
    for (int i = 0; i < 4; i++) {
        int hd = 0, vd = 0, hb = 0, vb = 0;
        gl_timing_prelock(rates[i], in_direct, 1, &hd, &vd);
        gl_timing_prelock(rates[i], in_buf,    0, &hb, &vb);
        const double row_d = (double)hd / BEAM_PIXELS;
        const double row_b = (double)hb / BEAM_PIXELS;
        const double err_d = gl_fit((double)hd * (double)vd / BEAM_PIXELS, rates[i]);
        const double err_b = gl_fit((double)hb * (double)vb / BEAM_PIXELS, rates[i]);
        /* Racing (direct=1): slow scan matching OFDM row arrival (~14.96-14.98 us/line), never too-fast 3517x1126 (14.80) */
        CHECK(row_d >= 14.90 && row_d <= 15.05);
        CHECK(fabs(err_d) <= 80.0);
        /* Buffered (Normal / Long Range, direct=0): fast scan <= 13.75 us/line (v in [1210, 1241]), |err| <= 40 ppm */
        CHECK(vb >= 1210 && vb <= GL_V_TOP);
        CHECK(row_b <= 13.75);
        CHECK(fabs(err_b) <= 45.0);
    }
    gl_match_in = 0;
    printf("  prelock geometry (Racing 14.96-14.98 us/line, Normal/LR <=13.75 us/line, |err|<=40ppm): PASS\n");
    return 0;
}

/* #226 regression test: startup spike (3.55 ms during first 2 s) must be dropped immediately once clean frames arrive
 * (no 20 s freeze + 54 s glide), and steady downward req glide must NOT wind up pll_learnt or overshoot slack < -35 us. */
static int test_startup_spike_and_glide_no_overshoot(void) {
    genlock_t g;
    memset(&g, 0, sizeof g);
    g.fast_mode = 1;
    g.pll_lock = 1;
    g.pull_cap_ppm = 1500.0;
    gl_ahead_pll = 150.0;
    gl_pll_pct = 95;
    gl_match_in = 1;

    const double T0 = test_panel_cycle_us(&OFDM_MODE_720P60);
    const double T_cam = T0 * (1.0 - 5.0e-6);
    int h = 0, v = 0;
    gl_timing_prelock(T_cam, 182.0 / 12.0, 1, &h, &v);
    const double T_nom = (double)h * (double)v / BEAM_PIXELS;
    gl_prelock_done(&g, h, v, T_nom, 180.0);

    double t_cam = 1000000.0;
    double t_panel = t_cam + 6500.0;
    beam_t bm = { .own = T_nom, .at = t_panel, .steady = BEAM_STEADY };

    /* 1. Seconds 0..2: cold-start 3.55 ms spike; Seconds 2..10: clean 0.60 ms (want=0.75 ms) */
    for (int f = 0; f < 600; f++) {
        gl_begin(&g, T0, t_cam);
        const double need_off = (f < 120) ? 3400.0 : 600.0;
        gl_need(&g, t_cam + need_off);
        const double ppm = gl_pll_step(&g, &bm, T_nom * 1e-6);
        t_cam += T_cam;
        t_panel += T_nom / (1.0 + ppm * 1e-6);
        bm.at = t_panel;
        if (f == 240) {
            /* By t=4 s, startup spike MUST already be gone (want <= 0.80 ms, NOT stuck at 3.55 ms!) */
            CHECK(g.req > 650.0 && g.req <= 800.0);
        }
    }
    CHECK(fabs(gl_slack(&g, &bm)) < 100.0);

    /* 2. Run to steady state (t=25 s), then force a 1.60 -> 0.75 ms downward glide (simulating post-flash recovery)
     *    and verify zero integral windup and zero negative slack overshoot (< -35 us) when glide hits floor! */
    for (int f = 0; f < 900; f++) {
        gl_begin(&g, T0, t_cam);
        gl_need(&g, t_cam + 600.0);
        const double ppm = gl_pll_step(&g, &bm, T_nom * 1e-6);
        t_cam += T_cam;
        t_panel += T_nom / (1.0 + ppm * 1e-6);
        bm.at = t_panel;
    }
    CHECK(g.m >= GL_FIRST);
    g.req = 1600.0; /* elevated after a burst; g.would is 750 us -> will glide down at -50 us/s for 17 s */
    double min_slack_post = 1e9;
    double max_learnt = 0.0;
    for (int f = 0; f < 1800; f++) { /* 30 s covering full 17 s glide + 13 s landing */
        gl_begin(&g, T0, t_cam);
        gl_need(&g, t_cam + 600.0);
        const double ppm = gl_pll_step(&g, &bm, T_nom * 1e-6);
        if (fabs(g.pll_learnt) > max_learnt) max_learnt = fabs(g.pll_learnt);
        /* Once glide finishes (req <= 760), slack MUST NOT overshoot negative into VSYNC misses! */
        if (g.req <= 760.0) {
            const double x = gl_slack(&g, &bm);
            if (x < min_slack_post) min_slack_post = x;
        }
        t_cam += T_cam;
        t_panel += T_nom / (1.0 + ppm * 1e-6);
        bm.at = t_panel;
    }
    gl_ahead_pll = 250.0; gl_pll_pct = 90; gl_match_in = 0;
    CHECK(g.req <= 760.0);
    CHECK(max_learnt < 15.0);
    CHECK(min_slack_post > -35.0);
    printf("  startup spike drop & glide anti-windup: PASS (want=%.2f ms, max_|learnt|=%.1f ppm, min_slack_post=%+.0f us)\n",
           g.req * 1e-3, max_learnt, min_slack_post);
    return 0;
}

/* #226 regression test: sustained flash/scene burst (+200 us) raises want within 2 s while ignoring a 1-s fluke. */
static int test_flash_burst_fast_upward_guard(void) {
    genlock_t g;
    memset(&g, 0, sizeof g);
    g.fast_mode = 1;
    g.pll_lock = 1;
    gl_ahead_pll = 150.0;
    gl_pll_pct = 95;

    const double T0 = test_panel_cycle_us(&OFDM_MODE_720P60);
    int h = 0, v = 0;
    gl_timing_prelock(T0, 182.0 / 12.0, 1, &h, &v);
    const double T_nom = (double)h * (double)v / BEAM_PIXELS;
    gl_prelock_done(&g, h, v, T_nom, 150.0);

    double t_cam = 1000000.0;
    /* Fill full 32 s clean window at 600 us -> want = 750 us */
    for (int f = 0; f < 33 * 60; f++) {
        gl_begin(&g, T0, t_cam);
        gl_need(&g, t_cam + 600.0);
        t_cam += T0;
    }
    CHECK(g.m == GL_SECONDS && fabs(g.req - 750.0) < 20.0);

    /* 1-second fluke at +200 us: MUST be ignored (want stays ~750 us) */
    for (int f = 0; f < 61; f++) {
        gl_begin(&g, T0, t_cam);
        gl_need(&g, t_cam + 800.0);
        t_cam += T0;
    }
    CHECK(g.req < 790.0);

    /* 2nd consecutive second at +200 us (real sustained flash/scene burst): want MUST jump immediately to ~950 us! */
    for (int f = 0; f < 61; f++) {
        gl_begin(&g, T0, t_cam);
        gl_need(&g, t_cam + 800.0);
        t_cam += T0;
    }
    CHECK(g.req >= 930.0);
    gl_ahead_pll = 250.0; gl_pll_pct = 90;
    printf("  flash burst upward guard (1-s fluke ignored, 2-s burst -> want=%.2f ms): PASS\n", g.req * 1e-3);
    return 0;
}

int main(void) {
    printf("test_vfp_registers...\n");
    if (test_vfp_registers()) return 1;
    printf("test_real_camera_rates_keys...\n");
    if (test_real_camera_rates_keys()) return 1;
    printf("test_prelock_geometry_matches_profiles...\n");
    if (test_prelock_geometry_matches_profiles()) return 1;
    printf("test_startup_spike_and_glide_no_overshoot...\n");
    if (test_startup_spike_and_glide_no_overshoot()) return 1;
    printf("test_flash_burst_fast_upward_guard...\n");
    if (test_flash_burst_fast_upward_guard()) return 1;
    printf("test_prelock_5994_vs_6000_camera...\n");
    if (test_prelock_5994_vs_6000_camera()) return 1;
    printf("test_camera_swap_after_done...\n");
    if (test_camera_swap_after_done()) return 1;
    printf("test_540p90_after_60hz_prelock...\n");
    if (test_540p90_after_60hz_prelock()) return 1;
    printf("test_buffered_mode_fast_genlock...\n");
    if (test_buffered_mode_fast_genlock()) return 1;
    printf("test_dynamic_pull_cap (tapered temporary 1500 ppm pull-in, Racing & Normal)...\n");
    if (test_dynamic_pull_cap(1, +8.3, 1500.0)) return 1;
    if (test_dynamic_pull_cap(1, +11.2, 1500.0)) return 1; /* shortest-path wrap test */
    if (test_dynamic_pull_cap(1, -4.5, 1500.0)) return 1;
    if (test_dynamic_pull_cap(0, +8.3, 1500.0)) return 1;
    if (test_dynamic_pull_cap(0, -4.5, 1500.0)) return 1;
    printf("test_phase_snap_and_no_disarmed (HW VFP active, armed & unknown ground)...\n");
    if (test_phase_snap_and_no_disarmed(-4.0,  0, 1)) return 1;
    if (test_phase_snap_and_no_disarmed(+2.0, -1, 1)) return 1;
    if (test_phase_snap_and_no_disarmed(+8.3,  0, 1)) return 1;
    if (test_phase_snap_and_no_disarmed(+11.0,-1, 1)) return 1;
    printf("test_phase_snap_and_no_disarmed (HW VFP ignored -> auto media0_pll fallback)...\n");
    if (test_phase_snap_and_no_disarmed(-3.5,  0, 0)) return 1;
    if (test_phase_snap_and_no_disarmed(+4.0, -1, 0)) return 1;
    printf("ALL GENLOCK 1+4 TESTS PASSED\n");
    return 0;
}
