// SPDX-License-Identifier: AGPL-3.0-or-later
/*
 * dsi_pll_guard_test.c — Unit tests for #267/#268 DSI / media0_pll hardening:
 *  1) VBLANK phase check & screen_vsync() gating (both genlock_fast=0 and 1)
 *  2) Steady-state 0.5 ppm deadband, +-0.25 ppm 0-crossing hysteresis, and <=10 Hz rate limit
 *  3) Read-only /proc/interrupts dsi_host0_dsi_irq parser (panel_fn only, never rx)
 *  4) dev.conf parsing & defaults for pll_vblank, pll_deadband, dsi_err_mon
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../view/dsi_pll_guard.h"
#include "../view/settings.h"

static void test_deadband_and_rate_limit(void) {
    dsi_pll_guard_t g;
    memset(&g, 0, sizeof g);

    /* First write always allowed */
    assert(dsi_pll_guard_should_write(&g, -4.8, 1, 1, 1000000ULL, 1) == 1);
    dsi_pll_guard_note_write(&g, -4.8, 1000000ULL);
    assert(g.valid == 1 && g.writes == 1);

    /* Locked + deadband=1: <0.5 ppm change suppressed even after 500 ms */
    assert(dsi_pll_guard_should_write(&g, -4.4, 1, 1, 1500000ULL, 1) == 0);
    dsi_pll_guard_note_skip(&g);

    /* Locked + deadband=1: >=0.5 ppm change suppressed if <100 ms since last write */
    assert(dsi_pll_guard_should_write(&g, -3.5, 1, 1, 1050000ULL, 1) == 0);
    assert(dsi_pll_guard_should_write(&g, -3.5, 1, 1, 1099999ULL, 1) == 0);

    /* Allowed once >=100 ms AND >=0.5 ppm */
    assert(dsi_pll_guard_should_write(&g, -3.5, 1, 1, 1100000ULL, 1) == 1);
    dsi_pll_guard_note_write(&g, -3.5, 1100000ULL);

    /* Zero-crossing chatter (0xE00000 <-> 0xDFFFFF) suppressed around 0 ppm */
    dsi_pll_guard_note_write(&g, -0.10, 2000000ULL);
    assert(dsi_pll_guard_should_write(&g, +0.10, 1, 1, 2500000ULL, 1) == 0);
    assert(dsi_pll_guard_should_write(&g, +0.24, 1, 1, 2500000ULL, 1) == 0);
    assert(dsi_pll_guard_should_write(&g, +0.60, 1, 1, 2500000ULL, 1) == 1);

    /* Pull-in (locked=0): full 16 ms responsiveness even when deadband=1 */
    dsi_pll_guard_note_write(&g, 100.0, 3000000ULL);
    assert(dsi_pll_guard_should_write(&g, 100.2, 1, 0, 3016000ULL, 1) == 1);

    /* deadband=0 + vblank=1: tiny real changes allowed, exact no-ops (<1e-4 ppm) skipped */
    assert(dsi_pll_guard_should_write(&g, 100.0, 0, 1, 3016000ULL, 1) == 0);
    assert(dsi_pll_guard_should_write(&g, 100.02, 0, 1, 3016000ULL, 1) == 1);

    /* deadband=0 + vblank=0: identical to legacy behavior (always write) */
    assert(dsi_pll_guard_should_write(&g, 100.0, 0, 1, 3016000ULL, 0) == 1);

    /* Reset forces next write */
    dsi_pll_guard_reset(&g);
    assert(g.valid == 0);
    assert(dsi_pll_guard_should_write(&g, 0.0, 1, 1, 3016000ULL, 1) == 1);
}

static void test_vblank_gate(void) {
    beam_t bm;
    memset(&bm, 0, sizeof bm);
    bm.at = 100000.0;
    bm.own = 16667.0;

    /* vblank_en=0 never requests screen_vsync */
    assert(dsi_pll_guard_need_vsync(0, &bm, 108000ULL) == 0);

    /* Within 700 us after VSYNC -> already inside VBLANK, no wait needed */
    assert(dsi_pll_guard_need_vsync(1, &bm, 100000ULL) == 0);
    assert(dsi_pll_guard_need_vsync(1, &bm, 100699ULL) == 0);
    assert(dsi_pll_guard_need_vsync(1, &bm, 116767ULL) == 0); /* 100 us into next VBLANK */

    /* Active scanline window -> must wait for screen_vsync() */
    assert(dsi_pll_guard_need_vsync(1, &bm, 100700ULL) == 1);
    assert(dsi_pll_guard_need_vsync(1, &bm, 108500ULL) == 1);
    assert(dsi_pll_guard_need_vsync(1, &bm, 116500ULL) == 1);

    /* Unknown/uncalibrated beam -> must wait for screen_vsync() */
    bm.at = 0.0;
    assert(dsi_pll_guard_need_vsync(1, &bm, 100100ULL) == 1);
    bm.at = 100000.0;
    bm.own = 0.0;
    assert(dsi_pll_guard_need_vsync(1, &bm, 100100ULL) == 1);
}

typedef struct {
    int      calls;
    int      rcs[4];
    uint64_t times[4];
    beam_t   beams[4];
    uint64_t initial_now;
} mock_vsync_t;

static int mock_wait_vsync(void *ctx) {
    mock_vsync_t *m = (mock_vsync_t *)ctx;
    const int idx = m->calls < 4 ? m->calls : 3;
    m->calls++;
    return m->rcs[idx];
}

static void mock_get_beam(void *ctx, beam_t *out) {
    mock_vsync_t *m = (mock_vsync_t *)ctx;
    const int idx = (m->calls > 0 && m->calls <= 4) ? m->calls - 1 : 0;
    *out = m->beams[idx];
}

static uint64_t mock_get_now(void *ctx) {
    mock_vsync_t *m = (mock_vsync_t *)ctx;
    if (m->calls == 0) return m->initial_now;
    const int idx = (m->calls <= 4) ? m->calls - 1 : 3;
    return m->times[idx];
}

static void test_post_vsync_recheck_and_late(void) {
    beam_t bm = { .at = 100000.0, .period = 16667.0, .own = 16667.0, .steady = 50 };
    dsi_pll_guard_t g;
    memset(&g, 0, sizeof g);

    /* Case 1: already inside [0, 700 us) -> 0 waits, writes immediately */
    mock_vsync_t m;
    memset(&m, 0, sizeof m);
    m.initial_now = 100250ULL;
    assert(dsi_pll_guard_wait_vblank(&g, 1, &bm, mock_wait_vsync, mock_get_beam, mock_get_now, &m) == 1);
    assert(m.calls == 0 && g.late == 0);

    /* Case 2: mid-frame -> 1st wait lands inside [0, 700 us) -> 1 wait, ok */
    memset(&m, 0, sizeof m);
    m.initial_now = 108000ULL;
    m.rcs[0] = 0; m.beams[0] = bm; m.times[0] = 116750ULL; /* +83 us after VSYNC */
    assert(dsi_pll_guard_wait_vblank(&g, 1, &bm, mock_wait_vsync, mock_get_beam, mock_get_now, &m) == 1);
    assert(m.calls == 1 && g.late == 0);

    /* Case 3: FIFO-7 panel_fn wakes 120 us ahead of on_pop() bm.at -> inside VFP lead, ok */
    memset(&m, 0, sizeof m);
    m.initial_now = 108000ULL;
    m.rcs[0] = 0; m.beams[0] = bm; m.times[0] = 116547ULL; /* T - 120 us */
    assert(dsi_pll_guard_wait_vblank(&g, 1, &bm, mock_wait_vsync, mock_get_beam, mock_get_now, &m) == 1);
    assert(m.calls == 1 && g.late == 0);

    /* Case 4: spurious early 1st wait (mid-frame 5000 us), 2nd wait lands in VBLANK -> 2 waits, ok */
    memset(&m, 0, sizeof m);
    m.initial_now = 105000ULL;
    m.rcs[0] = 0; m.beams[0] = bm; m.times[0] = 105100ULL; /* mid-picture */
    m.rcs[1] = 0; m.beams[1] = bm; m.times[1] = 116800ULL; /* +133 us after VSYNC */
    assert(dsi_pll_guard_wait_vblank(&g, 1, &bm, mock_wait_vsync, mock_get_beam, mock_get_now, &m) == 1);
    assert(m.calls == 2 && g.late == 0);

    /* Case 5: both 1st and 2nd waits wake late (>=700 us) -> max 2 waits, skip + late++ */
    memset(&m, 0, sizeof m);
    m.initial_now = 108000ULL;
    m.rcs[0] = 0; m.beams[0] = bm; m.times[0] = 117600ULL; /* +933 us (late) */
    m.rcs[1] = 0; m.beams[1] = bm; m.times[1] = 134100ULL; /* +766 us (late) */
    assert(dsi_pll_guard_wait_vblank(&g, 1, &bm, mock_wait_vsync, mock_get_beam, mock_get_now, &m) == 0);
    assert(m.calls == 2 && g.late == 1);

    /* Case 6: screen_vsync() fails (-1) both times -> skip + late++ */
    memset(&m, 0, sizeof m);
    m.initial_now = 108000ULL;
    m.rcs[0] = -1; m.beams[0] = bm; m.times[0] = 116700ULL;
    m.rcs[1] = -1; m.beams[1] = bm; m.times[1] = 133367ULL;
    assert(dsi_pll_guard_wait_vblank(&g, 1, &bm, mock_wait_vsync, mock_get_beam, mock_get_now, &m) == 0);
    assert(m.calls == 2 && g.late == 2);

    /* Case 7: uncalibrated beam (bm.at == 0) -> 1 wait, allowed without false late */
    beam_t uncal = { 0 };
    memset(&m, 0, sizeof m);
    m.initial_now = 108000ULL;
    m.rcs[0] = 0; m.beams[0] = uncal; m.times[0] = 116700ULL;
    assert(dsi_pll_guard_wait_vblank(&g, 1, &uncal, mock_wait_vsync, mock_get_beam, mock_get_now, &m) == 1);
    assert(m.calls == 1 && g.late == 2);

    /* Case 8: vblank_en == 0 -> immediate 1, 0 waits */
    memset(&m, 0, sizeof m);
    m.initial_now = 108000ULL;
    assert(dsi_pll_guard_wait_vblank(&g, 0, &bm, mock_wait_vsync, mock_get_beam, mock_get_now, &m) == 1);
    assert(m.calls == 0 && g.late == 2);
}

static void test_dsi_irq_parser(void) {
    char dir[] = "/tmp/ofdm-dsi-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char path[256];
    snprintf(path, sizeof path, "%s/interrupts", dir);

    /* Realistic G3 /proc/interrupts excerpt */
    FILE *f = fopen(path, "w");
    assert(f != NULL);
    fputs("           CPU0       CPU1       CPU2       CPU3\n"
          " 70:     191028          0          0          0     GICv3 110 Level     f8046000.omc\n"
          " 72:          1          2          0          4     GICv3 112 Level     dsi_host0_dsi_irq\n"
          "227:     512000          0          0          0     GICv3 243 Level     vop0_bl\n", f);
    fclose(f);

    uint64_t cnt = 999;
    assert(dsi_irq_count_read(path, &cnt) == 1);
    assert(cnt == 7ULL);

    /* Zero errors */
    f = fopen(path, "w");
    assert(f != NULL);
    fputs(" 72:          0          0          0          0     GICv3 112 Level     dsi_host0_dsi_irq\n", f);
    fclose(f);
    assert(dsi_irq_count_read(path, &cnt) == 1);
    assert(cnt == 0ULL);

    /* Absent IRQ line */
    f = fopen(path, "w");
    assert(f != NULL);
    fputs(" 70:     191028          0          0          0     GICv3 110 Level     f8046000.omc\n", f);
    fclose(f);
    cnt = 42;
    assert(dsi_irq_count_read(path, &cnt) == 0);
    assert(cnt == 42ULL);

    /* Missing file */
    assert(dsi_irq_count_read("/nonexistent/proc/interrupts", &cnt) == 0);

    unlink(path);
    rmdir(dir);
}

static void test_dev_conf_keys(void) {
    char dir[] = "/tmp/ofdm-dsiconf-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char cfg[256], dev[256];
    snprintf(cfg, sizeof cfg, "%s/open_ofdm.conf", dir);
    snprintf(dev, sizeof dev, "%s/dev.conf", dir);

    /* Defaults when absent */
    ofdm_settings_dev_path = dev;
    ofdm_settings_t s;
    ofdm_settings_read(cfg, &s);
    assert(s.pll_vblank == 0);
    assert(s.pll_deadband == 0);
    assert(s.dsi_err_mon == 1);

    /* Menu open_ofdm.conf must NOT activate dev-only keys */
    FILE *f = fopen(cfg, "w");
    assert(f != NULL);
    fputs("pll_vblank=1\npll_deadband=1\ndsi_err_mon=0\n", f);
    fclose(f);
    ofdm_settings_read(cfg, &s);
    assert(s.pll_vblank == 0);
    assert(s.pll_deadband == 0);
    assert(s.dsi_err_mon == 1);

    /* dev.conf sets all three independently */
    f = fopen(dev, "w");
    assert(f != NULL);
    fputs("pll_vblank=1\npll_deadband=1\ndsi_err_mon=0\n", f);
    fclose(f);
    ofdm_settings_read(cfg, &s);
    assert(s.pll_vblank == 1);
    assert(s.pll_deadband == 1);
    assert(s.dsi_err_mon == 0);

    unlink(cfg);
    unlink(dev);
    rmdir(dir);
}

int main(void) {
    test_deadband_and_rate_limit();
    test_vblank_gate();
    test_post_vsync_recheck_and_late();
    test_dsi_irq_parser();
    test_dev_conf_keys();
    printf("dsi_pll_guard_test: ALL PASS\n");
    return 0;
}
