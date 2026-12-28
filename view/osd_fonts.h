/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The setting "OSD characters" (mod.json, osd_font), without the fonts themselves */
#ifndef OFDM_OSD_FONTS_H
#define OFDM_OSD_FONTS_H
#define OSD_FONTS_BF 7                  /* Betaflight's fonts in osd_font_bf.h, from OSD_FONT_ALL on */
/* symbols: what the plain letters do not have, from Betaflight's first font */
enum { OSD_FONT_NONE, OSD_FONT_SYMBOLS, OSD_FONT_ALL, OSD_FONT_FILE = OSD_FONT_ALL + OSD_FONTS_BF,
       OSD_FONT_COLOUR };       /* the colour font that comes with the mod (assets/osd.bmp) */
#define OSD_FONT_LABELS "Letters only", "With symbols", "Betaflight font", "Bold", "Extra large", "Clarity", "Digital", "Impact", "Italic", \
    "Font from SD card", "Colour icons"
#endif /* OFDM_OSD_FONTS_H */
