/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Where OpenOFDM's files are, on both goggles. Goggles 3: the versioned layout under TG_PATH_CURRENT, programs in
 * mods/open_ofdm/bin. Goggles N3 (flat backend): the installed version's directory comes in TG_CURRENT_DIR (from the N3
 * boot launcher, passed on to apps by core.menu), and the programs are flat /vendor/tg_open_ofdm_* files, as /data is not
 * executable there (contract.json "paths"). */
#ifndef OPEN_OFDM_PATHS_H
#define OPEN_OFDM_PATHS_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tg_contract.h"
#include "tg_open_ofdm_contract.h"

static inline const char *ofdm_current_dir(void)
{
    const char *e = getenv("TG_CURRENT_DIR");
    return e && e[0] == '/' ? e : TG_PATH_CURRENT;
}

/* A file of the mod's own, by its path inside the mod's directory ("assets/radio_hook.bin") */
static inline const char *ofdm_file(char *out, size_t n, const char *rel)
{
    snprintf(out, n, "%s/mods/open_ofdm/%s", ofdm_current_dir(), rel);
    return out;
}

/* Which build this is, e.g. "dev ca98954": assets/tag.txt, written by tools/build-tag.sh and by GitHub's build of a branch
 * or pull request. Empty in a release, which has its version */
static inline const char *ofdm_build_tag(char *out, size_t n)
{
    char p[512];
    size_t r = 0;
    FILE *f = fopen(ofdm_file(p, sizeof p, "assets/tag.txt"), "re");
    if (f) { r = fread(out, 1, n - 1, f); fclose(f); }
    out[r] = 0;
    for (size_t i = 0; i < r; i++) if (out[i] < ' ' || out[i] > '~') { out[i] = 0; break; }
    return out;
}

/* The receiver's program */
static inline const char *ofdm_view_bin(char *out, size_t n)
{
    return TG_PATHS_VIEW_BIN[0] == '/' ? (snprintf(out, n, "%s", TG_PATHS_VIEW_BIN), out) : ofdm_file(out, n, TG_PATHS_VIEW_BIN);
}

/* Set by a page of the channel list that wants to go on over the live picture ("--picture"): the viewer starts the
 * channel list's program with it once, when the first picture is on the panel */
#define OFDM_OVER_ENV "OPEN_OFDM_OVER"
#define OFDM_PLAYER_FILE "playing"          /* in the run directory while a recording plays: the player's pid (view/play.c) */
/* In the run directory: CLOCK_MONOTONIC ms of the last button press on one of the mod's pages (kit.h kit_key). The goggles
 * are kept awake for OFDM_MENU_AWAKE_MS after it */
#define OFDM_MENU_FILE "menu_used"
#define OFDM_MENU_AWAKE_MS 60000
/* Set by the channel list when it starts the viewer: BACK before there is a receiver opens the list */
#define OFDM_LIST_ENV "OPEN_OFDM_FROM_LIST"
/* Set for a list without a picture under it that OpenOFDM was not left for (view/stay.h: after Recordings, or BACK while the
 * radio starts): BACK in it opens the last channel */
#define OFDM_STAY_ENV "OPEN_OFDM_STAY"
/* The opening: the list draws itself into this file and starts the viewer on the last channel right away. The viewer plays an
 * animation that ends on that picture (view/boot_anim.h) while the radio starts, then has the real list laid over it ("--boot") */
#define OFDM_BOOT_ENV "OPEN_OFDM_BOOT"
#define OFDM_BOOT_FILE "/tmp/open_ofdm-boot.nv12"      /* memory, not flash: 3 MB, gone as soon as the viewer has read it */
#define OFDM_SIDE_ENV "OPEN_OFDM_SIDE"      /* set by Recordings when it goes back to the list: its line is in focus */
/* Another program of the mod's ("channels"), beside the receiver's */
static inline const char *ofdm_bin(char *out, size_t n, const char *name)
{
    char v[256];
    ofdm_view_bin(v, sizeof v);
    snprintf(out, n, "%.*s%s", (int)(strlen(v) - strlen("open_ofdm_view")), v, name);
    return out;
}

/* The run directory of all mods */
static inline const char *ofdm_run_root(void)
{
    const char *e = getenv("TG_RUN_ROOT");
    return e && e[0] == '/' ? e : TG_PATH_RUN;
}
#endif
