// SPDX-License-Identifier: AGPL-3.0-or-later
#include "gfsk.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if defined(__has_include)
#if __has_include("tg_open_ofdm_contract.h")
#include "tg_open_ofdm_contract.h"
#elif __has_include("../gen/tg_open_ofdm_contract.h")
#include "../gen/tg_open_ofdm_contract.h"
#endif
#endif

#if defined(__ANDROID__) && !defined(OFDM_GFSK_TEST)
#include <sys/system_properties.h>
#endif

#ifndef TG_CAPS_GFSK
#define TG_CAPS_GFSK 0
#endif

#define GFSK_AGENT     "dji.gfsk_agent_service"      /* 1 / 0: init starts / stops it */
#define GFSK_AGENT_SVC "init.svc.dji_gfsk_agent"
#define GFSK_AGENT_MS  500                           /* init stops it within ~100 ms */

static int g_gfsk_muted = 0;
static int g_gfsk_atexit_armed = 0;

int ofdm_gfsk_is_muted(void) {
    return g_gfsk_muted;
}

#if (defined(__ANDROID__) || defined(OFDM_GFSK_TEST)) && TG_CAPS_GFSK

#ifndef OFDM_GFSK_UPTIME_MS_FN
static long long ofdm_gfsk_uptime_ms(void) {
    struct timespec ts;
#ifdef CLOCK_BOOTTIME
    if (clock_gettime(CLOCK_BOOTTIME, &ts) == 0)
        return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
#endif
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
    return 0LL;
}
#else
extern long long OFDM_GFSK_UPTIME_MS_FN(void);
#define ofdm_gfsk_uptime_ms OFDM_GFSK_UPTIME_MS_FN
#endif

static int gfsk_pin(const char *path, const char *v) {
    const int fd = open(path, O_WRONLY | O_CLOEXEC);
    const int ok = fd >= 0 && write(fd, v, 1) == 1;
    if (!ok) fprintf(stderr, "gfsk: %s: %s\n", path, strerror(errno));
    if (fd >= 0) close(fd);
    return ok ? 0 : -1;
}

static int gfsk_agent_gone(void) {
    char v[PROP_VALUE_MAX];
    for (int t = 0;; t += 20) {
        if (__system_property_get(GFSK_AGENT_SVC, v) > 0 && strcmp(v, "stopped") == 0) return 1;
        if (t >= GFSK_AGENT_MS) return 0;
        usleep(20000);
    }
}

static void gfsk_atexit(void) {
    ofdm_gfsk_back(0);
}

/* Stop agent first (while alive it resets a chip that stops answering); only once init reports
 * "stopped" hold nRF52810 in reset (gpio56=0) with sleep-state FEM (gpio91=1) and sync (gpio83=0). */
int ofdm_gfsk_quiet(void) {
    const long long up_ms = ofdm_gfsk_uptime_ms();
    if (up_ms < (long long)TG_GFSK_UP_MS) {
        fprintf(stderr, "gfsk: boot uptime %lld ms < %d ms guard; leaving 2.4 GHz module on\n",
                up_ms, (int)TG_GFSK_UP_MS);
        return 1;
    }
    if (__system_property_set(GFSK_AGENT, "0") == 0 && gfsk_agent_gone() &&
        gfsk_pin(TG_GFSK_RESET, "0") == 0 &&
        gfsk_pin(TG_GFSK_AMPLIFIER, "1") == 0 &&
        gfsk_pin(TG_GFSK_SYNC, "0") == 0) {
        g_gfsk_muted = 1;
        if (!g_gfsk_atexit_armed) {
            g_gfsk_atexit_armed = 1;
            atexit(gfsk_atexit);
        }
        return 0;
    }
    ofdm_gfsk_back(1);
    return -1;
}

void ofdm_gfsk_back(int force) {
    if (!force && !g_gfsk_muted) return;
    g_gfsk_muted = 0;
    if (__system_property_set(GFSK_AGENT, "1") != 0)
        fprintf(stderr, "gfsk: its agent cannot be started\n");
}

#else

int ofdm_gfsk_quiet(void) {
    return 1;
}

void ofdm_gfsk_back(int force) {
    (void)force;
    g_gfsk_muted = 0;
}

#endif
