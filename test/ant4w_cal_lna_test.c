/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Host unit test for fw/ant4w/hook/l1c (16-bit Door 2 L1C Phase E3 RF cal + glitchless LNA + mailbox ABI):
 * - Verifies s2_amt_lite_mailbox layout: Phase E3 cal fields match view/s2_radio.c offsets, door2_en stays at +0xcc,
 *   and lna_state sits at +0xe0 (zero collision with door2_en!).
 * - Verifies default LNA=1 on 16-bit Door 2 (0x4b, bypassed at -1 dB with glitchless RF-gain-after-bypass ordering,
 *   re-enabled at +9 dB with RF-gain-before-enable ordering) AND dev.conf lna=0 disable + pad restore.
 * - Verifies per-antenna factory Band 4 RX gain trims (SET_RX_TRIM) and bypassed trims.
 * - Verifies Door 2 s2_amt_lite_cal_dcoc binary-search calibration converges on Bank 5/6 regs 0x4e..0x51.
 * cc -std=gnu11 -Wall -Wno-unused-function -o t test/ant4w_cal_lna_test.c && ./t */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../fw/ant4w/hook/s2/s2_hw.h"
#define S2_CM7_H
static inline void cm7_nop(void) {}
static inline void cm7_dsb(void) {}
static inline void cm7_dmb(void) {}
static inline void cm7_isb(void) {}
static inline void cm7_wfi(void) {}
static uint32_t ticks;
static inline uint32_t cm7_cycles(void) { return ticks += 100000u; }
static inline void cm7_delay_cycles(uint32_t n) { ticks += n; }
static inline void cm7_dcache_clean(uint32_t a, uint32_t n) { (void)a; (void)n; }
static inline void cm7_dcache_inval(uint32_t a, uint32_t n) { (void)a; (void)n; }

#define SPI0 0x52008800u
#define SPI1 0x52009000u
static struct { uint32_t at, v; } mem[8192];
static unsigned n_mem;
static uint32_t sink;
static struct wr { uint8_t port, bank, reg, val; uint32_t c814; } wrs[4000];
static unsigned n_wrs;
static uint8_t bank_of[2];
/* Simulated RFIC Bank 5/6 DCOC registers [ant 0..3][r 0..3] (default mid=8) */
static uint8_t sim_dcoc[4][4];

static uint32_t *slot(uint32_t a) {
    for (unsigned i = 0; i < n_mem; i++) if (mem[i].at == a) return &mem[i].v;
    if (n_mem >= 8192u) return &sink;
    mem[n_mem].at = a; mem[n_mem].v = 0u;
    return &mem[n_mem++].v;
}

static uint32_t *mock(uint32_t a) {
    if (a == SPI0 + 0x44u || a == SPI1 + 0x44u) {
        const uint32_t port = a == SPI1 + 0x44u, w = *slot(a - 0x44u + 0x14u);
        if (!(w & 0x8000u)) {
            const struct wr e = { (uint8_t)port, bank_of[port], (uint8_t)(w >> 8), (uint8_t)w, *slot(0x5200c814u) };
            if (n_wrs < 4000u) wrs[n_wrs++] = e;
            if (e.reg == 0x7cu) bank_of[port] = e.val;
            if ((e.bank == 5u || e.bank == 6u) && e.reg >= 0x4eu && e.reg <= 0x51u) {
                uint32_t ant = port * 2u + (e.bank - 5u);
                sim_dcoc[ant][e.reg - 0x4eu] = e.val;
            }
        }
        *slot(a) = 0x6u;
    }
    return slot(a);
}

#undef S2_REG32
#undef S2_REG8
#define S2_REG32(a) (*mock((uint32_t)(a)))
#define S2_REG8(a)  ((uint8_t)0x31u)
#include "../fw/ant4w/hook/s2/s2_l1c_amt.h"
#include "../fw/ant4w/hook/s2/s2_l1c_amt_lite.h"
#include "../fw/ant4w/hook/l1c/rxdfe.h"
#include "../fw/ant4w/hook/l1c/rfic.c"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static uint32_t c814(void) { return *mock(0x5200c814u); }
static uint32_t pad(unsigned i) { return *mock(0x400050d0u + 4u * i); }

/* Mocked rxdfe hooks: r=0 (0x4e) steers I, r=1 (0x4f) steers Q, r=2/3 fine/inactive */
void s2_amt_lite_rxdfe_set_dcoc_bypass(int bypass) { (void)bypass; }
int s2_amt_lite_rxdfe_measure_dc(uint32_t ant_mask, int32_t mean_i[4], int32_t mean_q[4]) {
    static const int target_code[4][2] = { { 3, 12 }, { 11, 4 }, { 2, 14 }, { 13, 5 } };
    for (int a = 0; a < 4; a++) {
        if (!(ant_mask & (1u << a))) { mean_i[a] = 0; mean_q[a] = 0; continue; }
        /* Linear plant with slope 160 LSB/step (span = 2400 >= 32) centered at target_code[a] */
        mean_i[a] = ((int32_t)sim_dcoc[a][0] - target_code[a][0]) * 160;
        mean_q[a] = ((int32_t)sim_dcoc[a][1] - target_code[a][1]) * 160;
    }
    return 1;
}
void s2_amt_lite_rxdfe_set_sides(int sides) { (void)sides; }

static int gain_word(unsigned a, uint32_t *pins) {
    int v = -1;
    for (unsigned i = 0; i < n_wrs; i++)
        if (wrs[i].port == a / 2u && wrs[i].bank == 0u && wrs[i].reg == ((a & 1u) ? 0x2du : 0x25u)) {
            v = wrs[i].val;
            if (pins) *pins = wrs[i].c814;
        }
    return v;
}

static void start(int gain) {
    struct s2_amt_lite_tune t;
    memset(&t, 0, sizeof t);
    t.nf = 2284u + 188u; t.ant_mask = 0x0fu; t.gain_db = gain;
    *mock(AFE_LOCK_REGISTER) = 1u;
    n_wrs = 0;
    CHECK(s2_amt_lite_rf_start(&t, NULL) == S2_AMT_LITE_OK);
}

static void gain(uint32_t mask, int even, int odd) {
    n_wrs = 0;
    CHECK(s2_amt_lite_rf_set_gain(mask, even, odd) == S2_AMT_LITE_OK);
}

int main(void) {
    /* 1. Mailbox ABI verification against view/s2_radio.c + Door 2 compatibility */
    CHECK(offsetof(struct s2_amt_lite_mailbox, rc_code_port)    == 0xa0u);
    CHECK(offsetof(struct s2_amt_lite_mailbox, rc_valid_mask)   == 0xa8u);
    CHECK(offsetof(struct s2_amt_lite_mailbox, rx_gain_trim)    == 0xacu);
    CHECK(offsetof(struct s2_amt_lite_mailbox, dcoc_cal)        == 0xb0u);
    CHECK(offsetof(struct s2_amt_lite_mailbox, dcoc_valid_mask) == 0xc0u);
    CHECK(offsetof(struct s2_amt_lite_mailbox, dcoc_before_rms) == 0xc4u);
    CHECK(offsetof(struct s2_amt_lite_mailbox, dcoc_after_rms)  == 0xc8u);
    CHECK(offsetof(struct s2_amt_lite_mailbox, door2_en)        == 0xccu);
    CHECK(offsetof(struct s2_amt_lite_mailbox, door2_ring_base) == 0xd0u);
    CHECK(offsetof(struct s2_amt_lite_mailbox, lna_state)       == 0xe0u);
    CHECK(offsetof(struct s2_amt_lite_mailbox, probe_stats)     == 0xe4u);
    CHECK(sizeof(struct s2_amt_lite_mailbox)                    == 0xfcu);

    /* 2. Default LNA=1 on 16-bit Door 2 + factory per-antenna RX gain trims */
    for (unsigned i = 0; i < 26u; i++) *mock(0x400050d0u + 4u * i) = 0x100u + i;
    *mock(0x40005138u) = 0x00020018u;
    for (unsigned a = 0; a < 4u; a++) for (unsigned r = 0; r < 4u; r++) sim_dcoc[a][r] = 8u;
    s2_amt_lite_rf_set_sides(S2_ANT_SIDES_AS_WAS, 0);
    s2_amt_lite_rf_lna_init();
    const int8_t trim[4] = { 2, -1, 3, -2 };
    s2_amt_lite_rf_set_rx_trim(trim);

    start(20);
    CHECK(c814() == 0x4bu);
    for (unsigned i = 0; i < 26u; i++) CHECK(pad(i) == 0x00010060u);
    CHECK(*mock(0x40005138u) == 0x00020018u);
    for (unsigned a = 0; a < 4u; a++) CHECK(gain_word(a, NULL) == gain_db_to_rfic_idx(20, 1, trim[a]));
    CHECK(s2_amt_lite_rf_lna_state() == 0x10u);

    /* Glitchless bypass at -1 dB (bypass pin flips BEFORE RF gain rises by 18 dB; default byp_trim = 0) */
    uint32_t then = 0;
    gain(0x0fu, -1, -1);
    CHECK(c814() == 0xd8u);
    for (unsigned a = 0; a < 4u; a++) {
        CHECK(gain_word(a, &then) == gain_db_to_rfic_idx(-1, 0, 0) && then == 0xd8u);
    }
    /* Glitchless re-enable at +9 dB (RF gain drops BEFORE LNA pin turns back on) */
    gain(0x0fu, 9, 9);
    CHECK(c814() == 0x4bu);
    for (unsigned a = 0; a < 4u; a++) {
        CHECK(gain_word(a, &then) == gain_db_to_rfic_idx(9, 1, trim[a]) && then == 0xd8u);
    }

    /* 3. Bypassed trims via S2_AMT_LITE_LNA(1, packed) */
    const int8_t btrim[4] = { -1, 2, 1, -3 };
    s2_amt_lite_rf_set_lna(1u, (uint32_t)(uint8_t)btrim[0] | ((uint32_t)(uint8_t)btrim[1] << 8) |
                               ((uint32_t)(uint8_t)btrim[2] << 16) | ((uint32_t)(uint8_t)btrim[3] << 24));
    gain(0x0fu, -5, -5);
    for (unsigned a = 0; a < 4u; a++) {
        CHECK(gain_word(a, NULL) == gain_db_to_rfic_idx(-5, 0, btrim[a]));
    }

    /* 4. Door 2 analog DCOC calibration converges to 0 residual DC on all 4 antennas */
    uint8_t dcoc_out[4][4];
    uint32_t valid_mask = 0, before_rms = 0, after_rms = 0;
    CHECK(s2_amt_lite_cal_dcoc(0x0fu, 0u, dcoc_out, &valid_mask, &before_rms, &after_rms) == S2_AMT_LITE_OK);
    CHECK(valid_mask == 0x0fu);
    CHECK(before_rms != 0u && after_rms == 0u);
    CHECK(dcoc_out[0][0] == 3u  && dcoc_out[0][1] == 12u);
    CHECK(dcoc_out[1][0] == 11u && dcoc_out[1][1] == 4u);
    CHECK(dcoc_out[2][0] == 2u  && dcoc_out[2][1] == 14u);
    CHECK(dcoc_out[3][0] == 13u && dcoc_out[3][1] == 5u);

    /* 5. dev.conf lna=0 disables external LNAs (all 4 bypassed via 0xd8) while keeping RF pads routed */
    s2_amt_lite_rf_set_lna(0u, (uint32_t)(uint8_t)btrim[0] | ((uint32_t)(uint8_t)btrim[1] << 8) |
                               ((uint32_t)(uint8_t)btrim[2] << 16) | ((uint32_t)(uint8_t)btrim[3] << 24));
    start(20);
    CHECK(c814() == 0xd8u);
    for (unsigned i = 0; i < 26u; i++) CHECK(pad(i) == 0x00010060u);
    CHECK((s2_amt_lite_rf_lna_state() & 0x1fu) == 0u);
    for (unsigned a = 0; a < 4u; a++) CHECK(gain_word(a, NULL) == gain_db_to_rfic_idx(20, 0, btrim[a]));
    gain(0x0fu, -15, -15);
    CHECK(c814() == 0xd8u);

    s2_amt_lite_rf_stop(0x0fu);
    CHECK(c814() == 0u);
    if (fails) printf("%d FAILED\n", fails);
    else printf("ant4w_cal_lna: ok (before=0x%08x after=0x%08x)\n", before_rms, after_rms);
    return fails != 0;
}
