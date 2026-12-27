/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* fe_seq and bc_block (view/ofdm_rx_dsp.c, view/bad_carriers.h) against their reference versions on random input; the
 * NEON path needs aarch64 (the goggles):
 *   aarch64-linux-android29-clang -O2 -static -o seq_bc_test test/seq_bc_test.c && ./seq_bc_test */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <arm_neon.h>
#define OFDM_EQ_NB 889
#define B0 7
#define OFDM_N 1024
static struct { uint8_t all_data[OFDM_N]; int n_all_data; } g_lay;
static uint8_t g_seq[2][OFDM_EQ_NB], g_seq_d[OFDM_EQ_NB], g_seq_t[2][OFDM_EQ_NB];
static int g_seq_n[2];
static int seq_same(const uint8_t *restrict q, const uint8_t *restrict t, int from, int to) {
    int same = 0, i = from;
#if defined(__aarch64__)
    uint8x16_t acc = vdupq_n_u8(0);
    const uint8x16_t one = vdupq_n_u8(1);
    for (; i + 16 <= to; i += 16)       /* at most 28 steps a half: no u8 lane overflows */
        acc = vaddq_u8(acc, vandq_u8(veorq_u8(vandq_u8(vld1q_u8(q + i), vld1q_u8(g_seq_d + i)), vld1q_u8(t + i)), one));
    same = (int)vaddlvq_u8(acc);
#endif
    for (; i < to; i++) same += ((q[i] & g_seq_d[i]) ^ t[i]) & 1;
    return same;
}
static void fe_seq(const uint8_t *restrict q, float out[2]) {
    q += B0;
    for (int k = 0; k < 2; k++) {
        const int a = seq_same(q, g_seq_t[k], 0, OFDM_EQ_NB / 2), b = seq_same(q, g_seq_t[k], OFDM_EQ_NB / 2, OFDM_EQ_NB);
        out[k] = (float)(abs(2 * a - g_seq_n[0]) + abs(2 * b - g_seq_n[1])) / (float)g_lay.n_all_data;
    }
}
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
