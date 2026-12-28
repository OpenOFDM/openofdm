# OSD fonts for the SD card

Colour fonts for Betaflight: `fighter.bmp`, `gothic-v2.bmp`, `rock.bmp` (576x1728, 256 colours, run-length coded).
They are not part of the mod, so the installer stays small. They need a version that reads colour fonts (after v0.2.4).

To use one:

1. Copy it to the folder `OpenOFDM/fonts` on the goggles' SD card, renamed to `BTFL_FHD_000.bmp`,
   or keep its name and write `font=rock.bmp` into `/data/tinkerglass/data/open_ofdm/osd.conf`.
2. Set *OSD characters* to *Font from SD card*.

More in [SETTINGS.md](../docs/SETTINGS.md#osd-fonts). Made by DoTheDIY ([apoorv1in](https://github.com/apoorv1in)).
