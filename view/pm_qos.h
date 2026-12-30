/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Volatile Linux PM QoS CPU DMA latency guard (#keu):
 * Holding /dev/cpu_dma_latency open with int32_t 0 keeps ARM cores in shallow WFI (<1 us wakeup)
 * and blocks deep PSCI cpuidle states (G3 Eagle3T cpu-sleep-0 exit-latency-us = 1200 us).
 * Closing the fd (or process exit/crash) releases the constraint immediately in the kernel. */
#ifndef OFDM_PM_QOS_H
#define OFDM_PM_QOS_H

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define OFDM_PM_QOS_DEFAULT_PATH "/dev/cpu_dma_latency"

typedef struct {
    int     fd;
    int     active;
    int     failed;
    int32_t target_us;
} pm_qos_t;

static inline void pm_qos_init(pm_qos_t *q) {
    if (!q) return;
    q->fd = -1;
    q->active = 0;
    q->failed = 0;
    q->target_us = 0;
}

static inline void pm_qos_close(pm_qos_t *q) {
    if (!q) return;
    if (q->fd >= 0) {
        close(q->fd);
        q->fd = -1;
    }
    q->active = 0;
}

static inline int pm_qos_open_path(pm_qos_t *q, const char *path, int32_t max_latency_us) {
    if (!q || !path || !path[0]) return -1;
    if (q->active && q->fd >= 0 && q->target_us == max_latency_us) return 0;
    pm_qos_close(q);
    const int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        if (!q->failed) {
            fprintf(stderr, "open_ofdm: lat_pmqos: open(%s) failed: %s\n", path, strerror(errno));
            q->failed = 1;
        }
        return -1;
    }
    const ssize_t n = write(fd, &max_latency_us, sizeof max_latency_us);
    if (n != (ssize_t)sizeof max_latency_us) {
        if (!q->failed) {
            fprintf(stderr, "open_ofdm: lat_pmqos: write(%s, %d) failed: %s\n", path, (int)max_latency_us, strerror(errno));
            q->failed = 1;
        }
        close(fd);
        return -1;
    }
    q->fd = fd;
    q->active = 1;
    q->failed = 0;
    q->target_us = max_latency_us;
    fprintf(stderr, "open_ofdm: lat_pmqos: holding %s = %d us (PSCI deep sleep blocked)\n", path, (int)max_latency_us);
    return 0;
}

static inline int pm_qos_set_path(pm_qos_t *q, const char *path, int enable, int32_t max_latency_us) {
    if (!q) return -1;
    if (enable) {
        if (q->active && q->fd >= 0 && q->target_us == max_latency_us) return 0;
        if (q->failed) return -1;
        return pm_qos_open_path(q, path, max_latency_us);
    }
    if (q->active || q->fd >= 0) {
        pm_qos_close(q);
        fprintf(stderr, "open_ofdm: lat_pmqos: released %s\n", path ? path : OFDM_PM_QOS_DEFAULT_PATH);
    }
    q->failed = 0;
    return 0;
}

static inline int pm_qos_set(pm_qos_t *q, int enable) {
    return pm_qos_set_path(q, OFDM_PM_QOS_DEFAULT_PATH, enable, 0);
}

#endif /* OFDM_PM_QOS_H */
