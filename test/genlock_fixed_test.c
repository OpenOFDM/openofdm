// SPDX-License-Identifier: AGPL-3.0-or-later
/* A panel whose timing stays DJI's (the N3): one mode, and the pixel clock alone brings it to the camera (view/genlock.h
 * gl_follow). The loop closed over a panel that does as the clock says:
 *   cc -O2 -Iview test/genlock_fixed_test.c -lm -o t && ./t */
#define TG_PANEL_FIXED    1           /* as contract.json has them for zv300 */
#define TG_PANEL_KHZ      148500
#define TG_PANEL_H        2200
#define TG_PANEL_V        1125
#define TG_PANEL_BLANK    33
#define TG_CLOCK_BASE_PPM (-999)
#include <stdio.h>
#include "genlock.h"

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

/* hz: the camera's; off: us that the panel's sync is late at the start. Gives the clock and what is still off after a minute */
static void run(double hz, double off, int pll, double *clock, double *left) {
    const double T0 = 1e6 / hz, own = TG_PANEL_H * (double)TG_PANEL_V / BEAM_PIXELS, req = 4000.0;
    genlock_t g = { 0 };
    g.T0 = T0; g.req = g.would = req; g.given = own; g.lock = g.set = g.known = 1; g.m = GL_FIRST;
    double vs = 1e6 + req + off, told = 0.0, x = 0.0;
    double now = vs;
    g.pll_lock = pll; g.h = TG_PANEL_H; g.v = TG_PANEL_V;
    for (int i = 1; i <= 3600; i++) {                       /* refreshes: a minute */
        const double T = own / (1 + told * 1e-6);
        vs += T; now = vs;
        if (i % 3) continue;                                /* gl_follow comes every 50 ms */
        g.k = (int)((now - g.t0) / T0);
        g.last = now;
        const beam_t b = { .at = vs, .period = T, .own = own, .steady = BEAM_STEADY };
        x = gl_slack(&g, &b);
        told = pll ? gl_pll_step(&g, &b, 0.05) : gl_follow(&g, &b, 1, now);
        CHECK(told <= 250.0 && told >= GL_BASE - 250.0);
    }
    *clock = told; *left = x;
}

int main(void) {
    int h = 0, v = 0;
    gl_timing(1e6 / 59.94, 14.0, &h, &v);
    CHECK(h == TG_PANEL_H && v == TG_PANEL_V);              /* never a timing of our own */
    gl_timing_rows(1e6 / 60.0, 14.0, &h, &v);
    CHECK(h == TG_PANEL_H && v == TG_PANEL_V);

    CHECK(gl_within(-999.0, GL_REACH) && gl_within(0.0, GL_REACH) && !gl_within(200.0, GL_REACH) && !gl_within(-1200.0, GL_REACH));

    const double hz[] = { 60000.0 / 1001.0, 60.0 }, off[] = { 3000.0, -2000.0 };
    for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) for (int pll = 0; pll < 2; pll++) {
        double clock, left;
        run(hz[i], off[j], pll, &clock, &left);
        const double fit = gl_fit(TG_PANEL_H * (double)TG_PANEL_V / BEAM_PIXELS, 1e6 / hz[i]);
        printf("%s camera %.3f Hz, %+.0f us off: after 60 s the clock at %+.0f ppm (the camera needs %+.0f), %+.0f us off\n", pll ? "pll   " : "follow", hz[i], off[j], clock, fit, left);
        CHECK(fabs(clock - fit) < 15.0);
        CHECK(fabs(left) < 60.0);
    }
    printf(fails ? "genlock_fixed_test: %d failed\n" : "genlock_fixed_test: ok\n", fails);
    return fails != 0;
}
