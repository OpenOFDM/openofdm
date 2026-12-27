/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The AVI recorder: the pictures as the screen shows them, at the video mode's rate, through the goggles' JPEG encoder, into an MJPEG AVI
 * (avi_file.h) that a computer plays as it is. The encoder reads the screen's own buffer: nothing is copied for it.
 * A thread encodes, another writes; a card or an encoder that is too slow costs pictures of the recording (the one before
 * is repeated there, so the file keeps true speed), never time of the live picture. */
#ifndef OFDM_AVI_REC_H
#define OFDM_AVI_REC_H
#include <stdint.h>
#include "screen.h"

#define AVI_REC_MBIT 60                 /* the most the encoder is asked for: 1 Mbit a picture (~125 KB) up to 60 a second */

/* the receiver's loop, a few times a second; wish and on as cells_rec_poll() */
void avi_rec_poll(const char *wish, int on);
/* the picture's thread: b is complete, w x h of it is the picture. Never waits */
void avi_rec_picture(screen_buf_t *b, int w, int h, int fps);     /* fps: the video mode's, 30, 60 or 90 */
void avi_rec_stop(void);                /* the end of the viewer, before screen_close(); at most 3 s */
/* where to, and the start without a wish: for tests and measurements */
int  avi_rec_begin(const char *dir, int any_disk);
void avi_rec_end(void);
typedef struct { uint32_t pictures, repeated, lost; uint64_t bytes, cpu_us; int on, busy; } avi_rec_stats_t;
void avi_rec_stats(avi_rec_stats_t *s);
#endif
