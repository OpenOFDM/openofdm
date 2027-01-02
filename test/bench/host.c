/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Host fixture for tools/test/test_adb_integration.py. Use the actual config
 * reader and bench probes, with a deterministic clock, display and RF input. */
#include <assert.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include "settings.h"
#include "ofdm_mode.h"
#include "ofdm_channels.h"

static uint64_t wall = 1000000;
static int child;
static int fake_time(clockid_t clock, struct timespec *t) {
    uint64_t us = clock == CLOCK_MONOTONIC ? wall : wall / 10;
    t->tv_sec = us / 1000000;
    t->tv_nsec = us % 1000000 * 1000;
    return 0;
}
static int fake_usage(int who, struct rusage *u) {
    assert(who == RUSAGE_CHILDREN);
    memset(u, 0, sizeof *u);
    u->ru_utime.tv_usec = child;
    return 0;
}
#define clock_gettime fake_time
#define getrusage fake_usage
#define OPEN_OFDM_KIT_H
typedef void tg_ui;
enum { TG_UI_NONE, TG_UI_UP, TG_UI_DOWN, TG_UI_LEFT, TG_UI_RIGHT, TG_UI_OK, TG_UI_BACK, TG_UI_EXIT };
static int kit_key(tg_ui *ui, int ms) { (void)ui; wall += ms * 1000; return TG_UI_NONE; }
static void kit_used(void) {}
static int tg_ui_present(tg_ui *ui) { (void)ui; wall += 8000; return 0; }
static void tg_ui_key_sound(tg_ui *ui, int k) { (void)ui; (void)k; wall += 1000; }
#include "menu.c"

#define ofdm_analog_state(dir) 0
static volatile int g_stop;
#include "video.h"

static void menu(int settings) {
    bench_menu_start(settings);
    int selection = settings ? 0 : -1;
    bench_present(NULL, 0, selection);
    for (int i = 0; i < 48; i++) {
        const int key = bench_key(NULL, settings ? 2000 : 500);
        if (key == TG_UI_EXIT) return;
        if (key == TG_UI_NONE) continue;
        if (settings) {
            assert(key == TG_UI_LEFT || key == TG_UI_RIGHT);
            selection += key == TG_UI_RIGHT ? 1 : -1;
        } else if (key == TG_UI_OK) {
            assert(selection == 0);
            bench_present(NULL, 1, selection);
            wall += 1000000;
            child = 400000;
            printf("BENCH scan count=%d hits=1 best=R5 sole=1\n", OFDM_NUM_CH);
            FILE *f = fopen("scan-results.txt", "w");
            assert(f);
            for (int j = 0; j < OFDM_NUM_CH; j++)
                fprintf(f, "%s %d -50 0.01 0.80 %d 2.0\n", OFDM_CH[j].label, OFDM_CH[j].freq_mhz,
                        OFDM_CH[j].freq_mhz == 5806 ? 2 : 0);
            fclose(f);
        } else if (key == TG_UI_BACK) selection = 1;
        else selection += key == TG_UI_UP ? -1 : 1;
        bench_present(NULL, 0, selection);
    }
    abort();
}

static void video(void) {
    bench_begin();
    ofdm_settings_t set;
    ofdm_settings_read(getenv("TG_CONFIG_FILE"), &set);
    assert(set.read && !ofdm_race_quiet(&set) && !set.iq_live && !set.cells);
    int dsp = ofdm_engine_pick(-1, 0, &set) == OFDM_ENGINE_DSP4;
    if (dsp) {
        puts("open_ofdm: N3 DSP engine: weights follow");
        puts("s2_radio: AMT Lite tuned 5806 MHz (lo=5805908 kHz, nco_step=0x00000000, 27.0 MS/s, 4-ant mask=0xf, gain=12 dB, nco=1)");
        if (ofdm_dsp4_bits16(&set)) puts("open_ofdm: N3 DSP engine: 16-bit samples of all 4 antennas");
        if (set.race == 1) puts("open_ofdm: N3 DSP engine: DSP race, 8 symbols at a time");
        if (set.race == 2) puts("open_ofdm: N3 DSP engine: DSP ultra, 4 symbols at a time");
    }
    const ofdm_mode_t *m = &OFDM_MODE_720P60;
    const int wide = ofdm_mode_wide(m, bench.force43 ? 0xaa : 0x55);
    int width = set.aspect == 1 ? m->w : set.aspect == 2 && !wide ? 1440 : 1920;
    int height = set.aspect == 1 ? m->h : 1080;
    wall += 750000;
    for (unsigned i = 0; i < bench.seconds * 50; i++) {
        bench_picture(m->w, m->h, width, height, set.aspect);
        wall += 20000;
    }
    bench_timeout(SIGALRM);
    bench_end();
    assert(g_stop);
    assert(chdir(getenv("TG_RUN_DIR")) == 0);
    FILE *f = fopen("open_ofdm.log", "w");
    assert(f);
    if (dsp) {
        fputs("open_ofdm (s2): level rms/gain A0 45/+39 A1 49/+38 A2 50/+37 A3 38/-1, snr 5 6 7 8, shown -72 dBm, avg -72 -71 -70 -69\n"
              "open_ofdm (s2): 5806MHz engine=dsp ants=4 rt=99.7% rdrop=1 lost=2 skips=0 resets=0 locked=1 mode=720p60 frames=100 "
              "shown=98 rep=0 evm=-20.7dB drop=3(+2) level=45 pwr=-14.3dB ng=0.1% pics=0/1 kept=0(0) gaps=0(0) twice=0 ph=0/0\n", f);
    } else {
        fputs("open_ofdm: tuned 5806 MHz (wide, 27.00 MS/s IQ, nco=1, sw shift +0 kHz, gain 12 dB, quad antenna 3)\n"
              "open_ofdm: 5806MHz ant=3 ovr=1 rlost=2 qdrop=1 g=-6dB pk=368 locked=1 cp=0.57 pil=0.70 mode=720p60 "
              "frames=104 shown=100 rep=0 evm=-19.7dB cf=-2kHz drop=2 apwr=2741,26093,26100,245920 rx=v4\n", f);
    }
    fclose(f);
}

int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "-f")) video();
    else {
        assert(chdir(getenv("TG_DATA_DIR")) == 0);
        menu(argc > 1 && !strcmp(argv[1], "--settings"));
    }
    return 0;
}
