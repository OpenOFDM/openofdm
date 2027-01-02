/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Compiled into the ADB bench viewer only. Measure completed pictures in
 * both the normal worker and Ultra's inline path, before any log rounding. */
#pragma once
#include <time.h>

static struct {
    uint64_t start, first, last, longest;
    unsigned seconds, pictures, gaps, wrong_size;
    int input_w, input_h, width, height, aspect, force43;
    pthread_mutex_t mu;
} bench = { .mu = PTHREAD_MUTEX_INITIALIZER };
static volatile sig_atomic_t bench_elapsed;

static uint64_t bench_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static void bench_timeout(int sig) {
    (void)sig;
    bench_elapsed = 1;
    g_stop = 1;    /* same shutdown path as the viewer's SIGTERM */
}

static void bench_begin(void) {
    bench.start = bench_now();
    if (ofdm_analog_state(TG_PATH_ANALOG_DIR) != 0) {
        fprintf(stderr, "BENCH radio unavailable\n");
        exit(2);
    }
    const char *s = getenv("OFDM_BENCH_SECONDS");
    if (!s) return;    /* the scan subprocess has its own lifecycle */
    bench.seconds = (unsigned)atoi(s);
    if (bench.seconds < 6 || bench.seconds > 300 || !getenv("TG_CONFIG_FILE")) exit(2);
    bench.force43 = getenv("OFDM_BENCH_43") != NULL;
    ofdm_settings_dev_path = getenv("OFDM_BENCH_DEV");
    ofdm_settings_sparkle_path = ofdm_settings_look_path = NULL;
    signal(SIGALRM, bench_timeout);
    alarm(25);         /* no first picture */
}

static void bench_gap(uint64_t delta) {
    if (delta > bench.longest) bench.longest = delta;
    if (delta > 100000) bench.gaps++;
}

static void bench_picture(int iw, int ih, int w, int h, int aspect) {
    if (!bench.seconds || g_stop) return;
    pthread_mutex_lock(&bench.mu);
    const uint64_t now = bench_now();
    if (!bench.pictures) {
        bench.first = now;
        alarm(bench.seconds);
    } else bench_gap(now - bench.last);
    bench.last = now;
    bench.pictures++;
    bench.input_w = iw;
    bench.input_h = ih;
    bench.width = w;
    bench.height = h;
    bench.aspect = aspect;
    /* A camera may take several OSD packets to announce its aspect. */
    if (now - bench.first >= 1000000 &&
        (aspect == 1 ? w != iw || h != ih : w != (aspect == 2 ? 1440 : 1920) || h < 1072 || h > 1080))
        bench.wrong_size++;
    pthread_mutex_unlock(&bench.mu);
}

static void bench_end(void) {
    if (!bench.seconds) return;
    alarm(0);
    const uint64_t end = bench.first + (uint64_t)bench.seconds * 1000000;
    if (bench_elapsed && bench.pictures && end > bench.last) bench_gap(end - bench.last);
    printf("BENCH video elapsed=%d startup_us=%llu pictures=%u gaps=%u max_gap_us=%llu "
           "aspect=%d forced=%d input=%dx%d output=%dx%d wrong_size=%u\n",
           bench_elapsed, (unsigned long long)(bench.first ? bench.first - bench.start : 0),
           bench.pictures, bench.gaps, (unsigned long long)bench.longest, bench.aspect, bench.force43,
           bench.input_w, bench.input_h, bench.width, bench.height, bench.wrong_size);
}
