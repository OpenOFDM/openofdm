# OpenOFDM for DJI Goggles 3 and Goggles N3

> [!CAUTION]
> **This is the test branch `link-modes`. It is NOT FLIGHT TESTED.** Bench only: see [docs/LINK-MODES.md](docs/LINK-MODES.md) for what was tested and how to install it. To fly, use a [release](https://github.com/OpenOFDM/openofdm/releases).

**Watch HDZero-compatible digital video on your DJI goggles, with their own radio. No extra receiver, no soldering.**

[![Discord](https://img.shields.io/badge/Discord-join%20us-5865F2?logo=discord&logoColor=white)](https://discord.gg/6zQ3ApQqKN)

<a href="https://openofdm.org"><img src="docs/media/readme/flight.jpg" alt="A city at dusk from the drone with the OSD, recorded with OpenOFDM on DJI Goggles 3"></a>

*A real flight, recorded with OpenOFDM on Goggles 3.*

### [▶ Install from your browser: openofdm.org](https://openofdm.org)

[Recordings to MP4](https://openofdm.org/recordings) · [Flight log](https://openofdm.org/logs) · [Settings](https://openofdm.org/settings) · [Radio](https://openofdm.org/lab) · [Help](https://openofdm.org/help)

It runs in your browser and uploads none of your files. No goggles? **Try the demo**, or [watch a video](https://www.reddit.com/comments/1yqj844/) (v0.2.2).

> [!CAUTION]
> **Experimental. You may lose your drone.** The picture can break up, freeze or disappear at any time. There is no known way to reflash Goggles 3 if something goes badly wrong. No warranty.

## Features

- **Low latency:** just milliseconds behind an HDZero Goggle 2, [measured side by side](docs/RESULTS.md).
- **Four antennas at once** for a steadier picture. The Goggles 3 have six: [choose yours](#whats-new-in-v024). ★
- **720p60 and 540p90**, 4:3 and 16:9 cameras. 540p60 and 1080p30 are hardly tested.
- **Channel scan.** Your last channel opens by itself.
- **Lossless 60 fps recording**, started with the button or [a switch on your radio](docs/SETTINGS.md#record-with-a-switch-on-your-radio).
- **Watch your flights and [export them as MP4](#record-and-get-an-mp4)** in the goggles. ★
- **Your OSD, your way:** size, position, brightness, and hide what you do not need. ★
- **Picture looks:** Natural, Vivid, Night, Sun or your own colours. ★
- **Signal lost?** The last picture stays while it searches.
- **It stays on until you leave it:** BACK opens the channel list over the picture. *Back to DJI* in the list, or a DJI aircraft in Select Aircraft, gives the radio back for your O4 quads.

★ New in v0.2.4. On the Goggles N3 only the picture looks and the OSD.

| | |
|---|---|
| <img src="docs/media/readme/channels.png" alt="The channel list"> | <img src="docs/media/readme/antennas.png" alt="Settings in tabs, with the antenna choice"> |
| <img src="docs/media/readme/recordings.jpg" alt="The Recordings page"> | <img src="docs/media/readme/player.jpg" alt="Playing a recording"> |
| <img src="docs/media/readme/picture.png" alt="The Picture page"> | <img src="docs/media/readme/osd.png" alt="The OSD page with Betaflight's symbols"> |

## What you need

- **DJI Goggles 3** on firmware **01.00.1600**, or **Goggles N3** on **01.00.0900** ([very early, see below](#goggles-n3)). Other firmware does not work: do not update or downgrade for this mod.
- **An HDZero VTX** on Raceband, E1, F1, F2, F4 or L4 to L8. 720p60 is tested most.
- **To install:** a USB data cable and Chrome, Edge or Brave on a computer, or Chrome on Android. Windows needs [a driver once](https://openofdm.org/help#windows-driver).

## Install

OpenOFDM runs on [tinkerglass](https://github.com/tinkerglass-org/tinkerglass), a free mod platform. Read its [safety notes](https://github.com/tinkerglass-org/tinkerglass/blob/main/docs/safety.md) first.

1. Open **[openofdm.org/install](https://openofdm.org/install)** and connect the goggles by USB.
2. Choose a version. The page installs tinkerglass and OpenOFDM together. **Try the mod in RAM** (Goggles 3) lasts until the next restart.
3. If the page shows **Start automatically**, press it, or a restart takes the mod off the menu.
4. Unplug. On the goggles open **Apps → OpenOFDM**, then pick your channel or **Scan**.

**Update or remove:** on the same page. Do not update from tinkerglass.org: its 0.4.0 has no OpenOFDM and removes it.

**Second way:** <https://dev.tinkerglass.org/app/> with *untrusted mods* on (not reviewed by tinkerglass yet). [Steps and troubleshooting](docs/INSTALL.md)

## Use

- **UP / DOWN** changes the channel (over a picture, press twice), **BACK** opens the channel list over the picture, where BACK goes to the menu on the left and BACK twice, quickly, to the picture.
- **To leave:** *Back to DJI* in the list, or choose your DJI aircraft under Status → Switch.
- **Push right** while watching to change brightness and colours.
- **Settings:** Apps → OpenOFDM → Settings. For 540p60 set **Radio → Engine** to `E3T`. [All settings](docs/SETTINGS.md)

## Record and get an MP4

Press **Record** while you watch (**OK** on the N3). It takes about 620 MB a minute: use a fast SD card. On the N3, **Settings → Recording → AVI** records a video that plays on a computer as it is, at the video mode's frame rate, up to 450 MB a minute ([details](docs/BUILD-N3.md#recording-that-plays-on-a-computer-avi); CPU load while receiving not measured). Three ways to an MP4 of a lossless recording, with your OSD:

- **In the browser:** open the card's folder `OpenOFDM` on the [Recordings page](https://openofdm.org/recordings).
- **On the Goggles 3:** unplug USB, open **Apps → OpenOFDM → Recordings**, press **right** and choose **Export MP4**. It takes about twice as long as the flight. **OK** plays a flight.
- **A whole card at once:** `python3 tools/cells2video.py`. [How to](tools/README.md#cells2videopy-lossless-recordings-to-mp4-the-easy-way)

## Goggles N3

**Extremely experimental, for testers who send logs.** The picture glitches, range is shorter than on the Goggles 3, and it can freeze or need a reboot. v0.2.4 has no Recordings page and no DJI camera view on the N3; the code since has the Recordings page (not tried on the goggles), and the camera view stays off unless you [turn it on](docs/SETTINGS.md#development-devconf). The website installs it too. [Details](docs/N3.md) · [Build it](docs/BUILD-N3.md)

## What's new in v0.2.4

- **New pages:** Recordings, OSD, Picture, and all settings in tabs.
- **Choose your antennas** (Goggles 3, DSP engine): left and right, fold-out or forehead, with a picture. Range not compared yet. Set **Settings → More → Advanced settings** to `Advanced`, then open **Radio → Antennas**.
- **No more WEAK SIGNAL** over the picture.
- **From OpenOFDM to Analog** without a restart.
- **Panel follows the camera** (Goggles 3), so the delay does not grow. Bench tested, not flown.
- **Goggles N3:** finds a weak signal again after a loss.
- **For testers**, with Advanced settings only: IQ recorder, IQ stream and a 16-bit engine (on the N3 not tried).

All changes: [CHANGELOG.md](CHANGELOG.md)

## Help and docs

- **Help:** the [website](https://openofdm.org/help), or [Discord](https://discord.gg/6zQ3ApQqKN) with your firmware, VTX, camera, video mode, channel and the log (**More → tinkerglass → Logs → OpenOFDM**; read it before you post it).
- **Guides:** [Install](docs/INSTALL.md) · [Settings](docs/SETTINGS.md) · [Help testing](docs/TESTING.md) · [Results](docs/RESULTS.md)
- **Developers:** [How it works](docs/TECHNICAL.md) · [Tools](tools/README.md) · [tinkerglass catalog](docs/TINKERGLASS.md) · [AI agents](AGENTS.md)

## Credits

**Where it comes from**

- **[yi5 / 0x796935](https://github.com/0x796935)**: started this mod and wrote the E3T engine.
- **[earlynerd](https://github.com/earlynerd)**: the DSP engine with all 4 antennas, reception and recovery, 16-bit samples, interference rejection ([#14](https://github.com/OpenOFDM/openofdm/pull/14), [#19](https://github.com/OpenOFDM/openofdm/pull/19), [#20](https://github.com/OpenOFDM/openofdm/pull/20)). This repository comes from [their fork](https://github.com/earlynerd/tinkerglass-mod-open-ofdm).

**Contributors**

- **[Spacebug](https://github.com/SpaceBug199)**: the big latency improvements ([#17](https://github.com/OpenOFDM/openofdm/pull/17), [#21](https://github.com/OpenOFDM/openofdm/pull/21), [#22](https://github.com/OpenOFDM/openofdm/pull/22)), and the benches that measure them, [early HDZero video on Goggles 3](https://www.reddit.com/r/hackg3/comments/1ym4q04/), radio and panel fixes ([#1](https://github.com/OpenOFDM/openofdm/pull/1)), IQ stream and tester logs ([#13](https://github.com/OpenOFDM/openofdm/pull/13), [#18](https://github.com/OpenOFDM/openofdm/pull/18), [#23](https://github.com/OpenOFDM/openofdm/pull/23)).
- **[DoTheDIY](https://github.com/apoorv1in)**: the Goggles N3 port and its test flights ([#3](https://github.com/OpenOFDM/openofdm/pull/3), [#5](https://github.com/OpenOFDM/openofdm/pull/5), [#6](https://github.com/OpenOFDM/openofdm/pull/6), [#11](https://github.com/OpenOFDM/openofdm/pull/11), [#12](https://github.com/OpenOFDM/openofdm/pull/12)).
- **[j4sper](https://github.com/j4sper-FPV)**: switch from Analog, display resync, menu and log improvements, website texts, a lot of testing on G3 and N3 ([#2](https://github.com/OpenOFDM/openofdm/pull/2), [#7](https://github.com/OpenOFDM/openofdm/pull/7), [#15](https://github.com/OpenOFDM/openofdm/pull/15), [#16](https://github.com/OpenOFDM/openofdm/pull/16)).
- **[koorya](https://github.com/koorya)**: found the panel's clock drift and brought the Analog mod's clock sync to OpenOFDM, [latency measurements](https://lab.kdf.kz/).
- **[FLORIANSV35](https://github.com/FLORIANSV35)**: the OPENOFDM row in *Select Aircraft*.
- **[basil2fxs](https://github.com/basil2fxs)**: fuzz tests, binary check, resampler fixes ([#8](https://github.com/OpenOFDM/openofdm/pull/8)), latency simulation ([#9](https://github.com/OpenOFDM/openofdm/issues/9)).
- **Testing and feedback:** laker, Mad, Kleki, theyamasaur, Harddrive, poopee256, caakkcne, fpv_am, nemanjan00, theone and everyone else on [Discord](https://discord.gg/6zQ3ApQqKN).

<details>
<summary><b>Built on</b></summary>

- **Decoder:** [Auburn/fpvDROID](https://github.com/Auburn/fpvDROID) and [gilankpam/kepyur](https://github.com/gilankpam/kepyur) (`GPL-2.0`).
- **Platform:** [tinkerglass](https://github.com/tinkerglass-org/tinkerglass) by zuim and contributors. The way to DJI's recorder and to the panel's clock is from its [Analog mod](https://github.com/tinkerglass-org/tinkerglass-mod-analog) by MacieGx, yi5, LAP87 and others.
- **Radio:** [OpenDJI](https://github.com/LAP87/OpenDJI) by LAP87 and contributors (receive hook, radio bring-up); Sparrow2 DSP tracking work by [lukdmine](https://github.com/lukdmine).
- **Goggles N3:** Analog mod PR #33 (addresses), [OpenN3Display](https://github.com/nitinbngowda/OpenN3Display) by nitinbngowda (seize gate, scan slot), [TamairNV/analog-n3](https://github.com/TamairNV/analog-n3) (DSP boot through L1C, `GPL-3.0-or-later`).
- **OSD font:** [betaflight-configurator](https://github.com/betaflight/betaflight-configurator) (`GPL-3.0`).

</details>

## License

`AGPL-3.0-or-later`: see [LICENSE](LICENSE), [NOTICE](NOTICE) and [THIRD-PARTY-NOTICES](licenses/THIRD-PARTY-NOTICES). The decoder files in `view/ofdm_*` are ported from fpvDROID and kepyur (`GPL-2.0`). This repository is a modified version of [earlynerd/tinkerglass-mod-open-ofdm](https://github.com/earlynerd/tinkerglass-mod-open-ofdm), a fork of the mod that yi5 started; NOTICE lists what came from where.

- **Receive-only, RAM-only:** DJI's firmware on the goggles is never changed, the radio code runs in RAM, and all transmit paths stay off. Leaving the mod or restarting the goggles restores the stock radio. You are responsible for hardware safety and local RF rules.
- **No affiliation:** not affiliated with, endorsed by or supported by DJI, HDZero or any other maker. Product names and trademarks belong to their owners.
- **No third-party firmware:** the repository contains no firmware files, keys or artwork of DJI or of a video system's maker. Where the stock `l1c.img` is used, it is the one already on the user's goggles, in RAM.
