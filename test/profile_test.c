/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* dev.conf profile=normal|racing|long_range: a set of keys as if written before them (a key of its own still wins), applied
 * only with the engine it is made for (docs/SETTINGS.md#profiles).
 * cc -Wall -Wextra -Iview -Igen -o t test/profile_test.c view/settings.c && ./t */
#include <stdio.h>
#include <string.h>
#include "tg_open_ofdm_contract.h"
#include "../view/settings.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

/* the menu's file and dev.conf */
static ofdm_settings_t both(const char *menu, const char *dev) {
    const char *p = "profile_test.conf", *d = "profile_test.dev";
    ofdm_settings_t s;
    FILE *f = fopen(p, "w");
    if (f) { fputs(menu, f); fclose(f); }
    if ((f = fopen(d, "w"))) { fputs(dev, f); fclose(f); }
    ofdm_settings_dev_path = d;
    ofdm_settings_read(p, &s);
    remove(p);
    remove(d);
    return s;
}
/* everything a profile may set, to compare two reads */
static int same(const ofdm_settings_t *a, const ofdm_settings_t *b) {
    return a->direct == b->direct && a->pll_lock == b->pll_lock && a->inline_row == b->inline_row && a->early == b->early &&
           a->match == b->match && a->lat_pin == b->lat_pin && a->lat_irq == b->lat_irq && a->lat_match == b->lat_match &&
           a->lat_prio == b->lat_prio && a->pll_pct == b->pll_pct && a->pll_ahead == b->pll_ahead && a->race_log == b->race_log &&
           a->fly_keep == b->fly_keep && a->soft_reacq == b->soft_reacq && a->hide_odd == b->hide_odd && a->lost == b->lost &&
           a->hold == b->hold && a->race == b->race;
}

int main(void) {
    ofdm_settings_t s, plain;

    /* no profile: nothing changes, profile 0 */
    s = both("engine=DSP ultra\n", "lo_offset=0\n");
    CHECK(s.profile == OFDM_PROFILE_NONE && !s.profile_engine);

    /* racing = what DSP ultra already turns on: the same settings as without the profile */
    plain = both("engine=DSP ultra\n", "");
    s = both("engine=DSP ultra\n", "profile=racing\n");
    CHECK(s.profile == OFDM_PROFILE_RACING && s.profile_engine);
    CHECK(same(&s, &plain));
    CHECK(s.race == 2 && s.direct && s.pll_lock && s.inline_row && s.lat_prio && s.pll_pct == 95 && s.pll_ahead == 150 && !s.race_log);
    CHECK(s.screen_noclean && s.dec_split && s.conceal_fast && s.fw_k2_early);
    CHECK(!s.genlock_fast && !s.vfp_snap && s.vfp_step == 32);
    CHECK(plain.lr_snow == (TG_TUNE_LAYOUT == 2 ? 1 : 0) && !plain.agc_over_v2 && !plain.lr_grey_chroma && !plain.bc_defer);
    CHECK(!plain.screen_noclean && !plain.dec_split && !plain.conceal_fast && !plain.fw_k2_early && !plain.genlock_fast && !plain.vfp_snap);
    /* a key of its own wins over the profile, wherever it is in the file */
    s = both("engine=DSP ultra\n", "pll_ahead=250\nprofile=racing\nrace_log=1\ngenlock_fast=1\nfw_k2_early=0\n");
    CHECK(s.profile_engine && s.pll_ahead == 250 && s.race_log && s.genlock_fast && !s.fw_k2_early);
    s = both("engine=DSP ultra\n", "profile=racing\nlat_prio=0\n");
    CHECK(!s.lat_prio && s.pll_ahead == 250);           /* without lat_prio the margin is 250 again */

    /* normal: DSP race into a second buffer */
    s = both("engine=DSP race\n", "profile=normal\n");
    CHECK(s.profile == OFDM_PROFILE_NORMAL && s.profile_engine);
    CHECK(s.race == 1 && !s.direct && !s.pll_lock && !s.inline_row && s.early && s.match && s.lat_pin && s.lat_irq && !s.lat_prio);
    CHECK(s.panel_rows && s.pll_ahead == 250);
    CHECK(!s.screen_noclean && !s.dec_split && !s.conceal_fast && !s.fw_k2_early && !s.genlock_fast && !s.vfp_snap && s.vfp_step == 32);
    s = both("engine=DSP race\nearly=0\n", "profile=normal\n");
    CHECK(!s.early);                                    /* the menu's early (read before the profile) still wins */
    s = both("engine=DSP race\n", "profile=normal\ndirect=1\n");
    CHECK(s.direct);

    /* long range: the 32-symbol engines, never the search page */
    s = both("engine=DSP (recommended)\n", "profile=long_range\n");
    CHECK(s.profile == OFDM_PROFILE_LONG_RANGE && s.profile_engine);
    CHECK(s.weak_show);
    CHECK(!s.race && !s.direct && !s.early && s.match && s.fly_keep && s.soft_reacq && s.hide_odd && !s.lost && s.hold == -1 && !s.genlock_fast && !s.vfp_snap);
    s = both("engine=DSP 16-bit (test)\n", "profile=long_range\n");
    CHECK(s.profile_engine && s.bits16 && s.fly_keep && s.hold == -1);
    s = both("", "profile=long_range\n");                /* no engine in the menu's file: DSP (recommended) */
    CHECK(s.profile_engine && s.fly_keep);
    s = both("engine=DSP (recommended)\nhold=Last picture 5 s\n", "profile=long_range\n");
    CHECK(s.hold == 5);                                 /* the menu's hold is read after the profile: it wins */

    /* another engine than the profile's: not applied, everything as without it */
    plain = both("engine=DSP ultra\n", "");
    s = both("engine=DSP ultra\n", "profile=long_range\n");
    CHECK(s.profile == OFDM_PROFILE_LONG_RANGE && !s.profile_engine && same(&s, &plain));
    plain = both("engine=DSP (recommended)\n", "");
    s = both("engine=DSP (recommended)\n", "profile=racing\n");
    CHECK(!s.profile_engine && same(&s, &plain) && !s.direct && !s.inline_row);
    s = both("engine=DSP ultra\n", "profile=normal\n");
    CHECK(!s.profile_engine && s.direct);

    /* ultra_16: menu "DSP ultra 16" and profile=ultra_16 (defaults to 0-restart overlapped fw_16_ultra=2 -> ap_ofdm4w4.bin) */
    s = both("engine=DSP ultra 16\n", "");
    CHECK(s.race == 2 && s.bits16 && s.fw_16_ultra == 2 && ofdm_dsp4_bits16(&s));
    CHECK(s.direct && s.pll_lock && s.inline_row && s.screen_noclean && s.dec_split && s.conceal_fast && s.genlock_fast && !s.vfp_snap);
    s = both("engine=DSP ultra\n", "profile=ultra_16\n");
    CHECK(s.profile == OFDM_PROFILE_ULTRA_16 && s.profile_engine && s.race == 2 && s.bits16 && s.fw_16_ultra == 2 && ofdm_dsp4_bits16(&s));
    s = both("engine=DSP ultra 16\n", "fw_16_ultra=1\n");
    CHECK(s.fw_16_ultra == 1 && ofdm_dsp4_bits16(&s));
    CHECK(!strcmp(ofdm_profile_name(OFDM_PROFILE_ULTRA_16), "ultra_16"));
    /* 16-bit A/B tuning switches (defaults off / dem_level=1; explicit dev.conf overrides) */
    CHECK(s.dem_level == 1 && !s.level_fix1 && !s.agc_freeze_lock && !s.agc_target_m4db && s.pll_pull_ppm == 0);
    s = both("engine=DSP ultra 16\n", "dem_level=0\nlevel_fix1=1\nagc_freeze_lock=1\nagc_target_m4db=1\nvfp_snap=1\npll_pull_ppm=1500\n");
    CHECK(!s.dem_level && s.level_fix1 && s.agc_freeze_lock && s.agc_target_m4db && s.vfp_snap && s.pll_pull_ppm == 1500);
    s = both("engine=DSP ultra\n", "profile=racing\npll_pull_ppm=9999\n");
    CHECK(s.pll_pull_ppm == 0 && !s.ultra2);            /* out-of-range (>1800) rejected, ultra2 defaults off */
    s = both("engine=DSP ultra\n", "profile=racing\nultra2=1\n");
    CHECK(s.ultra2 == 1 && s.race == 2 && !s.mute_2g4);
    s = both("engine=DSP ultra\nmute_2g4=1\n", "profile=racing\n");
    CHECK(!s.mute_2g4);                                 /* dev.conf-only key ignored in open_ofdm.conf */
    s = both("engine=DSP ultra\n", "profile=racing\nmute_2g4=1\n");
    CHECK(s.mute_2g4 == 1 && s.vbi_probe == 0);
    s = both("engine=DSP ultra\nvbi_probe=1\n", "profile=racing\n");
    CHECK(s.vbi_probe == 0);                            /* dev.conf-only key ignored in open_ofdm.conf */
    s = both("engine=DSP ultra\n", "profile=racing\nvbi_probe=2\n");
    CHECK(s.vbi_probe == 2);

    /* an unknown name: no profile */
    s = both("engine=DSP ultra\n", "profile=fast\n");
    CHECK(s.profile == OFDM_PROFILE_NONE && !s.profile_engine);

    /* names for the log */
    CHECK(!strcmp(ofdm_profile_name(OFDM_PROFILE_LONG_RANGE), "long_range") && !strcmp(ofdm_profile_name(0), "none"));
    CHECK(strstr(ofdm_profile_engine(OFDM_PROFILE_RACING), "ultra") != NULL);

    /* the menu's modes: an engine and its profile in one choice, the same as the two set by hand */
    static const char *const DEV = "lo_offset=0\nlat_prio=1\npll_ahead=150\nsplit_row=0\nlat_match=1\npll_pct=95\niq_net=1\n";
    s = both("engine=Racing\n", "");
    plain = both("engine=DSP ultra\n", "profile=racing\n");
    CHECK(s.profile == OFDM_PROFILE_RACING && s.profile_engine && s.race == 2 && s.engine == OFDM_ENGINE_DSP4 && same(&s, &plain));
    CHECK(s.fw_k2_early && s.dec_split && !s.genlock_fast && !s.bits16);
    s = both("engine=Normal\n", "");
    plain = both("engine=DSP race\n", "profile=normal\n");
    CHECK(s.profile == OFDM_PROFILE_NORMAL && s.profile_engine && s.race == 1 && s.engine == OFDM_ENGINE_DSP4 && same(&s, &plain));
    s = both("engine=Long range\n", "");
    plain = both("engine=DSP (recommended)\n", "profile=long_range\n");
    CHECK(s.profile == OFDM_PROFILE_LONG_RANGE && s.profile_engine && s.race == 0 && s.engine == OFDM_ENGINE_DSP4 && same(&s, &plain));
    CHECK(!s.lost && s.hold == -1 && s.fly_keep && s.weak_show);
    /* dev.conf tuned for ultra: Racing keeps it, the other two leave out the latency keys and keep the rest */
    s = both("engine=Racing\n", DEV);
    CHECK(s.profile_engine && s.lat_prio && s.pll_ahead == 150 && s.lo_offset == 0);
    s = both("engine=Normal\n", DEV);
    plain = both("engine=DSP race\n", "lo_offset=0\nprofile=normal\n");
    CHECK(s.profile_engine && same(&s, &plain) && !s.lat_prio && s.lo_offset == 0 && s.iq_net == 1);
    s = both("engine=Long range\n", DEV);
    plain = both("engine=DSP (recommended)\n", "lo_offset=0\nprofile=long_range\n");
    CHECK(s.profile_engine && same(&s, &plain) && !s.lat_prio && s.lo_offset == 0);
    /* another key of dev.conf still wins; dev.conf's own profile does not; its own engine= wins over the menu, as before */
    s = both("engine=Racing\n", "genlock_fast=1\nprofile=long_range\n");
    CHECK(s.profile == OFDM_PROFILE_RACING && s.genlock_fast && s.race == 2);
    s = both("engine=Racing\n", "engine=DSP race\n");
    CHECK(s.profile == OFDM_PROFILE_NONE && s.race == 1);
    /* the engines as they were */
    s = both("engine=DSP ultra\n", DEV);
    CHECK(s.profile == OFDM_PROFILE_NONE && s.race == 2 && !s.fw_k2_early);

    printf(fails ? "profile: %d failed\n" : "profile: ok\n", fails);
    return fails != 0;
}
