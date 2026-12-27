// SPDX-License-Identifier: AGPL-3.0-or-later
/* The panel's rhythm (view/beam.h) on both panels. The G3's:
 *   cc -O2 -Iview test/beam_test.c -lm -o t && ./t
 * The N3's, its numbers as in contract.json:
 *   cc -O2 -Iview -DN3 test/beam_test.c -lm -o t && ./t */
#ifdef N3
#define TG_PANEL_FIXED 1
#define TG_PANEL_KHZ   148500
#define TG_PANEL_H     2200
#define TG_PANEL_V     1125
#define TG_PANEL_BLANK 33
#define SYNC 16683.3            /* 59.94 Hz */
#else
#define SYNC 10000.0
#endif
#include <stdio.h>
#include <stdlib.h>
#include "beam.h"

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

int main(void) {
    beam_t b = { 0 };
    double v = 1e6;
    srand(1);
    for (int i = 0; i < 300; i++, v += SYNC) beam_seen(&b, (uint64_t)(v + 30 + rand() % 200));   /* messages come late */
    CHECK(b.steady >= BEAM_STEADY);
    CHECK(fabs(b.period - SYNC) < 5.0);

    const uint64_t now = (uint64_t)(v - SYNC + 2000);           /* 2 ms after a sync */
    const uint64_t next = beam_sync(&b, now, 0);
    CHECK(next > now && next - now < SYNC);
    CHECK(beam_go(&b, now, now + 10000));                       /* 10 ms of rows left: in time for that refresh */
    CHECK(!beam_go(&b, now, next + (uint64_t)BEAM_LAST));       /* its last row after the panel has read it */

#ifdef N3
    CHECK(fabs(BEAM_PERIOD - 16666.7) < 1.0);
    CHECK(fabs(BEAM_ROW - 14.815) < 0.001);
    CHECK(BEAM_LAST > 15800 && BEAM_LAST < BEAM_PERIOD);
#else
    CHECK(BEAM_PERIOD == 10000.0 && BEAM_LAST == 9500 && BEAM_ROW == 8.986 && BEAM_PIXELS == 237.6);
#endif
    CHECK(beam_last(0.0) == BEAM_LAST);
    CHECK(beam_last_of(0.0, 1080) == BEAM_LAST);

    printf(fails ? "beam_test: %d failed\n" : "beam_test: ok\n", fails);
    return fails != 0;
}
