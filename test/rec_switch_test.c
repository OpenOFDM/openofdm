/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The pilot's record switch: read from the OSD, obeyed on a change only, and coordinated with
 * the N3 OK key ("last action wins", #war) plus status-page mode resolution (#dlb). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../view/rec_switch.h"
#include "../view/rec_ctl.h"
#if defined(__has_include) && __has_include("tg.h")
#include "../src/record.h"
#else
/* Exact copy of src/record.h:ofdm_record_wanted for standalone builds without tinkerglass SDK headers */
static inline int ofdm_record_wanted(int sw, int last, int runs) {
    if (sw < 0 || sw == last) return -1;
    if (sw) return runs ? -1 : 1;
    return last == 1 && runs ? 0 : -1;
}
#endif

static void put(ofdm_osd_t *o, int r, int c, const char *s) { for (; *s; s++) o->cell[r][c++] = (uint16_t)*s; }

typedef struct {
    rec_ctl_t ctl;
    int       rec_last; /* src/record.c: static int last */
    int       rec_runs; /* actual recorder running state (REC_RUNS / REC_CELLS / REC_WAITS vs REC_OFF) */
    int       starts;
    int       stops;
} sim_t;

static void sim_init(sim_t *s) {
    rec_ctl_init(&s->ctl);
    s->rec_last = -1;
    s->rec_runs = 0;
    s->starts = 0;
    s->stops = 0;
}

/* Simulates one round of entry.c -> record.c reading `record=` from /run/open_ofdm/status + viewer syncing RECORDER_FILE */
static void sim_poll(sim_t *s) {
    const int out = rec_ctl_out(&s->ctl);
    const int want = ofdm_record_wanted(out, s->rec_last, s->rec_runs);
    if (want == 1) { s->rec_runs = 1; s->starts++; }
    else if (want == 0) { s->rec_runs = 0; s->stops++; }
    if (out >= 0) s->rec_last = out;
    (void)rec_ctl_sync(&s->ctl, s->rec_runs);
}

/* Feed `n` consecutive OSD switch readings (debounce threshold 3) and poll */
static int sim_switch(sim_t *s, int sw_enabled, int val, int n) {
    int dirty = 0, sw_changed = 0;
    for (int i = 0; i < n; i++) {
        int ch = 0;
        if (rec_ctl_switch(&s->ctl, sw_enabled, val, 3, &ch)) dirty = 1;
        if (ch) sw_changed = 1;
    }
    sim_poll(s);
    return dirty | (sw_changed << 1);
}

static int sim_ok(sim_t *s) {
    const int want = rec_ctl_key(&s->ctl, s->rec_runs);
    sim_poll(s);
    return want;
}

/* Recorder stops externally (card full / DJI fault / signal timeout) */
static void sim_self_stop(sim_t *s) {
    s->rec_runs = 0;
    (void)rec_ctl_sync(&s->ctl, s->rec_runs);
    sim_poll(s);
}

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void test_osd_and_switch_basics(void) {
    static ofdm_osd_t o;
    memset(&o, 0, sizeof o);
    o.cols = 53; o.rows = 20;
    assert(rec_switch_read(&o) == -1);
    put(&o, 3, 10, "&9"); assert(rec_switch_read(&o) == 1);
    assert(rec_switch_at(&o, 3, 10) && !rec_switch_at(&o, 3, 11));
    put(&o, 3, 10, "&0"); assert(rec_switch_read(&o) == 0);
    put(&o, 3, 10, "&08"); assert(rec_switch_read(&o) == -1);          /* another scale: not ours */
    memset(o.cell, 0, sizeof o.cell);
    put(&o, 19, 51, "&8"); assert(rec_switch_read(&o) == 1);            /* the last corner */
    put(&o, 0, 0, "&0"); assert(rec_switch_read(&o) == -1);             /* twice */
    memset(o.cell, 0, sizeof o.cell); put(&o, 19, 52, "&"); assert(rec_switch_read(&o) == -1);

    memset(o.cell, 0, sizeof o.cell); assert(!osd_disarmed(&o));
    put(&o, 0, 12, "ARMED"); assert(!osd_disarmed(&o));
    put(&o, 0, 10, "DISARMED ANGL"); assert(osd_disarmed(&o));
    put(&o, 0, 10, "DISARMEN"); put(&o, 19, 45, "DISARMED"); assert(osd_disarmed(&o));      /* the last corner */

    rec_switch_t s = { -1, -1, 0 };
    assert(!rec_switch_step(&s, 1, 3) && !rec_switch_step(&s, 1, 3) && rec_switch_step(&s, 1, 3) && s.is == 1);
    for (int i = 0; i < 9; i++) assert(!rec_switch_step(&s, -1, 3));    /* link lost: stays */
    assert(s.is == 1 && !rec_switch_step(&s, 0, 3) && !rec_switch_step(&s, 1, 3) && !rec_switch_step(&s, 0, 3));
    assert(!rec_switch_step(&s, 0, 3) && rec_switch_step(&s, 0, 3) && s.is == 0);

    assert(ofdm_record_wanted(1, -1, 0) == 1 && ofdm_record_wanted(1, 0, 0) == 1);
    assert(ofdm_record_wanted(1, 1, 0) == -1);      /* stopped by the button: the switch, still on, does not start it again */
    assert(ofdm_record_wanted(1, 0, 1) == -1);
    assert(ofdm_record_wanted(0, 1, 1) == 0);
    assert(ofdm_record_wanted(0, -1, 1) == -1 && ofdm_record_wanted(0, 0, 1) == -1);    /* begun by the button */
    assert(ofdm_record_wanted(-1, 1, 1) == -1);
}

static void test_case1_sw_on_ok_stops_sw_restarts(void) {
    sim_t s;
    sim_init(&s);
    CHECK(rec_ctl_out(&s.ctl) == -1 && s.rec_runs == 0);

    /* 1. Switch ON -> starts */
    sim_switch(&s, 1, 1, 3);
    CHECK(rec_ctl_out(&s.ctl) == 1 && rec_ctl_hud_sw(&s.ctl) == 1);
    CHECK(s.rec_runs == 1 && s.starts == 1 && s.stops == 0);

    /* 2. OK pressed -> stops (OK overrides switch) */
    CHECK(sim_ok(&s) == 0);
    CHECK(rec_ctl_out(&s.ctl) == 0 && rec_ctl_hud_sw(&s.ctl) == 0);
    CHECK(s.rec_runs == 0 && s.starts == 1 && s.stops == 1);

    /* Stays stopped even while switch remains ON */
    sim_switch(&s, 1, 1, 5);
    CHECK(rec_ctl_out(&s.ctl) == 0 && s.rec_runs == 0 && s.starts == 1);

    /* 3. Switch OFF -> clears OK override, stays stopped */
    sim_switch(&s, 1, 0, 3);
    CHECK(s.ctl.key == -1 && rec_ctl_out(&s.ctl) == 0 && s.rec_runs == 0);

    /* 4. Switch ON -> starts again (switch overrides OK!) */
    sim_switch(&s, 1, 1, 3);
    CHECK(s.ctl.key == -1 && rec_ctl_out(&s.ctl) == 1 && rec_ctl_hud_sw(&s.ctl) == 1);
    CHECK(s.rec_runs == 1 && s.starts == 2 && s.stops == 1);
}

static void test_case2_sw_off_ok_starts_sw_on_off_stops(void) {
    sim_t s;
    sim_init(&s);

    /* 1. Switch OFF -> idle */
    sim_switch(&s, 1, 0, 3);
    CHECK(rec_ctl_out(&s.ctl) == 0 && s.rec_runs == 0);

    /* 2. OK pressed -> starts */
    CHECK(sim_ok(&s) == 1);
    CHECK(rec_ctl_out(&s.ctl) == 1 && rec_ctl_hud_sw(&s.ctl) == 1);
    CHECK(s.rec_runs == 1 && s.ctl.seen_run == 1 && s.starts == 1 && s.stops == 0);

    /* Stays running while switch stays OFF */
    sim_switch(&s, 1, 0, 5);
    CHECK(rec_ctl_out(&s.ctl) == 1 && s.rec_runs == 1);

    /* 3. Switch ON -> switch takes ownership (clears OK override), recording stays running */
    sim_switch(&s, 1, 1, 3);
    CHECK(s.ctl.key == -1 && rec_ctl_out(&s.ctl) == 1 && s.rec_runs == 1 && s.stops == 0);

    /* 4. Switch OFF -> stops (switch overrides OK!) */
    sim_switch(&s, 1, 0, 3);
    CHECK(s.ctl.key == -1 && rec_ctl_out(&s.ctl) == 0 && rec_ctl_hud_sw(&s.ctl) == 0);
    CHECK(s.rec_runs == 0 && s.starts == 1 && s.stops == 1);
}

static void test_case3_ok_self_stop_resets_cleanly(void) {
    /* 3a: with switch OFF, OK starts -> self-stop -> next OK starts on FIRST press */
    {
        sim_t s;
        sim_init(&s);
        sim_switch(&s, 1, 0, 3);
        CHECK(sim_ok(&s) == 1);
        CHECK(s.rec_runs == 1 && s.ctl.key == 1 && s.ctl.seen_run == 1);

        sim_self_stop(&s);
        CHECK(s.ctl.key == -1 && s.ctl.seen_run == 0 && rec_ctl_out(&s.ctl) == 0 && s.rec_last == 0);

        /* Next OK starts on first press (no double-press required!) */
        CHECK(sim_ok(&s) == 1);
        CHECK(s.rec_runs == 1 && s.starts == 2 && rec_ctl_out(&s.ctl) == 1);
    }

    /* 3b: with switch OFF, OK starts -> self-stop -> switch ON starts immediately */
    {
        sim_t s;
        sim_init(&s);
        sim_switch(&s, 1, 0, 3);
        CHECK(sim_ok(&s) == 1);
        CHECK(s.rec_runs == 1);

        sim_self_stop(&s);
        CHECK(s.ctl.key == -1 && rec_ctl_out(&s.ctl) == 0 && s.rec_last == 0);

        sim_switch(&s, 1, 1, 3);
        CHECK(s.rec_runs == 1 && s.starts == 2 && rec_ctl_out(&s.ctl) == 1);
    }

    /* 3c: with NO OSD switch seen yet (sw.is == -1), OK starts -> self-stop -> next OK AND switch ON both work */
    {
        sim_t s;
        sim_init(&s);
        CHECK(sim_ok(&s) == 1);
        CHECK(s.rec_runs == 1 && s.ctl.seen_run == 1);

        sim_self_stop(&s);
        /* idle_zero emits 0 so record.c resets last=0, while HUD rec_switch stays -1 (armed NO REC preserved) */
        CHECK(s.ctl.key == -1 && rec_ctl_out(&s.ctl) == 0 && rec_ctl_hud_sw(&s.ctl) == -1 && s.rec_last == 0);

        /* Next OK starts on first press */
        CHECK(sim_ok(&s) == 1);
        CHECK(s.rec_runs == 1 && s.starts == 2);

        /* Self-stop again, then switch first-seen ON (-1 -> 1) starts immediately */
        sim_self_stop(&s);
        CHECK(s.ctl.key == -1 && rec_ctl_out(&s.ctl) == 0 && s.rec_last == 0);
        sim_switch(&s, 1, 1, 3);
        CHECK(s.rec_runs == 1 && s.starts == 3 && rec_ctl_out(&s.ctl) == 1);
    }

    /* 3d: OK pressed BEFORE video lock -> initial resting switch OFF (-1 -> 0) does NOT kill OK recording,
     * but subsequent switch ON -> OFF DOES stop it */
    {
        sim_t s;
        sim_init(&s);
        CHECK(sim_ok(&s) == 1);
        CHECK(s.rec_runs == 1);

        sim_switch(&s, 1, 0, 3); /* initial resting &0 on lock */
        CHECK(s.ctl.key == 1 && rec_ctl_out(&s.ctl) == 1 && s.rec_runs == 1);

        sim_switch(&s, 1, 1, 3); /* pilot flips switch ON */
        CHECK(s.ctl.key == -1 && rec_ctl_out(&s.ctl) == 1 && s.rec_runs == 1);

        sim_switch(&s, 1, 0, 3); /* pilot flips switch OFF -> stops! */
        CHECK(rec_ctl_out(&s.ctl) == 0 && s.rec_runs == 0 && s.stops == 1);
    }
}

static void test_case4_manual_only_rec_switch_zero(void) {
    sim_t s;
    sim_init(&s);

    /* Switch edges ignored when rec_switch=0 */
    sim_switch(&s, 0, 1, 5);
    CHECK(s.ctl.sw.is == -1 && rec_ctl_out(&s.ctl) == -1 && s.rec_runs == 0);

    /* OK toggles ON */
    CHECK(sim_ok(&s) == 1);
    CHECK(s.rec_runs == 1 && s.starts == 1 && rec_ctl_out(&s.ctl) == 1);

    /* Switch OFF ignored while running */
    sim_switch(&s, 0, 0, 5);
    CHECK(s.ctl.sw.is == -1 && s.rec_runs == 1 && rec_ctl_out(&s.ctl) == 1);

    /* OK toggles OFF */
    CHECK(sim_ok(&s) == 0);
    CHECK(s.rec_runs == 0 && s.stops == 1 && rec_ctl_out(&s.ctl) == 0);

    /* OK toggles ON again, then self-stops -> resets cleanly so next OK starts on first press */
    CHECK(sim_ok(&s) == 1);
    CHECK(s.rec_runs == 1 && s.starts == 2);
    sim_self_stop(&s);
    CHECK(s.ctl.key == -1 && rec_ctl_out(&s.ctl) == 0 && s.rec_last == 0);
    CHECK(sim_ok(&s) == 1);
    CHECK(s.rec_runs == 1 && s.starts == 3);
}

static void test_case5_g3_compatibility_and_debounce(void) {
    /* On G3 (rec_ctl_key never called), output is strictly sw.is; debounce requires 3 identical reads */
    sim_t s;
    sim_init(&s);

    /* 2 reads of ON -> not yet debounced */
    sim_switch(&s, 1, 1, 2);
    CHECK(rec_ctl_out(&s.ctl) == -1 && s.rec_runs == 0);

    /* Interleaved glitch (0) resets debounce count */
    sim_switch(&s, 1, 0, 1);
    sim_switch(&s, 1, 1, 2);
    CHECK(rec_ctl_out(&s.ctl) == -1 && s.rec_runs == 0);

    /* 3rd consecutive ON triggers */
    sim_switch(&s, 1, 1, 1);
    CHECK(rec_ctl_out(&s.ctl) == 1 && s.rec_runs == 1 && s.starts == 1);

    /* G3 physical button stops & restarts recording while sw stays ON -> flipping sw OFF still stops! */
    s.rec_runs = 0;
    (void)rec_ctl_sync(&s.ctl, 0);
    CHECK(rec_ctl_out(&s.ctl) == 1); /* unchanged on G3 */
    s.rec_runs = 1;
    sim_switch(&s, 1, 0, 3);
    CHECK(rec_ctl_out(&s.ctl) == 0 && s.rec_runs == 0 && s.stops == 1);
}

static void test_case6_dlb_status_mode_pick(void) {
    /* Locked received mode always wins */
    CHECK(strcmp(ofdm_status_mode_pick("540p90", 0, 0, NULL), "540p90") == 0);
    CHECK(strcmp(ofdm_status_mode_pick("540p90 crop", 1, 0, NULL), "540p90 crop") == 0);

    /* Unlocked with explicit menu video_mode (e.g. startup on E3T or DSP) */
    CHECK(strcmp(ofdm_status_mode_pick(NULL, 3, 0, NULL), "540p90") == 0);
    CHECK(strcmp(ofdm_status_mode_pick(NULL, 4, 0, NULL), "540p90 crop") == 0);
    CHECK(strcmp(ofdm_status_mode_pick(NULL, 2, 0, NULL), "1080p30") == 0);
    CHECK(strcmp(ofdm_status_mode_pick(NULL, 5, 1, NULL), "540p60") == 0);

    /* Unlocked in video_mode=Auto after running in 540p90 on same channel+band -> stays 540p90, NOT 720p60! */
    CHECK(strcmp(ofdm_status_mode_pick(NULL, 0, 0, "540p90"), "540p90") == 0);
    CHECK(strcmp(ofdm_status_mode_pick(NULL, 0, 0, "540p90 crop"), "540p90 crop") == 0);

    /* Explicit menu choice overrides stale last_mode when unlocked */
    CHECK(strcmp(ofdm_status_mode_pick(NULL, 3, 0, "720p60"), "540p90") == 0);

    /* Unlocked on a new channel with Auto (last_mode == NULL) -> band default */
    CHECK(strcmp(ofdm_status_mode_pick(NULL, 0, 0, NULL), "720p60") == 0);
    CHECK(strcmp(ofdm_status_mode_pick(NULL, 0, 1, NULL), "540p60") == 0);
}

int main(void) {
    test_osd_and_switch_basics();
    test_case1_sw_on_ok_stops_sw_restarts();
    test_case2_sw_off_ok_starts_sw_on_off_stops();
    test_case3_ok_self_stop_resets_cleanly();
    test_case4_manual_only_rec_switch_zero();
    test_case5_g3_compatibility_and_debounce();
    test_case6_dlb_status_mode_pick();

    if (fails) {
        fprintf(stderr, "rec_switch_test: FAILED (%d failures)\n", fails);
        return 1;
    }
    puts("ok (rec_switch_test: OSD/switch basics + #war OK/switch/self-stop/manual/G3 + #dlb status_mode)");
    return 0;
}
