// SPDX-License-Identifier: AGPL-3.0-or-later
/* gfsk.c: Optional G3-only 2.4 GHz nRF52810 mute (Ticket #4no / F-004, F-013).
 *
 * DJI's internal Nordic nRF52810 (spi1.0, gpio-56 reset, gpio-91 fem, gpio-83 sync) continuously
 * hops across 2401-2474 MHz even when unbound. Behind opt-in `dev.conf mute_2g4=1` (default 0),
 * we wait until boot uptime >= TG_GFSK_UP_MS (60 s, after DJI's updater version check), stop
 * `dji_gfsk_agent` cleanly via `dji.gfsk_agent_service=0`, verify `init.svc.dji_gfsk_agent == "stopped"`,
 * and hold the chip in reset with sleep-state FEM/sync pins. On exit or `stock`, restarting
 * `dji_gfsk_agent` restores normal 2.4 GHz operation in ~3 s. */
#ifndef OFDM_GFSK_H
#define OFDM_GFSK_H

#if defined(__has_include)
#if __has_include("tg_contract.h")
#include "tg_contract.h"
#endif
#endif

#if defined(TG_PATH_DATA)
#define GFSK_MUTE_MARK TG_PATH_DATA "/open_ofdm/gfsk-muted"
#else
#define GFSK_MUTE_MARK "open_ofdm/gfsk-muted"
#endif

/* Check for a crash-recovery mark left by a SIGKILLed viewer in the same boot,
 * and restore dji_gfsk_agent unconditionally (even when mute_2g4=0). */
void ofdm_gfsk_start(const char *mark_path);

/* Stop dji_gfsk_agent and hold nRF52810 in reset (G3 only, uptime >= TG_GFSK_UP_MS).
 * Writes mark_path (if set via ofdm_gfsk_start) BEFORE stopping the agent.
 * Returns 0 on success, 1 if skipped (unsupported platform or within boot guard), -1 on failure (restores agent). */
int ofdm_gfsk_quiet(void);

/* Restore dji_gfsk_agent if currently muted (idempotent) and remove the crash mark on success.
 * Pass force=1 for `open_ofdm_view stock` or crash recovery. */
void ofdm_gfsk_back(int force);

/* 1 if this process currently holds the 2.4 GHz radio muted. */
int ofdm_gfsk_is_muted(void);

#endif /* OFDM_GFSK_H */
