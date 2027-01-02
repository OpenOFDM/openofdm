/* SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once
#include "../../src/kit.h"
void bench_menu_start(int settings);
void bench_present(tg_ui *ui, int scanning, int selection);
int bench_key(tg_ui *ui, int ms);
