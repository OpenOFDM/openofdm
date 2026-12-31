/* SPDX-License-Identifier: MIT */
/*
 * ant4w_ultra_prefetch_test.c — Verify Door 2 S2_ULTRA_EARLY Batch-2 symbol-0 prefetch
 * and 64-bit LDRD paired s2_cp_tap_corr reads for 16-bit 4-antenna mode (fw/ant4w).
 */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S2_OFDM_NFFT           1024u
#define S2_OFDM_CP             32u
#define S2_OFDM_TSYM           1056u
#define DOOR2_RING_SAMPS       65536u
#define DOOR2_RING_MASK        (DOOR2_RING_SAMPS - 1u)
#define DOOR2_LANE_STRIDE      0x00040000u
#define DEM_DMEM_P16_BASE      0x0005c000u
#define DEM_DMEM_P16_STRIDE    0x00004400u
#define DEM_DMEM_P16_RAW(a)    (DEM_DMEM_P16_BASE + ((a) * DEM_DMEM_P16_STRIDE))

struct s2_dem_p16 {
    uint32_t src0, len0, src1, len1;
    uint32_t stride;
    uint32_t pad;
};

struct ddma_op {
    uint32_t src, dst, len;
};

static inline void s2_demod_make_p16(uint32_t rd_samp, uint32_t batch_samps, uint32_t ring_samps,
                                     uint32_t rx_ring_base, uint32_t lane_stride,
                                     struct s2_dem_p16 *out)
{
    const uint32_t rd_aln = rd_samp & ~3u;
    const uint32_t pad    = rd_samp - rd_aln;
    const uint32_t copy_s = (batch_samps + pad + 3u) & ~3u;
    const uint32_t tail_s = ring_samps - rd_aln;
    out->src0   = rx_ring_base + (rd_aln << 2);
    out->len0   = (tail_s >= copy_s) ? (copy_s << 2) : (tail_s << 2);
    out->src1   = rx_ring_base;
    out->len1   = (tail_s >= copy_s) ? 0u : ((copy_s - tail_s) << 2);
    out->stride = lane_stride;
    out->pad    = pad;
}

static uint32_t push_p16(struct ddma_op *ops, uint32_t nops, const struct s2_dem_p16 *p,
                         uint32_t f, uint32_t sym_stride, uint32_t cp_skip, uint32_t a)
{
    const uint32_t s   = p->pad + f * sym_stride + cp_skip;
    const uint32_t all = p->len0 + p->len1;
    const uint32_t at  = (s & ~3u) << 2;
    uint32_t end       = ((s + S2_OFDM_NFFT + 3u) & ~3u) << 2;
    if (end > all) end = all;
    const uint32_t dst = DEM_DMEM_P16_RAW(a), off = a * p->stride;
    if (at < p->len0) {
        const uint32_t e = (end < p->len0) ? end : p->len0;
        ops[nops++] = (struct ddma_op){ p->src0 + off + at, dst + at, e - at };
    }
    if (end > p->len0) {
        const uint32_t b = (at > p->len0) ? at : p->len0;
        ops[nops++] = (struct ddma_op){ p->src1 + off + (b - p->len0), dst + b, end - b };
    }
    return nops;
}

static void test_door2_prefetch_exhaustive(void)
{
    const uint32_t ring_base   = 0x73000000u;
    const uint32_t batch_samps = 4u * S2_OFDM_TSYM;
    const uint32_t cp_skip     = 16u;

    /* Allocate 4 planar 16-bit rings (4 x 256 KiB = 1 MiB) filled with unique sample IDs */
    uint32_t *ring = (uint32_t *)malloc(4u * DOOR2_RING_SAMPS * sizeof(uint32_t));
    assert(ring != NULL);
    for (uint32_t a = 0u; a < 4u; a++) {
        for (uint32_t i = 0u; i < DOOR2_RING_SAMPS; i++) {
            ring[a * DOOR2_RING_SAMPS + i] = (a << 24) | (i & 0xffffu) | ((i * 7u & 0xffu) << 16);
        }
    }

    uint8_t dmem[4][DEM_DMEM_P16_STRIDE];
    uint32_t max_batch2_cmds = 0u;
    uint32_t max_ahead_samps = 0u;
    uint32_t wrap_cases      = 0u;

    /* Test all 32,768 even rd_samp positions across full 64K ring (both pad=0 and pad=2) */
    for (uint32_t rd_samp = 0u; rd_samp < DOOR2_RING_SAMPS; rd_samp += 2u) {
        struct s2_dem_p16 p;
        s2_demod_make_p16(rd_samp, batch_samps, DOOR2_RING_SAMPS, ring_base, DOOR2_LANE_STRIDE, &p);

        struct ddma_op ops[16];
        uint32_t nops = 0u;
        for (uint32_t a = 0u; a < 4u; a++) {
            nops = push_p16(ops, nops, &p, 0u, S2_OFDM_TSYM, cp_skip, a);
        }
        /* Total Batch 2 cmds = nops (p16) + 4 (ROT_SLICE) + 4 (DDMA_OUT) <= 16 */
        const uint32_t total_b2 = nops + 8u;
        if (total_b2 > max_batch2_cmds) max_batch2_cmds = total_b2;
        assert(total_b2 <= 16u);
        if (nops > 4u) wrap_cases++;

        /* Verify every DDMA_IN is 16-byte aligned and strictly within [rd_samp, rd_samp + stride + 8) */
        const int check_bytes = (rd_samp < 32u || rd_samp > DOOR2_RING_SAMPS - 1200u || (rd_samp & 1022u) == 0u);
        if (check_bytes) memset(dmem, 0xa5, sizeof(dmem));

        for (uint32_t i = 0u; i < nops; i++) {
            assert((ops[i].src & 0xfu) == 0u);
            assert((ops[i].dst & 0xfu) == 0u);
            assert((ops[i].len & 0xfu) == 0u);
            assert(ops[i].len > 0u);
            const uint32_t lane = (ops[i].dst - DEM_DMEM_P16_BASE) / DEM_DMEM_P16_STRIDE;
            const uint32_t doff = (ops[i].dst - DEM_DMEM_P16_BASE) % DEM_DMEM_P16_STRIDE;
            assert(lane < 4u);
            assert(doff + ops[i].len <= DEM_DMEM_P16_STRIDE);

            const uint32_t s_off = (ops[i].src - (ring_base + lane * DOOR2_LANE_STRIDE)) >> 2;
            const uint32_t n_s   = ops[i].len >> 2;
            assert(s_off + n_s <= DOOR2_RING_SAMPS);

            /* Furthest sample read ahead of rd_samp (note rd_aln may be 2 samples behind rd_samp) */
            const uint32_t end_s  = (s_off + n_s - 1u) & DOOR2_RING_MASK;
            const uint32_t ahead  = (end_s - rd_samp) & DOOR2_RING_MASK;
            if (ahead < 32768u && ahead + 1u > max_ahead_samps) max_ahead_samps = ahead + 1u;
            assert(ahead < S2_OFDM_TSYM + 8u || ahead >= DOOR2_RING_SAMPS - 4u);

            if (check_bytes) {
                memcpy(&dmem[lane][doff], &ring[lane * DOOR2_RING_SAMPS + s_off], ops[i].len);
            }
        }

        if (check_bytes) {
            /* OP_OFDM_ZIP_4ANT reads starting at sym_byte = (p.pad + cp_skip) << 2 */
            const uint32_t sym_byte = (p.pad + cp_skip) << 2;
            assert(sym_byte + S2_OFDM_NFFT * 4u <= DEM_DMEM_P16_STRIDE);
            for (uint32_t a = 0u; a < 4u; a++) {
                const uint32_t *got = (const uint32_t *)(const void *)&dmem[a][sym_byte];
                for (uint32_t k = 0u; k < S2_OFDM_NFFT; k++) {
                    const uint32_t ridx = (rd_samp + cp_skip + k) & DOOR2_RING_MASK;
                    const uint32_t exp  = ring[a * DOOR2_RING_SAMPS + ridx];
                    if (got[k] != exp) {
                        fprintf(stderr, "FAIL rd=%u a=%u k=%u got=0x%08x exp=0x%08x\n",
                                rd_samp, a, k, got[k], exp);
                        abort();
                    }
                }
            }
        }
    }

    assert(wrap_cases > 0u);
    assert(max_batch2_cmds == 16u);
    assert(max_ahead_samps <= S2_OFDM_TSYM + 8u);
    printf("PASS door2_prefetch_exhaustive: 32768 even rd_samp (wraps=%u max_b2_cmds=%u max_ahead=%u <= %u)\n",
           wrap_cases, max_batch2_cmds, max_ahead_samps, S2_OFDM_TSYM + 8u);
    free(ring);
}

static void cp_corr_ref_32(const uint32_t *ring, uint32_t lane_words, uint32_t ring_mask,
                           uint32_t chunk_start, const int32_t dc_i[4], const int32_t dc_q[4],
                           uint32_t cp_mask, int32_t delta, uint32_t sym_step,
                           int64_t *out_re, int64_t *out_im, uint64_t *out_en)
{
    int64_t sr = 0, si = 0;
    uint64_t se = 0;
    for (uint32_t a = 0u; a < 4u; a++) {
        if (!(cp_mask & (1u << a))) continue;
        const uint32_t *lring = ring + a * lane_words;
        for (uint32_t s = 0u; s < 32u; s += sym_step) {
            uint32_t sbase = (uint32_t)((int32_t)(chunk_start + s * S2_OFDM_TSYM) + delta);
            for (uint32_t k = 0u; k < S2_OFDM_CP; k += 2u) {
                uint32_t w0 = lring[(sbase + k) & ring_mask];
                uint32_t w1 = lring[(sbase + k + S2_OFDM_NFFT) & ring_mask];
                int32_t a0 = (int32_t)(int16_t)(w0 & 0xffffu) - dc_i[a];
                int32_t b0 = (int32_t)(int16_t)(w0 >> 16) - dc_q[a];
                int32_t a1 = (int32_t)(int16_t)(w1 & 0xffffu) - dc_i[a];
                int32_t b1 = (int32_t)(int16_t)(w1 >> 16) - dc_q[a];
                sr += (int64_t)(a0 * a1 + b0 * b1);
                si += (int64_t)(a0 * b1 - b0 * a1);
                se += (uint64_t)(int64_t)(a0 * a0 + b0 * b0 + a1 * a1 + b1 * b1) >> 1;
            }
        }
    }
    *out_re = sr; *out_im = si; *out_en = se ? se : 1ULL;
}

static void cp_corr_ldrd_64(const uint32_t *ring, uint32_t lane_words, uint32_t ring_mask,
                            uint32_t chunk_start, const int32_t dc_i[4], const int32_t dc_q[4],
                            uint32_t cp_mask, int32_t delta, uint32_t sym_step,
                            int64_t *out_re, int64_t *out_im, uint64_t *out_en)
{
    int64_t sr = 0, si = 0;
    uint64_t se = 0;
    for (uint32_t a = 0u; a < 4u; a++) {
        if (!(cp_mask & (1u << a))) continue;
        const uint32_t *lring   = ring + a * lane_words;
        const uint64_t *lring64 = (const uint64_t *)(const void *)lring;
        const int32_t mia = dc_i[a], mqa = dc_q[a];
        for (uint32_t s = 0u; s < 32u; s += sym_step) {
            uint32_t sbase = (uint32_t)((int32_t)(chunk_start + s * S2_OFDM_TSYM) + delta);
            if ((sbase & 1u) == 0u) {
                static const uint8_t k_pair[8] = { 0u, 4u, 8u, 12u, 18u, 22u, 26u, 30u };
                for (uint32_t ki = 0u; ki < 8u; ki++) {
                    uint32_t k    = k_pair[ki];
                    uint32_t idx0 = (sbase + k) & ring_mask;
                    uint32_t idx1 = (sbase + k + S2_OFDM_NFFT) & ring_mask;
                    uint64_t q0 = lring64[idx0 >> 1];
                    uint64_t q1 = lring64[idx1 >> 1];
                    uint32_t w0 = (uint32_t)q0, w1 = (uint32_t)q1;
                    int32_t a0 = (int32_t)(int16_t)(w0 & 0xffffu) - mia;
                    int32_t b0 = (int32_t)(int16_t)(w0 >> 16) - mqa;
                    int32_t a1 = (int32_t)(int16_t)(w1 & 0xffffu) - mia;
                    int32_t b1 = (int32_t)(int16_t)(w1 >> 16) - mqa;
                    sr += (int64_t)(a0 * a1 + b0 * b1);
                    si += (int64_t)(a0 * b1 - b0 * a1);
                    se += (uint64_t)(int64_t)(a0 * a0 + b0 * b0 + a1 * a1 + b1 * b1) >> 1;
                    w0 = (uint32_t)(q0 >> 32); w1 = (uint32_t)(q1 >> 32);
                    a0 = (int32_t)(int16_t)(w0 & 0xffffu) - mia;
                    b0 = (int32_t)(int16_t)(w0 >> 16) - mqa;
                    a1 = (int32_t)(int16_t)(w1 & 0xffffu) - mia;
                    b1 = (int32_t)(int16_t)(w1 >> 16) - mqa;
                    sr += (int64_t)(a0 * a1 + b0 * b1);
                    si += (int64_t)(a0 * b1 - b0 * a1);
                    se += (uint64_t)(int64_t)(a0 * a0 + b0 * b0 + a1 * a1 + b1 * b1) >> 1;
                }
            } else {
                for (uint32_t k = 0u; k < S2_OFDM_CP; k += 2u) {
                    uint32_t w0 = lring[(sbase + k) & ring_mask];
                    uint32_t w1 = lring[(sbase + k + S2_OFDM_NFFT) & ring_mask];
                    int32_t a0 = (int32_t)(int16_t)(w0 & 0xffffu) - mia;
                    int32_t b0 = (int32_t)(int16_t)(w0 >> 16) - mqa;
                    int32_t a1 = (int32_t)(int16_t)(w1 & 0xffffu) - mia;
                    int32_t b1 = (int32_t)(int16_t)(w1 >> 16) - mqa;
                    sr += (int64_t)(a0 * a1 + b0 * b1);
                    si += (int64_t)(a0 * b1 - b0 * a1);
                    se += (uint64_t)(int64_t)(a0 * a0 + b0 * b0 + a1 * a1 + b1 * b1) >> 1;
                }
            }
        }
    }
    *out_re = sr; *out_im = si; *out_en = se ? se : 1ULL;
}

static void test_cp_tap_ldrd_64(void)
{
    uint32_t *ring = (uint32_t *)aligned_alloc(64, 4u * DOOR2_RING_SAMPS * sizeof(uint32_t));
    assert(ring != NULL);
    const int32_t dc_i[4] = { 12, -8, 19, -5 };
    const int32_t dc_q[4] = { -15, 7, -4, 11 };

    /* Synthesize 62 OFDM symbols with exact CP (x[k + 1024] == x[k] * exp(j*0.25)) + DC offset */
    uint32_t seed = 0x12345678u;
    const double c = cos(0.25), s = sin(0.25);
    const uint32_t base0 = 65000u; /* forces wrap across 65535 -> 0! */
    for (uint32_t a = 0u; a < 4u; a++) {
        for (uint32_t sym = 0u; sym < 40u; sym++) {
            uint32_t sb = base0 + sym * S2_OFDM_TSYM;
            for (uint32_t k = 0u; k < S2_OFDM_NFFT; k++) {
                seed = seed * 1664525u + 1013904223u;
                int16_t ri = (int16_t)(((int32_t)(seed >> 22) - 512) / 2);
                seed = seed * 1664525u + 1013904223u;
                int16_t rq = (int16_t)(((int32_t)(seed >> 22) - 512) / 2);
                uint32_t idx = (sb + k) & DOOR2_RING_MASK;
                int16_t vi = (int16_t)(ri + dc_i[a]);
                int16_t vq = (int16_t)(rq + dc_q[a]);
                ring[a * DOOR2_RING_SAMPS + idx] = ((uint32_t)(uint16_t)vi) | ((uint32_t)(uint16_t)vq << 16);
                if (k < S2_OFDM_CP) {
                    int16_t wi = (int16_t)(lrint(ri * c - rq * s) + dc_i[a]);
                    int16_t wq = (int16_t)(lrint(ri * s + rq * c) + dc_q[a]);
                    uint32_t idx1 = (sb + k + S2_OFDM_NFFT) & DOOR2_RING_MASK;
                    ring[a * DOOR2_RING_SAMPS + idx1] = ((uint32_t)(uint16_t)wi) | ((uint32_t)(uint16_t)wq << 16);
                }
            }
        }
    }

    /* Check exact early/late mirror symmetry for delta = +-2, +-4, +-6, +-8 (32 syms for low noise) */
    const int32_t sym_d[] = { 2, 4, 6, 8 };
    for (size_t si = 0; si < sizeof(sym_d) / sizeof(sym_d[0]); si++) {
        int64_t re_e, im_e, re_l, im_l;
        uint64_t en_e, en_l;
        cp_corr_ldrd_64(ring, DOOR2_RING_SAMPS, DOOR2_RING_MASK, base0, dc_i, dc_q, 0x0fu, -sym_d[si], 1u, &re_e, &im_e, &en_e);
        cp_corr_ldrd_64(ring, DOOR2_RING_SAMPS, DOOR2_RING_MASK, base0, dc_i, dc_q, 0x0fu, +sym_d[si], 1u, &re_l, &im_l, &en_l);
        double ce = hypot((double)re_e, (double)im_e) / (double)en_e;
        double cl = hypot((double)re_l, (double)im_l) / (double)en_l;
        assert(fabs(ce - cl) < 0.03);
        printf("PASS cp_tap_ldrd_64 symmetry delta=+-%d: early=%.4f late=%.4f diff=%+.4f\n",
               sym_d[si], ce, cl, ce - cl);
    }

    const int32_t deltas[] = { 0, 512, 1 };
    for (size_t di = 0; di < sizeof(deltas) / sizeof(deltas[0]); di++) {
        int64_t r32, i32, r64, i64;
        uint64_t e32, e64;
        cp_corr_ref_32(ring, DOOR2_RING_SAMPS, DOOR2_RING_MASK, base0, dc_i, dc_q, 0x0fu, deltas[di], 4u, &r32, &i32, &e32);
        cp_corr_ldrd_64(ring, DOOR2_RING_SAMPS, DOOR2_RING_MASK, base0, dc_i, dc_q, 0x0fu, deltas[di], 4u, &r64, &i64, &e64);
        if (deltas[di] == 1) {
            /* Odd delta takes identical fallback -> bit-exact match */
            assert(r32 == r64 && i32 == i64 && e32 == e64);
        } else if (deltas[di] == 0) {
            double coh32 = hypot((double)r32, (double)i32) / (double)e32;
            double coh64 = hypot((double)r64, (double)i64) / (double)e64;
            double ang32 = atan2((double)i32, (double)r32);
            double ang64 = atan2((double)i64, (double)r64);
            assert(coh32 > 0.99 && coh64 > 0.99);
            assert(fabs(ang32 - 0.25) < 0.01 && fabs(ang64 - 0.25) < 0.01);
            printf("PASS cp_tap_ldrd_64 (on-time wrap): coh32=%.4f coh64=%.4f ang32=%.4f ang64=%.4f\n",
                   coh32, coh64, ang32, ang64);
        } else {
            /* Mid-symbol background: near zero coherence on both */
            double coh64 = hypot((double)r64, (double)i64) / (double)e64;
            assert(coh64 < 0.10);
        }
    }
    free(ring);
}

int main(void)
{
    test_door2_prefetch_exhaustive();
    test_cp_tap_ldrd_64();
    printf("ALL ant4w_ultra_prefetch_test CHECKS PASSED!\n");
    return 0;
}
