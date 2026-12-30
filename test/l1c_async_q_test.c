/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Host unit test for Ticket #9yx: Non-blocking AP -> L1C async RPC queue + self-arming VBI gain gating.
 * Tests the exact production inline queue in fw/ant4/hook/s2/s2_rxdfe.h against a mocked L1C DTCM mailbox:
 *   1. Dual-port simultaneous gain steps (0x03 + 0x0c): Port 0 posts immediately with zero spin, Port 1 queues
 *      and flushes on the next s2_l1c_async_poll() once L1C completes Port 0.
 *   2. Latest-wins coalescing when rapid gain/NCO updates arrive while L1C is busy (never drops latest value).
 *   3. Priority order: NCO -> ANT_SIDES -> Port 0 gain -> Port 1 gain -> All-ant gain.
 *   4. Self-arming VBI gain gating: non-urgent gain steps defer until VBI pulse (or 4-tick safety timeout),
 *      urgent steps (clipping/panic/LNA) bypass VBI hold immediately, and silence auto-disables VBI hold.
 *   5. Stream-exit s2_l1c_async_drain() flushes remaining queued commands and waits for L1C idle.
 * cc -std=gnu11 -Wall -Wextra -o t test/l1c_async_q_test.c && ./t */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define S2_CM7_H
static inline void cm7_nop(void) {}
static inline void cm7_dsb(void) {}
static inline void cm7_dmb(void) {}
static inline void cm7_isb(void) {}
static inline void cm7_wfi(void) {}

#ifdef S2_TEST_ANT4W
#include "../fw/ant4w/hook/s2/s2_hw.h"
static uint32_t dummy_reg;
#undef S2_REG32
#define S2_REG32(a) (dummy_reg)
#include "../fw/ant4w/hook/s2/s2_l1c_amt_lite.h"

static struct s2_amt_lite_mailbox mock_mb;
#define S2_AMT_LITE_MBOX_PTR() (&mock_mb)
#include "../fw/ant4w/hook/s2/s2_rxdfe.h"
#else
#include "../fw/ant4/hook/s2/s2_hw.h"
static uint32_t dummy_reg;
#undef S2_REG32
#define S2_REG32(a) (dummy_reg)
#include "../fw/ant4/hook/s2/s2_l1c_amt_lite.h"

static struct s2_amt_lite_mailbox mock_mb;
#define S2_AMT_LITE_MBOX_PTR() (&mock_mb)
#include "../fw/ant4/hook/s2/s2_rxdfe.h"
#endif

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

struct l1c_event {
    uint32_t op, a0, a1, a2;
};
static struct l1c_event log_ev[32];
static unsigned n_ev;

static void l1c_reset(void) {
    memset(&mock_mb, 0, sizeof mock_mb);
    mock_mb.magic   = S2_AMT_LITE_MAGIC;
    mock_mb.version = S2_AMT_LITE_VERSION;
    mock_mb.state   = S2_AMT_LITE_RUNNING;
    n_ev = 0;
}

/* Simulate L1C finishing the currently in-flight mailbox command */
static int l1c_step(void) {
    if (mock_mb.req_seq == 0u || mock_mb.req_seq == mock_mb.rsp_seq) return 0;
    if (n_ev < 32u) {
        log_ev[n_ev].op = mock_mb.req_op;
        log_ev[n_ev].a0 = mock_mb.req_args[0];
        log_ev[n_ev].a1 = mock_mb.req_args[1];
        log_ev[n_ev].a2 = mock_mb.req_args[2];
        n_ev++;
    }
    mock_mb.rsp_status = S2_AMT_LITE_OK;
    mock_mb.rsp_seq    = mock_mb.req_seq;
    return 1;
}

int main(void) {
    l1c_reset();
    s2_l1c_async_reset(&g_s2_l1c_q, 1u);

    /* 1. Simultaneous Port 0 + Port 1 gain step: Port 0 posts immediately, Port 1 queues non-blocking */
    s2_l1c_async_enqueue_gain(&g_s2_l1c_q, 0x03u, 18, 20, 1);
    CHECK(mock_mb.req_seq == 1u && mock_mb.rsp_seq == 0u);
    CHECK(mock_mb.req_op == S2_AMT_LITE_SET_GAIN && mock_mb.req_args[0] == 0x03u);
    CHECK(mock_mb.req_args[1] == 18u && mock_mb.req_args[2] == 20u);

    /* Port 1 arrives while L1C is still executing Port 0 SPI -> queues with zero spin! */
    s2_l1c_async_enqueue_gain(&g_s2_l1c_q, 0x0cu, 12, 14, 1);
    CHECK(mock_mb.req_seq == 1u);
    CHECK(g_s2_l1c_q.g1_pend == 1u);
    CHECK(s2_l1c_async_poll(&g_s2_l1c_q) == 0); /* still busy */

    /* 2. Latest-wins coalescing while L1C is busy (Port 1 updated twice + NCO arrives) */
    s2_l1c_async_enqueue_gain(&g_s2_l1c_q, 0x0cu, 10, 16, 1);
    CHECK(g_s2_l1c_q.coalesced == 1u);
    s2_l1c_async_enqueue_nco(&g_s2_l1c_q, 0x12345678u);
    CHECK(g_s2_l1c_q.nco_pend == 1u);

    /* L1C finishes Port 0 -> next poll dispatches higher-priority NCO first, then Port 1 latest value */
    CHECK(l1c_step() == 1);
    CHECK(s2_l1c_async_poll(&g_s2_l1c_q) == 1);
    CHECK(mock_mb.req_op == S2_AMT_LITE_SET_NCO && mock_mb.req_args[0] == 0x12345678u);
    CHECK(l1c_step() == 1);
    CHECK(s2_l1c_async_poll(&g_s2_l1c_q) == 1);
    CHECK(mock_mb.req_op == S2_AMT_LITE_SET_GAIN && mock_mb.req_args[0] == 0x0cu);
    CHECK(mock_mb.req_args[1] == 10u && mock_mb.req_args[2] == 16u);
    CHECK(l1c_step() == 1);
    CHECK(n_ev == 3u && g_s2_l1c_q.posts == 3u);

    /* 3. Self-arming VBI gain gating */
    s2_l1c_async_vbi_pulse(&g_s2_l1c_q);
    CHECK(g_s2_l1c_q.vbi_gate_en == 1u);
    /* Non-urgent +/-2 dB gain step defers cleanly waiting for VBI */
    s2_l1c_async_enqueue_gain(&g_s2_l1c_q, 0x03u, 22, 22, 0);
    CHECK(g_s2_l1c_q.g0_pend == 1u && g_s2_l1c_q.vbi_defer == 4u && g_s2_l1c_q.deferred == 1u);
    CHECK(s2_l1c_async_poll(&g_s2_l1c_q) == 0); /* held outside VBI */
    /* VBI pulse arrives -> fires deferred step immediately! */
    s2_l1c_async_vbi_pulse(&g_s2_l1c_q);
    CHECK(g_s2_l1c_q.g0_pend == 0u && mock_mb.req_op == S2_AMT_LITE_SET_GAIN && mock_mb.req_args[1] == 22u);
    CHECK(l1c_step() == 1);

    /* Urgent (clipping/panic) step bypasses VBI hold immediately! */
    s2_l1c_async_enqueue_gain(&g_s2_l1c_q, 0x03u, 24, 24, 0);
    CHECK(g_s2_l1c_q.vbi_defer == 4u);
    s2_l1c_async_enqueue_gain(&g_s2_l1c_q, 0x0cu, 6, 6, 1); /* urgent! */
    CHECK(g_s2_l1c_q.vbi_defer == 0u);
    CHECK(mock_mb.req_op == S2_AMT_LITE_SET_GAIN); /* posted immediately */
    CHECK(l1c_step() == 1);
    CHECK(s2_l1c_async_poll(&g_s2_l1c_q) == 1);
    CHECK(l1c_step() == 1);

    /* Safety timeout: if VBI pulses stop, non-urgent step still flushes after 4 FE ticks and VBI gate auto-disables after 8 */
    s2_l1c_async_enqueue_gain(&g_s2_l1c_q, 0x03u, 26, 26, 0);
    for (int t = 0; t < 3; t++) {
        s2_l1c_async_tick(&g_s2_l1c_q);
        CHECK(g_s2_l1c_q.g0_pend == 1u);
    }
    s2_l1c_async_tick(&g_s2_l1c_q); /* 4th tick -> timeout flush! */
    CHECK(g_s2_l1c_q.g0_pend == 0u && mock_mb.req_args[1] == 26u);
    CHECK(l1c_step() == 1);
    for (int t = 0; t < 5; t++) s2_l1c_async_tick(&g_s2_l1c_q);
    CHECK(g_s2_l1c_q.vbi_gate_en == 0u);

    /* 4. ANT_SIDES_LIVE + VBI probe priority over gain */
    s2_l1c_async_enqueue_gain(&g_s2_l1c_q, 0x03u, 28, 28, 1); /* occupies L1C */
    s2_l1c_async_enqueue_gain(&g_s2_l1c_q, 0x0cu, 14, 14, 1);
    s2_l1c_async_enqueue_probe(&g_s2_l1c_q, 1u);
    s2_l1c_async_enqueue_probe(&g_s2_l1c_q, 2u); /* coalesces to mode 2 */
    s2_l1c_async_enqueue_sides(&g_s2_l1c_q, 2u);
    CHECK(l1c_step() == 1);
    CHECK(s2_l1c_async_poll(&g_s2_l1c_q) == 1);
    CHECK(mock_mb.req_op == S2_AMT_LITE_ANT_SIDES && mock_mb.req_args[0] == 2u);
    CHECK(l1c_step() == 1);
    CHECK(s2_l1c_async_poll(&g_s2_l1c_q) == 1);
    CHECK(mock_mb.req_op == S2_AMT_LITE_PROBE_SIDES && mock_mb.req_args[0] == 2u);
    CHECK(l1c_step() == 1);
    CHECK(s2_l1c_async_poll(&g_s2_l1c_q) == 1);
    CHECK(mock_mb.req_op == S2_AMT_LITE_SET_GAIN && mock_mb.req_args[0] == 0x0cu);
    CHECK(l1c_step() == 1);

    /* 5. Drain cleanly clears enabled flag */
    s2_l1c_async_drain(&g_s2_l1c_q, 100u);
    CHECK(g_s2_l1c_q.enabled == 0u && mock_mb.req_seq == mock_mb.rsp_seq);

    if (fails) printf("%d FAILED\n", fails);
    else printf("l1c_async_q: ok (posts=%u coalesced=%u deferred=%u)\n",
                g_s2_l1c_q.posts, g_s2_l1c_q.coalesced, g_s2_l1c_q.deferred);
    return fails != 0;
}
