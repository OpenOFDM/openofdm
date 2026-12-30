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

/* Stop dji_gfsk_agent and hold nRF52810 in reset (G3 only, uptime >= TG_GFSK_UP_MS).
 * Returns 0 on success, 1 if skipped (unsupported platform or within boot guard), -1 on failure (restores agent). */
int ofdm_gfsk_quiet(void);

/* Restore dji_gfsk_agent if currently muted (idempotent). Pass force=1 for `open_ofdm_view stock`. */
void ofdm_gfsk_back(int force);

/* 1 if this process currently holds the 2.4 GHz radio muted. */
int ofdm_gfsk_is_muted(void);

#endif /* OFDM_GFSK_H */
