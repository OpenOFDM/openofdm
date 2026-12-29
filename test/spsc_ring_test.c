#include <assert.h>
/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Stress test for view/s2_ring.h Lock-Free SPSC futex USB ring (#74.4):
 * verifies 0 lost wakeups, 0 data corruption, burst full/drop handling, timeout, and close wakeup.
 * clang -O2 -Wall -Wextra -Iview -o t test/spsc_ring_test.c -lpthread && ./t */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "s2_ring.h"

#define SLOTS  64u
#define STRIDE 960u
#define TOTAL  200000u

typedef struct {
    s2_ring_t *r;
    uint32_t   drops;
    uint32_t   sent;
    int        burst_mode;
} prod_arg_t;

static void *producer_fn(void *v) {
    prod_arg_t *a = (prod_arg_t *)v;
    uint8_t buf[STRIDE];
    for (uint32_t i = 0; i < TOTAL; i++) {
        uint32_t hdr[4] = { i, i ^ 0xa5a55a5au, (i * 2654435761u), 0xfeedfaceu };
        memcpy(buf, hdr, sizeof hdr);
        buf[STRIDE - 1] = (uint8_t)(i & 0xffu);
        while (!s2_ring_push(a->r, buf, STRIDE, 1000000ull + i)) {
            a->drops++;
            if (a->burst_mode) break;
            sched_yield();
        }
        a->sent++;
        /* Periodically pause to force consumer into FUTEX_WAIT (tests lost-wakeup safety!) */
        if ((i & 4095u) == 4095u) usleep(200);
    }
    s2_ring_close(a->r);
    return NULL;
}


/* Stress-test s2_ring_close() wakeup race (#122): consumer waits with 2000 ms timeout while
 * producer closes in the tight window around FUTEX_WAIT; must never sleep to timeout! */
static s2_ring_t *g_cr;
static volatile int g_cr_go, g_cr_done;
static void *close_race_prod(void *arg) {
    (void)arg;
    for (int i = 0; i < 400; i++) {
        while (!__atomic_load_n(&g_cr_go, __ATOMIC_ACQUIRE)) {}
        __atomic_store_n(&g_cr_go, 0, __ATOMIC_RELAXED);
        for (volatile int spin = 0; spin < (i & 31) * 40; spin++) {}
        s2_ring_close(g_cr);
        __atomic_store_n(&g_cr_done, 1, __ATOMIC_RELEASE);
    }
    return NULL;
}
static void test_close_wakeup_race(void) {
    static uint8_t b[4 * 64];
    static uint64_t cm[4];
    s2_ring_t r;
    s2_ring_init(&r, b, cm, 4u, 64u);
    g_cr = &r; g_cr_go = g_cr_done = 0;
    pthread_t pt;
    assert(pthread_create(&pt, NULL, close_race_prod, NULL) == 0);
    for (int i = 0; i < 400; i++) {
        s2_ring_reset(&r);
        __atomic_store_n(&g_cr_done, 0, __ATOMIC_RELAXED);
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        __atomic_store_n(&g_cr_go, 1, __ATOMIC_RELEASE);
        const uint8_t *p = s2_ring_peek(&r, 2000, NULL);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        assert(p == NULL);
        long ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
        if (ms >= 500) {
            fprintf(stderr, "FAIL: s2_ring_close lost wakeup on iter %d (slept %ld ms)\n", i, ms);
            exit(1);
        }
        while (!__atomic_load_n(&g_cr_done, __ATOMIC_ACQUIRE)) {}
    }
    pthread_join(pt, NULL);
    s2_ring_destroy(&r);
}

int main(void) {
    uint8_t  *mem  = (uint8_t *)calloc(SLOTS, STRIDE);
    uint64_t *came = (uint64_t *)calloc(SLOTS, sizeof(uint64_t));
    if (!mem || !came) return 1;

    s2_ring_t ring;
    s2_ring_init(&ring, mem, came, SLOTS, STRIDE);

    /* 1. Empty timeout check */
    uint64_t ts = 0;
    if (s2_ring_peek(&ring, 5, &ts) != NULL) { fprintf(stderr, "FAIL: non-null on empty\n"); return 1; }

    /* 2. Full 200,000-chunk lossless SPSC transfer with periodic sleep/futex-wait transitions */
    prod_arg_t pa = { .r = &ring, .drops = 0, .sent = 0, .burst_mode = 0 };
    pthread_t th;
    if (pthread_create(&th, NULL, producer_fn, &pa) != 0) return 1;

    uint32_t got = 0;
    for (;;) {
        const uint8_t *p = s2_ring_peek(&ring, 50, &ts);
        if (!p) {
            if (__atomic_load_n(&ring.closed, __ATOMIC_ACQUIRE) && s2_ring_depth(&ring) == 0u) break;
            fprintf(stderr, "FAIL: timeout waiting at got=%u (possible lost wakeup!)\n", got);
            return 1;
        }
        uint32_t hdr[4];
        memcpy(hdr, p, sizeof hdr);
        if (hdr[0] != got || hdr[1] != (got ^ 0xa5a55a5au) || hdr[2] != (got * 2654435761u) ||
            hdr[3] != 0xfeedfaceu || p[STRIDE - 1] != (uint8_t)(got & 0xffu) || ts != 1000000ull + got) {
            fprintf(stderr, "FAIL: corruption at got=%u (hdr0=%u ts=%llu)\n", got, hdr[0], (unsigned long long)ts);
            return 1;
        }
        s2_ring_pop(&ring);
        got++;
    }
    pthread_join(th, NULL);
    if (got != TOTAL) { fprintf(stderr, "FAIL: got=%u expected=%u\n", got, TOTAL); return 1; }

    /* 3. Ring-full drop & close-wakeup check */
    s2_ring_reset(&ring);
    uint8_t dummy[STRIDE] = { 0 };
    uint32_t pushed = 0, dropped = 0;
    for (uint32_t i = 0; i < SLOTS + 10u; i++) {
        if (s2_ring_push(&ring, dummy, STRIDE, i)) pushed++;
        else dropped++;
    }
    if (pushed != SLOTS || dropped != 10u || s2_ring_depth(&ring) != SLOTS) {
        fprintf(stderr, "FAIL: full check pushed=%u dropped=%u depth=%u\n", pushed, dropped, s2_ring_depth(&ring));
        return 1;
    }

    s2_ring_destroy(&ring);
    free(came);
    free(mem);
    test_close_wakeup_race();
    printf("spsc_ring_test: PASS (400 close-race iters OK,  (chunks=%u, backpressure_yields=%u, full_drops=%u)\n", got, pa.drops, dropped);
    return 0;
}
