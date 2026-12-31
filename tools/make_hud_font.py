#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Makes view/hud_font.h, the lettering of the HUD's layouts (view/hud_canopy.h): Chakra Petch SemiBold (OFL,
licenses/OFL-1.1-ChakraPetch.txt), each character's ink as 4 bits a dot, given as the only argument:
    python3 tools/make_hud_font.py ChakraPetch-SemiBold.ttf
Needs Pillow."""
import os
import sys
from PIL import Image, ImageDraw, ImageFont
EM = 64
CHARS = "".join(chr(c) for c in range(32, 127)) + "\u2022"      # the bullet has the code 127 here

font = ImageFont.truetype(sys.argv[1], EM)
data, rows = [], []
for ch in CHARS:
    adv = font.getlength(ch)
    img = Image.new("L", (EM * 2, EM * 2), 0)
    ImageDraw.Draw(img).text((EM // 2, EM + EM // 4), ch, font=font, fill=255, anchor="ls")
    box = img.getbbox()
    at = len(data)
    if not box:
        rows.append((at, 0, 0, 0, 0, adv))
        continue
    x0, y0, x1, y1 = box
    w, h = x1 - x0, y1 - y0
    w += w & 1
    px = img.crop((x0, y0, x0 + w, y1)).tobytes()
    q = [(v * 15 + 127) // 255 for v in px]
    data += [q[i] << 4 | q[i + 1] for i in range(0, len(q), 2)]
    rows.append((at, w, h, x0 - EM // 2, (EM + EM // 4) - y0, adv))     # left of the ink, its top over the baseline
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "view", "hud_font.h")
with open(out, "w") as f:
    f.write("/* SPDX-License-Identifier: OFL-1.1 */\n/* Made by tools/make_hud_font.py: do not change by hand. Chakra Petch SemiBold, Copyright 2018 The Chakra Petch Project\n"
            " * Authors, SIL Open Font License 1.1 (licenses/OFL-1.1-ChakraPetch.txt). Characters 32..126, and 127: the bullet. */\n"
            "#ifndef OFDM_HUD_FONT_H\n#define OFDM_HUD_FONT_H\n#include <stdint.h>\n#define HF_EM %d\n#define HF_FIRST 32\n#define HF_COUNT %d\n" % (EM, len(CHARS)))
    f.write("typedef struct { uint32_t at; uint8_t w, h; int8_t left, top; float adv; } hf_glyph_t;    /* dots of an em of HF_EM; two a byte, the left one high */\n")
    f.write("static const hf_glyph_t HF_GLYPH[HF_COUNT] = {\n")
    for i in range(0, len(rows), 6):
        f.write("    " + " ".join("{%d,%d,%d,%d,%d,%.2ff}," % r for r in rows[i:i + 6]) + "\n")
    f.write("};\nstatic const uint8_t HF_INK[%d] = {\n" % len(data))
    for i in range(0, len(data), 48):
        f.write(",".join(str(v) for v in data[i:i + 48]) + ",\n")
    f.write("};\n#endif /* OFDM_HUD_FONT_H */\n")
print(len(data), "bytes of ink")
