/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* fe_seq and bc_block (view/ofdm_rx_dsp.c, view/bad_carriers.h) against their reference versions on random input; the
 * NEON path needs aarch64 (the goggles):
 *   aarch64-linux-android29-clang -O2 -static -o seq_bc_test test/seq_bc_test.c && ./seq_bc_test */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#define OFDM_EQ_NB 889
#define B0 7
#define OFDM_N 1024
static struct { uint8_t all_data[OFDM_N]; int n_all_data; } g_lay;
static uint8_t g_seq[2][OFDM_EQ_NB], g_seq_d[OFDM_EQ_NB], g_seq_t[2][OFDM_EQ_NB];
static int g_seq_n[2];
static void seq_same_dual(const uint8_t *restrict q, int from, int to, int out[2]) {
    int s0 = 0, s1 = 0, i = from;
    const uint8_t *restrict t0 = g_seq_t[0];
    const uint8_t *restrict t1 = g_seq_t[1];
#if defined(__aarch64__)
    uint8x16_t a0 = vdupq_n_u8(0), a1 = vdupq_n_u8(0);
    for (; i + 16 <= to; i += 16) {
        const uint8x16_t qd = vandq_u8(vld1q_u8(q + i), vld1q_u8(g_seq_d + i));
        a0 = vaddq_u8(a0, veorq_u8(qd, vld1q_u8(t0 + i)));
        a1 = vaddq_u8(a1, veorq_u8(qd, vld1q_u8(t1 + i)));
    }
    s0 = (int)vaddlvq_u8(a0);
    s1 = (int)vaddlvq_u8(a1);
#endif
    for (; i < to; i++) {
        const uint8_t qd = q[i] & g_seq_d[i];
        s0 += qd ^ t0[i];
        s1 += qd ^ t1[i];
    }
    out[0] = s0;
    out[1] = s1;
}
static void fe_seq(const uint8_t *restrict q, float out[2]) {
    q += B0;
    int a[2], b[2];
    seq_same_dual(q, 0, OFDM_EQ_NB / 2, a);
    seq_same_dual(q, OFDM_EQ_NB / 2, OFDM_EQ_NB, b);
    out[0] = (float)(abs(2 * a[0] - g_seq_n[0]) + abs(2 * b[0] - g_seq_n[1])) / (float)g_lay.n_all_data;
    out[1] = (float)(abs(2 * a[1] - g_seq_n[0]) + abs(2 * b[1] - g_seq_n[1])) / (float)g_lay.n_all_data;
}
#if defined(__aarch64__)
static void fe_unpack_seq_fused(const uint8_t *restrict nib, uint8_t *restrict eq_qcode, float out[2]) {
    static const uint8_t HALF0_MASK[16] = { 1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0 };
    static const uint8_t HALF1_MASK[16] = { 0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1 };
    const uint8x16_t m0f = vdupq_n_u8(0x0fu), m00 = vdupq_n_u8(0x00u);
    uint8x16_t s0a = m00, s1a = m00, s0b = m00, s1b = m00;
    const uint8_t *restrict t0 = g_seq_t[0], *restrict t1 = g_seq_t[1];
    int j = 0;
    for (; j < 416; j += 32) {
        const uint8x16_t raw = vld1q_u8(nib + (j >> 1));
        const uint8x16x2_t z = vzipq_u8(vandq_u8(raw, m0f), vshrq_n_u8(raw, 4));
        vst1q_u8(eq_qcode + B0 + j, z.val[0]);
        vst1q_u8(eq_qcode + B0 + j + 16, z.val[1]);
        const uint8x16_t qd0 = vandq_u8(z.val[0], vld1q_u8(g_lay.all_data + B0 + j));
        const uint8x16_t qd1 = vandq_u8(z.val[1], vld1q_u8(g_lay.all_data + B0 + j + 16));
        s0a = vaddq_u8(s0a, vaddq_u8(veorq_u8(qd0, vld1q_u8(t0 + j)), veorq_u8(qd1, vld1q_u8(t0 + j + 16))));
        s1a = vaddq_u8(s1a, vaddq_u8(veorq_u8(qd0, vld1q_u8(t1 + j)), veorq_u8(qd1, vld1q_u8(t1 + j + 16))));
    }
    {
        const uint8x16_t raw = vld1q_u8(nib + (416 >> 1));
        const uint8x16x2_t z = vzipq_u8(vandq_u8(raw, m0f), vshrq_n_u8(raw, 4));
        vst1q_u8(eq_qcode + B0 + 416, z.val[0]);
        vst1q_u8(eq_qcode + B0 + 432, z.val[1]);
        const uint8x16_t qd0 = vandq_u8(z.val[0], vld1q_u8(g_lay.all_data + B0 + 416));
        const uint8x16_t qd1 = vandq_u8(z.val[1], vld1q_u8(g_lay.all_data + B0 + 432));
        const uint8x16_t x01 = veorq_u8(qd1, vld1q_u8(t0 + 432));
        const uint8x16_t x11 = veorq_u8(qd1, vld1q_u8(t1 + 432));
        const uint8x16_t mh0 = vld1q_u8(HALF0_MASK), mh1 = vld1q_u8(HALF1_MASK);
        s0a = vaddq_u8(s0a, vaddq_u8(veorq_u8(qd0, vld1q_u8(t0 + 416)), vandq_u8(x01, mh0)));
        s1a = vaddq_u8(s1a, vaddq_u8(veorq_u8(qd0, vld1q_u8(t1 + 416)), vandq_u8(x11, mh0)));
        s0b = vandq_u8(x01, mh1);
        s1b = vandq_u8(x11, mh1);
        j = 448;
    }
    for (; j + 32 <= OFDM_EQ_NB; j += 32) {
        const uint8x16_t raw = vld1q_u8(nib + (j >> 1));
        const uint8x16x2_t z = vzipq_u8(vandq_u8(raw, m0f), vshrq_n_u8(raw, 4));
        vst1q_u8(eq_qcode + B0 + j, z.val[0]);
        vst1q_u8(eq_qcode + B0 + j + 16, z.val[1]);
        const uint8x16_t qd0 = vandq_u8(z.val[0], vld1q_u8(g_lay.all_data + B0 + j));
        const uint8x16_t qd1 = vandq_u8(z.val[1], vld1q_u8(g_lay.all_data + B0 + j + 16));
        s0b = vaddq_u8(s0b, vaddq_u8(veorq_u8(qd0, vld1q_u8(t0 + j)), veorq_u8(qd1, vld1q_u8(t0 + j + 16))));
        s1b = vaddq_u8(s1b, vaddq_u8(veorq_u8(qd0, vld1q_u8(t1 + j)), veorq_u8(qd1, vld1q_u8(t1 + j + 16))));
    }
    int a0 = (int)vaddlvq_u8(s0a), a1 = (int)vaddlvq_u8(s1a);
    int b0 = (int)vaddlvq_u8(s0b), b1 = (int)vaddlvq_u8(s1b);
    for (; j < OFDM_EQ_NB; j++) {
        const uint8_t b = (j & 1) ? (uint8_t)(nib[j >> 1] >> 4) : (uint8_t)(nib[j >> 1] & 0x0fu);
        eq_qcode[B0 + j] = b;
        const uint8_t qd = b & g_lay.all_data[B0 + j];
        b0 += qd ^ t0[j]; b1 += qd ^ t1[j];
    }
    out[0] = (float)(abs(2 * a0 - g_seq_n[0]) + abs(2 * b0 - g_seq_n[1])) / (float)g_lay.n_all_data;
    out[1] = (float)(abs(2 * a1 - g_seq_n[0]) + abs(2 * b1 - g_seq_n[1])) / (float)g_lay.n_all_data;
}
#endif
static void fe_seq_ref(const uint8_t *restrict q, float out[2]) __attribute__((unused));
/* The same, 16 carriers a step (bit-exact with fe_seq_ref, test/seq_bc_test.c) */
static void fe_seq_ref(const uint8_t *restrict q, float out[2]) {
    for (int k = 0; k < 2; k++) {
        int sum = 0;
        for (int h = 0; h < 2; h++) {
            int same = 0, n = 0;
            for (int i = h ? OFDM_EQ_NB / 2 : 0; i < (h ? OFDM_EQ_NB : OFDM_EQ_NB / 2); i++) {
                const int d = g_lay.all_data[B0 + i];
                same += d & (q[B0 + i] ^ g_seq[k][i] ^ 1);
                n += d;
            }
            sum += abs(2 * same - n);
        }
        out[k] = (float)sum / (float)g_lay.n_all_data;
    }
}

#include "../view/bad_carriers.h"
int main(void) {
    srand(7);
    long bad = 0;
    for (int trial = 0; trial < 200; trial++) {
        g_lay.n_all_data = 0;
        for (int j = 0; j < OFDM_N; j++) { g_lay.all_data[j] = rand() % 5 != 0; g_lay.n_all_data += g_lay.all_data[j]; }
        for (int q = 0; q < 2; q++) for (int i = 0; i < OFDM_EQ_NB; i++) g_seq[q][i] = rand() & 1;
        g_seq_n[0] = g_seq_n[1] = 0;
        for (int i = 0; i < OFDM_EQ_NB; i++) { const uint8_t d = g_lay.all_data[B0 + i] & 1u; g_seq_d[i] = d;
            for (int q = 0; q < 2; q++) g_seq_t[q][i] = (uint8_t)((g_seq[q][i] ^ 1u) & d); g_seq_n[i >= OFDM_EQ_NB / 2] += d; }
        for (int r = 0; r < 50; r++) {
            uint8_t q[OFDM_N]; for (int i = 0; i < OFDM_N; i++) q[i] = (uint8_t)(rand() & 15);
            float a[2], b[2]; fe_seq(q, a); fe_seq_ref(q, b);
            if (memcmp(a, b, sizeof a)) { if (bad++ < 5) printf("seq differs: %f %f / %f %f\n", a[0], a[1], b[0], b[1]); }
#if defined(__aarch64__)
            uint8_t nib[448], qf[OFDM_N] = {0};
            for (int i = 0; i < OFDM_EQ_NB; i++) {
                if ((i & 1) == 0) nib[i >> 1] = q[B0 + i] & 0x0fu;
                else nib[i >> 1] |= (uint8_t)((q[B0 + i] & 0x0fu) << 4);
            }
            float f[2]; fe_unpack_seq_fused(nib, qf, f);
            if (memcmp(f, b, sizeof f) || memcmp(qf + B0, q + B0, OFDM_EQ_NB)) {
                if (bad++ < 5) printf("fused differs: %f %f / %f %f\n", f[0], f[1], b[0], b[1]);
            }
#endif
        }
        static bad_carriers_t x, y;
        bc_reset(&x); bc_begin(&x);
        size_t at = rand() % 50;
        for (int k = 0; k < 300; k++) { bc_symbol(&x, at); at += 700 + rand() % 140; if (rand() % 40 == 0) at -= 0; }
        y = x;
        size_t from = rand() % 100;
        for (int k = 0; k < 9000; k++) {
            const int n = 1 + rand() % 40, odd = rand() % 3 == 0;
            bc_block(&x, from, n, odd); bc_block_ref(&y, from, n, odd);
            from += (size_t)(rand() % 60); if (rand() % 500 == 0 && from > 3000) from -= 3000;
        }
        if (memcmp(&x, &y, sizeof x)) { if (bad++ < 5) printf("bc differs, trial %d\n", trial); }
    }
    printf(bad ? "seq_bc_test: FAILED %ld\n" : "seq_bc_test: ok\n", bad);
    return bad != 0;
}
