/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* trim.c: the panel's pixel clock, moved by parts per million so that the panel follows the camera (genlock.h).
 * From the Analog mod (NOTICE). One at a time opens, sets and closes (panel_clock.c); trim_own() alone may be called from a
 * signal handler. */
#ifndef OFDM_TRIM_H
#define OFDM_TRIM_H
#include "../gen/tg_open_ofdm_contract.h"
int  trim_open(void);           /* 0: the clock can be moved, and runs at its own rate; -1: not the PLL that is known, nothing to do;
                                 * -2: it is, and could not be reached. Nothing was touched then */
int  trim_open_native(void);    /* N3 standard DSP and 16-bit DSP, restricted to ±100 ppm */
int  trim_recover(void);        /* like trim_open, with a marker left by a killed viewer */
int  trim_set(double ppm);      /* 1 if applied, 0 if rejected or readback failed */
void trim_own(void);            /* its own rate; one register write, may be called from a crash handler */
int  trim_close(void);          /* 1 if restored, unmapped either way */
#define N3_TRIM_MOST 100.0
#define TRIM_MOST ((double)TG_CLOCK_MOST_PPM)
/* The slowest: a panel whose own mode is 60.000 Hz (the N3) needs base_ppm more for a camera of 59.94; elsewhere -TRIM_MOST */
#define TRIM_LEAST ((double)((TG_CLOCK_BASE_PPM < 0 ? TG_CLOCK_BASE_PPM : 0) - TG_CLOCK_MOST_PPM))
#endif
