// SPDX-License-Identifier: AGPL-3.0-or-later
// cc -O2 test/gain_presets_test.c -o /tmp/gain-test && /tmp/gain-test
// Repeat with -DN3 for the N3 1500 presets.
#include <assert.h>
#include <stdint.h>
#ifdef N3
#define TG_GAIN_LAYOUT 2
#define TG_GAIN_PRESETS_AT 0x71276d58u
#else
#define TG_GAIN_LAYOUT 1
#define TG_GAIN_PRESETS_AT 0x71277468u
#endif
#define RADIO_GAIN_NONE 1000
enum { MAGIC = 1, CMD_WRITE = 8 };
typedef struct { uint32_t magic, cmd, a[4]; } req_t;
static int read_word(uint32_t addr, uint32_t *v);
#include "../view/gain_presets.h"

static gain_msg_t mem;
static int read_word(uint32_t addr, uint32_t *v) {
    for (unsigned i = 0; i < mem.q.a[0]; i++) {
        if (mem.w[i][0] != addr) continue;
        *v = mem.w[i][1];
        return 0;
    }
    return -1;
}

int main(void) {
    const int n3 = TG_GAIN_LAYOUT == 2;
    gain_msg(&mem, -3);
    assert(mem.q.a[0] == (n3 ? 10 : 19));
    assert(gain_known());
    for (unsigned i = 0; i < 5; i++) {
        unsigned j = 2*i;
        assert(mem.w[j][0] == TG_GAIN_PRESETS_AT + 316*i);
        assert(mem.w[j+1][0] == mem.w[j][0]+4);
        assert(mem.w[j][1] == (n3 ? 0x14141900u : 0xfdfd1900u));
        assert(mem.w[j+1][1] == (n3 ? 0x06121e14u : 0x06121efdu));
    }
    mem.w[9][1] ^= 0x100;
    assert(!gain_known());
    gain_msg(&mem, RADIO_GAIN_NONE);
    assert(gain_known());
    for (unsigned i = 0; i < 5; i++) {
        assert(mem.w[2*i][1] == 0x0aec1900u);
        assert(mem.w[2*i+1][1] == (i == 3 ? 0x06121e28u : 0x06121e2du));
    }
}
