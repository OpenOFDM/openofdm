/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Staying in OpenOFDM until the pilot leaves it. The viewer has the radio from its start to its end, so it goes on while
 * the channel list is open: BACK in the picture lays the list over it (channels --list, a popup of core.display), a channel
 * chosen there is tuned by the viewer that runs, and BACK in the list shows the picture again. The radio is DJI's again
 * after "Back to DJI" in the list, after another aircraft in Select Aircraft (src/aircraft.c), or when the viewer ends.
 *
 * Files in the run directory, one number each (camera_view.h cv_read, cv_write): */
#ifndef OFDM_STAY_H
#define OFDM_STAY_H
#include <stdint.h>

#define STAY_LIVE_FILE  "live"          /* the viewer's pid, while it receives and takes a channel from the list */
#define STAY_TUNE_FILE  "tune"          /* list to viewer: this channel, MHz */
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

/* Is it time to end for a DJI aircraft? asked: when the file was seen (us), 0: not. analog: its service has the radio, or a
 * press on its row is on the way: then *asked is over, the viewer ends for Analog by itself (view.c analog_round) */
static inline int stay_leave(uint64_t *asked, int analog, uint64_t now) {
    if (!*asked) return 0;
    if (analog) { *asked = 0; return 0; }
    return now - *asked >= STAY_LEAVE_US;
}
#endif
