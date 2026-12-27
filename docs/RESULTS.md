# Results

Bench and flight results, collected from the people who measured them. Every bench has one or two pairs of goggles. Treat them as a guide, not a spec. All at HDZero `720p60` unless noted.

## Latency

**Do not compare numbers from different tables.** Each bench starts and stops the clock at another point. Compare rows of one table.

- **First change:** the first light on the screen moves. **Half:** 50 % brightness. **Full:** 90 % brightness.
- **Mid-screen:** from a line entering the transmitter to that line at 50 % brightness, without a camera.

### Overview

| Build | Compared with HDZero goggles on the same bench | Bench |
|---|---|---|
| v0.2.0 to v0.2.3, `DSP` | about 3.4 to 3.6 ms later | Spacebug, light sensor |
| `dev` 26 Dec, `DSP` / `DSP race` / `DSP ultra` | about 2.0 / 1.0 / 0.9 ms later | Spacebug, light sensor |
| `DSP ultra` with the timing changes (this pull request), installed on the goggles | about 0.57 ms earlier | Spacebug, light sensor, dark room |
| `DSP` with *Panel follows the camera* | about 3 ms later (HDZero Goggles V2) | koorya, camera on every frame |

The newest build has been measured on one bench only. `DSP race` and `DSP ultra` are test engines for Goggles 3.

### `DSP ultra` with the timing changes (Spacebug, 26 and 27 Dec)

LED in front of the drone's camera, light sensor on the eyepiece (one sample every 12 µs), dark room, same drone and sensor position for both goggles. `DSP ultra` with the timing changes in this repository (thread pinning, the USB interrupt beside the reader, panel lines matched to the rows, `pll_pct=95`), installed on the goggles and measured 27 Dec. Mean of the red, green and blue medians, 95 % interval in brackets.

| | Goggles 3, OpenOFDM (300 flashes) | HDZero goggles (75 flashes) |
|---|---|---|
| First change | **3.249 ms** (3.237–3.271) | **3.823 ms** (3.753–3.914) |
| Half | 7.69 ms (7.54–7.89) | 9.13 ms (8.91–9.36) |
| Full | 12.42 ms (12.18–12.70) | 15.30 ms (14.79–16.06) |
| Spread of first change (sd) | 0.139 ms | 0.268 ms |

- The same build run from RAM earlier measured 3.267 ms (3.260–3.285). The 26 Dec development version of these changes measured 3.314 ms (3.299–3.324), and 3.305 to 3.358 ms over twelve runs in two 30-minute tests, with no drift. The installed build has not had a 30-minute test yet.
- Half and full brightness depend on where the flash falls in the camera's frame (two groups about 1.5 ms apart, the same on HDZero's goggles), so they move more between runs than the first change.
- Before these changes the same setup measured 5.028 ms.
- About 0.25 % of the pictures had a late band of rows (0.36 % over the 30-minute tests on 26 Dec).
- With the room light on, the same evening's runs read 5.9 to 6.9 ms. Spacebug found that room light shifts the sensor's readings, so only the dark runs count.
- Only `720p60` was tested, without recording.

Details: [white paper](https://spacebug.dev/whitepaper.html), [blog post](https://spacebug.dev).

### Engines (Spacebug)

Same light sensor bench, 100 flashes per colour, only the engine changed between runs. The HDZero row is that bench's best earlier run (24 Dec, 20 flashes per colour).

**26 Dec, `dev` 1337c01** (with [#18](https://github.com/OpenOFDM/openofdm/pull/18) to [#22](https://github.com/OpenOFDM/openofdm/pull/22)). First change is the mean of the red, green and blue medians.

| Engine | First change | 10–90 % of flashes | Half | Behind HDZero |
|---|---|---|---|---|
| `DSP ultra` | 4.99 ms | 4.50–5.87 | 11.56 ms | +0.85 ms |
| `DSP race` | 5.18 ms | 4.67–6.05 | 11.77 ms | +1.04 ms |
| `DSP (recommended)` | 6.18 ms | 5.68–7.01 | 12.71 ms | +2.04 ms |
| HDZero goggles | 4.14 ms | 3.76–4.57 | 9.82 ms | – |

**25 Dec, [#17](https://github.com/OpenOFDM/openofdm/pull/17).** First change is the median of all flashes, white included. Counted like the table above: 5.20 / 6.38 / 7.36 ms.

| Engine | First change | 10–90 % of flashes | Half | Behind HDZero |
|---|---|---|---|---|
| `DSP ultra` | 5.25 ms | 4.74–6.09 | 11.80 ms | +1.11 ms |
| `DSP race` | 6.77 ms | 5.72–7.80 | 13.27 ms | +2.63 ms |
| `DSP (recommended)` | 7.69 ms | 6.72–8.74 | 13.89 ms | +3.55 ms |
| HDZero goggles | 4.14 ms | 3.76–4.59 | 9.82 ms | – |

With the IQ stream running, `DSP ultra` read 7.80 ms. Switch it off to fly or measure.

### Every version (Spacebug, 25 Dec)

Same bench, 100 flashes per colour, median of all flashes.

| Build | First change | 10–90 % of flashes | Half | Behind HDZero |
|---|---|---|---|---|
| v0.2.3 | 7.49 ms | 6.59–8.49 | 13.99 ms | +3.35 ms |
| v0.2.2 | 7.75 ms | 6.74–8.76 | 14.14 ms | +3.61 ms |
| v0.2.1 | 7.73 ms | 6.75–8.80 | 14.12 ms | +3.60 ms |
| v0.2.0-experimental | 7.77 ms | 6.76–8.81 | 14.07 ms | +3.63 ms |
| HDZero goggles | 4.14 ms | 3.76–4.59 | 9.82 ms | – |

<details>
<summary>Development builds from the same run</summary>

| Build | First change | 10–90 % of flashes | Half | Behind HDZero |
|---|---|---|---|---|
| Glassline race-ultra (became `DSP ultra`) | 5.32 ms | 4.82–6.16 | 11.78 ms | +1.19 ms |
| Glassline race (became `DSP race`) | 6.45 ms | 5.56–7.48 | 12.90 ms | +2.31 ms |
| Capture v023 (IQ capture) | 7.80 ms | 6.82–8.84 | 14.18 ms | +3.66 ms |
| Capture v026 (sessions) | 9.28 ms | 8.12–16.86 | 15.94 ms | +5.14 ms |
| Tester logger ([#13](https://github.com/OpenOFDM/openofdm/pull/13)) | 9.32 ms | 8.11–24.08 | 16.24 ms | +5.18 ms |
| Capture v024 (IQ + video) | 9.34 ms | 7.98–16.53 | 15.95 ms | +5.20 ms |
| Capture v025 (logs) | 12.13 ms | 11.00–13.19 | 18.61 ms | +7.99 ms |

Builds that stream or log a lot show some pictures one frame late. Two 0.1.0 builds and Glassline main gave no picture to time.

</details>

### Every frame, without a camera (koorya)

A signal generator replaces the drone's camera and feeds an HDZero AIO. A camera at the eyepiece, in step with the signal, times every frame. Mid-screen, 5658 MHz.

| Goggles and build | Mean | 1–99 % of frames | Length | Notes |
|---|---|---|---|---|
| [HDZero Goggles V2](https://lab.kdf.kz/hdzero_goggles_v2/hdzero/) | 2.35 ms | 2.0–2.8 | 30 min | no drift; about 53 pictures a minute repeated and the next one skipped |
| [HDZero BoxPro+](https://lab.kdf.kz/boxpro_plus/hdzero/) | 6.5 ms | 3.5–11.0 | 6 min | about 4 ms to white, 8–9 ms to black |
| [0.2.4-panel-follow](https://lab.kdf.kz/tinkerglass/open_ofdm/0.2.4-panel-follow/) (koorya's build) | **5.3 ms** | 5.1–5.4 | 30 min | no drift; one picture repeated and one skipped |
| [v0.2.3](https://lab.kdf.kz/tinkerglass/open_ofdm/0.2.3/), *Panel at camera rate* | 5.4 ms at the start | – | 6 min | grows about 0.5 ms a minute |
| [v0.2.2](https://lab.kdf.kz/tinkerglass/open_ofdm/0.2.2/sweep/), *Panel at camera rate* | 12.0 ms | 3.7–19.9 | 45 min | grows 0.41 ms a minute; steady 12.3 ms with the setting off |
| [v0.2.2](https://lab.kdf.kz/tinkerglass/open_ofdm/0.2.2/), panel at 100 Hz | 20.4 ms | 16.1–26.1 | 3 min | |
| [0.1.0](https://lab.kdf.kz/tinkerglass/open_ofdm/0.1.0/), panel at 100 Hz | 23.9 ms | 18.8–29.4 | 2 min | |

`DSP race`, `DSP ultra` and Spacebug's newest build are not measured on this bench yet.

### Drift

- Up to v0.2.3, *Panel at camera rate* set the panel's clock once, a little too slow. The delay grew by 0.4 to 0.5 ms a minute, and after about 35 minutes pictures repeated and skipped for about 2 minutes (koorya).
- *Panel follows the camera* fixes it: 30 minutes without drift (koorya), and two 30-minute tests without drift on Spacebug's newest build.
- With *Show sync offset* on a bench, j4sper saw about 0.1 ms every 10 seconds on `DSP` and `DSP 16-bit` with *Panel follows the camera* off, and none with it on or with `DSP ultra`. After a reconnect the offset was once about 10 ms on `DSP 16-bit`.

### Another tester (Mads Tech, 23 Dec)

Filmed at 1000 fps and counted by hand, six runs each. Probably v0.2.2.

| Mode | First pixel | Full frame | HDZero goggles, first / full |
|---|---|---|---|
| `720p60` | 15–17 ms | 31–33 ms | 4 / 17 ms |
| `540p90` | 6–14 ms | 15–24 ms | 2 / 14 ms |

These are clearly slower than on the other benches. The log showed that the panel was not in step with the camera, which was fixed afterwards. Not measured again yet.

### First light sensor runs (Spacebug, 23 and 24 Dec)

One pair of goggles after the other, so a different sensor position can shift a result.

| Run | First light | Half | Full |
|---|---|---|---|
| 23 Dec: 0.2.3 development build, 30 flashes | 8.5 ms (10 %) | 15.1 ms | 22.3 ms |
| 23 Dec: HDZero goggles, 30 flashes | 4.5 ms (10 %) | 9.8 ms | 17.3 ms |
| 23 Dec: DJI O4 Lite on Goggles 3, 30 flashes | – | 61.3 ms | – |
| 24 Dec: OpenOFDM, build not noted, 80 flashes | 11.76 ms | 18.98 ms | 27.12 ms |
| 24 Dec: HDZero goggles, 80 flashes | 4.36 ms | 10.50 ms | 20.27 ms |
| 24 Dec: first race build, 80 flashes | 6.03 ms | 12.54 ms | 21.15 ms |

On 24 Dec "full" is the first full response, not 90 %.

### Both goggles in one 240 fps clip

![Latency of OpenOFDM compared with HDZero Goggle 2](media/results/latency-vs-hdzero.png)

Each flash gives one difference, so the camera's random frame wait (0 to 16.7 ms) cancels out. Only the difference is meaningful. Engine `DSP`, 4 antennas.

| Test | Behind HDZero | Flashes |
|---|---|---|
| Spacebug, 0.1.0 "setup D", R1 | +2.6 ms (± 0.5) | 23 |
| DangyFPV, before v0.2.0, flashlight, R5, lossy DVR | +2.6 ms | 72 |
| DangyFPV, before v0.2.0, flashlight, R5, lossless DVR | +4.7 ms | 74 |
| Spacebug, v0.2.2, DVR off, 21 Dec | +4.7 ms | 205 |
| Spacebug, v0.2.2, lossless DVR, 21 Dec | +4.9 ms | 207 |
| Spacebug, 0.2.3 development build, DVR off, 22 Dec | +3.9 ms, repeat +3.8 ms | 207 each |
| Spacebug, 0.2.3 development build, lossless DVR, 22 Dec | +4.9 ms | 207 |

Lossless recording cost 0.1 ms on v0.2.2 and 1.1 ms on the 0.2.3 development build in Spacebug's runs. The flashlight test cannot separate it.

<details>
<summary>First engine comparison (Spacebug, 20 Dec)</summary>

![Latency with an LED flash, setup D](media/results/latency-led-flash.png)

8×8 LED panel from dark to full white, Pixel 8 Pro at 240 fps, R1, median over 20 to 23 flashes ([#1](https://github.com/OpenOFDM/openofdm/pull/1)). The times include the drone camera's frame wait.

| Setup | Latency |
|---|---|
| `E3T`, receiver v4 | 24.6 ms |
| `E3T` | 17.1 ms |
| `DSP`, 4 antennas, weights that follow | 12.6 ms |
| The same with #1 ("setup D") | 11.0 ms |
| Setup D again, newer build | 13.0 ms (HDZero goggles in the same clip: 12.0 ms) |

</details>

## Picture quality in flight

From flight log analysis before v0.2.3, channel R5. Share of 2-second windows that were clean:

| Mode | Clean | Bad |
|---|---|---|
| DSP, 4 antennas + Hide | 88 % | 8 % |
| Hide rows | 88 % | 11 % |
| E3T + Hide | 0 % (unflyable) | – |

Earlier builds on R1 reached 52–65 % clean.

## Recording

Lossless recording dropped **0 frames** in all test flights.

## Measure it yourself

- Put both goggles in front of the phone and film them in the **same** 240 fps clip. Compare per flash, not separate averages.
- An LED (or a monitor) switching from dark to full white is cleaner than a flashlight. [Spacebug](https://github.com/SpaceBug199)'s bench (ESP32-S3 8×8 LED firmware, Pixel 240 fps capture app, analyzers and an audit) is in [#1](https://github.com/OpenOFDM/openofdm/pull/1) and on the `dev` branch (`tools/g2g_bench`).
- Lock exposure and focus on the phone before recording.
- Use many flashes (50+) and report the **median** difference.
- Note the channel, resolution, engine, DVR mode, IQ stream and build.
- With a light sensor on the eyepiece, measure in a dark room and put the sensor in the same place on both goggles.

Share your results in Discord: https://discord.gg/6zQ3ApQqKN
