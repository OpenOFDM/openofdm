/* SPDX-License-Identifier: MIT */
/*
 * s2_vbi_probe.h — VBI-Only 6-Antenna SPDT Diversity Probing State Machine (Ticket #qqn / F-001).
 *
 * DJI Goggles 3 routes 6 physical antennas into 4 simultaneous RXDFE0..3 chains via 0x5200c818 bits [1:0]:
 *   - ANT2 (side 0): bit 0 selects Left Fold-out (0) vs Left Forehead/Headband (1)
 *   - ANT3 (side 1): bit 1 selects Right Fold-out (0) vs Right Forehead/Headband (1)
 *   - ANT0, ANT1:    fixed center antennas (always active)
 *
 * Runs strictly on L1C Cortex-M7 (98-99% idle) during HDZero's 17-symbol (665 us) VBI gap between
 * pictures. Measures back-to-back gain-matched power (128 samples on current sides, flip 0x5200c818,
 * ~24 us flush, 128 samples on alternate sides, restore or commit winner -> ~50 us total dwell,
 * 0 us active picture latency, 0 mid-picture switches).
 *
 * Pure freestanding integer C (zero float, zero libm) — runs identically on L1C CM7 and host tests.
 */
#ifndef S2_VBI_PROBE_H
#define S2_VBI_PROBE_H

#include <stdint.h>
#include "s2_l1c_amt_lite.h"

#ifdef __cplusplus
extern "C" {
#endif

#define S2_VBI_PROBE_MODE_OFF     0u
#define S2_VBI_PROBE_MODE_NORMAL  1u /* Normal / Long Range: 30-frame (0.5 s) cadence, +2.5 dB x2 or +6 dB instant */
#define S2_VBI_PROBE_MODE_RACING  2u /* Racing / Ultra:      60-frame (1.0 s) cadence, +4.0 dB x2 or +8 dB instant */

#define S2_VBI_PROBE_CLIP_THR     4u /* >4 clipped samples out of 128 counts as clipping */

struct s2_vbi_probe_state {
    uint32_t vbi_ticks;     /* total VBI pulses received */
    uint32_t probes;        /* total ~50 us hardware probes executed */
    uint32_t switches;      /* total committed 0x5200c818 diversity switches */
    uint32_t sides;         /* active S2_ANT_SIDES_* mask (0..3) */
    uint32_t last_cur[2];   /* last measured baseline power [0=ANT2 left, 1=ANT3 right] */
    uint32_t last_alt[2];   /* last measured alternate power [0=ANT2 left, 1=ANT3 right] */
    uint32_t pwr_ema[2];    /* smoothed baseline power per side (detects sudden head-shadow drop) */
    uint16_t dwell[2];      /* frames remaining before side may switch again */
    uint16_t until_probe;   /* VBI ticks remaining until next hardware probe */
    uint8_t  wins[2];       /* consecutive probes where alternate beat active by margin */
    uint8_t  init;          /* 1 once sides initialized */
    uint8_t  pad;
};

static inline void s2_vbi_probe_reset(struct s2_vbi_probe_state *st, uint32_t init_sides)
{
    uint8_t *p = (uint8_t *)st;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(*st); i++) p[i] = 0u;
    st->sides       = init_sides & 3u;
    st->until_probe = 10u; /* first probe after 10 clean frames (~167 ms) */
    st->init        = 1u;
}

static inline uint32_t s2_vbi_probe_pins_to_sides(uint32_t pins)
{
    return ((pins & 1u) ? S2_ANT_SIDES_LEFT_HB : 0u) | ((pins & 2u) ? 0u : S2_ANT_SIDES_RIGHT_HB);
}

/*
 * Advance one VBI frame tick. Returns 1 when a hardware probe should run in this VBI, 0 otherwise.
 * Zero hardware access on non-probe ticks (< 0.1 us on L1C M7).
 */
static inline int s2_vbi_probe_tick(struct s2_vbi_probe_state *st, uint32_t mode)
{
    if (mode != S2_VBI_PROBE_MODE_NORMAL && mode != S2_VBI_PROBE_MODE_RACING) return 0;
    st->vbi_ticks++;
    for (int s = 0; s < 2; s++) {
        if (st->dwell[s] > 0u) st->dwell[s]--;
    }
    if (st->until_probe > 1u) {
        st->until_probe--;
        return 0;
    }
    st->until_probe = (mode == S2_VBI_PROBE_MODE_RACING) ? 60u : 30u;
    return 1;
}

/*
 * Evaluate one completed back-to-back VBI probe on [0=ANT2 left, 1=ANT3 right].
 * Updates hysteresis/dwell/EMA state and returns the new 2-bit S2_ANT_SIDES_* mask (0..3)
 * to write immediately to 0x5200c818 (either restoring st->sides or committing the winner).
 */
static inline uint32_t s2_vbi_probe_decide(struct s2_vbi_probe_state *st, uint32_t mode,
                                           const uint32_t cur_pwr[2], const uint32_t cur_clips[2],
                                           const uint32_t alt_pwr[2], const uint32_t alt_clips[2])
{
    const uint32_t thr_pct   = (mode == S2_VBI_PROBE_MODE_RACING) ? 251u : 178u; /* +4.0 dB vs +2.5 dB */
    const uint32_t inst_pct  = (mode == S2_VBI_PROBE_MODE_RACING) ? 631u : 400u; /* +8.0 dB vs +6.0 dB */
    const uint16_t dwell_set = (mode == S2_VBI_PROBE_MODE_RACING) ? 60u  : 30u;
    const uint16_t fast_cad  = (mode == S2_VBI_PROBE_MODE_RACING) ? 12u  : 6u;

    st->probes++;
    uint32_t new_sides = st->sides & 3u;
    int sudden_drop = 0;

    for (int s = 0; s < 2; s++) {
        const uint32_t cp = cur_pwr[s] ? cur_pwr[s] : 1u;
        const uint32_t ap = alt_pwr[s];
        const int cur_clip = (cur_clips[s] > S2_VBI_PROBE_CLIP_THR);
        const int alt_clip = (alt_clips[s] > S2_VBI_PROBE_CLIP_THR);

        st->last_cur[s] = cur_pwr[s];
        st->last_alt[s] = alt_pwr[s];

        if (st->pwr_ema[s] == 0u) {
            st->pwr_ema[s] = cp;
        } else {
            /* >4 dB drop vs EMA (cp * 5 < ema * 2) accelerates next probe for fast head-shadow tracking */
            if ((uint64_t)cp * 5u < (uint64_t)st->pwr_ema[s] * 2u) sudden_drop = 1;
            st->pwr_ema[s] = st->pwr_ema[s] - (st->pwr_ema[s] >> 3) + (cp >> 3);
            if (st->pwr_ema[s] == 0u) st->pwr_ema[s] = 1u;
        }

        /* Never switch onto a clipping antenna while current is unclipped */
        if (alt_clip && !cur_clip) {
            st->wins[s] = 0u;
            continue;
        }

        /* Instant relief if active antenna is clipping and alternate is clean (respecting dwell) */
        int commit = 0;
        if (cur_clip && !alt_clip && ap > 0u) {
            if (st->dwell[s] == 0u) commit = 1;
        } else {
            const int beat_margin = ((uint64_t)ap * 100u > (uint64_t)cp * (uint64_t)thr_pct);
            const int beat_inst   = ((uint64_t)ap * 100u > (uint64_t)cp * (uint64_t)inst_pct);
            if (beat_inst && st->dwell[s] == 0u) {
                commit = 1;
            } else if (beat_margin) {
                if (st->wins[s] < 255u) st->wins[s]++;
                if (st->wins[s] >= 2u && st->dwell[s] == 0u) commit = 1;
                /* Confirming a first win sooner reduces head-shadow reaction time to ~100 ms */
                if (!commit && st->dwell[s] == 0u) sudden_drop = 1;
            } else {
                st->wins[s] = 0u;
            }
        }

        if (commit) {
            new_sides ^= (1u << (uint32_t)s);
            st->dwell[s]   = dwell_set;
            st->wins[s]    = 0u;
            st->pwr_ema[s] = ap ? ap : 1u;
            st->switches++;
        }
    }

    if (sudden_drop && st->until_probe > fast_cad) {
        st->until_probe = fast_cad;
    }
    st->sides = new_sides;
    return new_sides;
}

#ifdef __cplusplus
}
#endif

#endif /* S2_VBI_PROBE_H */
