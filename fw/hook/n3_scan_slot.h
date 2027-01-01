/* SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once
/* N3 list search adapted from tinkerglass-mod-analog v0.11.0 (AGPL-3.0-or-later). */
#define N3_LIST(i)  (TG_TUNE_LIST_AT + 4u * (i))
#define N3_SLOTS    8u
static uint32_t g_n3_count;
static uint32_t g_n3_list[N3_SLOTS];    /* the radio's own list, from before the first tune */
static uint32_t g_n3_wide;              /* 0: 10 MHz, 1: 20 MHz */
static uint32_t g_n3_nf;                /* the channel the goggles asked for */
static void n3_hold(uint32_t on)
{
    const uint32_t from = on ? TG_TUNE_HOLD_STOCK : TG_TUNE_HOLD_OURS, to = on ? TG_TUNE_HOLD_OURS : TG_TUNE_HOLD_STOCK;
    if (REG32(TG_TUNE_HOLD_AT) == from) REG32(TG_TUNE_HOLD_AT) = to;
    N3_BARRIER();
}
static uint32_t n3_held(void) { return REG32(TG_TUNE_HOLD_AT) == TG_TUNE_HOLD_OURS; }
static uint32_t n3_wanted(void) { return is_valid_nf(g_n3_nf) ? g_n3_nf : tune_cur_nf(); }
static uint32_t n3_slots(void) { return (REG32(TG_TUNE_LIST_N_AT) >> 16) & 0xffu; }
static uint32_t n3_slot_now(void) { return (REG32(TG_TUNE_SLOT_NOW_AT) >> 8) & 0xffu; }
static uint32_t n3_word(uint32_t nf) { return (4u + g_n3_wide) << 16 | nf; }
static uint32_t n3_there(uint32_t nf) { return ((REG32(TUNE_CUR_NF) ^ n3_word(nf)) & 0x00ffffffu) == 0u; }

/* To the other slot, with the channel and the bandwidth in it before the search looks. Never into the slot it is on: OpenN3Display
 * saw the L1 core stop after a bandwidth changed under an open one. So a new start on the same channel is a tune like any other. */
COLD static uint32_t n3_tune(uint32_t nf, uint32_t *out_ms)
{
    const uint32_t n = n3_slots(), was = n3_slot_now();
    uint32_t ms = 0u;
    if (n < 2u || n > N3_SLOTS || was >= n) return 0u;      /* not the list we know */
    if (g_n3_count && g_n3_count != n) return 0u;
    if (!g_n3_count) {
        for (uint32_t i = 0; i < n; i++) g_n3_list[i] = REG32(N3_LIST(i));
        g_n3_count = n;
    }
    pk_cal_align();         /* align 5.8 GHz path modes to 2 */
    const uint32_t to = was ? 0u : 1u;
    REG32(N3_LIST(to)) = (REG32(N3_LIST(to)) & 0xff000000u) | n3_word(nf);
    N3_BARRIER();
    n3_hold(0u);
    for (; ms < 800u && !(n3_slot_now() == to && n3_there(nf)); ms++) {
        /* its count of ms / 480 is the slot; again in case it counted on at the same moment */
        if (ms % 40u == 0u) REG32(TG_TUNE_SLOT_MS_AT) = 480u * to;
        VTASK_DELAY(1);
    }
    if (out_ms) *out_ms = ms;
    if (ms == 800u) return 0u;
    VTASK_DELAY(35);        /* RFIC PLL/AGC stays muted ~15-30 ms after a change */
    if (n3_slot_now() != to || !n3_there(nf)) return 0u;
    n3_hold(1u);
    return n3_held() ? nf : 0u;
}

static void n3_restore(void)
{
    n3_hold(0u);
    if (g_n3_count == n3_slots())
        for (uint32_t i = 0; i < g_n3_count; i++) REG32(N3_LIST(i)) = g_n3_list[i];
    g_n3_count = 0u;
}
