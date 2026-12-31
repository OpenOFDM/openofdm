/* stock_ui — DJI O4 UI clutter suppression & keep-awake while OpenOFDM is active. */
#ifndef OFDM_STOCK_UI_H
#define OFDM_STOCK_UI_H

#include <stdint.h>
#include "tg.h"
#include "../gen/tg_open_ofdm_contract.h"

/* The way to our page as the pilot walks it. The N3 has no More menu (ZV300Glasses_IsMoreMenuSupported is 0):
 * core.menu puts the console into its main menu. */
#if TG_TUNE_LAYOUT == 2
#define ANALOG_PAGE "tinkerglass > Mods > Analog FPV"
#else
#define ANALOG_PAGE "More > tinkerglass > Mods > Analog FPV"
#endif

__attribute__((visibility("hidden"))) void ofdm_stock_ui_start(const tg_host *host);
__attribute__((visibility("hidden"))) void ofdm_stock_ui_set(int active, int hud_battery);
__attribute__((visibility("hidden"))) int  ofdm_stock_ui_active(void);
/* A page of the mod's was used a short while ago: the goggles are kept awake, DJI's UI is left as it is */
__attribute__((visibility("hidden"))) void ofdm_stock_ui_page(int page, int opening);
void ofdm_stock_ui_menu(int used);
/* A recording plays: DJI's menu, still open below when the pilot came through it, is not drawn over the video */
__attribute__((visibility("hidden"))) void ofdm_stock_ui_player(int on);

#endif
