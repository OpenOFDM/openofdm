/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* dev.conf lna (issue #28) in the L1C of DSP (fw/ant4), against mocked registers: off (the image's start) writes what it
 * wrote before, on drives the external receive amplifiers as earlynerd's fw/ant4w (PR #14): 0x4b, bypassed per antenna at
 * -1 dB and on again from +9 dB, 18 dB more in the RF chip while bypassed, the RF GPIO pads routed and put back.
 * cc -std=gnu11 -Wall -Wno-unused-function -o t test/lna_fem_test.c && ./t */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../fw/ant4/hook/s2/s2_hw.h"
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
/* the RF chips' bank 0 gain words as written, and Bank 1's pins at that moment */
static struct wr { uint8_t port, bank, reg, val; uint32_t c814; } wrs[4000];
static unsigned n_wrs;
static uint8_t bank_of[2];
static uint32_t *slot(uint32_t a) {
    for (unsigned i = 0; i < n_mem; i++) if (mem[i].at == a) return &mem[i].v;
    if (n_mem >= 8192u) return &sink;
    mem[n_mem].at = a; mem[n_mem].v = 0u;
    return &mem[n_mem++].v;
}
static uint32_t *mock(uint32_t a) {
    if (a == SPI0 + 0x44u || a == SPI1 + 0x44u) {      /* the status poll: the word just sent */
        const uint32_t port = a == SPI1 + 0x44u, w = *slot(a - 0x44u + 0x14u);
        if (!(w & 0x8000u)) {
            const struct wr e = { (uint8_t)port, bank_of[port], (uint8_t)(w >> 8), (uint8_t)w, *slot(0x5200c814u) };
            if (n_wrs < 4000u) wrs[n_wrs++] = e;
            if (e.reg == 0x7cu) bank_of[port] = e.val;
        }
        *slot(a) = 0x6u;
    }
    return slot(a);
}
#undef S2_REG32
#undef S2_REG8
#define S2_REG32(a) (*mock((uint32_t)(a)))
#define S2_REG8(a)  ((uint8_t)0x31u)
#include "../fw/ant4/hook/s2/s2_l1c_amt.h"
#include "../fw/ant4/hook/l1c/rxdfe.h"
#include "../fw/ant4/hook/l1c/rfic.c"
#include "../fw/ant4/hook/l1c/rxdfe.c"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static uint32_t c814(void) { return *mock(0x5200c814u); }
static uint32_t seq(unsigned i) { return *mock(MDM_SEQ0_RAM + 4u * i); }
static uint32_t pad(unsigned i) { return *mock(0x400050d0u + 4u * i); }

/* the last gain word of antenna a (bank 0, 0x25 even, 0x2d odd), and Bank 1 then; -1 none */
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
    fire_rxdfe_sequencer(0x0fu);
}

static void gain(uint32_t mask, int even, int odd) {
    n_wrs = 0;
    CHECK(s2_amt_lite_rf_set_gain(mask, even, odd) == S2_AMT_LITE_OK);
}

int main(void) {
    for (unsigned i = 0; i < 26u; i++) *mock(0x400050d0u + 4u * i) = 0x100u + i;       /* as found */
    *mock(0x40005138u) = 0x00020018u;
    s2_amt_lite_rf_set_sides(S2_ANT_SIDES_AS_WAS, 0);
    s2_amt_lite_rf_lna_init();
    const int8_t trim[4] = { 1, -1, 2, 0 };
    s2_amt_lite_rf_set_rx_trim(trim);

    /* off: what the image did before */
    start(20);
    CHECK(c814() == 0xd8u && seq(3) == 0x29d80001u);
    CHECK(pad(0) == 0x00010060u && pad(1) == 0x101u && pad(8) == 0x108u && pad(25) == 0x119u);
    for (unsigned a = 0; a < 4u; a++) CHECK(gain_word(a, NULL) == gain_db_to_rfic_idx(20, trim[a]));
    gain(0x0fu, -15, -15);                                  /* no amplifier moves */
    CHECK(c814() == 0xd8u && gain_word(2, NULL) == gain_db_to_rfic_idx(-15, trim[2]));
    CHECK((s2_amt_lite_rf_lna_state() & 0x1fu) == 0u);

    /* on */
    s2_amt_lite_rf_set_lna(1u, 0xfd0302ffu);                /* bypassed trims -1, 2, 3, -3 */
    const int8_t btrim[4] = { -1, 2, 3, -3 };
    start(20);
    CHECK(c814() == 0x4bu && seq(3) == 0x294b0001u);
    for (unsigned i = 0; i < 26u; i++) CHECK(pad(i) == 0x00010060u);
    CHECK(*mock(0x40005138u) == 0x00020018u);              /* the bus beyond RF GPIO 25 stays */
    for (unsigned a = 0; a < 4u; a++) CHECK(gain_word(a, NULL) == gain_db_to_rfic_idx(20, trim[a]));
    CHECK(s2_amt_lite_rf_lna_state() == 0x10u);

    /* down to 0 dB: still on; -1 dB: bypassed, before the RF chip's gain went up by 18 dB */
    gain(0x0fu, 0, 0);
    CHECK(c814() == 0x4bu);
    gain(0x0fu, -1, -1);
    uint32_t then = 0;
    CHECK(c814() == 0xd8u);
    for (unsigned a = 0; a < 4u; a++) {
        CHECK(gain_word(a, &then) == gain_db_to_rfic_idx(-1 + 18, btrim[a]) && then == 0xd8u);
    }
    /* up to 8 dB: still bypassed; 9 dB: on, after the RF chip's gain went down */
    gain(0x0fu, 8, 8);
    CHECK(c814() == 0xd8u);
    gain(0x0fu, 9, 9);
    CHECK(c814() == 0x4bu);
    for (unsigned a = 0; a < 4u; a++) CHECK(gain_word(a, &then) == gain_db_to_rfic_idx(9, trim[a]) && then == 0xd8u);

    /* each antenna by itself: ANT2 bypassed is 0x18 in place of 0x08 */
    gain(0x04u, -5, 30);
    CHECK(c814() == 0x5bu);
    gain(0x08u, 30, -5);                                    /* ANT3: 0xc0 */
    CHECK(c814() == 0xdbu);
    gain(0x03u, -5, 20);                                    /* ANT0 bypassed: its pin low */
    CHECK(c814() == 0xdau);
    const uint32_t st = s2_amt_lite_rf_lna_state();
    CHECK((st & 0x1fu) == 0x1du);
    CHECK(((st >> 8) & 63u) == 3u && ((st >> 14) & 63u) == 2u && ((st >> 20) & 63u) == 3u && (st >> 26) == 3u);
    fire_rxdfe_sequencer(0x0fu);
    CHECK(seq(3) == 0x29da0001u);

    /* a start with little gain: bypassed from the start */
    start(-10);
    CHECK(c814() == 0xd8u && (s2_amt_lite_rf_lna_state() & 0x0fu) == 0x0fu);
    CHECK(gain_word(0, NULL) == gain_db_to_rfic_idx(8, btrim[0]));

    /* off again: the pads as found, the old pins */
    s2_amt_lite_rf_set_lna(0u, 0u);
    start(20);
    CHECK(c814() == 0xd8u && pad(0) == 0x00010060u && pad(1) == 0x101u && pad(25) == 0x119u);
    for (unsigned a = 0; a < 4u; a++) CHECK(gain_word(a, NULL) == gain_db_to_rfic_idx(20, trim[a]));
    gain(0x0fu, -15, -15);
    CHECK(c814() == 0xd8u);

    /* and a stop clears it, as before */
    s2_amt_lite_rf_stop(0x0fu);
    CHECK(c814() == 0u);
    printf(fails ? "%d FAILED\n" : "lna_fem: ok\n", fails);
    return fails != 0;
}
