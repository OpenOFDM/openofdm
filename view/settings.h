// SPDX-License-Identifier: AGPL-3.0-or-later
/* Live OpenOFDM settings from mod.json's config (TG_PATH_CONFIG/open_ofdm.conf), and the development switches of
 * data/open_ofdm/dev.conf (dev_conf.h), which are not in the menu. */
#ifndef OFDM_SETTINGS_H
#define OFDM_SETTINGS_H

#include "look.h"

#define OFDM_SETTINGS_FILE "open_ofdm.conf"
/* "DSP 4 antennas", our firmware: the LO 92 kHz below the channel, earlynerd's default of e4f47d2. Our L1C
 * (fw/ant4/hook/l1c_ofdm.c) then keeps the RXDFE NCO (d[29]) at 0 for offsets within +-150 kHz, so the hardware DC
 * correction still removes the RFIC's LO leakage at 0 Hz, and the AP's DSP NCO takes the 92 kHz back (s2_auto_fe.h
 * dsp_nco_base_hz). The receiver's DC and the correction's notch land 3.5 carriers below the middle (carrier -4.5 as
 * test/lo_offset_test.c counts, -1 + lo/26.37), in the hole; the pilot-phase vote leaves comb place K = -4 and the
 * groups next to the DC out (s2_ofdm_demod.h vote_mask), which -79 kHz broke before 2026-12-23.
 * dev.conf lo_offset=<kHz> REPLACES this value, it is never added to it: lo_offset=0 puts the LO back on the channel,
 * lo_offset=-105 is our earlier spur shift. Beyond +-150 kHz the L1C moves the channel with the RXDFE NCO again, as
 * before e4f47d2 (the DC correction then works at the shifted DC). The other engines always use 0. */
#define OFDM_LO_OFFSET_4ANT        (-92) /* 27.0 MS/s Wideband: -92 / 26.367 = -3.49 -> DC at K = -4.49 */
#define OFDM_LO_OFFSET_4ANT_NARROW (-58) /* 17.0 MS/s Narrowband: -58 / 16.602 = -3.49 -> DC at K = -4.49 */

#define OFDM_IQ_GAIN_AUTO (-1000)
#define OFDM_ENGINE_MENU_IQ "IQ recorder"   /* the menu's third engine: E3T's radio stream, recorded raw, no picture */
enum { OFDM_ENGINE_E3T, OFDM_ENGINE_DSP /* 2 antennas */, OFDM_ENGINE_DSP4 /* 4 antennas */,
       OFDM_ENGINE_DSP4U /* 4 antennas, earlynerd's firmware of 67d9f44 unchanged (fw/ant4u/) */ };

typedef struct {
    int engine;     /* OFDM_ENGINE_*: where the signal is demodulated; read once, at the start */
    int bits16;     /* 1 = the menu's "DSP 16-bit (test)": engine DSP 4 antennas with the firmware of fw/ant4w/ (Goggles 3) */
    int osd;        /* 1 = show Betaflight MSP DisplayPort OSD */
    int hud_side;   /* G3H_SIDE_*: 0=Off, 1=Left, 2=Right, 3=Center */
    int hud_vpos;   /* G3H_VPOS_*: 0=Bottom, 1=Middle, 2=Top */
    int hud_size;   /* G3H_SIZE_*: 0=Small, 1=Medium, 2=Large, 3=Extra large */
    int diversity;  /* 1 = Quad (4 antennas), 0 = Single (strongest) */
    int aspect;     /* 0 = 16:9 fullscreen, 1 = native 1:1, 2 = camera aspect ratio */
    int look;       /* LOOK_* (look.h): the preset, LOOK_CUSTOM the pilot's own */
    look_set_t look_set; /* its values */
    int early;      /* 1 = pictures go to the display while their last rows are still being written */
    int match;      /* 1 = the panel refreshes at the camera's rate (genlock.h) */
    int manual_sync; /* hold RIGHT to request a single panel adjustment */
    int sync_offset; /* signed panel timing error over the live picture */
    int direct;     /* 1 = front-buffer beam racing directly into active VIDEO0 buffer (Ultra-Race default 1) */
    int race;       /* 0 off, 1 "DSP race", 2 "DSP ultra" (the engine menu; G3, test): radio chunks of 32, 8 or 4 symbols */
    int pll_lock;   /* 1 = closed-loop media0_pll fractional pixel-clock tracking (Ultra-Race default 1, dev.conf pll_lock=0); owns the clock over panel_follow */
    int pll_ahead;  /* dev.conf pll_ahead=us: genlock margin with the PLL (default 250; 150 in ultra with lat_prio) */
    int pll_pct;    /* dev.conf pll_pct=50..99: percentile of what pictures need, with the PLL (default 90, ultra 95) */
    int lat_pin;    /* 1 = busy threads on cores of their own (ultra default 1, dev.conf lat_pin=0) */
    int lat_irq;    /* 1 = the USB host controller's interrupt on core 2, beside the radio reader (ultra default 1, dev.conf lat_irq=0) */
    int lat_prio;   /* 1 = the receiving thread FIFO 40, the USB reader 41: above DJI's real-time threads (ultra default 1, dev.conf lat_prio=0) */
    int lat_pmqos;  /* dev.conf lat_pmqos=0|1|2 (#keu): 1 = hold /dev/cpu_dma_latency=0 while live; 2 = also FIFO 55/56 above PREEMPT_RT IRQ prio 50 */
    int lat_match;  /* 1 = with the PLL, panel lines chosen so the panel scans as fast as rows come in (ultra default 1, dev.conf lat_match=0) */
    int inline_row; /* 1 = zero-hop inline DSP row decode/upscale directly into front buffer (Ultra-Race default 1) */
    int screen_noclean, dec_split, conceal_fast, fw_k2_early, bc_defer, fw_k2_relock, agc_over_v2, lr_snow, lr_grey_chroma; /* verified racing keepers (H17a, A1, A3 v3, K2 early), default 0 */
    int ultra2;       /* dev.conf ultra2=1 (Ticket #z0c / E10v2): 2-symbol (78.2 us, 960 B) micro-chunks on 8-bit K2+early Ultra, default 0 */
    int mute_2g4;     /* dev.conf mute_2g4=1 (Ticket #4no / F-004, F-013): G3-only mute internal 2.4 GHz nRF52810 during OpenOFDM (restores on exit), default 0 */
    int vbi_probe;    /* dev.conf vbi_probe=0|1|2 (Ticket #qqn / F-001): G3-only VBI 6-ant SPDT probing (0=off, 1=Normal/LR +2.5 dB/0.5 s, 2=Racing +4.0 dB/1.0 s), default 0 */
    int fw_16_ultra;  /* dev.conf fw_16_ultra=1|2 (or engine=DSP ultra 16 / profile=ultra_16): 16-bit Door 2 4/8-sym AP (1=early ap_ofdm4wu.bin, 2=overlapped ap_ofdm4w4.bin) */
    int genlock_fast; /* Genlock 1+4: 60Hz pre-lock at channel open + zero mid-video modesets + fast PLL pull-in (no DISARMED req) */
    int vfp_snap;     /* Genlock 1+4 Stage 2: bounded VOP0 VFP shadow-register coarse phase snap with auto PLL fallback */
    int vfp_step;     /* Genlock 1+4 Stage 2: max extra blank lines per frame during VFP snap (8..128, default 32) */
    int pll_pull_ppm; /* Genlock 1+4: temporary tapered media0_pll pull-in cap (0=default 240/250 ppm, or 250..1800 ppm; steady-state stays <=200 ppm) */
    int pll_vblank;   /* dev.conf pll_vblank=1 (#267/#268): VBLANK-gate all media0_pll r[2] writes (both genlock_fast=0 and 1), default 0 */
    int pll_deadband; /* dev.conf pll_deadband=1 (#267/#268): steady-state 0.5 ppm deadband + <=10 Hz rate limit once |slack|<80 us, default 0 */
    int dsi_err_mon;  /* dev.conf dsi_err_mon=0|1 (#268): log dsi_host0_dsi_irq delta/total from /proc/interrupts (panel_fn, never rx), default 1 */
    int lost;       /* 1 = SIGNAL LOST on the last picture after 0.3 s, and only a whole picture ends it */
    int hold;       /* "On signal loss" (hold.h): seconds the last picture stays before the status page; 0 at once, -1 always */
    int panel_rows; /* with match: the panel reads its rows faster than they come (gl_timing_rows, default 1 in Race Mode) */
    int match_first; /* with match: the panel is set before the pictures are shown and the recorder starts (panel_first.h) */
    int video_mode; /* 0 Auto, 1 720p60, 2 1080p30, 3 540p90, 4 540p90 crop, 5 540p60: decoded so until the VTX names another */
    int panel_90;   /* with match: 540p90 / 540p90 crop get the camera's 90 Hz rate (gl_can, default 1 on Goggles 3) */
    int panel_follow; /* with match: the panel's clock follows the camera (gl_follow, trim.h); the menu only, not dev.conf. Read once, at the start.
                     * Not used while pll_lock has the clock */
    int osd_font;   /* OSD_FONT_* (osd_font.h): 1 = Betaflight's symbols, 2.. = its letters too, last = the SD card's */
    int warnings;   /* WARNINGS_* (hud_warn.h) */
    int weak_show;  /* 1: WEAK SIGNAL and SIGNAL ALMOST LOST are shown (Long range profile; not with Warnings Off) */
    int rec_switch; /* 1 = the OSD's "&0".."&9" is the pilot's record switch (always, but dev.conf rec_switch=0) */
    int recording;  /* OFDM_REC_* (rec_mode.h): what the Record button and the switch start */
    int avi;        /* Recording is "AVI" (the N3): recording is then OFDM_REC_LOSSLESS */
    int rec_start;  /* OFDM_REC_START_*: also once by itself as soon as the picture is there */
    int rec_hold_ok; /* G3: with Switch or button, OK held 2 s starts or stops the recording; the viewer then claims OK from DJI's UI */
    int cells;      /* 0 = off, else a recording is also, or only, made as it was received (cells_rec.h); of recording */
    int c2d;        /* strips that the goggles' 2D unit stretches the picture in (c2d.h), 0 = the processor does it */
    int hide;       /* 1 = badly received blocks are drawn softer, from this picture alone */
    int conceal;    /* 1 = single broken blocks are replaced by what is around them or was there before (ofdm_conceal.h);
                     * 2 = and rows with many doubts by the picture before, whole ("Hide rows") */
    int sparkle;    /* 1 = single sparkles are painted over too, after the above (the switch "Sparkle filter", sparkle.h) */
    int doubt_cells;/* 1 = with conceal 1, "Hide (cells)": DSP 4 antennas also sends the slicer's doubt of every carrier
                     * (ap_ofdm4fd2/4sd2 + dsp_rpc4d), Hide judges a block by them (OFDM_CONCEAL_CELLS) */
    int rx;         /* OFDM_RX_* (ofdm_rx.h): 0 = as flown, 1 = v3, 2 = v4 */
    int dc_frame;   /* 1 = the DC is taken off each radio frame by its own mean (not with the receiver as flown) */
    int pair;       /* 1 = two sums of the antennas, made one per carrier (ofdm_pair.h); with v4 only */
    int ant_fast;   /* 1 = with v4: the four antennas' weights anew every radio frame, not every 2nd */
    int look_short; /* 1 = with v4: 11 symbols looked ahead instead of 15, for less latency (ofdm_frontend_set_look) */
    int follow;     /* 1 = DSP with 4 antennas: our firmware, whose weights follow (fw/ant4/README.md); 0 = upstream's */
    int follow_fast; /* with follow: the CP image whose forecast fits itself to the motion */
    int rx_log;     /* with follow or steady: the AP image that tells its state in the stream, for the log (rxlog.h) */
    int steady;     /* follows too: the symbols wait 0.47 ms on the radio chip for weights of their own time; 2: 0.31 ms */
    int follow_fix; /* with follow or steady: the AP image that corrects each bank by its own pilots after combining */
    int watch_storm; /* dev.conf watch_storm=1: dsp_watch.h starts the stream anew in a restart storm too */
    int fly_keep;    /* dev.conf fly_keep=1: ofdm_dsp_set_fly_keep */
    int soft_reacq;  /* dev.conf soft_reacq=1: the watchdog has the radio search anew in the running stream first (reacq.h) */
    int agc_max;     /* dev.conf agc_max=43: the 4-antenna AGC goes no higher (0: its own top, 45 dB) */
    int lo_offset;   /* DSP 4 antennas (ours): the LO this many kHz from the channel, OFDM_LO_OFFSET_4ANT unless dev.conf
                     * lo_offset= replaces it (view/load.h) */
    int lna;        /* dev.conf lna=1: the external receive amplifiers on (Goggles 3: DSP's L1C, s2_radio_set_lna; N3 as test.txt
                     * lna, 0..2). -1 (default): not set, as before on the Goggles 3, the N3's own default there */
    int carrier_marks; /* dev.conf carrier_marks=0 turns it off: ofdm_dsp_set_carrier_marks (bad_carriers.h) */
    int side_ant;   /* side_ant (menu, dev.conf over it): S2_ANT_SIDES_* (s2_radio_set_ant_sides), 0 = both fold-out antennas */
    int profile;    /* dev.conf profile=normal|racing|long_range (OFDM_PROFILE_*): a set of the keys below, before them; 0 none */
    int profile_engine;   /* 1: the engine chosen is the profile's and it applied; 0: not applied (another engine) */
    int hide_odd;   /* dev.conf hide_odd=1: Hide raises a row's doubt by its impossibly coded blocks (ofdm_conceal.h odd_rows) */
    int iq_format;  /* TGIQ_MODE_* (iq_capture.h): 0=27M MRC, 1=27M 1-Ant, 2=20.48M IQ44, 3=30.72M IQ44, 4=15.36M IQ8x4 */
    int iq_fast_gain; /* 1 = hardware fast AGC enabled in IQ Capture mode */
    int iq_port;    /* TCP port for IQ Capture phone streaming (default 47820) */
    int iq_net;     /* dev.conf iq_net=1: the stream also over the network, without a password (default 0) */
    int race_log;   /* 1 = "Logs in race modes": DSP race/ultra keep the logs of the other engines; 0 (default) they are off, ofdm_race_quiet */
    int dem_level;  /* dev.conf dem_level=0|1 (default 1): S2_DEMOD_LEVEL (>3 dB pow_avg snap in AP demod) */
    int level_fix1; /* dev.conf level_fix1=1 (default 0): clamp host status/HUD level to 1 for A/B bench tests */
    int agc_freeze_lock; /* dev.conf agc_freeze_lock=1 (default 0): freeze AP AGC once demod locked & weights valid */
    int agc_target_m4db; /* dev.conf agc_target_m4db=1 (default 0): shift AP AGC target/deadband/panic -4 dB (A/B only) */
    int iq_live;    /* 1 = while watching, stream the same raw IQ to a phone or PC (video + IQ; needs the E3T engine) */
    int testmode;   /* dev.conf testmode=1: "What do these do?" also offers Next test and Restart tests */
    int iq_rec;     /* 1 = the IQ recorder (iq_rec.h) instead of a picture: Engine "IQ recorder", or dev.conf iq_rec=1 */
    int iq_ant;     /* dev.conf iq_ant=0..3: the ring's antenna to record; -1 (default) the strongest at the start */
    int iq_gain;    /* dev.conf iq_gain=<dB>: fixed receive gain; OFDM_IQ_GAIN_AUTO (default) the E3T AGC, every change logged */
    int iq_ram_mb;  /* dev.conf iq_ram_mb=32..256: the recorder's queue in RAM (0: its default, 48; at least 4 writes of 8 MB) */
    int iq_bits;    /* dev.conf iq_bits=6: 6+6 bits (40.5 MB/s, for a card that is too slow); 8 (default) 8+8 bits at 30.72 MS/s, 61.4 MB/s */
    int dev;        /* 1 = dev.conf was there */
    int read;       /* 1 = the file was there; else all of this is defaults */
} ofdm_settings_t;

/* Where dev.conf is read: OFDM_DEV_PATH, NULL for none (the host tests set their own) */
extern const char *ofdm_settings_dev_path;
/* Where Custom's values of the picture's look are read (look.h LOOK_FILE); as ofdm_settings_dev_path */
extern const char *ofdm_settings_look_path;
/* Where the switch "Sparkle filter" is read (dev_conf.h OFDM_SPARKLE_FILE); as ofdm_settings_dev_path */
extern const char *ofdm_settings_sparkle_path;
/* The menu's file at path, then dev.conf over it. The menu's engine "DSP (recommended)" is DSP 4 antennas whose weights
 * follow, faster (the old "DSP 4 antennas" and the other DSP engines of before read as it); only dev.conf picks the
 * others. With E3T, Glitch cleanup's Hide and Hide rows soften instead (E3T could not be flown with them). */
void ofdm_settings_read(const char *path, ofdm_settings_t *s);
/* The engine to start: the command line's (OFDM_ENGINE_*, -1: not given) before the settings'; raw_bw: --bw was given,
 * which only the raw stream of E3T has. */
int ofdm_engine_pick(int cli, int raw_bw, const ofdm_settings_t *s);
/* DSP 4 antennas with our firmware: the AP and CP images in assets/ that belong together for these settings; 0 and both NULL
 * when nothing follows, which is upstream's pair. Steadier picture in motion follows by itself and has a CP image of its own,
 * so Faster weights that follow do nothing with it. */
int ofdm_dsp4_images(const ofdm_settings_t *s, const char **ap, const char **cp);
/* 1: the images of fw/ant4w/ instead (16-bit samples of all 4 antennas). They exist for the menu's settings only: weights that
 * follow, faster; with others from dev.conf (steadier, corrected, extra log) it is 0 and the engine is the usual one. */
int ofdm_dsp4_bits16(const ofdm_settings_t *s);
/* DSP race or ultra without "Logs in race modes": no stats lines, IQ stream server, SD log copy, log_rec or cpu lines */
int ofdm_race_quiet(const ofdm_settings_t *s);
enum { OFDM_PROFILE_NONE, OFDM_PROFILE_NORMAL, OFDM_PROFILE_RACING, OFDM_PROFILE_LONG_RANGE, OFDM_PROFILE_ULTRA_16 };
const char *ofdm_profile_name(int profile);
const char *ofdm_profile_engine(int profile);       /* the engine (menu) the profile is made for */
/* 1: ofdm_dsp4_images gives the images with the slicer's doubts, which want dsp_rpc4d.bin */
int ofdm_dsp4_doubts(const ofdm_settings_t *s);

#endif /* OFDM_SETTINGS_H */
