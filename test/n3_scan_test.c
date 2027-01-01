/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* cc -O2 test/n3_scan_test.c -o /tmp/n3_scan_test && /tmp/n3_scan_test */
#include <assert.h>
#include <stdint.h>
#include <stddef.h>

enum { TG_TUNE_LIST_N_AT, TG_TUNE_SLOT_NOW_AT, TG_TUNE_SLOT_MS_AT, TUNE_CUR_NF,
       TG_TUNE_HOLD_AT, TG_TUNE_LIST_AT };
enum { TG_TUNE_HOLD_STOCK = 10, TG_TUNE_HOLD_OURS = 11 };
static uint32_t regs[TG_TUNE_LIST_AT + 8], stalled;
#define REG32(i) regs[i]
#define N3_BARRIER() ((void)0)
#define COLD
static void pk_cal_align(void) {}
static int is_valid_nf(uint32_t nf) { return nf != 0; }
static uint32_t tune_cur_nf(void) { return regs[TUNE_CUR_NF] & 0xffff; }
static void tick(unsigned ms);
#define VTASK_DELAY tick
#include "../fw/hook/n3_scan_slot.h"

static void tick(unsigned ms)
{
    if (stalled || ms != 1) return;
    unsigned slot = regs[TG_TUNE_SLOT_MS_AT] / 480;
    regs[TG_TUNE_SLOT_NOW_AT] = slot << 8;
    regs[TUNE_CUR_NF] = regs[N3_LIST(slot)];
}

int main(void)
{
    uint32_t ms;
    regs[TG_TUNE_HOLD_AT] = TG_TUNE_HOLD_STOCK;
    regs[N3_LIST(1)] = 0xab000001;
    g_n3_nf = 2300;
    for (unsigned n = 0; n <= 9; n++) {
        if (n >= 2 && n <= 8) continue;
        regs[TG_TUNE_LIST_N_AT] = n << 16;
        assert(!n3_tune(n3_wanted(), NULL));
    }
    regs[TG_TUNE_LIST_N_AT] = 2 << 16;
    regs[TG_TUNE_SLOT_NOW_AT] = 2 << 8;
    assert(!n3_tune(2300, NULL));
    regs[TG_TUNE_SLOT_NOW_AT] = 0;
    g_n3_wide = 1;
    assert(n3_tune(2300, &ms) == 2300 && ms == 1 && n3_held());
    assert(regs[N3_LIST(0)] == 0 && regs[N3_LIST(1)] == 0xab050000 + 2300);
    g_n3_wide = 0;
    assert(n3_tune(2300, NULL) == 2300 && n3_slot_now() == 0 && n3_there(2300));
    stalled = 1;
    assert(!n3_tune(2350, &ms) && ms == 800 && !n3_held());
    n3_restore();
    assert(regs[N3_LIST(0)] == 0 && regs[N3_LIST(1)] == 0xab000001);
}
