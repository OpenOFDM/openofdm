/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Lock-free Single-Producer Single-Consumer (SPSC) ring buffer with Linux futex wakeup (#74.4).
 * Zero mutexes, zero syscalls on non-empty fast path, and relative-timeout FUTEX_WAIT_PRIVATE
 * (no clock_gettime(CLOCK_REALTIME) syscall) when empty. Built for 6,400-12,800 USB chunks/s. */
#ifndef OFDM_S2_RING_H
#define OFDM_S2_RING_H

#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#if defined(__linux__)
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#define S2_RING_USE_FUTEX 1
#else
#include <pthread.h>
#define S2_RING_USE_FUTEX 0
#endif

typedef struct {
    uint8_t  *buf;
    uint64_t *came;
    uint32_t  mask;     /* slots - 1 (slots must be power of two) */
    uint32_t  stride;   /* bytes per slot */

    uint32_t  head     __attribute__((aligned(64))); /* producer-owned */
    uint32_t  wake_seq;                              /* producer-owned: incremented by push() & close() (#122) */
    uint32_t  closed;                                /* written once on close() */
    uint32_t  tail     __attribute__((aligned(64))); /* consumer-owned */
    uint32_t  waiters  __attribute__((aligned(64))); /* consumer-owned: isolated from producer writes */
#if !S2_RING_USE_FUTEX
    pthread_mutex_t mu;
    pthread_cond_t  cv;
#endif
} s2_ring_t;

static inline void s2_ring_init(s2_ring_t *r, uint8_t *buf, uint64_t *came, uint32_t slots, uint32_t stride) {
    memset(r, 0, sizeof *r);
    r->buf    = buf;
    r->came   = came;
    r->mask   = slots - 1u;
    r->stride = stride;
#if !S2_RING_USE_FUTEX
    pthread_mutex_init(&r->mu, NULL);
    pthread_cond_init(&r->cv, NULL);
#endif
}

static inline void s2_ring_reset(s2_ring_t *r) {
    __atomic_store_n(&r->head, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&r->tail, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&r->waiters, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&r->closed, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&r->wake_seq, 0u, __ATOMIC_RELEASE);
}

static inline void s2_ring_destroy(s2_ring_t *r) {
#if !S2_RING_USE_FUTEX
    pthread_mutex_destroy(&r->mu);
    pthread_cond_destroy(&r->cv);
#else
    (void)r;
#endif
}

static inline void s2_ring_wake_all(s2_ring_t *r) {
#if S2_RING_USE_FUTEX
    (void)syscall(SYS_futex, &r->wake_seq, FUTEX_WAKE_PRIVATE, INT_MAX, NULL, NULL, 0);
#else
    pthread_mutex_lock(&r->mu);
    pthread_cond_broadcast(&r->cv);
    pthread_mutex_unlock(&r->mu);
#endif
}

/* Producer: copy len bytes into next free slot and publish. Returns 1 on success, 0 if full. */
static inline int s2_ring_push(s2_ring_t *r, const void *data, size_t len, uint64_t came_us) {
    const uint32_t h = __atomic_load_n(&r->head, __ATOMIC_RELAXED);
    const uint32_t t = __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
    if ((uint32_t)(h - t) > r->mask) return 0;
    const uint32_t slot = h & r->mask;
    memcpy(r->buf + (size_t)slot * r->stride, data, len);
    if (r->came) r->came[slot] = came_us;
    __atomic_store_n(&r->head, h + 1u, __ATOMIC_RELEASE);
    __atomic_fetch_add(&r->wake_seq, 1u, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__atomic_load_n(&r->waiters, __ATOMIC_RELAXED)) {
#if S2_RING_USE_FUTEX
        (void)syscall(SYS_futex, &r->wake_seq, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
#else
        pthread_mutex_lock(&r->mu);
        pthread_cond_signal(&r->cv);
        pthread_mutex_unlock(&r->mu);
#endif
    }
    return 1;
}

/* Producer: mark stream closed/failed and wake any sleeping consumer. */
static inline void s2_ring_close(s2_ring_t *r) {
    __atomic_store_n(&r->closed, 1u, __ATOMIC_RELEASE);
    __atomic_fetch_add(&r->wake_seq, 1u, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__atomic_load_n(&r->waiters, __ATOMIC_RELAXED)) s2_ring_wake_all(r);
}

/* Consumer: peek oldest unread slot, waiting up to timeout_ms if empty and not closed. */
static inline const uint8_t *s2_ring_peek(s2_ring_t *r, int timeout_ms, uint64_t *came_out) {
    const uint32_t t = __atomic_load_n(&r->tail, __ATOMIC_RELAXED);
    uint32_t h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
    if (h == t && timeout_ms > 0 && !__atomic_load_n(&r->closed, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&r->waiters, 1u, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
#if S2_RING_USE_FUTEX
        int rem_ms = timeout_ms;
        uint64_t dl_ms = 0u;
        for (;;) {
            const uint32_t seq = __atomic_load_n(&r->wake_seq, __ATOMIC_ACQUIRE);
            h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
            if (h != t || __atomic_load_n(&r->closed, __ATOMIC_ACQUIRE)) break;
            struct timespec ts = {
                .tv_sec  = rem_ms / 1000,
                .tv_nsec = (long)(rem_ms % 1000) * 1000000L,
            };
            long rc = syscall(SYS_futex, &r->wake_seq, FUTEX_WAIT_PRIVATE, seq, &ts, NULL, 0);
            if (rc < 0 && errno == ETIMEDOUT) break;
            h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
            if (h != t || __atomic_load_n(&r->closed, __ATOMIC_ACQUIRE)) break;
            /* Spurious wake (delayed FUTEX_WAKE from previous slot or EINTR): check remaining deadline */
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            const uint64_t now_ms = (uint64_t)now.tv_sec * 1000u + (uint64_t)(now.tv_nsec / 1000000L);
            if (!dl_ms) dl_ms = now_ms + (uint64_t)timeout_ms;
            if (now_ms >= dl_ms) break;
            rem_ms = (int)(dl_ms - now_ms);
        }
#else
        h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
        if (h == t && !__atomic_load_n(&r->closed, __ATOMIC_ACQUIRE)) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec  += timeout_ms / 1000;
            ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_mutex_lock(&r->mu);
            while (__atomic_load_n(&r->head, __ATOMIC_ACQUIRE) == t && !__atomic_load_n(&r->closed, __ATOMIC_ACQUIRE)) {
                if (pthread_cond_timedwait(&r->cv, &r->mu, &ts) == ETIMEDOUT) break;
            }
            pthread_mutex_unlock(&r->mu);
        }
#endif
        __atomic_store_n(&r->waiters, 0u, __ATOMIC_RELAXED);
        h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
    }
    if (h == t) return NULL;
    const uint32_t slot = t & r->mask;
    if (came_out && r->came) *came_out = r->came[slot];
    return r->buf + (size_t)slot * r->stride;
}

/* Consumer: release the peeked slot. */
static inline void s2_ring_pop(s2_ring_t *r) {
    const uint32_t t = __atomic_load_n(&r->tail, __ATOMIC_RELAXED);
    const uint32_t h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
    if (t != h) __atomic_store_n(&r->tail, t + 1u, __ATOMIC_RELEASE);
}

static inline uint32_t s2_ring_depth(const s2_ring_t *r) {
    return __atomic_load_n(&r->head, __ATOMIC_ACQUIRE) - __atomic_load_n(&r->tail, __ATOMIC_RELAXED);
}

#endif /* OFDM_S2_RING_H */
