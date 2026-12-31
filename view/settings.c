// SPDX-License-Identifier: AGPL-3.0-or-later
#include "settings.h"
#include "osd_fonts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_include)
#if __has_include("tg_contract.h")
#include "tg_contract.h"
#endif
#if __has_include("tg_open_ofdm_contract.h")
#include "tg_open_ofdm_contract.h"          /* TG_TUNE_LAYOUT */
#endif
#endif
#include "dev_conf.h"
#include "hold.h"
#include "rec_mode.h"

const char *ofdm_settings_dev_path = OFDM_DEV_PATH;
#if defined(TG_PATH_DATA)
const char *ofdm_settings_look_path = TG_PATH_DATA "/open_ofdm/" LOOK_FILE;
const char *ofdm_settings_sparkle_path = TG_PATH_DATA "/open_ofdm/" OFDM_SPARKLE_FILE;
#else
const char *ofdm_settings_look_path = "open_ofdm/" LOOK_FILE;
const char *ofdm_settings_sparkle_path = "open_ofdm/" OFDM_SPARKLE_FILE;
#endif

static int on_flag(const char *v, int dflt) {
    return v[0] == '1' ? 1 : v[0] == '0' ? 0 : dflt;
}

static int choice(const char *v, const char *const *labels, int dflt) {
    for (int i = 0; labels[i]; i++) {
        if (!strcmp(v, labels[i])) return i;
    }
    return dflt;
}

static const char *const HUD_SIDE[] = { "Off", "Left", "Right", "Center", NULL };
static const char *const HUD_VPOS[] = { "Bottom", "Middle", "Top", NULL };
static const char *const HUD_SIZE[] = { "Small", "Medium", "Large", "Extra large", NULL };
/* dev.conf's engines, by OFDM_ENGINE_*; the menu has "DSP (recommended)", "DSP 16-bit (test)" and "E3T" */
static const char *const ENGINE[] = { "E3T", "DSP", "DSP 4 antennas", "DSP 4 antennas (upstream)", NULL };
#define ENGINE_MENU_DSP "DSP (recommended)"
#define ENGINE_MENU_16  "DSP 16-bit (test)"
#define ENGINE_MENU_RACE    "DSP race"     /* DSP 4 antennas, race: 8-symbol chunks, panel_90, panel_rows (G3, test) */
#define ENGINE_MENU_ULTRA   "DSP ultra"    /* race and 4-symbol chunks, direct, pll_lock, inline_row */
/* the menu's three modes: an engine and its profile in one choice (mode_apply) */
#define MODE_RACING     "Racing"
#define MODE_NORMAL     "Normal"
#define MODE_LONG_RANGE "Long range"
#define ENGINE_MENU_ULTRA16 "DSP ultra 16" /* 16-bit Door 2 4-symbol Ultra (ap_ofdm4wu.bin + full Ultra/Genlock 1+4 stack) */
static const char *const RX[] = { "Flown", "v3", "v4", NULL };
static const char *const OSD_FONT[] = { OSD_FONT_LABELS, NULL };
static const char *const WARNINGS[] = { "Off", "Signal and battery", "Recording too", NULL };
static const char *const C2D[] = { "Off", "4 strips", "9 strips", "15 strips", NULL };
static const int C2D_STRIPS[] = { 0, 4, 9, 15 };
static const char *const ASPECT[] = { "16:9 Fullscreen", "Native (1:1)", "Camera aspect ratio", NULL };
static const char *const WEIGHTS[] = { "Off", "On", "Faster", "On + corrected", "Faster + corrected", "Steadier", "Steadier + corrected",
                                        "Steadier (short)", "Steadier (short) + corrected", NULL };
/* "On signal loss" (hold.h): seconds the last picture stays, -1 always */
static const char *const HOLD[] = { "Search page at once", "Last picture 5 s", "Last picture 8 s", "Last picture 15 s",
                                    "Last picture 30 s", "Last picture always", NULL };
static const int HOLD_S[] = { 0, 5, 8, 15, 30, -1 };
static const char *const SIDE_ANT[] = { "Fold-out", "Left forehead", "Right forehead", "Forehead", "As before", NULL };
static const char *const VIDEO_MODE[] = { "Auto", "720p60", "1080p30", "540p90", "540p90 crop", "540p60", NULL };
static const char *const BROKEN[] = { "Show", "Soften", "Hide", "Soften + hide", "Hide rows", "Hide (cells)", NULL };
static const char *const IQ_FORMAT[] = {
    "Wide 27 MS/s (IQ66 4-Ant MRC)",
    "Wide 27 MS/s (IQ66 Single Ant)",
    "Narrow 20.48 MS/s (IQ44)",
    "Wide 30.72 MS/s (IQ44)",
    "4-Ant 15.36 MS/s (IQ8x4 Snap)",
    NULL
};

#define CONF_MAX 8192
static int read_text(const char *path, char *buf, size_t n) {
    buf[0] = 0;
    if (!path || !*path) return 0;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    const size_t got = fread(buf, 1, n - 1, f);
    buf[got] = 0;
    fclose(f);
    return 1;
}

/* dev.conf first, then the menu's file for a key it may have */
typedef struct { const char *cfg, *dev; } conf_t;
static int get(const conf_t *c, const char *key, char *out, size_t n) {
    if (c->dev && ofdm_conf_value(c->dev, key, out, n)) return 1;
    return !ofdm_dev_key(key) && c->cfg && ofdm_conf_value(c->cfg, key, out, n);
}

/* A mode of the menu's Engine: `out` is dev.conf as if it had the mode's engine and profile in front. Its own engine and profile
 * lines are left out, and for Normal and Long range the latency keys too, which are tuned for ultra (every other key of dev.conf
 * still wins, as with profile=). 1: `eng` is a mode; 0: it is not, out is not used */
static int mode_apply(const char *eng, const char *dev, char *out, size_t n) {
    static const char *const ALWAYS[] = { "engine", "profile", NULL };
    static const char *const ULTRAS[] = { "lat_prio", "lat_match", "pll_ahead", "pll_pct", "split_row", NULL };
    const int racing = !strcmp(eng, MODE_RACING), normal = !strcmp(eng, MODE_NORMAL);
    if (!racing && !normal && strcmp(eng, MODE_LONG_RANGE)) return 0;
    size_t at = (size_t)snprintf(out, n, "engine=%s\nprofile=%s\n", racing ? ENGINE_MENU_ULTRA : normal ? ENGINE_MENU_RACE : ENGINE_MENU_DSP,
                                 racing ? "racing" : normal ? "normal" : "long_range");
    for (const char *l = dev; l && *l;) {
        const char *end = strchr(l, '\n');
        const size_t len = end ? (size_t)(end - l) + 1 : strlen(l), key = strcspn(l, "=\n");
        int drop = 0;
        for (int i = 0; ALWAYS[i]; i++) drop |= strlen(ALWAYS[i]) == key && !strncmp(l, ALWAYS[i], key);
        for (int i = 0; !racing && ULTRAS[i]; i++) drop |= strlen(ULTRAS[i]) == key && !strncmp(l, ULTRAS[i], key);
        if (!drop) {
            if (at + len >= n) break;
            memcpy(out + at, l, len);
            at += len;
        }
        l += len;
    }
    out[at] = 0;
    return 1;
}

/* Profiles (docs/SETTINGS.md#profiles). Racing: today's DSP ultra set (the engine turns it on; pll_ahead 150 follows from
 * lat_prio below). Normal: DSP race's 8-symbol chunks into a second buffer (no torn pictures), the slow panel follow. Long range:
 * the 32-symbol engines, the picture kept through a weak signal, never the search page. */
static void profile_apply(ofdm_settings_t *s) {
    switch (s->profile) {
    case OFDM_PROFILE_RACING:
        s->direct = s->pll_lock = s->inline_row = 1;
        s->lat_pin = s->lat_irq = s->lat_match = s->lat_prio = 1;
        s->screen_noclean = s->dec_split = s->conceal_fast = 1;
        s->fw_k2_early = 1;
        s->genlock_fast = 0;    /* #239 / b1339f4: default off until genlock_fast + pll_pull_ppm=1500 passes live */
        s->vfp_snap = 0;
        s->vfp_step = 32;
        s->pll_pct = 95;
        s->race_log = 0;
        break;
    case OFDM_PROFILE_NORMAL:
        s->direct = s->pll_lock = s->inline_row = 0;
        s->early = s->match = 1;
        s->lat_pin = s->lat_irq = 1;
        s->lat_match = s->lat_prio = 0;
        s->genlock_fast = 0;    /* #239 / 2597b2a: default off until genlock_fast + pll_pull_ppm=1500 passes live */
        s->vfp_snap = 0;
        s->vfp_step = 32;
        break;
    case OFDM_PROFILE_LONG_RANGE:
        s->direct = s->pll_lock = s->inline_row = 0;
        s->early = 0;
        s->match = 1;
        s->lat_pin = s->lat_irq = 1;
        s->fly_keep = s->soft_reacq = s->hide_odd = 1;
        s->genlock_fast = 0;    /* #239 / 2597b2a: default off until genlock_fast + pll_pull_ppm=1500 passes live */
        s->vfp_snap = 0;
        s->vfp_step = 32;
        s->lost = 0;
        s->hold = -1;
        s->weak_show = 1;
        break;
    case OFDM_PROFILE_ULTRA_16:
        s->direct = s->pll_lock = s->inline_row = 1;
        s->lat_pin = s->lat_irq = s->lat_match = s->lat_prio = 1;
        s->screen_noclean = s->dec_split = s->conceal_fast = 1;
        s->bits16 = 1;
        s->fw_16_ultra = 2; /* 0-restart overlapped 4-sym ap_ofdm4w4.bin (override fw_16_ultra=1 for early-send 4wu) */
        s->genlock_fast = 1;
        s->vfp_snap = 0;
        s->vfp_step = 32;
        s->pll_pct = 95;
        s->race_log = 0;
        break;
    default:
        break;
    }
}

const char *ofdm_profile_name(int p) {
    return p == OFDM_PROFILE_NORMAL ? "normal" : p == OFDM_PROFILE_RACING ? "racing"
         : p == OFDM_PROFILE_LONG_RANGE ? "long_range" : p == OFDM_PROFILE_ULTRA_16 ? "ultra_16" : "none";
}
const char *ofdm_profile_engine(int p) {
    return p == OFDM_PROFILE_NORMAL ? ENGINE_MENU_RACE : p == OFDM_PROFILE_RACING ? ENGINE_MENU_ULTRA
         : p == OFDM_PROFILE_ULTRA_16 ? ENGINE_MENU_ULTRA16 " or " ENGINE_MENU_ULTRA
         : p == OFDM_PROFILE_LONG_RANGE ? ENGINE_MENU_DSP " or " ENGINE_MENU_16 : "";
}

void ofdm_settings_read(const char *path, ofdm_settings_t *s) {
    s->engine = OFDM_ENGINE_DSP4;
    s->bits16 = 0;
    s->osd = 1;
    s->osd_font = OSD_FONT_ALL;
    s->warnings = 1;    /* Signal and battery */
    s->weak_show = 0;
    s->hud_side = 3;    /* Center */
    s->hud_vpos = 2;    /* Top */
    s->hud_size = 1;    /* Medium */
    s->diversity = 1;   /* Quad (4 antennas) */
    s->aspect = 0;      /* 16:9 Fullscreen */
    s->look = LOOK_NATURAL;
    s->early = 1;
    s->match = 1;
    s->manual_sync = s->sync_offset = 0;
    s->race = 0;        /* the engine "DSP race" (1) or "DSP ultra" (2) sets the five below on, before dev.conf is read */
    s->direct = 0;
    s->pll_ahead = 250;
    s->pll_pct = 90;
    s->lat_pin = s->lat_irq = s->lat_match = s->lat_prio = s->lat_pmqos = 0;   /* ultra: on, before dev.conf is read */
    s->pll_lock = 0;    /* race ultra: closed-loop media0_pll tracking */
    s->inline_row = 0;  /* race ultra: DSP rows straight into the front buffer */
    s->screen_noclean = s->dec_split = s->conceal_fast = s->fw_k2_early = s->bc_defer = s->fw_k2_relock = s->agc_over_v2 = s->lr_grey_chroma = s->ultra2 = s->mute_2g4 = s->vbi_probe = 0;
    s->fw_16_ultra = 0;
    s->genlock_fast = s->vfp_snap = 0;
    s->vfp_step = 32;
    s->pll_pull_ppm = 0;
    s->pll_vblank = 0;
    s->pll_deadband = 0;
    s->dsi_err_mon = 1;
    s->lr_snow = (TG_TUNE_LAYOUT == 2) ? 1 : 0; /* preserve N3 default snow_mode=1 (#123) */
    s->panel_rows = 0;
    s->match_first = 0;
    s->panel_90 = 0;
    s->panel_follow = 1; /* the menu's slow follow; pll_lock owns media0_pll while it is on */
    s->video_mode = 0;
    s->lost = 1;        /* with Warnings */
    s->hold = HOLD_DEFAULT_S;
    s->hide = 0;
    s->conceal = 1;     /* Glitch cleanup: Hide */
    s->doubt_cells = 0; /* not "Hide (cells)" */
    s->c2d = 0;
    s->rec_switch = 1;
    s->recording = OFDM_REC_LOSSLESS;
    s->rec_start = OFDM_REC_START_SWITCH;
    s->rec_hold_ok = 1;
    s->cells = 0;
    s->rx = 0;          /* Flown (as mod.json: a setting never changed is not in the file) */
    s->dc_frame = 1;
    s->pair = 0;
    s->ant_fast = 0;
    s->look_short = 0;
    s->follow = 0;
    s->follow_fast = 0;
    s->rx_log = 0;
    s->watch_storm = 0;
#if defined(TG_TUNE_LAYOUT) && TG_TUNE_LAYOUT == 2
    s->fly_keep = 1;    /* N3: a weak picture is shown rather than the last one held (dev.conf fly_keep=0: as before) */
#else
    s->fly_keep = 0;
#endif
    s->soft_reacq = 0;
    s->carrier_marks = 1;
    s->side_ant = 0;
    s->hide_odd = 0;
    s->agc_max = 0;
    s->lna = -1;
    s->lo_offset = OFDM_LO_OFFSET_4ANT;
    s->steady = 0;
    s->follow_fix = 0;
    s->iq_format = 0;
    s->iq_fast_gain = 1;
    s->iq_port = 47820;
    s->iq_live = 0;
    s->race_log = 0;
    s->dem_level = 1;
    s->level_fix1 = 0;
    s->agc_freeze_lock = 0;
    s->agc_target_m4db = 0;
    s->iq_net = 0;
    s->testmode = 0;
    s->iq_rec = 0;
    s->iq_ant = -1;
    s->iq_gain = OFDM_IQ_GAIN_AUTO;
    s->iq_ram_mb = 0;
    s->iq_bits = 8;
    char cfg_text[CONF_MAX], dev_text[CONF_MAX];      /* not static: the HUD thread reads them too (hud.c) */
    s->read = read_text(path, cfg_text, sizeof cfg_text);
    s->dev = read_text(ofdm_settings_dev_path, dev_text, sizeof dev_text);
    conf_t c = { s->read ? cfg_text : NULL, s->dev ? dev_text : NULL };
    char v[96], mode_text[CONF_MAX + 64];
    if (get(&c, "engine", v, sizeof v) && mode_apply(v, c.dev, mode_text, sizeof mode_text)) c.dev = mode_text;
#define FLAG(key, field) do { if (get(&c, key, v, sizeof v)) s->field = on_flag(v, s->field); } while (0)
#define PICK(key, field, labels) do { if (get(&c, key, v, sizeof v)) s->field = choice(v, labels, s->field); } while (0)
    FLAG("osd", osd);
    PICK("osd_font", osd_font, OSD_FONT);
    PICK("warnings", warnings, WARNINGS);
    s->lost = s->warnings != 0;
    PICK("hud_side", hud_side, HUD_SIDE);
    PICK("hud_vpos", hud_vpos, HUD_VPOS);
    PICK("hud_size", hud_size, HUD_SIZE);
    if (get(&c, "diversity", v, sizeof v)) s->diversity = !strncmp(v, "Single", 6) ? 0 : 1;
    FLAG("early", early);
    FLAG("match", match);
    FLAG("manual_sync", manual_sync);
    FLAG("sync_offset", sync_offset);
    /* Race (G3, test): the engine's choice turns the race switches on; a dev.conf key of each still wins below */
    if (get(&c, "engine", v, sizeof v)) {
        const int u16 = !strcmp(v, ENGINE_MENU_ULTRA16);
        s->race = (u16 || !strcmp(v, ENGINE_MENU_ULTRA)) ? 2 : !strcmp(v, ENGINE_MENU_RACE) ? 1 : 0;
        if (u16) {
            s->bits16 = 1;
            s->fw_16_ultra = 2;
            s->screen_noclean = s->dec_split = s->conceal_fast = 1;
            s->genlock_fast = 1;
            s->vfp_snap = 0;
            s->vfp_step = 32;
        }
    }
    if (s->race >= 1) s->panel_rows = s->panel_90 = 1;
    if (s->race >= 2) s->direct = s->pll_lock = s->inline_row = 1;
    if (s->race >= 2) { s->lat_pin = s->lat_irq = s->lat_match = s->lat_prio = 1; s->pll_pct = 95; }   /* ultra: docs/RESULTS.md, 3.314 ms */
    /* dev.conf profile=: a set of the keys below, as if written before them, so a key of its own in dev.conf still wins. The
     * engine stays the menu's: with another engine than the profile's the profile is not applied (profile_engine 0, logged) */
    s->profile = OFDM_PROFILE_NONE;
    s->profile_engine = 0;
    if (c.dev && ofdm_conf_value(c.dev, "profile", v, sizeof v)) {
        s->profile = !strcmp(v, "normal") ? OFDM_PROFILE_NORMAL : !strcmp(v, "racing") ? OFDM_PROFILE_RACING
                   : !strcmp(v, "long_range") ? OFDM_PROFILE_LONG_RANGE : !strcmp(v, "ultra_16") ? OFDM_PROFILE_ULTRA_16 : OFDM_PROFILE_NONE;
        char eng[96];
        if (!get(&c, "engine", eng, sizeof eng)) snprintf(eng, sizeof eng, "%s", ENGINE_MENU_DSP);
        s->profile_engine = s->profile == OFDM_PROFILE_RACING ? !strcmp(eng, ENGINE_MENU_ULTRA)
                          : s->profile == OFDM_PROFILE_ULTRA_16 ? (!strcmp(eng, ENGINE_MENU_ULTRA16) || !strcmp(eng, ENGINE_MENU_ULTRA))
                          : s->profile == OFDM_PROFILE_NORMAL ? !strcmp(eng, ENGINE_MENU_RACE)
                          : s->profile == OFDM_PROFILE_LONG_RANGE ? (!strcmp(eng, ENGINE_MENU_DSP) || !strcmp(eng, ENGINE_MENU_16))
                          : 0;
        if (s->profile_engine) {        /* another engine: the profile is not applied (its keys were never tried there) */
            profile_apply(s);
            FLAG("early", early);       /* read above, before the profile: a key of their own wins */
            FLAG("match", match);
        }
    }
    FLAG("direct", direct);
    FLAG("pll_lock", pll_lock);
    FLAG("inline_row", inline_row);
    FLAG("panel_rows", panel_rows);
    FLAG("match_first", match_first);
    FLAG("panel_90", panel_90);
    /* The menu's alone: a panel_follow left in dev.conf from before it was there must not hold against the switch */
    if (c.cfg && ofdm_conf_value(c.cfg, "panel_follow", v, sizeof v)) s->panel_follow = on_flag(v, s->panel_follow);
    PICK("video_mode", video_mode, VIDEO_MODE);
    if ((s->video_mode == 3 || (s->race && s->video_mode == 4)) && !(c.dev && ofdm_conf_value(c.dev, "panel_90", v, sizeof v)))
        s->panel_90 = 1;    /* 540p90 chosen (with race 540p90 crop too): the panel at 90 Hz, unless dev.conf panel_90=0 */
    FLAG("lost", lost);
    if (get(&c, "hold", v, sizeof v)) s->hold = HOLD_S[choice(v, HOLD, 2)];       /* (unknown: 8 s) */
    if (get(&c, "c2d", v, sizeof v)) s->c2d = C2D_STRIPS[choice(v, C2D, 0)];
    FLAG("rec_switch", rec_switch);
    PICK("rx", rx, RX);
    FLAG("dc_frame", dc_frame);
    FLAG("pair", pair);
    FLAG("ant_fast", ant_fast);
    FLAG("look_short", look_short);
    FLAG("rx_log", rx_log);
    FLAG("watch_storm", watch_storm);
    FLAG("fly_keep", fly_keep);
    FLAG("soft_reacq", soft_reacq);
    FLAG("carrier_marks", carrier_marks);
    FLAG("hide_odd", hide_odd);
    if (get(&c, "side_ant", v, sizeof v)) {
        char *const h = strstr(v, "eadband");       /* "Headband", as it was called at first: Forehead */
        if (h) snprintf(v, sizeof v, "%s", !strncmp(v, "Left", 4) ? SIDE_ANT[1] : !strncmp(v, "Right", 5) ? SIDE_ANT[2] : SIDE_ANT[3]);
        s->side_ant = choice(v, SIDE_ANT, 0);
    }
    if (get(&c, "agc_max", v, sizeof v)) s->agc_max = atoi(v);
    if (get(&c, "lna", v, sizeof v)) { const int k = atoi(v); s->lna = k >= 0 && k <= 2 ? k : -1; }
    FLAG("lat_pin", lat_pin);
    FLAG("lat_irq", lat_irq);
    FLAG("lat_prio", lat_prio);
    if (get(&c, "lat_pmqos", v, sizeof v)) { const int k = atoi(v); s->lat_pmqos = (k >= 0 && k <= 2) ? k : 0; }
    /* ultra with lat_prio: rows no longer wait for the core, 150 us is margin enough (8 min: 0.031 % torn, 100 us: 0.42 %),
     * -0.09 ms against 250 (A-B-A, 2026-12-28); without lat_prio 250 as before. dev.conf pll_ahead still wins */
    if (s->race >= 2 && s->lat_prio) s->pll_ahead = 150;
    if (get(&c, "pll_ahead", v, sizeof v)) { const int k = atoi(v); if (k >= 0 && k <= 3000) s->pll_ahead = k; }
    FLAG("lat_match", lat_match);
    FLAG("screen_noclean", screen_noclean);
    FLAG("dec_split", dec_split);
    FLAG("conceal_fast", conceal_fast);
    FLAG("fw_k2_early", fw_k2_early);
    FLAG("ultra2", ultra2);
    FLAG("mute_2g4", mute_2g4);
    if (get(&c, "vbi_probe", v, sizeof v)) { const int k = atoi(v); s->vbi_probe = (k >= 0 && k <= 2) ? k : 0; }
    if (get(&c, "fw_16_ultra", v, sizeof v)) { const int k = atoi(v); s->fw_16_ultra = (k >= 0 && k <= 2) ? k : 0; }
    FLAG("bc_defer", bc_defer);
    FLAG("fw_k2_relock", fw_k2_relock);
    FLAG("agc_over_v2", agc_over_v2);
    FLAG("lr_snow", lr_snow);
    FLAG("lr_grey_chroma", lr_grey_chroma);
    FLAG("genlock_fast", genlock_fast);
    FLAG("vfp_snap", vfp_snap);
    if (get(&c, "vfp_step", v, sizeof v)) { const int k = atoi(v); if (k >= 8 && k <= 128) s->vfp_step = k; }
    if (get(&c, "pll_pull_ppm", v, sizeof v)) { const int k = atoi(v); if (k == 0 || (k >= 250 && k <= 1800)) s->pll_pull_ppm = k; }
    FLAG("pll_vblank", pll_vblank);
    FLAG("pll_deadband", pll_deadband);
    FLAG("dsi_err_mon", dsi_err_mon);
    if (get(&c, "pll_pct", v, sizeof v)) { const int k = atoi(v); if (k >= 50 && k <= 99) s->pll_pct = k; }
    if (get(&c, "lo_offset", v, sizeof v)) {    /* kHz, -500..500, instead of the default (never added to it); unknown: the default */
        const int k = atoi(v);
        if (k >= -500 && k <= 500) s->lo_offset = k;
    }
    FLAG("testmode", testmode);
    PICK("iq_format", iq_format, IQ_FORMAT);
    FLAG("iq_fast_gain", iq_fast_gain);
    FLAG("iq_live", iq_live);
    FLAG("race_log", race_log);
    FLAG("dem_level", dem_level);
    FLAG("level_fix1", level_fix1);
    FLAG("agc_freeze_lock", agc_freeze_lock);
    FLAG("agc_target_m4db", agc_target_m4db);
    FLAG("iq_net", iq_net);
    if (get(&c, "iq_port", v, sizeof v)) {
        const int p = atoi(v);
        if (p > 1024 && p < 65535) s->iq_port = p;
    }
    if (get(&c, "aspect", v, sizeof v))
        s->aspect = !strcmp(v, "Camera shape") ? 2 : choice(v, ASPECT, s->aspect);  /* accept the previous label */

    PICK("look", look, LOOK_NAME);
    if (s->look != LOOK_CUSTOM) s->look_set = LOOK_PRESET[s->look];
    else {
        char own[512];
        read_text(ofdm_settings_look_path, own, sizeof own);
        look_parse(own, &s->look_set);
    }

    /* the engine: the menu's options, or one of dev.conf's */
    if (c.dev && ofdm_conf_value(c.dev, "engine", v, sizeof v)) {
        s->iq_rec = !strcmp(v, OFDM_ENGINE_MENU_IQ);
        s->bits16 = !strcmp(v, ENGINE_MENU_16) || !strcmp(v, ENGINE_MENU_ULTRA16) || (s->fw_16_ultra && s->race >= 1);
        s->engine = s->bits16 || s->race || !strcmp(v, ENGINE_MENU_DSP) ? OFDM_ENGINE_DSP4 : s->iq_rec ? OFDM_ENGINE_E3T : choice(v, ENGINE, s->engine);
    } else if (c.cfg && ofdm_conf_value(c.cfg, "engine", v, sizeof v)) {
        /* the menu has no IQ recorder since v0.2.3: one a 0.2.3-dev menu saved is DSP now (dev.conf can still pick it) */
        s->bits16 = !strcmp(v, ENGINE_MENU_16) || !strcmp(v, ENGINE_MENU_ULTRA16) || (s->fw_16_ultra && s->race >= 1);
        s->engine = !strcmp(v, "E3T") ? OFDM_ENGINE_E3T : OFDM_ENGINE_DSP4;
    }
    /* the IQ recorder: the menu's engine, or dev.conf's switches (which only dev.conf has) */
    FLAG("iq_rec", iq_rec);
    if (s->iq_rec) s->engine = OFDM_ENGINE_E3T;
    if (get(&c, "iq_ant", v, sizeof v)) { const int a = atoi(v); s->iq_ant = v[0] >= '0' && v[0] <= '3' && a >= 0 && a <= 3 ? a : -1; }
    if (get(&c, "iq_gain", v, sizeof v) && strcmp(v, "auto")) {
        const int g = atoi(v);
        if ((v[0] == '-' || (v[0] >= '0' && v[0] <= '9')) && g >= -40 && g <= 40) s->iq_gain = g;
    }
    if (get(&c, "iq_ram_mb", v, sizeof v)) { const int m = atoi(v); s->iq_ram_mb = m >= 32 && m <= 256 ? m : 0; }
    if (get(&c, "iq_bits", v, sizeof v)) s->iq_bits = atoi(v) == 6 ? 6 : 8;

    /* DSP 4 antennas: weights that follow, faster, unless dev.conf says otherwise */
    int weights = -1;
    if (c.dev && ofdm_conf_value(c.dev, "weights", v, sizeof v)) weights = choice(v, WEIGHTS, 0);
    const int raw = c.dev && (ofdm_conf_value(c.dev, "follow", v, sizeof v) || ofdm_conf_value(c.dev, "steady", v, sizeof v));
#if defined(TG_TUNE_LAYOUT) && TG_TUNE_LAYOUT == 2
    if (weights < 0 && !raw && s->engine == OFDM_ENGINE_DSP4) weights = 7;      /* N3: Steadier (short); test.txt steadier */
#else
    if (weights < 0 && !raw && s->engine == OFDM_ENGINE_DSP4) weights = 2;      /* Faster */
#endif
    FLAG("follow", follow);
    FLAG("follow_fast", follow_fast);
    if (get(&c, "steady", v, sizeof v)) s->steady = v[0] == '2' ? 2 : on_flag(v, s->steady);     /* 2: short */
    FLAG("follow_fix", follow_fix);
    if (weights >= 0) {
        s->follow = weights >= 1 && weights <= 4;
        s->follow_fast = weights == 2 || weights == 4;
        s->follow_fix = weights == 3 || weights == 4 || weights == 6 || weights == 8;
        s->steady = weights == 5 || weights == 6 ? 1 : weights >= 7 ? 2 : 0;
    }

    /* Glitch cleanup; dev.conf's hide= and conceal= over it */
    if (get(&c, "broken", v, sizeof v)) {
        const int broken = choice(v, BROKEN, 2);
        s->hide = broken == 1 || broken == 3;
        s->conceal = broken == 4 ? 2 : broken >= 2;
        s->doubt_cells = broken == 5;
    }
    FLAG("hide", hide);
    FLAG("doubt_cells", doubt_cells);
    if (get(&c, "conceal", v, sizeof v)) s->conceal = v[0] == '2' ? 2 : on_flag(v, s->conceal);
    if (s->engine == OFDM_ENGINE_E3T && s->conceal) { s->hide = 1; s->conceal = 0; }     /* E3T: Soften */
    if (s->conceal != 1) s->doubt_cells = 0;

    {
        char sp[32];
        s->sparkle = read_text(ofdm_settings_sparkle_path, sp, sizeof sp) && ofdm_conf_value(sp, "on", v, sizeof v) && v[0] == '1';
    }

    s->recording = ofdm_rec_mode(c.cfg);
    {
        char r[40];
        s->avi = c.cfg && ofdm_conf_value(c.cfg, "recording", r, sizeof r) && !strcmp(r, OFDM_REC_AVI_NAME);
    }
    s->rec_start = ofdm_rec_start(c.cfg);
    s->rec_hold_ok = s->rec_start == OFDM_REC_START_SWITCH;         /* the G3 only: view.c */
    s->cells = ofdm_rec_cells(s->recording);
#undef FLAG
#undef PICK
}

int ofdm_engine_pick(int cli, int raw_bw, const ofdm_settings_t *s) {
    /* video + IQ needs the raw IQ on the main processor: only the E3T engine has it (the DSP engines hand over symbols) */
    return cli >= 0 ? cli : (raw_bw || s->iq_live) ? OFDM_ENGINE_E3T : s->engine;
}

/* (built without "corrected after combining" and the extra log: ap_ofdm.c S2_AP_DOUBT) */
int ofdm_dsp4_doubts(const ofdm_settings_t *s) {
    return s->doubt_cells && (s->follow || s->steady) && s->steady != 2 && !s->follow_fix && !s->rx_log;
}

/* rx_log (Tester Logs > Radio detail in the log) has no 16-bit images: the engine chosen wins, without the extra log.
 * Before, it quietly ran the usual engine instead */
int ofdm_dsp4_bits16(const ofdm_settings_t *s) {
    return (s->bits16 || (s->fw_16_ultra && s->race >= 1)) && s->follow && s->follow_fast && !s->steady && !s->follow_fix;
}

int ofdm_dsp4_images(const ofdm_settings_t *s, const char **ap, const char **cp) {
    /* by steady (0, 1, 2: short), follow_fix, rx_log */
    static const char *const k_ap[12] = { "ap_ofdm4f2.bin", "ap_ofdm4fl2.bin", "ap_ofdm4h2.bin", "ap_ofdm4hl2.bin",
                                          "ap_ofdm4s2.bin", "ap_ofdm4sl2.bin", "ap_ofdm4sh2.bin", "ap_ofdm4shl2.bin",
                                          "ap_ofdm4s8.bin", "ap_ofdm4s8l.bin", "ap_ofdm4s8h.bin", "ap_ofdm4s8hl.bin" };
    *ap = *cp = 0;
    if (!s->follow && !s->steady) return 0;
    const int steady = s->steady == 2 ? 2 : s->steady ? 1 : 0;
    /* slicer doubts exist only for the 4-symbol wait (Follow, Steadier) */
    *ap = ofdm_dsp4_doubts(s) ? (steady ? "ap_ofdm4sd2.bin" : "ap_ofdm4fd2.bin")
        : k_ap[4 * steady | (s->follow_fix ? 2 : 0) | (s->rx_log ? 1 : 0)];
    *cp = steady == 2 ? "cp_ofdm4s8.bin" : steady ? "cp_ofdm4s2.bin" : s->follow_fast ? "cp_ofdm4g2.bin" : "cp_ofdm4f2.bin";
    return 1;
}

int ofdm_race_quiet(const ofdm_settings_t *s) {
    return s->race && !s->race_log;
}
