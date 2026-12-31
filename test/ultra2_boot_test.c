// SPDX-License-Identifier: AGPL-3.0-or-later
/*
 * ultra2_boot_test.c — Regression tests for #245 live G3 findings:
 *  1) ultra2=1 (2-sym pair mode) cold-start CP build dispatch: pair_hold on half 0 must NOT
 *     consume g_ap_cp_init_build_sent or g_dem_flush_ring_req; half 1 must emit REQ_BUILD.
 *  2) S2_ULTRA_EARLY unlocked chunk TX: when has_mrc==0 (need_rot_slice==0), prev_slot must still
 *     be transmitted over USB so host never hits 3.1 s stream timeout during startup/relock.
 *  3) no_good_chunks super-chunk evaluation (good_32 >= 4): 4.5% random false-good symbols
 *     (ng=95.5% stuck startup as in u5-010918/1.log) must trigger relock in ~30 ms instead of
 *     being reset to 0 by single lucky symbols in 4-sym / 2-sym chunks.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define REQ_INGEST     (1u << 0)
#define REQ_BUILD      (1u << 1)
#define REQ_FLUSH_RING (1u << 2)

/* Model of the exact AP pairing + CP build-request state machine in fw/ant4/hook/ap_ofdm.c */
struct sim_ap {
    uint32_t g_dem_gtbls_uploaded;
    uint32_t g_ap_gpre_next;
    uint32_t g_ap_gpre_sub;
    uint32_t g_ap_gpre_cur_gs;
    uint32_t g_ap_cp_init_build_sent;
    uint32_t g_dem_flush_ring_req;
    uint32_t weights_valid;
    uint32_t pair_active;
    uint32_t pair_gs;
    uint32_t cp_reqs;
    uint32_t cp_builds;
    uint32_t cp_flushes;
    uint32_t cp_last_nsyms;
    uint32_t cp_build_eta;
    /* Bank metadata (ping-pong 0/1) */
    struct {
        uint32_t n_syms;
        uint32_t ap_pending;
        uint32_t gs;
        uint32_t gsub;
        uint32_t has_mrc;
        uint32_t need_rot_slice;
    } bank[2];
    /* USB TX model */
    uint32_t sent_chunks;
    uint32_t sent_unlocked;
    uint32_t sent_locked;
};

static void sim_kick_bank(struct sim_ap *s, uint32_t b, uint32_t n_syms) {
    uint32_t gs, gsub;
    if (n_syms == 2u && s->g_dem_gtbls_uploaded) {
        if (s->g_ap_gpre_sub == 0u) {
            gs = s->g_ap_gpre_next;
            s->g_ap_gpre_next = (gs + 1u < 3u) ? (gs + 1u) : 0u;
            s->g_ap_gpre_cur_gs = gs;
            gsub = 0u;
            s->g_ap_gpre_sub = 1u;
        } else {
            gs = s->g_ap_gpre_cur_gs;
            gsub = 1u;
            s->g_ap_gpre_sub = 0u;
        }
    } else {
        gs = s->g_ap_gpre_next;
        s->g_ap_gpre_next = (gs + 1u < 3u) ? (gs + 1u) : 0u;
        gsub = 0u;
        s->g_ap_gpre_sub = 0u;
    }
    s->bank[b].n_syms = n_syms;
    s->bank[b].ap_pending = n_syms;
    s->bank[b].gs = gs;
    s->bank[b].gsub = gsub;
    s->bank[b].has_mrc = (s->g_dem_gtbls_uploaded && s->weights_valid) ? 1u : 0u;
    s->bank[b].need_rot_slice = 0u;
}

static void sim_lock_and_gather(struct sim_ap *s, uint32_t b) {
    /* s2_cp_mrc_send_reset() zeroes g_ap_gpre_next, then lock_and_gather advances past bm->gs */
    s->g_ap_gpre_next = 0u;
    s->g_ap_gpre_next = (s->bank[b].gs + 1u < 3u) ? (s->bank[b].gs + 1u) : 0u;
    s->g_dem_gtbls_uploaded = 1u;
    if (s->bank[b].n_syms == 2u && s->bank[b].gsub == 0u) {
        s->g_ap_gpre_cur_gs = s->bank[b].gs;
        s->g_ap_gpre_sub = 1u;
    }
}

static void sim_ap_process_bank(struct sim_ap *s, uint32_t b) {
    if (!s->bank[b].ap_pending) return;
    s->bank[b].ap_pending = 0u;
    const uint32_t gs = s->bank[b].gs;
    const int pair_mode = (s->bank[b].n_syms == 2u) ? 1 : 0;
    int pair_hold = 0;
    uint32_t cp_n_syms = s->bank[b].n_syms;
    if (pair_mode && s->bank[b].gsub == 0u) {
        s->pair_active = 1u;
        s->pair_gs = gs;
        pair_hold = 1;
    } else if (pair_mode && s->bank[b].gsub == 1u && s->pair_active && s->pair_gs == gs) {
        cp_n_syms = 4u;
        s->pair_active = 0u;
    } else if (s->bank[b].gsub != 0u) {
        s->pair_active = 0u;
        pair_hold = 1;
    }
    if (s->bank[b].has_mrc) {
        s->bank[b].need_rot_slice = 1u;
    }
    /* Fixed order (#245): only consume init_build_sent & flush_ring_req when actually dispatching! */
    if (!pair_hold) {
        uint32_t rflags = REQ_INGEST;
        if (s->g_dem_flush_ring_req) {
            rflags |= REQ_FLUSH_RING;
            s->g_dem_flush_ring_req = 0u;
        }
        if (!s->weights_valid && !s->g_ap_cp_init_build_sent) {
            rflags |= REQ_BUILD;
            s->g_ap_cp_init_build_sent = 1u;
        }
        s->cp_reqs++;
        s->cp_last_nsyms = cp_n_syms;
        if (rflags & REQ_FLUSH_RING) s->cp_flushes++;
        if (rflags & REQ_BUILD) {
            s->cp_builds++;
            s->cp_build_eta = 3u; /* ~240 us = 3 x 78 us banks */
        }
    }
}

static void test_ultra2_cold_start_and_early_tx(void) {
    struct sim_ap s;
    memset(&s, 0, sizeof s);
    s.g_dem_flush_ring_req = 1u;

    uint32_t cur_b = 0u;
    uint32_t prev_slot = 4u, early_slot = 4u;
    for (uint32_t k = 0u; k < 20u; k++) {
        uint32_t cur_slot = k & 3u;
        uint32_t prev_b = cur_b ^ 1u;

        /* Finish previous early_slot USB TX */
        if (early_slot < 4u) {
            s.sent_chunks++;
            s.sent_locked++;
            early_slot = 4u;
        }
        /* Harvest CP weights once build completes */
        if (s.cp_build_eta > 0u) {
            s.cp_build_eta--;
            if (s.cp_build_eta == 0u) s.weights_valid = 1u;
        }

        sim_kick_bank(&s, cur_b, 2u);
        /* Zero SHARERAM GPRE race: when kicking a new slot (gsub==0), never stomp on prev_b's pending GPRE slot! */
        if (s.bank[prev_b].ap_pending && s.bank[cur_b].gsub == 0u) {
            assert(s.bank[cur_b].gs != s.bank[prev_b].gs);
        }
        sim_ap_process_bank(&s, prev_b);
        if (!s.g_dem_gtbls_uploaded) sim_lock_and_gather(&s, cur_b);

        /* S2_ULTRA_EARLY TX with unlocked fallback */
        if (k >= 1u && prev_slot < 4u) {
            if (s.bank[prev_b].need_rot_slice) {
                s.bank[prev_b].need_rot_slice = 0u;
                early_slot = prev_slot;
            } else {
                s.sent_chunks++;
                s.sent_unlocked++;
            }
        }
        prev_slot = cur_slot;
        cur_b ^= 1u;
    }

    assert(s.cp_builds == 1u);
    assert(s.cp_flushes == 1u);
    assert(s.cp_last_nsyms == 4u);
    assert(s.weights_valid == 1u);
    assert(s.sent_unlocked >= 4u);
    assert(s.sent_locked >= 12u);
    assert(s.sent_chunks >= 18u);
    printf("  ultra2 cold-start + early USB TX: PASS (cp_builds=%u flushes=%u unlocked=%u locked=%u total=%u)\n",
           s.cp_builds, s.cp_flushes, s.sent_unlocked, s.sent_locked, s.sent_chunks);
}

static void test_no_good_chunks_super_end(void) {
    /* Simulate ng=95.5% (1 false-good symbol every 22 symbols) across 2/4/8/32-sym modes */
    const uint32_t c_muls[4] = { 16u, 8u, 4u, 1u };
    const uint32_t syms_per_k[4] = { 2u, 4u, 8u, 32u };
    for (int m = 0; m < 4; m++) {
        uint32_t c_mul = c_muls[m], spk = syms_per_k[m];
        uint32_t good_32 = 0u, no_good = 0u, sym = 0u, hit_at = 0u;
        for (uint32_t k = 0u; k < 200u * c_mul; k++) {
            uint32_t good_k = 0u;
            for (uint32_t i = 0u; i < spk; i++, sym++) {
                if ((sym % 22u) == 7u) good_k++; /* ~4.5% false-good symbols (ng=95.5%) */
            }
            const int super_end = ((k + 1u) & (c_mul - 1u)) == 0u;
            good_32 += good_k;
            if (super_end) {
                if (good_32 >= 4u) no_good = 0u;
                else if (no_good < 60000u) no_good++;
                good_32 = 0u;
                if (no_good >= 24u && !hit_at) {
                    hit_at = (k + 1u) / c_mul; /* super-chunks (1.25 ms each) */
                    break;
                }
            }
        }
        assert(hit_at == 24u); /* exact 30 ms across all 4 chunk sizes! */
    }
    /* Verify snowy real signal (30% ng -> ~22 good symbols / 32) never triggers no_good */
    uint32_t good_32 = 0u, no_good = 0u, sym = 0u;
    for (uint32_t k = 0u; k < 400u * 8u; k++) {
        uint32_t good_k = 0u;
        for (uint32_t i = 0u; i < 4u; i++, sym++) {
            if ((sym % 10u) >= 3u) good_k++; /* 70% good */
        }
        const int super_end = ((k + 1u) & 7u) == 0u;
        good_32 += good_k;
        if (super_end) {
            if (good_32 >= 4u) no_good = 0u;
            else no_good++;
            good_32 = 0u;
        }
    }
    assert(no_good == 0u);
    /* Verify split threshold (#255/#268): once verified + locked (sym_in >= 2048), even weak-signal
     * Long Range snow-through with only 1..2 good symbols per 32 keeps no_good_chunks == 0! */
    for (int verified = 0; verified <= 1; verified++) {
        uint32_t g32 = 0u, ng = 0u, s_in = verified ? 2048u : 128u;
        for (uint32_t k = 0u; k < 400u; k++) {
            uint32_t good_k = 0u;
            for (uint32_t i = 0u; i < 32u; i++) {
                if (i == 10u || i == 25u) good_k++; /* 2/32 = 6.25% good (deep LR snow) */
            }
            g32 += good_k;
            const uint32_t min_good = (verified && s_in >= 2048u) ? 1u : 4u;
            if (g32 >= min_good) ng = 0u;
            else if (ng < 60000u) ng++;
            g32 = 0u;
            s_in += 32u;
        }
        if (verified) assert(ng == 0u);
        else assert(ng == 400u);
    }
    printf("  no_good_chunks split (unverified>=4 vs verified>=1): PASS (unverified ng=95.5%% -> 30 ms; verified LR 2/32 -> 0)\n");
}

int main(void) {
    test_ultra2_cold_start_and_early_tx();
    test_no_good_chunks_super_end();
    printf("ultra2_boot_test: ALL PASS\n");
    return 0;
}
