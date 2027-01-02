/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Exercise the normal channel/settings event loops. Inject at the app's
 * input boundary only, never send buttons to DJI or another process. */
#include <sys/resource.h>
#include "menu.h"

static int settings_page_active, presses, scanning, done;
static uint64_t launched, presented, sent, scan_at;
static struct { uint64_t wall, self, children; } baseline;

static uint64_t micros(clockid_t clock) {
    struct timespec t;
    clock_gettime(clock, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static uint64_t child_us(void) {
    struct rusage u;
    if (getrusage(RUSAGE_CHILDREN, &u)) exit(2);
    return (uint64_t)(u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1000000 + u.ru_utime.tv_usec + u.ru_stime.tv_usec;
}

static void phase(const char *finished) {
    const uint64_t wall = micros(CLOCK_MONOTONIC), self = micros(CLOCK_PROCESS_CPUTIME_ID), children = child_us();
    if (finished)
        printf("BENCH cpu phase=%s wall_us=%llu self_us=%llu child_us=%llu\n", finished,
               (unsigned long long)(wall - baseline.wall), (unsigned long long)(self - baseline.self),
               (unsigned long long)(children - baseline.children));
    baseline.wall = wall;
    baseline.self = self;
    baseline.children = children;
}

void bench_menu_start(int settings) {
    launched = micros(CLOCK_MONOTONIC);
    settings_page_active = settings;
    setvbuf(stdout, NULL, _IOLBF, 0);
}

void bench_present(tg_ui *ui, int during_scan, int selection) {
    if (tg_ui_present(ui) < 0) { done = 1; return; }
    const uint64_t now = micros(CLOCK_MONOTONIC);
    if (!presented) {
        presented = now;
        printf("BENCH open us=%llu\n", (unsigned long long)(now - launched));
        phase(NULL);
    } else if (during_scan) {
        if (!scanning) printf("BENCH feedback us=%llu\n", (unsigned long long)(now - scan_at));
        scanning = 1;
    } else if (scan_at) {
        phase("scan");
        done = 1;
    } else if (sent) {
        /* Both scripts alternate indices 1 and 0, starting at Raceband or Radio. */
        if (selection != presses % 2) { done = 1; return; }
        printf("BENCH key us=%llu\n", (unsigned long long)(now - sent));
        sent = 0;
    }
}

static int quiet(tg_ui *ui, int ms) {
    if (kit_key(ui, ms) == TG_UI_NONE) return 1;
    puts("BENCH interrupted");
    return 0;
}

int bench_key(tg_ui *ui, int ms) {
    if (done || !presented) return TG_UI_EXIT;
    if (!presses && micros(CLOCK_MONOTONIC) - baseline.wall < 4000000) {
        /* Let the normal idle timeouts drive redraws. Abort on manual input. */
        return quiet(ui, ms) ? TG_UI_NONE : TG_UI_EXIT;
    }
    if (!presses) phase("idle");
    if (presses == 24) {
        phase("navigation");
        if (settings_page_active) return TG_UI_EXIT;
        scan_at = micros(CLOCK_MONOTONIC);
        tg_ui_key_sound(ui, TG_UI_OK);
        kit_used();
        return TG_UI_OK;
    }
    if (!quiet(ui, 150)) return TG_UI_EXIT;
    /* Channel grid starts on R2. BACK goes to Raceband, UP to Scan.
     * Alternate Raceband and Scan. Settings stays in the tab strip. */
    int k = settings_page_active ? (presses % 2 ? TG_UI_LEFT : TG_UI_RIGHT) :
            !presses ? TG_UI_BACK : presses % 2 ? TG_UI_UP : TG_UI_DOWN;
    presses++;
    sent = micros(CLOCK_MONOTONIC);
    tg_ui_key_sound(ui, k);
    kit_used();
    return k;
}
