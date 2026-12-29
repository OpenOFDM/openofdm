"""N3 clock guard and restore. Run python3 test/n3_trim_test.py on a 64-bit Linux host."""
import ctypes
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
BASE = 0xF5E44000
OWN = 0xE00000
DIV = 0x030F0703
PLL = "clocks/media0_pll/"
HALF = "clocks/media0_pll_clk/"
PIX = "clocks/clk_div10/main_pixel_clk_div/"
GATE = "clocks/vo_clk_gate0/lcdc_main_pixelclk/"


class N3Trim(unittest.TestCase):
    def prop(self, name, *words):
        path = self.tree / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(struct.pack(f">{len(words)}I", *words))

    def write(self, offset, word):
        os.pwrite(self.fd, struct.pack("<I", word), BASE + offset)

    def page(self, fraction=OWN, divider=DIV, control=0xBD24103D):
        page = bytearray(4096)
        for offset, word in [(0x124, control), (0x12C, fraction), (0x1DC, divider)]:
            struct.pack_into("<I", page, offset, word)
        self.assertEqual(os.pread(self.fd, 4096, BASE), page)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tree = Path(tmp.name)
        self.fd = os.open(self.tree / "mem", os.O_CREAT | os.O_RDWR, 0o600)
        self.addCleanup(os.close, self.fd)
        os.ftruncate(self.fd, BASE + 4096)  # sparse mock /dev/mem
        self.write(0x124, 0xBD24103D)
        self.write(0x12C, OWN)
        self.write(0x1DC, DIV)
        self.prop(PLL + "reg", BASE, 4096)
        self.prop(PLL + "dji,reg-shift", 0x124, 0x128, 0x12C, 0x130)
        self.prop(PLL + "dji,clk-version", 32)
        self.prop(PLL + "dji,def-rate", 2376000000)
        self.prop(PLL + "dji,no-change-rate")
        self.prop("clocks/clk_tcxo/clock-frequency", 38400000)
        self.prop("clocks/clk_tcxo/phandle", 0x199)
        self.prop(PLL + "clocks", 0x199)
        self.prop(PLL + "phandle", 0x19A)
        self.prop(HALF + "clocks", 0x19A)
        self.prop(HALF + "phandle", 0x1A1)
        self.prop(HALF + "clock-div", 2)
        self.prop(HALF + "clock-mult", 1)
        self.prop("clocks/clk_div10/reg", BASE, 4096)
        self.prop("clocks/clk_div10/dji,reg-shift", 0x1DC)
        self.prop(PIX + "dji,bit-shift", 8)
        self.prop(PIX + "dji,bit-width", 8)
        self.prop(PIX + "clocks", 0x1A1)
        self.prop(PIX + "phandle", 0x1AD)
        self.prop(GATE + "clocks", 0x1AD)
        self.prop(GATE + "phandle", 0xCA)
        self.prop("soc/vop_lcdc@f3480000/vop_lcdc0/clocks", 0xCA, 0xCB, 0x35, 0x34, 0xCC, 0x36, 0xCD, 0xCE)
        src = self.tree / "mock.c"
        src.write_text(f'''#include "trim.h"
#undef TG_CLOCK_NODE
#undef TG_CLOCK_REFERENCE
#undef TG_CLOCK_MEM
#undef TG_PANEL_FIXED
#define TG_PANEL_FIXED 1
#define N3_TREE "{self.tree}/"
#define TG_CLOCK_NODE N3_TREE "clocks/media0_pll"
#define TG_CLOCK_REFERENCE N3_TREE "clocks/clk_tcxo/clock-frequency"
#define TG_CLOCK_MEM N3_TREE "mem"
#include "trim.c"
#include "panel_clock.c"
''')
        so = self.tree / "mock.so"
        subprocess.run(["cc", "-shared", "-fPIC", "-O3", "-ffast-math", "-Wall", "-Wextra", "-Werror",
                        "-I", ROOT / "view", src, "-pthread", "-lm", "-o", so], check=True)
        self.lib = ctypes.CDLL(str(so))
        self.lib.trim_set.argtypes = self.lib.panel_clock_set.argtypes = [ctypes.c_double]
        self.addCleanup(self.lib.trim_close)

    def test_fraction(self):
        self.assertEqual(self.lib.trim_open_native(), 0)
        self.page()
        for ppm in (-100, -29.24, 0, 100):
            self.assertEqual(self.lib.trim_set(ppm), 1)
            self.page(OWN + round(ppm * 61.875 * 16.777216))
        self.lib.trim_own()
        for ppm in (-101, 100.1, float("nan")):
            self.assertEqual(self.lib.trim_set(ppm), 0)
        self.page()
        self.assertEqual(self.lib.trim_set(-29), 1)
        self.assertEqual(self.lib.trim_close(), 1)
        self.page()

    def test_guards(self):
        self.prop(PIX + "clocks", 0x19A)
        self.assertEqual(self.lib.trim_open_native(), -1)
        self.page()
        self.prop(PIX + "clocks", 0x1A1)
        self.write(0x1DC, DIV - 256)
        self.assertEqual(self.lib.trim_open_native(), -1)
        self.page(divider=DIV - 256)
        self.write(0x1DC, DIV)
        self.write(0x12C, OWN + 10)
        self.assertEqual(self.lib.trim_open_native(), -1)
        self.page(OWN + 10)
        self.assertEqual(self.lib.trim_recover(), 0)
        self.page()
        self.lib.trim_close()
        self.write(0x12C, OWN - 2000000)
        self.assertEqual(self.lib.trim_recover(), -1)
        self.page(OWN - 2000000)

    def test_divider_changed(self):
        mark = self.tree / "mark"
        self.lib.panel_clock_start(bytes(mark), 1)
        self.assertEqual(self.lib.panel_clock_open_native(), 1)
        self.assertTrue(mark.exists())
        self.assertEqual(self.lib.panel_clock_set(-29), 1)
        self.write(0x1DC, DIV - 256)
        self.assertEqual(self.lib.panel_clock_set(-30), 0)
        self.page(divider=DIV - 256)
        self.assertFalse(mark.exists())
        self.assertEqual(self.lib.panel_clock_is_open(), 0)
        self.assertEqual(self.lib.panel_clock_open_native(), 0)


if __name__ == "__main__":
    unittest.main()
