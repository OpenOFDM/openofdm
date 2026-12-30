// stay.h: what BACK does in the picture, and leaving by Select Aircraft.
// cc -O2 -std=gnu11 -Wall -Wextra -Iview -o t test/stay_test.c && ./t
#include <stdio.h>
#include "stay.h"
#include "ofdm_channels.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __func__, __LINE__, #c); fails++; } } while (0)

int main(void) {
    const uint64_t t = 50000000u;
    CHECK(stay_back(0, 0, t) == STAY_EXIT);                     /* starting, or "Radio lost": as before */
    CHECK(stay_back(1, 0, t) == STAY_LIST);
    CHECK(stay_back(1, t, t + 500000u) == STAY_NOTHING);        /* on its way: not a second list */
    CHECK(stay_back(1, t, t + STAY_LIST_US) == STAY_EXIT);      /* it never came: never locked in */
    uint64_t a = 0;
    CHECK(!stay_leave(&a, 0, t));
    a = t;
    CHECK(!stay_leave(&a, 0, t + 100000u) && a == t);
    CHECK(stay_leave(&a, 0, t + STAY_LEAVE_US));
    a = t;
    CHECK(!stay_leave(&a, 1, t + 100000u) && !a);               /* Analog's row: the radio is its own */
    CHECK(!stay_leave(&a, 0, t + 9000000u));

    /* the channel from the list or from UP/DOWN: -1 nothing to do */
    const int r1 = ofdm_ch_index(5658), r8 = ofdm_ch_index(5917);
    CHECK(r1 >= 0 && r8 >= 0);
    CHECK(ofdm_ch_next(r1, 0, 0) == -1);
    CHECK(ofdm_ch_next(r1, 1, 0) == ofdm_ch_step(r1, 1));
    CHECK(ofdm_ch_next(r1, 0, 5917) == r8);
    CHECK(ofdm_ch_next(r1, 0, 5658) == -1);                     /* the one that is on: no new tune */
    CHECK(ofdm_ch_next(r1, 0, 1234) == -1);                     /* no channel */
    CHECK(ofdm_ch_next(r1, 1, 5917) == r8);                     /* chosen by name wins */
    puts(fails ? "FAILED" : "ok");
    return fails != 0;
}
