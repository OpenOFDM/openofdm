// SPDX-License-Identifier: AGPL-3.0-or-later
/* Host unit test for view/gfsk.c (Ticket #4no / F-004, F-013):
 * Mocked Android init properties, sysfs GPIO pins, and boot-uptime guard. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define OFDM_GFSK_TEST 1
#define OFDM_GFSK_UPTIME_MS_FN mock_uptime_ms
#define OFDM_GFSK_BOOT_ID_FN mock_boot_id
#define PROP_VALUE_MAX 92

static char g_reset[160], g_amp[160], g_sync[160], g_mark[160];
static char g_boot_id[64] = "boot-aaa-1111";
static long long g_uptime_ms = 120000LL;

#include "../gen/tg_open_ofdm_contract.h"
#undef TG_CAPS_GFSK
#define TG_CAPS_GFSK 1
#undef TG_GFSK_RESET
#undef TG_GFSK_AMPLIFIER
#undef TG_GFSK_SYNC
#define TG_GFSK_RESET g_reset
#define TG_GFSK_AMPLIFIER g_amp
#define TG_GFSK_SYNC g_sync

long long mock_uptime_ms(void) { return g_uptime_ms; }
int mock_boot_id(char *out, size_t n) { snprintf(out, n, "%s", g_boot_id); return g_boot_id[0] != 0; }
int __system_property_set(const char *name, const char *value);
int __system_property_get(const char *name, char *value);

#include "../view/gfsk.c"

static int fails, g_running, g_stubborn, g_early;
static int g_takes, g_dying, g_start_calls;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __func__, __LINE__, #c); fails++; } } while (0)

static void set_pin(const char *p, const char *v) { FILE *f = fopen(p, "w"); if (f) { fputs(v, f); fclose(f); } }
static char at(const char *p) { FILE *f = fopen(p, "r"); int c = f ? fgetc(f) : '?'; if (f) fclose(f); return (char)c; }
static int working(void) { return at(g_reset) == '1' && at(g_amp) == '0' && at(g_sync) == '1'; }

int __system_property_set(const char *name, const char *value) {
    if (strcmp(name, "dji.gfsk_agent_service") != 0) return -1;
    if (strcmp(value, "1") == 0) {
        g_start_calls++;
        if (!g_running) { set_pin(g_reset, "1"); set_pin(g_amp, "0"); set_pin(g_sync, "1"); }
        g_running = 1;
    } else if (!g_stubborn && !(g_dying = g_takes)) {
        g_running = 0;
    }
    return 0;
}

int __system_property_get(const char *name, char *value) {
    if (strcmp(name, "init.svc.dji_gfsk_agent") != 0) return 0;
    if (g_running && !working()) g_early = 1;
    strcpy(value, !g_running ? "stopped" : g_dying ? "stopping" : "running");
    if (g_dying && --g_dying == 0) g_running = 0;
    return (int)strlen(value);
}

static void fresh(void) {
    g_stubborn = g_early = g_running = g_takes = g_dying = g_start_calls = 0;
    g_gfsk_muted = 0;
    g_uptime_ms = 120000LL;
    snprintf(g_boot_id, sizeof g_boot_id, "boot-aaa-1111");
    unlink(g_mark);
    ofdm_gfsk_start(g_mark);
    __system_property_set("dji.gfsk_agent_service", "1");
    g_start_calls = 0;
}

static void skips_during_boot_guard(void) {
    fresh();
    g_uptime_ms = 15000LL;
    CHECK(ofdm_gfsk_quiet() == 1);
    CHECK(g_running && working() && !ofdm_gfsk_is_muted());
    ofdm_gfsk_back(0);
    CHECK(g_start_calls == 0);
}

static void silent_once_agent_stopped(void) {
    fresh();
    CHECK(ofdm_gfsk_quiet() == 0);
    CHECK(!g_running && !g_early && ofdm_gfsk_is_muted());
    CHECK(at(g_reset) == '0' && at(g_amp) == '1' && at(g_sync) == '0');
    /* Idempotent if already stopped */
    CHECK(ofdm_gfsk_quiet() == 0 && at(g_reset) == '0');
}

static void waits_for_stopping_agent(void) {
    fresh();
    g_takes = 5;
    CHECK(ofdm_gfsk_quiet() == 0);
    CHECK(!g_running && !g_early && at(g_reset) == '0' && ofdm_gfsk_is_muted());
}

static void restores_cleanly_and_idempotently(void) {
    fresh();
    CHECK(ofdm_gfsk_quiet() == 0);
    ofdm_gfsk_back(0);
    CHECK(g_running && working() && !ofdm_gfsk_is_muted() && g_start_calls == 1);
    /* Second non-forced restore is a no-op */
    ofdm_gfsk_back(0);
    CHECK(g_start_calls == 1);
    /* Forced restore (`open_ofdm_view stock`) always kicks agent */
    ofdm_gfsk_back(1);
    CHECK(g_start_calls == 2 && g_running && working());
}

static void rolls_back_if_agent_stubborn(void) {
    fresh();
    g_stubborn = 1;
    CHECK(ofdm_gfsk_quiet() < 0);
    CHECK(g_running && working() && !g_early && !ofdm_gfsk_is_muted());
}

static void rolls_back_if_pin_missing(void) {
    fresh();
    char was[160];
    strcpy(was, g_amp);
    strcpy(g_amp, "/nonexistent/gpio91/value");
    CHECK(ofdm_gfsk_quiet() < 0);
    strcpy(g_amp, was);
    CHECK(g_running && at(g_reset) == '1' && !ofdm_gfsk_is_muted());
    CHECK(access(g_mark, F_OK) != 0);
}

static void recovers_after_sigkill_even_when_mute_disabled(void) {
    fresh();
    CHECK(ofdm_gfsk_quiet() == 0);
    CHECK(access(g_mark, F_OK) == 0);
    CHECK(!g_running && ofdm_gfsk_is_muted());

    /* Simulate SIGKILL: process dies without running atexit/ofdm_gfsk_back */
    g_gfsk_muted = 0;
    g_start_calls = 0;

    /* Next viewer starts with mute_2g4=0 (only calls ofdm_gfsk_start, never quiet) */
    ofdm_gfsk_start(g_mark);
    CHECK(g_running && working() && g_start_calls == 1);
    CHECK(access(g_mark, F_OK) != 0);
}

static void ignores_stale_mark_from_prior_boot(void) {
    fresh();
    CHECK(ofdm_gfsk_quiet() == 0);
    CHECK(access(g_mark, F_OK) == 0);

    /* Simulate reboot: kernel already started agent, new boot_id */
    g_gfsk_muted = 0;
    g_running = 1;
    set_pin(g_reset, "1"); set_pin(g_amp, "0"); set_pin(g_sync, "1");
    g_start_calls = 0;
    snprintf(g_boot_id, sizeof g_boot_id, "boot-bbb-2222");

    ofdm_gfsk_start(g_mark);
    CHECK(g_start_calls == 0);
    CHECK(access(g_mark, F_OK) != 0);
}

int main(void) {
    char dir[] = "/tmp/ofdm-gfsk-XXXXXX", cmd[256];
    if (!mkdtemp(dir)) return 1;
    snprintf(g_reset, sizeof g_reset, "%s/reset", dir);
    snprintf(g_amp, sizeof g_amp, "%s/amp", dir);
    snprintf(g_sync, sizeof g_sync, "%s/sync", dir);
    snprintf(g_mark, sizeof g_mark, "%s/gfsk-muted", dir);

    skips_during_boot_guard();
    silent_once_agent_stopped();
    waits_for_stopping_agent();
    restores_cleanly_and_idempotently();
    rolls_back_if_agent_stubborn();
    rolls_back_if_pin_missing();
    recovers_after_sigkill_even_when_mute_disabled();
    ignores_stale_mark_from_prior_boot();

    /* Prevent atexit from calling mock after temp dir removal */
    g_gfsk_muted = 0;
    snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
    if (system(cmd) != 0) fails++;
    printf("gfsk_test: %s (fails=%d)\n", fails ? "FAILED" : "PASS", fails);
    return fails != 0;
}
