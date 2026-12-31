/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The pixel clock is media0_pll / 10 (G3) or / 16 (N3). PLL: 38.4 MHz * (M + F / 2^24) / N / P1 / P2. Only F is
 * written, one word; the kernel's own driver (dji_clk_pll, version 0x20) writes it the same way, without stopping the
 * PLL, and never does after boot (dji,no-change-rate). One step of F is 0.001 ppm. The same PLL is the reference of the
 * DSI link, the front camera's clock and the second display path: they move with it, by no more than crystals differ.
 * Where the registers are comes from the device tree; unless they read as the rate it names, to what a run that was
 * killed may have left (this mod's or the Analog mod's), nothing is written.
 *
 * Taken from the Analog mod's view/trim.c (https://github.com/tinkerglass-org/tinkerglass-mod-analog, commit bae86d2) and
 * changed: no offset for 50 Hz cameras, the fraction in whole steps, checks that hold with -ffast-math, and trim_own() for a
 * signal handler. Tested on a computer: test/trim_test.c. */
#include "trim.h"
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define NODE TG_CLOCK_NODE "/"
enum { FRACTION_ON = 1u << 27, FRACTION = 0xffffff };

/* reg is set last and cleared first: a signal handler that finds it finds the rest too. own: the fraction of its own rate, and
 * most/least: active step bounds (base_most/base_least are the default TRIM_MOST/TRIM_LEAST bounds); a_ppm: steps per ppm;
 * hw_hi_ppm/hw_lo_ppm: single-M fractional headroom with 0.5% margin; lim_abs: active |ppm| bit-check ceiling for -ffast-math. */
static struct {
    volatile uint32_t *reg;
    void *map;
    size_t size;
    int32_t own, most, least, base_most, base_least;
    double a_ppm, hw_hi_ppm, hw_lo_ppm, lim_abs;
} T;

/* Big-endian words of a property */
static int words(const char *path, uint32_t *w, int n) {
    uint8_t b[32];
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    const ssize_t got = read(fd, b, sizeof b);
    close(fd);
    if (got != n * 4) return -1;
    for (int i = 0; i < n; i++) w[i] = (uint32_t)b[4 * i] << 24 | (uint32_t)b[4 * i + 1] << 16 | (uint32_t)b[4 * i + 2] << 8 | b[4 * i + 3];
    return 0;
}

/* N3 01.00.0900: VOP0 pix_clk -> main pixel gate -> clk_div10[15:8] -> media0_pll_clk (/2).
 * Check the actual route as well as the rate. Phandles are local to the device tree. */
#ifndef N3_TREE
#define N3_TREE "/proc/device-tree/"
#endif
#define N3_DIV N3_TREE "clocks/clk_div10/"
#define N3_PIX N3_DIV "main_pixel_clk_div/"
#define N3_GATE N3_TREE "clocks/vo_clk_gate0/lcdc_main_pixelclk/"
#define N3_HALF N3_TREE "clocks/media0_pll_clk/"
static int property(const char *path, uint32_t expected) {
    uint32_t v;
    return !words(path, &v, 1) && v == expected;
}

static int n3_route(void) {
    uint32_t vop[8], gate, div, half, pll, ref, reg[2];
    return !words(N3_TREE "soc/vop_lcdc@f3480000/vop_lcdc0/clocks", vop, 8) &&
           !words(N3_GATE "phandle", &gate, 1) && gate && vop[0] == gate &&
           !words(N3_PIX "phandle", &div, 1) && div && property(N3_GATE "clocks", div) &&
           !words(N3_DIV "reg", reg, 2) && reg[0] == 0xf5e44000 && reg[1] == 4096 &&
           property(N3_DIV "dji,reg-shift", 0x1dc) && property(N3_PIX "dji,bit-shift", 8) && property(N3_PIX "dji,bit-width", 8) &&
           !words(N3_HALF "phandle", &half, 1) && half && property(N3_PIX "clocks", half) &&
           property(N3_HALF "clock-div", 2) && property(N3_HALF "clock-mult", 1) &&
           !words(NODE "phandle", &pll, 1) && pll && property(N3_HALF "clocks", pll) &&
           !words(N3_TREE "clocks/clk_tcxo/phandle", &ref, 1) && ref && property(NODE "clocks", ref);
}

static int n3_native(volatile uint32_t *r) {
    return r[0] == 0xbd24103d && (r[(0x1dc - 0x124) / 4] & 0xff00) == 0x0700;
}

/* The only place that writes. No libm, stdio or lock: trim_own() runs it in a signal handler */
static int put(int32_t f) {
    volatile uint32_t *r = __atomic_load_n(&T.reg, __ATOMIC_ACQUIRE);
    if (!r || f < 0 || f > FRACTION) return 0;
    if (TG_PANEL_FIXED && (r[0] != 0xbd24103d || (f != T.own && !n3_native(r)))) return 0;
    const uint32_t was = r[2], is = (was & ~(uint32_t)FRACTION) | (uint32_t)f;
    if (TG_PANEL_FIXED && (was > (uint32_t)(T.own + T.most) || was < (uint32_t)(T.own + T.least))) return 0;
    if (is != was) r[2] = is;
    return !TG_PANEL_FIXED || r[2] == is;
}

static int open_pll(int recover, int native, double recover_ppm) {
    uint32_t reg[2], shift[4], version, rate, tcxo;
    if (T.reg) { trim_own(); return 0; }
    if (words(NODE "reg", reg, 2) || words(NODE "dji,reg-shift", shift, 4) || words(NODE "dji,clk-version", &version, 1) ||
        words(NODE "dji,def-rate", &rate, 1) || words(TG_CLOCK_REFERENCE, &tcxo, 1) || version != TG_CLOCK_VERSION || !tcxo || !rate ||
        access(NODE TG_CLOCK_FIXED, F_OK) != 0 || (reg[0] & 0xfff) || reg[1] < 16 || reg[1] > 0x10000 || (shift[0] & 3) ||
        shift[0] > reg[1] - 16 || shift[2] != shift[0] + 8 || shift[3] != shift[0] + 12) {
        fprintf(stderr, "trim: no PLL as expected in the device tree\n");
        return -1;
    }
    if (TG_PANEL_FIXED && (reg[0] != 0xf5e44000 || reg[1] != 4096 || shift[0] != 0x124 || shift[1] != 0x128 ||
            tcxo != 38400000 || rate != 2376000000u || !n3_route())) {
        fprintf(stderr, "trim: unverified N3 pixel clock route, left alone\n");
        return -1;
    }
    const int fd = open(TG_CLOCK_MEM, O_RDWR | O_SYNC | O_CLOEXEC);
    void *m = fd < 0 ? MAP_FAILED : mmap(NULL, reg[1], PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)reg[0]);
    if (m == MAP_FAILED) perror("trim: " TG_CLOCK_MEM);
    if (fd >= 0) close(fd);
    if (m == MAP_FAILED) return -2;
    volatile uint32_t *r = (volatile uint32_t *)((uint8_t *)m + shift[0]);
    const uint32_t a = r[0], b = r[2], f = b & FRACTION;
    const uint32_t M = a & 0xfff, N = a >> 12 & 0x3f, P1 = a >> 18 & 7, P2 = a >> 21 & 7;
    int ok = 0;
    if ((a & FRACTION_ON) && N && P1 && P2) {
        /* its own rate is the device tree's, whatever a run that was killed left in F */
        const double own = (double)rate * N * P1 * P2 / tcxo - M;
        const double now = (double)tcxo * (M + f / 16777216.0) / N / P1 / P2;
        const double span = (M + own) * -TRIM_LEAST * 1e-6;       /* M stays as it is over the whole range */
        const double base_tol = TRIM_MOST - TRIM_LEAST;
        const double rec = recover_ppm > TRIM_PULL_MAX_PPM ? TRIM_PULL_MAX_PPM : recover_ppm > 0.0 ? recover_ppm : 0.0;
        const double base_neg = TG_CLOCK_BASE_PPM < 0 ? -(double)TG_CLOCK_BASE_PPM : 0.0;
        const double tol = (rec > 0.0 && (rec + base_neg + 250.0) > base_tol ? (rec + base_neg + 250.0) : base_tol) * 1e-6;
        if (own >= span && own <= 1 - span && fabs(now / rate - 1) <= tol) {
            T.own = (int32_t)lround(own * 16777216.0);
            T.a_ppm = (M + own) * 16.777216;
            T.base_most = T.most = (int32_t)((native ? N3_TRIM_MOST : TRIM_MOST) * T.a_ppm) + 1;
            T.base_least = T.least = native ? -T.most : (int32_t)(TRIM_LEAST * T.a_ppm) - 1;
            T.lim_abs = native ? N3_TRIM_MOST : -TRIM_LEAST;
            /* Dynamic single-M fractional headroom with 0.5% margin at each end of the 24-bit F word */
            T.hw_hi_ppm = own < 0.995 ? (0.995 - own) * 16777216.0 / T.a_ppm : 0.0;
            T.hw_lo_ppm = own > 0.005 ? -(own - 0.005) * 16777216.0 / T.a_ppm : 0.0;
            ok = 1;
        }
    }
    if (TG_PANEL_FIXED && ok) {
        ok = n3_native(r) && T.own == 0xe00000 && (b == 0xe00000 ||
             (recover && b >= (uint32_t)(T.own + T.least) && b <= (uint32_t)(T.own + T.most)));
    }
    if (!ok) {
        fprintf(stderr, "trim: the PLL reads %08x %08x, not %u Hz: left alone\n", a, b, rate);
        munmap(m, reg[1]);
        return -1;
    }
    T.map = m; T.size = reg[1];
    __atomic_store_n(&T.reg, r, __ATOMIC_RELEASE);
    if (!put(T.own)) { trim_close(); return -1; }
    if (TG_PANEL_FIXED) fprintf(stderr, "trim: N3 media0_pll 2376000000 / 2 / 8 verified, native fraction 0xe00000\n");
    return 0;
}

int trim_open(void) { return open_pll(0, 0, 0.0); }
int trim_open_native(void) { return open_pll(0, 1, 0.0); }
int trim_recover(void) { return open_pll(1, 0, 0.0); }
int trim_open_recover(double max_ppm) { return open_pll(1, 0, max_ppm); }

double trim_set_pull_cap(double cap_ppm) {
    if (!T.reg || TG_PANEL_FIXED) return 0.0;
    /* -ffast-math-safe NaN/Inf reject */
    volatile union { double d; uint64_t u; } v;
    v.d = cap_ppm;
    if ((v.u & ~(1ull << 63)) >= 0x7ff0000000000000ull) {
        T.most = T.base_most; T.least = T.base_least; T.lim_abs = -TRIM_LEAST;
        return 0.0;
    }
    const double base_neg = TG_CLOCK_BASE_PPM < 0 ? (double)TG_CLOCK_BASE_PPM : 0.0;
    double max_sym = TRIM_PULL_MAX_PPM;
    if (T.hw_hi_ppm < max_sym) max_sym = T.hw_hi_ppm;
    if (base_neg - T.hw_lo_ppm < max_sym) max_sym = base_neg - T.hw_lo_ppm;
    double eff = cap_ppm > max_sym ? max_sym : cap_ppm;
    if (eff <= TRIM_MOST) {
        T.most = T.base_most; T.least = T.base_least; T.lim_abs = -TRIM_LEAST;
        return 0.0;
    }
    T.most = (int32_t)(eff * T.a_ppm) + 1;
    T.least = (int32_t)((base_neg - eff) * T.a_ppm) - 1;
    T.lim_abs = eff - base_neg;
    return eff;
}

int trim_set(double ppm) {
    /* With -ffast-math the compiler takes it that there is no NaN and drops a test for one: the bits are compared, as it
     * finds them in memory. Without the sign they are in the order of the numbers, inf and NaN above all */
    const double most = T.lim_abs;            /* active |ppm| bound; each end is looked at in steps below */
    volatile union { double d; uint64_t u; } v;
    uint64_t top;
    v.d = ppm;
    memcpy(&top, &most, sizeof top);
    if (!T.reg || (v.u & ~(1ull << 63)) > top) return 0;
    const int32_t by = (int32_t)lround(ppm * T.a_ppm);
    if (by < T.least || by > T.most) return 0;
    return put(T.own + by);
}

void trim_own(void) { put(T.own); }

int trim_close(void) {
    if (!T.reg) return 1;
    const int ok = put(T.own);
    __atomic_store_n(&T.reg, NULL, __ATOMIC_SEQ_CST);
    T.most = T.least = T.base_most = T.base_least = 0;
    T.lim_abs = T.hw_hi_ppm = T.hw_lo_ppm = 0.0;
    munmap(T.map, T.size);
    return ok;
}
