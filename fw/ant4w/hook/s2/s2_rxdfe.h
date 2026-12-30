/* SPDX-License-Identifier: MIT */
/*
 * s2_rxdfe.h — Sparrow2 RXDFE I/Q capture DMA driver (collision-free SHARERAM 0x73280000).
 *
 * Verified live on Goggles 3 Goggles 3 (services/host/s2_ap_hook_g3.c).
 */
#ifndef S2_RXDFE_H
#define S2_RXDFE_H

#include <stdint.h>
#include "s2_hw.h"
#include "s2_cm7.h"
#include "s2_l1c_amt.h"
#include "s2_l1c_amt_lite.h"

#define S2_RXDFE_DUMP_FALLBACK 0x50020000u
#define S2_DOOR2_BASE          0x52110000u
#define S2_DOOR2_WR_CNT        (S2_DOOR2_BASE + 0xe4u)
#define S2_DOOR2_RING_BASE     0x73200000u /* 4 x 256 KiB planar 16-bit rings (0x73200000..0x732fffff) */
#define S2_DOOR2_LANE_STRIDE   0x00040000u /* 256 KiB = 65,536 complex 16-bit samples/lane */
#define S2_DOOR2_RING_WORDS    0x00010000u /* 65,536 samples (power-of-2 & 0xffff wrap) */

#ifndef S2_AMT_LITE_MBOX_PTR
#define S2_AMT_LITE_MBOX_PTR() ((volatile struct s2_amt_lite_mailbox *)(uintptr_t)S2_AMT_LITE_MAILBOX_GLOBAL)
#endif

static inline int s2_amt_lite_active(void)
{
    return (S2_AMT_LITE_MBOX_PTR()->magic == S2_AMT_LITE_MAGIC);
}

static inline int s2_door2_active(void)
{
    if (!s2_amt_lite_active()) return 0;
    uint32_t en     = S2_REG32(S2_AMT_LITE_MAILBOX_GLOBAL + offsetof(struct s2_amt_lite_mailbox, door2_en));
    uint32_t rbase  = S2_REG32(S2_AMT_LITE_MAILBOX_GLOBAL + offsetof(struct s2_amt_lite_mailbox, door2_ring_base));
    uint32_t stride = S2_REG32(S2_AMT_LITE_MAILBOX_GLOBAL + offsetof(struct s2_amt_lite_mailbox, door2_lane_stride));
    uint32_t nw     = S2_REG32(S2_AMT_LITE_MAILBOX_GLOBAL + offsetof(struct s2_amt_lite_mailbox, door2_ring_words));
    /* Require all four geometry words so older 0xd0-byte mailboxes (e.g. ant4u/ N3 diag at +0xcc) never false-match. */
    return (en == 1u && rbase == S2_DOOR2_RING_BASE && stride == S2_DOOR2_LANE_STRIDE && nw == S2_DOOR2_RING_WORDS) ? 1 : 0;
}

static inline uint32_t s2_door2_write_samp(uint32_t ring_mask)
{
    uint32_t wr0 = S2_REG32(S2_AMT_LITE_MAILBOX_GLOBAL + offsetof(struct s2_amt_lite_mailbox, door2_wr0));
    return (S2_REG32(S2_DOOR2_WR_CNT) - wr0) & ring_mask;
}

static inline int s2_amt_lite_is_idle(void)
{
    volatile struct s2_amt_lite_mailbox *mb = S2_AMT_LITE_MBOX_PTR();
    if (mb->magic != S2_AMT_LITE_MAGIC || mb->version != S2_AMT_LITE_VERSION ||
        mb->state == S2_AMT_LITE_FAULT) {
        return 0;
    }
    return (mb->req_seq == mb->rsp_seq) ? 1 : 0;
}

/* Non-blocking fire-and-forget post to L1C DTCM mailbox (<0.5 us, zero spin).
 * Returns 0 if posted, -1 if L1C inactive/faulted, -2 if previous RPC still in flight. */
static inline int s2_amt_lite_rpc_try_post(uint32_t op, uint32_t a0, uint32_t a1, uint32_t a2)
{
    volatile struct s2_amt_lite_mailbox *mb = S2_AMT_LITE_MBOX_PTR();
    if (mb->magic != S2_AMT_LITE_MAGIC || mb->version != S2_AMT_LITE_VERSION ||
        mb->state == S2_AMT_LITE_FAULT) {
        return -1;
    }
    uint32_t seq = mb->req_seq;
    if (seq != mb->rsp_seq) return -2;
    seq++;
    if (seq == 0u) seq = 1u;
    mb->req_op      = op;
    mb->req_args[0] = a0;
    mb->req_args[1] = a1;
    mb->req_args[2] = a2;
    cm7_dmb();
    mb->req_seq = seq;
    cm7_dsb();
    return 0;
}

static inline int s2_amt_lite_rpc_fast(uint32_t op, uint32_t a0, uint32_t a1, uint32_t a2)
{
    volatile struct s2_amt_lite_mailbox *mb = S2_AMT_LITE_MBOX_PTR();
    if (mb->magic != S2_AMT_LITE_MAGIC || mb->version != S2_AMT_LITE_VERSION ||
        mb->state == S2_AMT_LITE_FAULT) {
        return -1;
    }
    uint32_t w_spins = 2000000u;
    while (mb->req_seq != mb->rsp_seq && mb->state != S2_AMT_LITE_FAULT && --w_spins) {}
    uint32_t seq = mb->req_seq;
    if (seq != mb->rsp_seq) return -2;
    seq++;
    if (seq == 0u) seq = 1u;
    mb->req_op      = op;
    mb->req_args[0] = a0;
    mb->req_args[1] = a1;
    mb->req_args[2] = a2;
    cm7_dmb();
    mb->req_seq = seq;
    cm7_dsb();
    uint32_t spins = 2000000u;
    while (mb->rsp_seq != seq && mb->state != S2_AMT_LITE_FAULT && --spins) {}
    cm7_dmb();
    if (mb->rsp_seq != seq || mb->rsp_status != S2_AMT_LITE_OK) return -3;
    return 0;
}

/*
 * Non-blocking latest-wins AP -> L1C async queue (Ticket #9yx / F-005 / F-007):
 * Eliminates the 0.5-1.27 ms AP SPI blocking stalls during live DEMOD_STREAM while L1C (416 MHz,
 * 98-99% idle) executes RFIC SPI writes and FEM LNA switches asynchronously.
 */
struct s2_l1c_async_q {
    uint32_t enabled;
    uint32_t g0_pend;
    uint32_t g0_mask;
    int32_t  g0_even;
    int32_t  g0_odd;
    uint32_t g1_pend;
    uint32_t g1_mask;
    int32_t  g1_even;
    int32_t  g1_odd;
    uint32_t ga_pend;
    uint32_t ga_mask;
    int32_t  ga_even;
    int32_t  ga_odd;
    uint32_t nco_pend;
    uint32_t nco_step;
    uint32_t sides_pend;
    uint32_t sides_val;
    uint32_t probe_pend;
    uint32_t probe_mode;
    uint32_t vbi_gate_en;
    uint32_t vbi_defer;
    uint32_t vbi_miss;
    uint32_t posts;
    uint32_t coalesced;
    uint32_t deferred;
};

static struct s2_l1c_async_q g_s2_l1c_q;

static inline void s2_l1c_async_reset(struct s2_l1c_async_q *q, uint32_t enable)
{
    uint8_t *p = (uint8_t *)q;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(*q); i++) p[i] = 0u;
    q->enabled = enable ? 1u : 0u;
}

static inline int s2_l1c_async_poll(struct s2_l1c_async_q *q)
{
    if (!q->enabled) return 0;
    if (!(q->nco_pend | q->sides_pend | q->probe_pend | q->g0_pend | q->g1_pend | q->ga_pend)) return 0;
    if (!s2_amt_lite_is_idle()) return 0;

    if (q->nco_pend) {
        if (s2_amt_lite_rpc_try_post(S2_AMT_LITE_SET_NCO, q->nco_step, 0u, 0u) == 0) {
            q->nco_pend = 0u;
            q->posts++;
            return 1;
        }
        return 0;
    }
    if (q->sides_pend) {
        if (s2_amt_lite_rpc_try_post(S2_AMT_LITE_ANT_SIDES, q->sides_val, 0u, 0u) == 0) {
            q->sides_pend = 0u;
            q->posts++;
            return 1;
        }
        return 0;
    }
    if (q->probe_pend) {
        if (s2_amt_lite_rpc_try_post(S2_AMT_LITE_PROBE_SIDES, q->probe_mode, 0u, 0u) == 0) {
            q->probe_pend = 0u;
            q->posts++;
            return 1;
        }
        return 0;
    }
    if (q->vbi_defer > 0u) return 0;
    if (q->g0_pend) {
        if (s2_amt_lite_rpc_try_post(S2_AMT_LITE_SET_GAIN, q->g0_mask,
                                     (uint32_t)q->g0_even, (uint32_t)q->g0_odd) == 0) {
            q->g0_pend = 0u;
            q->posts++;
            return 1;
        }
        return 0;
    }
    if (q->g1_pend) {
        if (s2_amt_lite_rpc_try_post(S2_AMT_LITE_SET_GAIN, q->g1_mask,
                                     (uint32_t)q->g1_even, (uint32_t)q->g1_odd) == 0) {
            q->g1_pend = 0u;
            q->posts++;
            return 1;
        }
        return 0;
    }
    if (q->ga_pend) {
        if (s2_amt_lite_rpc_try_post(S2_AMT_LITE_SET_GAIN, q->ga_mask,
                                     (uint32_t)q->ga_even, (uint32_t)q->ga_odd) == 0) {
            q->ga_pend = 0u;
            q->posts++;
            return 1;
        }
    }
    return 0;
}

static inline void s2_l1c_async_enqueue_gain(struct s2_l1c_async_q *q, uint32_t mask,
                                             int32_t even_db, int32_t odd_db, int urgent)
{
    if (mask == 0x03u) {
        if (q->g0_pend) q->coalesced++;
        q->g0_mask = mask; q->g0_even = even_db; q->g0_odd = odd_db; q->g0_pend = 1u;
    } else if (mask == 0x0cu) {
        if (q->g1_pend) q->coalesced++;
        q->g1_mask = mask; q->g1_even = even_db; q->g1_odd = odd_db; q->g1_pend = 1u;
    } else {
        if (q->ga_pend) q->coalesced++;
        q->ga_mask = mask; q->ga_even = even_db; q->ga_odd = odd_db; q->ga_pend = 1u;
    }
    if (urgent || !q->vbi_gate_en) {
        q->vbi_defer = 0u;
        (void)s2_l1c_async_poll(q);
    } else {
        if (q->vbi_defer == 0u) q->vbi_defer = 4u;
        q->deferred++;
    }
}

static inline void s2_l1c_async_enqueue_nco(struct s2_l1c_async_q *q, uint32_t nco_step)
{
    if (q->nco_pend) q->coalesced++;
    q->nco_step = nco_step;
    q->nco_pend = 1u;
    (void)s2_l1c_async_poll(q);
}

static inline void s2_l1c_async_enqueue_sides(struct s2_l1c_async_q *q, uint32_t sides)
{
    if (q->sides_pend) q->coalesced++;
    q->sides_val  = sides;
    q->sides_pend = 1u;
    (void)s2_l1c_async_poll(q);
}

static inline void s2_l1c_async_enqueue_probe(struct s2_l1c_async_q *q, uint32_t mode)
{
    if (q->probe_pend) q->coalesced++;
    q->probe_mode = mode;
    q->probe_pend = 1u;
    (void)s2_l1c_async_poll(q);
}

static inline void s2_l1c_async_vbi_pulse(struct s2_l1c_async_q *q)
{
    q->vbi_gate_en = 1u;
    q->vbi_miss    = 0u;
    q->vbi_defer   = 0u;
    (void)s2_l1c_async_poll(q);
}

static inline void s2_l1c_async_tick(struct s2_l1c_async_q *q)
{
    if (!q->enabled) return;
    if (q->vbi_defer > 0u) {
        q->vbi_defer--;
    }
    if (q->vbi_gate_en) {
        q->vbi_miss++;
        if (q->vbi_miss >= 8u) {
            q->vbi_gate_en = 0u;
            q->vbi_defer   = 0u;
        }
    }
    (void)s2_l1c_async_poll(q);
}

static inline void s2_l1c_async_drain(struct s2_l1c_async_q *q, uint32_t max_spins)
{
    q->vbi_defer = 0u;
    uint32_t spins = max_spins ? max_spins : 2000000u;
    while (spins--) {
        if (!s2_amt_lite_active()) break;
        volatile struct s2_amt_lite_mailbox *mb = S2_AMT_LITE_MBOX_PTR();
        if (mb->state == S2_AMT_LITE_FAULT) break;
        if (mb->req_seq == mb->rsp_seq) {
            if (!s2_l1c_async_poll(q)) break;
        }
    }
    q->g0_pend = q->g1_pend = q->ga_pend = q->nco_pend = q->sides_pend = q->probe_pend = 0u;
    q->enabled = 0u;
}

static inline uint32_t s2_rxdfe_dump_base(void)
{
    if (s2_amt_lite_active()) {
        return S2_RXDFE_DUMP_FALLBACK;
    }
    uint32_t p = S2_REG32(S2_L1C_DUMP_BASE_PTR);
    if ((p & 0xffff0000u) == 0x50020000u || (p & 0xffff0000u) == 0x52040000u) {
        return p;
    }
    return S2_RXDFE_DUMP_FALLBACK;
}

/* Arm RXDFE circular I/Q DMA into SHARERAM (typically S2_IQ_RING_SAFE_BASE 0x73280000).
 * tap: 1 = post-channel-filter W0/W1 decimated I/Q (0x00103100u),
 *      0 = pre-channel-filter tap (0x00123100u, bits[17:16]=2 per l1c_seg1 @ 0x7301e3f0/0x7301e87c). */
static inline void s2_rxdfe_arm_ring(uint32_t ring_base, uint32_t ring_len,
                                     uint32_t ant_mask, uint32_t tap)
{
    int lite = s2_amt_lite_active();
    uint32_t base = s2_rxdfe_dump_base();
    if (ant_mask == 0u) ant_mask = 0x04u;
    ant_mask &= 0x0fu;

    if (!lite) {
        S2_REG32(S2_L1C_RXDFE_DUMP_CTL + 0x00u) = 0u;
    }
    S2_REG32(base + 0x38u) = 1u;
    cm7_dsb(); cm7_isb();
    S2_REG32(base + 0x38u) = 0u;
    S2_REG32(base + 0x20u) = 0x55aau;
    S2_REG32(base + 0x24u) = tap ? 0x00103100u : 0x00123100u;
    S2_REG32(base + 0x28u) = ring_len;
    S2_REG32(base + 0x2cu) = ring_base;
    (void)S2_REG32(base + 0x5cu);
    S2_REG32(base + 0x5cu) = 0u;
    S2_REG32(base + 0x30u) = 1u;
    cm7_isb(); cm7_dsb();
    S2_REG32(base + 0x30u) = 0u;

    if (!lite) {
        S2_REG32(S2_L1C_RXDFE_DUMP_CTL + 0x04u) = 0u;
        S2_REG32(S2_L1C_RXDFE_DUMP_CTL + 0x08u) = 0xffffu;
        S2_REG32(S2_L1C_RXDFE_DUMP_CTL + 0x0cu) = 0u;
        S2_REG32(S2_L1C_RXDFE_DUMP_CTL + 0x10u) = 0u;
        S2_REG32(S2_L1C_RXDFE_DUMP_CTL + 0x14u) = 0u;
        S2_REG32(S2_L1C_RXDFE_DUMP_CTL + 0x20u) = 0u;
        cm7_dsb();
        S2_REG32(S2_L1C_RXDFE_DUMP_CTL + 0x00u) = 1u | ((tap ? 1u : 0u) << 8) | (ant_mask << 16);
        cm7_dsb();
    }
}

static inline void s2_rxdfe_stop(void)
{
    uint32_t base = s2_rxdfe_dump_base();
    if (!s2_amt_lite_active()) {
        S2_REG32(S2_L1C_RXDFE_DUMP_CTL + 0x00u) = 0u;
    }
    S2_REG32(base + 0x38u) = 1u;
    cm7_dsb(); cm7_isb();
}

static inline uint32_t s2_rxdfe_write_ptr(void)
{
    return S2_REG32(s2_rxdfe_dump_base() + 0x5cu);
}

/* Uniform live write-sample cursor for both Door 2 (0x521100e4) and DUMP_DMA (0x5002005c). */
static inline int s2_rxdfe_read_wr_samp(uint32_t ring_base, uint32_t ring_len,
                                        uint32_t ring_mask, int is_door2, uint32_t *out_samp)
{
    if (is_door2) {
        if (out_samp) *out_samp = s2_door2_write_samp(ring_mask);
        return 1;
    }
    uint32_t wp = s2_rxdfe_write_ptr();
    if (wp >= ring_base && wp < ring_base + ring_len) {
        if (out_samp) *out_samp = ((wp - ring_base) >> 3) & ring_mask;
        return 1;
    }
    return 0;
}

static inline uint32_t s2_isqrt32(uint32_t x)
{
    uint32_t r = 0u;
    uint32_t bit = 1u << 30;
    while (bit > x) bit >>= 2;
    while (bit != 0u) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

/* Compute integer RMS amplitude over `nsamples` W0 complex pairs (8 B stride) at `ring_base`. */
static inline uint32_t s2_rxdfe_rms_w0(uint32_t ring_base, uint32_t nsamples)
{
    if (nsamples == 0u) return 0u;
    const volatile uint32_t *src = (const volatile uint32_t *)(uintptr_t)ring_base;
    int32_t si = 0, sq = 0;
    for (uint32_t k = 0u; k < nsamples; k++) {
        uint32_t w = src[k << 1];
        si += (int16_t)(w & 0xffffu);
        sq += (int16_t)(w >> 16);
    }
    int32_t mi = si / (int32_t)nsamples;
    int32_t mq = sq / (int32_t)nsamples;
    uint64_t acc = 0u;
    for (uint32_t k = 0u; k < nsamples; k++) {
        uint32_t w = src[k << 1];
        int32_t di = (int16_t)(w & 0xffffu) - mi;
        int32_t dq = (int16_t)(w >> 16) - mq;
        acc += (uint64_t)(uint32_t)(di * di + dq * dq);
    }
    return s2_isqrt32((uint32_t)(acc / nsamples));
}

#endif /* S2_RXDFE_H */

