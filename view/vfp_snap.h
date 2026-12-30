/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* vfp_snap.h — Seamless bounded VOP0 VFP shadow-register phase snap (Option 4 of Genlock 1+4).
 *
 * Uses Eagle3T LCDC/VOP0 (0xf3480000) hardware shadow registers:
 *   0x0000 LCDC_V4_OUT_EN     (bit 0: output enabled)
 *   0x0004 LCDC_V4_FRAME_FMT0 ([31:16] VACTIVE=1080, [15:0] HACTIVE=1920)
 *   0x000c LCDC_V4_FRAME_FMT2 ([31:16] HSW,          [15:0] HTOTAL)
 *   0x0010 LCDC_V4_FRAME_FMT3 ([31:16] VFP,          [15:0] VBP)
 *   0x0014 LCDC_V4_FRAME_FMT4 ([31:16] VSW,          [15:0] VTOTAL)
 *   0x0020 LCDC_V4_CFG_DONE   (bit 0: commit shadow registers on next vblank)
 *
 * Safety guarantees:
 *  - Strictly read-back verified before any write (checks OUT_EN, 1920x1080, HTOTAL/VTOTAL).
 *  - Positive-only VFP extension (never shrinks VFP below nominal; caps VTOTAL <= VFP_SNAP_V_MAX = 1241).
 *  - Async-signal-safe vfp_snap_crash() restores exact base FMT3/FMT4 + CFG_DONE=1.
 *  - Automatic fallback to media0_pll if hardware rejects or overwrites FMT3/FMT4 or VSYNC doesn't move.
 */
#ifndef OFDM_VFP_SNAP_H
#define OFDM_VFP_SNAP_H

#include <stdint.h>

#define VFP_SNAP_PHYS_BASE  0xf3480000u
#define VFP_SNAP_MAP_SIZE   0x1000u
#define VFP_SNAP_V_MAX      1241    /* flight-proven safe upper VTOTAL bound on Goggles 3 (GL_V_TOP) */
#define VFP_SNAP_STEP_MIN   8
#define VFP_SNAP_STEP_DEF   32
#define VFP_SNAP_STEP_MAX   128

enum {
    VFP_STATE_OFF = 0,
    VFP_STATE_IDLE = 1,
    VFP_STATE_ACTIVE = 2,
    VFP_STATE_DONE = 3,
    VFP_STATE_FALLBACK_PLL = 4,
    VFP_STATE_UNSUPPORTED = 5,
};

typedef struct {
    int      open;
    int      state;
    int      minus1;         /* 1 if VOP0 stores (val - 1), 0 if raw val */
    uint32_t base_fmt3;
    uint32_t base_fmt4;
    int      base_vfp;
    int      base_vbp;
    int      base_vsw;
    int      base_vtot;
    int      max_dv;         /* max safe positive VFP extension (lines) */
    int      cur_dv;         /* currently programmed positive delta (lines) */
    uint32_t steps;          /* frames where dv > 0 was applied */
    uint32_t lines_total;    /* cumulative extra blank lines shifted */
    double   exp_shift_us;   /* cumulative expected phase shift (us) */
    double   meas_shift_us;  /* cumulative measured VSYNC shift (us) */
    int      verified;       /* 0=pending, 1=confirmed VSYNC moved, -1=failed/fallback */
} vfp_snap_info_t;

const char *vfp_snap_state_name(int st);

/* Set SIGKILL recovery mark path (e.g. TG_PATH_RUN "/open_ofdm/vfp-snap-moved") and recover if prior run was SIGKILLed while dv > 0. */
void vfp_snap_start(const char *mark_path);

/* Map VOP0 via /dev/mem and verify it matches expected_h x expected_v (returns 0 on success, <0 on unsupported). */
int  vfp_snap_open(int expected_h, int expected_v);
/* Test/host hook: bind directly to a caller-provided 16-word mock register bank. */
int  vfp_snap_open_mem(volatile uint32_t *regs, int expected_h, int expected_v);

int  vfp_snap_is_open(void);
/* Apply bounded positive VFP delta (0 restores base). Returns actual applied dv, or -1 if overwritten/unavailable. */
int  vfp_snap_set_delta(int dv_lines);
/* Restore base FMT3/FMT4 + CFG_DONE=1 (safe from normal paths). */
void vfp_snap_restore(void);
/* Restore base FMT3/FMT4 + CFG_DONE=1 and unmap. */
void vfp_snap_close(void);
/* Async-signal-safe restore for crash handlers. */
void vfp_snap_crash(void);

/* Check if hardware still holds our last programmed FMT3/FMT4 (0 = ok, -1 = kernel overwrote). */
int  vfp_snap_check_intact(void);
/* Snapshot current telemetry/info. */
void vfp_snap_get_info(vfp_snap_info_t *out);

#endif /* OFDM_VFP_SNAP_H */
