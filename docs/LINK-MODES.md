# Branch `link-modes`: Racing, Normal and Long range

> [!CAUTION]
> **NOT FLIGHT TESTED.** Nobody has flown this branch. The picture can jump, freeze or disappear at any time, and you can lose your drone.
> Use it on the bench. Do not fly with it as your only view. No warranty.

This branch is `dev` (`c4f70b2`, 31 December 2026) with our work on latency and on three modes. Goggles 3 only: nothing here was tried on the N3.

## What was tested, and what was not

| Item | State |
|---|---|
| This branch as it is | Builds, and the host tests named below pass. **Never run on goggles** |
| The same code without the menu's three modes | Installed on one Goggles 3: it starts and passes tinkerglass' health check. **No picture was seen with it yet** |
| The build before the merge with `dev`, with the new lock on | Bench, one pair of goggles, strong signal: the numbers below |
| Weak signal, range, flight, heat, battery life | **Not tested** |

First light on the bench, build `66c718e`, 20 flashes a run, with `genlock_fast=1` and `pll_pull_ppm=1500` (**both off in this branch**):

| Mode | First light | Longer run |
|---|---|---|
| Racing | 3.55 to 3.73 ms | 15 min, no fault |
| Normal | 5.03 ms | 20 min, no fault |
| Long range | 5.94 ms | 20 min: **the whole picture jumped sideways once** after a display link error, until the picture was opened again |

The cause of the jump is not proven. It was seen with the new lock on; that it cannot happen with the lock off is not shown.

## The modes

**OpenOFDM → Settings → Radio → Engine**. Choose on the ground: the picture is gone for some seconds.

| Engine | For | Mind |
|---|---|---|
| `Racing` | the lowest latency | draws straight to the display: a late row can show as a tear |
| `Normal` | whole pictures | a little later than Racing |
| `Long range` | keeps the picture through a weak signal | the last picture stays until a new one comes, with **SIGNAL LOST** and the seconds since the last complete picture. Before that, **WEAK SIGNAL** (amber) and **SIGNAL ALMOST LOST** (red) while the picture is breaking up (not with Warnings `Off`). Their limits come from a recording with noise added, **not from a flight: do not rely on them to know when to turn back** |
| `DSP (recommended)` | as in `dev`, the default | |

Every other new switch is off by default. They are in [SETTINGS.md](SETTINGS.md).

Other changes from `dev`: BACK in the picture opens the channel list, a second BACK returns to the picture; the radio's transfer core runs at 624 MHz (both from `dev`).

## Install on Goggles 3

You need firmware `01.00.1600`, a USB cable, Node 24 or newer, pnpm, the Android NDK (built and tried with r27b) and adb. Read the
[safety notes](https://github.com/tinkerglass-org/tinkerglass/blob/main/docs/safety.md) first. Keep a copy of what is installed now.

```sh
git clone https://github.com/tinkerglass-org/tinkerglass.git
git clone -b link-modes https://github.com/OpenOFDM/openofdm.git
cd tinkerglass
git checkout 60834ed7          # the version this was built with
pnpm install
pnpm tg dev build --core-only --out out/core
pnpm tg dev pack --dir ../openofdm --platform zv902
pnpm tg mod plan  --bundle out/core/tinkerglass-*.zip out/tinkerglass-mod.zip     # shows what will change
pnpm tg mod apply --bundle out/core/tinkerglass-*.zip out/tinkerglass-mod.zip     # the same, asks first
```

- Do not switch the goggles off or pull the cable until it says `installed and healthy`. If the new version does not start well, tinkerglass goes back by itself.
- `mod plan` must say `update open_ofdm` (or `add`) and `keep` for your other mods. If it says anything else, stop.
- It does not fit a RAM try (`tg dev push`): with the opening animation it is over tinkerglass' size limit. It has to be installed.
- After it: switch the goggles off and on, and look at the picture with the drone on the ground.

**Back:** install a [release](https://github.com/OpenOFDM/openofdm/releases) on <https://openofdm.org/install>.
