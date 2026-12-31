/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Staying in OpenOFDM until the pilot leaves it. The viewer has the radio from its start to its end, so it goes on while
 * the channel list is open: BACK in the picture lays the list over it (channels --list, a popup of core.display), a channel
 * chosen there is tuned by the viewer that runs, and BACK twice in the list shows the picture again (once: its menu). The radio is DJI's again
 * after "Back to DJI" in the list, after another aircraft in Select Aircraft (src/aircraft.c), or when the viewer ends.
 *
 * Files in the run directory, one number each (camera_view.h cv_read, cv_write): */
#ifndef OFDM_STAY_H
#define OFDM_STAY_H
#include <stdint.h>

#define STAY_LIVE_FILE  "live"          /* the viewer's pid, while it receives and takes a channel from the list */
#define STAY_TUNE_FILE  "tune"          /* list to viewer: this channel, MHz */
#define STAY_SEEN_FILE  "seen"          /* 1 while pictures come in, 0 when they do not */
#define STAY_LEAVE_FILE "leave"         /* Select Aircraft to viewer: a DJI aircraft was chosen */

#define STAY_LIST_US  3000000u          /* the list has come up within this, or it does not come */
#define STAY_LEAVE_US 1500000u          /* so long Analog has to say that the row chosen was its own */

enum { STAY_EXIT, STAY_LIST, STAY_NOTHING };
/* BACK in the picture. live: STAY_LIVE_FILE is there; asked: when the list was asked for and has not been seen since (us),
 * 0: not. Without a list there would be no way out: the second BACK is one then */
static inline int stay_back(int live, uint64_t asked, uint64_t now) {
    if (!live) return STAY_EXIT;
    if (!asked) return STAY_LIST;
    return now - asked >= STAY_LIST_US ? STAY_EXIT : STAY_NOTHING;
}

/* UP or DOWN in the picture (way -1, +1). While there is a picture the first press only asks: a key hit by mistake would take it, and
 * not every OSD says whether the quad flies. 1: change the channel, 0: ask. picture: when the last one came (us), 0: none; gone
 * for STAY_LOST_US there is nothing to lose, and looking on other channels is right. *asked, *way: the press that asked, 0 at first */
#define STAY_AGAIN_US 2000000u          /* the second press comes within this; as long as the note stands (HUD_TOAST_US) */
#define STAY_LOST_US  2000000u
static inline int stay_channel(uint64_t *asked, int *last, int way, uint64_t picture, uint64_t now) {
    const int seen = picture && now < picture + STAY_LOST_US;
    if (!seen || (*asked && *last == way && now - *asked < STAY_AGAIN_US)) { *asked = 0; return 1; }
    *asked = now; *last = way;
    return 0;
}

/* Do pictures come in? One alone may be noise that looked like one: they have to go on for STAY_SEEN_US. *since: 0 at first */
#define STAY_SEEN_US 400000u
#define STAY_GAP_US  500000u
static inline int stay_seen(uint64_t *since, uint64_t picture, uint64_t now) {
    if (!picture || now > picture + STAY_GAP_US) { *since = 0; return 0; }
    if (!*since) *since = now;
    return now - *since >= STAY_SEEN_US;
}

/* BACK in the list over the picture: once goes to the menu on its left, twice within STAY_TWICE_MS back to the picture. *last: when it
 * was pressed before (ms), 0 at first and after any other key. 1: to the picture */
#define STAY_TWICE_MS 600
static inline int stay_twice(int64_t *last, int64_t now) {
    if (*last && now - *last <= STAY_TWICE_MS) { *last = 0; return 1; }
    *last = now;
    return 0;
}

/* Is it time to end for a DJI aircraft? asked: when the file was seen (us), 0: not. analog: its service has the radio, or a
 * press on its row is on the way: then *asked is over, the viewer ends for Analog by itself (view.c analog_round) */
static inline int stay_leave(uint64_t *asked, int analog, uint64_t now) {
    if (!*asked) return 0;
    if (analog) { *asked = 0; return 0; }
    return now - *asked >= STAY_LEAVE_US;
}
#endif
