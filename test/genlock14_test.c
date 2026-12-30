/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Host unit & closed-loop simulation test for Genlock 1+4 (pre-lock 60Hz + bounded VOP0 VFP snap + media0_pll):
 *   cc -O2 -std=gnu11 -Iview -Igen test/genlock14_test.c view/vfp_snap.c -lm -o /tmp/genlock14_test && /tmp/genlock14_test
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "genlock.h"
#include "vfp_snap.h"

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

int main(void) {
    printf("test_vfp_registers...\n");
    if (test_vfp_registers()) return 1;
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
