/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * rec_ctl — coordinates the pilot's OSD record switch (rec_switch.h) and the N3's OK-key toggle
 * into the `record=` field of the status file (read by src/entry.c -> src/record.c ofdm_record_wanted).
 *
 * Rules ("last action wins"):
 *   - Pressing OK toggles recording (stops if running or requested ON, starts if idle or requested
 *     OFF) and overrides the OSD switch until the switch next changes.
 *   - A debounced OSD switch change (0->1, 1->0, or first-seen ON -1->1) clears any OK-key override
 *     so the radio switch wins. A first-seen resting OFF (-1->0) does not cancel an active OK-key
 *     start that began before video lock.
 *   - When an OK-started recording ends by itself (e.g. card full or external stop after it was
 *     observed running), the OK-key override resets cleanly and emits 0 (`idle_zero`) so
 *     src/record.c's edge detector (`last`) returns to 0 and the next OK press or switch ON starts
 *     on the first action.
 *   - When `rec_switch=0` (manual-only), OSD switch samples are ignored and `sw` is cleared without
 *     disturbing OK-key control.
 *   - On Goggles 3 (`TG_CAPS_REC_KEY == 0`), `rec_ctl_key` is never called, so `key` stays -1 and
 *     output is strictly `sw.is`.
 */
#ifndef OFDM_REC_CTL_H
#define OFDM_REC_CTL_H

#include <stddef.h>
#include "rec_switch.h"

typedef struct {
    rec_switch_t sw;        /* debounced OSD switch: is in {-1, 0, 1} */
    int          key;       /* N3 OK override: -1 none, 0 stop, 1 start */
    int          seen_run;  /* 1 once recorder was observed running for key == 1 */
    int          idle_zero; /* 1 after key == 1 self-stopped: emit 0 so record.c resets last=0 */
} rec_ctl_t;

#define REC_CTL_INIT { { -1, -1, 0 }, -1, 0, 0 }

static inline void rec_ctl_init(rec_ctl_t *c) {
    *c = (rec_ctl_t)REC_CTL_INIT;
}

/* Value written to `/run/open_ofdm/status` `record=` (-1 unknown, 0 off, 1 on). */
static inline int rec_ctl_out(const rec_ctl_t *c) {
    if (c->key >= 0) return c->key;
    if (c->idle_zero) return 0;
    return c->sw.is;
}

/* Value reported to the HUD warning engine (`warn_in_t.rec_switch`): -1 unknown, 0 off, 1 on.
 * Unlike `rec_ctl_out`, does not turn `-1` into `0` via `idle_zero` so armed `NO REC` still works. */
static inline int rec_ctl_hud_sw(const rec_ctl_t *c) {
    return c->key >= 0 ? c->key : c->sw.is;
}

/* Observe actual recorder state (`rec_running`: 1 running/waiting, 0 idle, -1 unknown).
 * Returns 1 if an OK-started recording ended by itself and `rec_ctl_out` changed (status flush needed). */
static inline int rec_ctl_sync(rec_ctl_t *c, int rec_running) {
    if (rec_running < 0) return 0;
    if (rec_running > 0) {
        if (c->key == 1) c->seen_run = 1;
        return 0;
    }
    if (c->key == 1 && c->seen_run) {
        const int before = rec_ctl_out(c);
        c->key = -1;
        c->seen_run = 0;
        c->idle_zero = 1;
        return rec_ctl_out(c) != before;
    }
    return 0;
}

/* Handle an N3 OK key press (`rec_running`: 1 running/waiting, 0 idle, -1 unknown).
 * Returns the new requested state: 1 = start, 0 = stop. */
static inline int rec_ctl_key(rec_ctl_t *c, int rec_running) {
    rec_ctl_sync(c, rec_running);
    const int cur = c->key >= 0 ? c->key
                  : rec_running >= 0 ? (rec_running != 0)
                  : (c->sw.is == 1);
    const int want = !cur;
    c->key = want;
    c->seen_run = 0;
    c->idle_zero = 0;
    return want;
}

/* Step the OSD record switch (`sw_enabled`: setting `rec_switch`, `osd_read`: rec_switch_read() or -1
 * if unlocked/absent, `need`: debounce count, typically 3).
 * Sets `*sw_changed = 1` if `c->sw.is` transitioned to a new state (for logging).
 * Returns 1 if `rec_ctl_out` changed (status flush needed). */
static inline int rec_ctl_switch(rec_ctl_t *c, int sw_enabled, int osd_read, int need, int *sw_changed) {
    if (sw_changed) *sw_changed = 0;
    const int before = rec_ctl_out(c);
    if (!sw_enabled) {
        c->sw = (rec_switch_t){ -1, -1, 0 };
        return rec_ctl_out(c) != before;
    }
    const int prev_sw = c->sw.is;
    if (!rec_switch_step(&c->sw, osd_read, need)) return 0;
    if (sw_changed) *sw_changed = 1;
    const int new_sw = c->sw.is;
    c->idle_zero = 0;
    /* Any real switch edge (0->1, 1->0), first-seen ON (-1->1), or switch agreeing with key clears OK override.
     * Only first-seen resting OFF (-1->0) preserves an active OK-key start (key == 1). */
    if (prev_sw >= 0 || new_sw == 1 || c->key == new_sw) {
        c->key = -1;
        c->seen_run = 0;
    }
    return rec_ctl_out(c) != before;
}

/* Status-page mode label (#dlb):
 * locked received mode > explicit menu video_mode (1..5 matching band) > last locked mode on same
 * channel+band > band default ("540p60" narrow, "720p60" wide). */
static inline const char *ofdm_status_mode_pick(const char *locked_mode, int video_mode, int band_narrow,
                                                const char *last_mode) {
    static const char *const CHOSEN[] = { NULL, "720p60", "1080p30", "540p90", "540p90 crop", "540p60" };
    if (locked_mode) return locked_mode;
    if (video_mode > 0 && video_mode < 6 && (band_narrow ? video_mode == 5 : video_mode < 5))
        return CHOSEN[video_mode];
    if (last_mode) return last_mode;
    return band_narrow ? "540p60" : "720p60";
}

#endif /* OFDM_REC_CTL_H */
