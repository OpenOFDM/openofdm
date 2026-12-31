// stay.h: what BACK does in the picture, and leaving by Select Aircraft.
// cc -O2 -std=gnu11 -Wall -Wextra -Iview -o t test/stay_test.c && ./t
#include <stdio.h>
#include "stay.h"
#include "ofdm_channels.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __func__, __LINE__, #c); fails++; } } while (0)

int main(void) {
    const uint64_t t = 50000000u;
    {   /* BACK in the list */
        int64_t last = 0;
        CHECK(!stay_twice(&last, 5000));
        CHECK(stay_twice(&last, 5000 + STAY_TWICE_MS) && !last);
        CHECK(!stay_twice(&last, 6000));                            /* a third is a first one again */
        CHECK(!stay_twice(&last, 6001 + STAY_TWICE_MS));            /* too slow */
        CHECK(stay_twice(&last, 6100 + STAY_TWICE_MS));
    }
    {   /* pictures come in: only when they go on (the list after the opening closes for them) */
        uint64_t since = 0;
        CHECK(!stay_seen(&since, 0, 1000000));
        CHECK(!stay_seen(&since, 1000000, 1000000));
        CHECK(!stay_seen(&since, 1000000, 1300000));
        CHECK(!stay_seen(&since, 1000000, 1600000) && since == 0);      /* it was one alone */
        CHECK(!stay_seen(&since, 2000000, 2000000));
        CHECK(stay_seen(&since, 2390000, 2400000));
        CHECK(!stay_seen(&since, 2390000, 3000000));
    }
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

    /* UP/DOWN: over a picture only the second press, the same way and soon */
    uint64_t asked = 0;
    int way = 0;
    CHECK(!stay_channel(&asked, &way, 1, t, t) && stay_channel(&asked, &way, 1, t + 900000u, t + 1000000u));
    CHECK(!stay_channel(&asked, &way, 1, t, t + 1100000u));                  /* and it asks anew */
    CHECK(!stay_channel(&asked, &way, -1, t, t + 1200000u));                 /* the other way: another question */
    CHECK(!stay_channel(&asked, &way, -1, t + 3000000u, t + 1200000u + STAY_AGAIN_US));      /* too late */
    asked = 0;
    CHECK(!stay_channel(&asked, &way, 1, t, t + STAY_LOST_US - 1));          /* a short dropout is still a picture */
    asked = 0;
    CHECK(stay_channel(&asked, &way, 1, t, t + STAY_LOST_US) && stay_channel(&asked, &way, 1, 0, t));       /* no picture */
    puts(fails ? "FAILED" : "ok");
    return fails != 0;
}
