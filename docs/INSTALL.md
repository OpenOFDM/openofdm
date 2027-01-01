# Installing OpenOFDM

OpenOFDM is a [tinkerglass](https://github.com/tinkerglass-org/tinkerglass) mod. The website <https://openofdm.org/install> puts both on the goggles.

This page is for the **Goggles 3**. The website installs the **Goggles N3** too. For their limits see [N3.md](N3.md), to build for them see [BUILD-N3.md](BUILD-N3.md).

> [!WARNING]
> Experimental. You may lose your drone. Fly with goggles of the video system. The Goggles 3 only watch.
>
> There is no known way to reflash Goggles 3 if something goes badly wrong. Read tinkerglass' [safety notes](https://github.com/tinkerglass-org/tinkerglass/blob/main/docs/safety.md) first. You do this at your own risk.

## Before you start

| Check | How |
|---|---|
| Goggles 3 on firmware `01.00.1600` | On the goggles: **Settings → About**. Any other version: stop here, do not update or downgrade for this mod |
| A USB-C data cable | The goggles' USB port to the computer |
| A Chromium browser | Chrome, Edge, Brave or Opera on a computer, or Chrome on Android (WebUSB). iPhone and iPad cannot connect |
| Windows only | The goggles' *BULK Interface (Interface 4)* needs the WinUSB driver once, with [Zadig](https://zadig.akeo.ie) (Options → List All Devices). [Steps](https://openofdm.org/help#windows-driver) |

## Easiest: openofdm.org

1. Switch the goggles on and wait for their menu. Close the Betaflight app, DJI Assistant and other tabs that use the goggles.
2. Open <https://openofdm.org/install>, connect the USB cable and press **Connect goggles**. The first time, the page asks before it opens ADB, the goggles' service connection. That ends with a restart.
3. Choose a version: the latest release, **dev** (for testers), an older one or a file of your own. **What will change** shows what the page will do. Your other mods stay, or the page tells you first.
4. Then one of the two:
   - **Install** keeps it. The page installs tinkerglass and OpenOFDM together. If it then shows **Start automatically**, press it. Without that, OpenOFDM is gone from the menu after a restart.
   - **Try the mod in RAM** (Goggles 3 only) lasts until the next restart.
5. Unplug USB. While the cable is in, the computer has the goggles' SD card.

**Update:** the same way, on the same page.

> [!NOTE]
> Do not take an update from tinkerglass.org. Its 0.4.0 has no OpenOFDM and would remove it.

The website also helps later. Your files are read in your browser and not uploaded.

| Page | What it does |
|---|---|
| [/recordings](https://openofdm.org/recordings) | Makes an MP4 of a lossless recording |
| [/logs](https://openofdm.org/logs) | Reads `open_ofdm.log`, from the goggles or from a file, and shows where the picture was bad |
| [/settings](https://openofdm.org/settings) | Changes the mod's settings with the goggles on the cable |

## The tinkerglass mod catalog (dev.tinkerglass.org)

The mod is also in tinkerglass' own catalog, marked *untrusted*: built by our GitHub Actions, not yet reviewed by tinkerglass. This site is tinkerglass' development build, so expect the odd hiccup.

1. Open <https://dev.tinkerglass.org/app/>, connect the goggles and install tinkerglass. If the page offers **Update** first, take it.
   If it refuses because of old mods ("legacy mods need an explicit repository or removal"), uninstall tinkerglass on the **More** page and install again.
2. **More → Developer mode** on, then tick **Show and install untrusted mods**. Tick it again after a reload of the page.
3. **Mods**: select **OpenOFDM** from **fpvdangy**, then **Preview**, then install. **Try** runs it until the goggles restart.

<img src="media/readme/catalog.png" alt="OpenOFDM in the catalog, marked Alpha and Untrusted" width="300">

## A. The ready-made download

Each [release](https://github.com/OpenOFDM/openofdm/releases) has `tinkerglass-mod.zip` for the Goggles 3 and `tinkerglass-mod-zv300.zip` for the N3. Install one on <https://openofdm.org/install> with **File**, or in the catalog app above with untrusted mods on.

The released tinkerglass 0.4.0 cannot take these files.

## B. Build it yourself

**You need:** git, Node.js 24 or newer, pnpm (`npm install -g pnpm`) and the Android NDK r25 or newer. If the NDK is not where Android Studio puts it: `export ANDROID_NDK_HOME=<the NDK's folder>`.

```sh
git clone https://github.com/tinkerglass-org/tinkerglass
# Use the local openofdm checkout on branch n3-1500.
cd tinkerglass
git checkout 11382c70
pnpm install
pnpm tg doctor            # says what is missing
pnpm tg dev pack --dir=../openofdm
```

This writes `out/tinkerglass-mod.zip` for the Goggles 3 and `out/tinkerglass-mod-zv300.zip` for the N3. Install the zip as in **A**.

Do not use tinkerglass' `v0.4.0` tag: OpenOFDM needs a newer one since v0.2.3.

**Update:** `git pull` in the OpenOFDM folder, then `pnpm tg dev pack` again.

## C. Try the `dev` branch

The next version before its release, for testers. Choose **dev** on <https://openofdm.org/install>. It can be a little older than the branch.

For the newest state build it as in **B**, but get the sources with:

```sh
git clone --branch dev https://github.com/OpenOFDM/openofdm
```

## Use

1. On the goggles open **Apps → OpenOFDM**.
2. Pick your channel or press **Scan**. **UP / DOWN** changes the channel; while there is a picture, press it twice.
3. **BACK** in the picture opens the channel list over it. There **BACK** goes to the menu on the left, and **BACK** twice, quickly, back to the picture. *Back to DJI* in that menu leaves the mod and brings the DJI radio back.

**Settings** and **Recordings** are in the channel list, below the bands. How to record and get an MP4: [README](../README.md#record-and-get-an-mp4). What each setting does: [SETTINGS.md](SETTINGS.md).

## Troubleshooting

More answers: <https://openofdm.org/help>.

| Problem | Try |
|---|---|
| No connection | Another cable or port (many cables only charge). Close the Betaflight app, DJI Assistant and other tabs that use the goggles: one program at a time can hold the USB port. An adb server holds it too: `adb kill-server`. Windows: the Zadig step above |
| OpenOFDM is not in the goggles' menu | A try is gone after a restart. If you installed it: connect the goggles on the [Install page](https://openofdm.org/install), press **Start the mods** and switch on **Start mods automatically** |
| OpenOFDM is not in the catalog | Turn on **Developer mode** and **Show and install untrusted mods** |
| The firmware is not supported | The goggles are not on `01.00.1600`. Do not go on |
| Black picture, no picture | In **Settings → Radio** set **Engine** to `DSP (recommended)` (the default), or to `E3T` for 540p60. For 720p60 you can also set **RF band** to `Wide` (with **Settings → More → Advanced settings** on). Press **BACK** and open the channel again. Channels L1 to L3 are too low for the goggles' radio. Check the VTX channel and power |
| Picture breaks up | Expected at distance. Check that **Engine** is `DSP (recommended)`, and the antennas and power of the VTX |
| Goggles stuck in the mod | **BACK**, then *Back to DJI* in the menu on the left. If nothing reacts: restart the goggles (a try in RAM is gone then) |

**Logs.** The easiest way is <https://openofdm.org/logs>. On the goggles: **More → tinkerglass → Logs**, then choose **OpenOFDM**. On the computer:

```sh
pnpm tg logs --mod=open_ofdm                                     # tinkerglass' log of the mod
adb shell cat /data/tinkerglass/run/open_ofdm/open_ofdm.log   # the mod's own log
```

Look through a log before you post it. Ask on [Discord](https://discord.gg/6zQ3ApQqKN) or in an [issue](https://github.com/OpenOFDM/openofdm/issues) with: goggles firmware, VTX, camera, video mode, channel, the settings you changed and what you saw.

## Remove it, back to stock

| You want | Do |
|---|---|
| The DJI radio back now | **BACK**, then *Back to DJI* in the list |
| End a try in RAM | Restart the goggles |
| Remove only OpenOFDM | **Remove OpenOFDM** on <https://openofdm.org/install>. tinkerglass and your other mods stay |
| Remove tinkerglass completely | **Remove tinkerglass and all mods** on the same page. It asks if the mods' settings go too. CLI: `pnpm tg uninstall` (`--purge` also deletes settings and data) |

tinkerglass never writes the stock system partitions, so after an uninstall the goggles run DJI's firmware as before.

## For maintainers: making download A

A tag `v<version>` builds both zips on GitHub and puts them into the release (see [TINKERGLASS.md](TINKERGLASS.md)). [`tools/pack.sh`](../tools/pack.sh) builds the Goggles 3 zip on your computer, the same byte for byte.
