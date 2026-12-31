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
static char g_gfsk_mark[300] = { 0 };

int ofdm_gfsk_is_muted(void) {
    return g_gfsk_muted;
}

#if (defined(__ANDROID__) || defined(OFDM_GFSK_TEST)) && TG_CAPS_GFSK

#ifndef OFDM_GFSK_BOOT_ID_FN
static int ofdm_gfsk_boot_id(char *out, size_t n) {
    out[0] = 0;
    FILE *f = fopen("/proc/sys/kernel/random/boot_id", "r");
    if (!f) return 0;
    if (!fgets(out, (int)n, f)) { fclose(f); out[0] = 0; return 0; }
    fclose(f);
    size_t len = strlen(out);
    while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r' || out[len - 1] == ' ')) out[--len] = 0;
    return len > 0;
}
#else
extern int OFDM_GFSK_BOOT_ID_FN(char *out, size_t n);
#define ofdm_gfsk_boot_id OFDM_GFSK_BOOT_ID_FN
#endif

static void gfsk_mark_write(void) {
    if (!g_gfsk_mark[0]) return;
    char bid[64];
    if (!ofdm_gfsk_boot_id(bid, sizeof bid)) snprintf(bid, sizeof bid, "nobootid");
    FILE *f = fopen(g_gfsk_mark, "w");
    if (!f) return;
    fprintf(f, "%s\n", bid);
    fclose(f);
}

static void gfsk_mark_clear(void) {
    if (g_gfsk_mark[0]) unlink(g_gfsk_mark);
}

void ofdm_gfsk_start(const char *mark_path) {
    g_gfsk_mark[0] = 0;
    if (!mark_path || !*mark_path) return;
    snprintf(g_gfsk_mark, sizeof g_gfsk_mark, "%s", mark_path);
    FILE *f = fopen(g_gfsk_mark, "r");
    if (!f) return;
    char saved_bid[64] = { 0 };
    const int ok = fscanf(f, "%63s", saved_bid) == 1;
    fclose(f);
    char cur_bid[64] = { 0 };
    const int have_cur = ofdm_gfsk_boot_id(cur_bid, sizeof cur_bid);
    const int same_boot = !ok || !have_cur || strcmp(saved_bid, "nobootid") == 0 || strcmp(saved_bid, cur_bid) == 0;
    if (!same_boot) {
        fprintf(stderr, "open_ofdm: gfsk: ignoring stale mark from prior boot (saved=%s cur=%s)\n",
                saved_bid, cur_bid);
        gfsk_mark_clear();
        return;
    }
    fprintf(stderr, "open_ofdm: gfsk: recovered dji_gfsk_agent after prior SIGKILL\n");
    ofdm_gfsk_back(1);
}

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
 * "stopped" hold nRF52810 in reset (gpio56=0) with sleep-state FEM (gpio91=1) and sync (gpio83=0).
 * Write GFSK_MUTE_MARK BEFORE stopping the agent so a SIGKILL/OOM mid-mute or mid-run always
 * restores dji_gfsk_agent at the next viewer start even when mute_2g4=0. */
int ofdm_gfsk_quiet(void) {
    const long long up_ms = ofdm_gfsk_uptime_ms();
    if (up_ms < (long long)TG_GFSK_UP_MS) {
        fprintf(stderr, "gfsk: boot uptime %lld ms < %d ms guard; leaving 2.4 GHz module on\n",
                up_ms, (int)TG_GFSK_UP_MS);
        return 1;
    }
    gfsk_mark_write();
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
    else
        gfsk_mark_clear();
}

#else

void ofdm_gfsk_start(const char *mark_path) {
    (void)mark_path;
}

int ofdm_gfsk_quiet(void) {
    return 1;
}

void ofdm_gfsk_back(int force) {
    (void)force;
    g_gfsk_muted = 0;
}

#endif
