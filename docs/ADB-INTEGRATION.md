# OpenOFDM integration test for Goggles N3 01.00.1500

The default run measures the OpenOFDM settings page and channel picker, runs a real scan,
then opens the receiver 15 times. Each of the five engines runs with each of the three
display settings. Allow several minutes for the full run, including radio restarts.

## Prepare the bench

1. Use an idle N3 with Tinkerglass and OpenOFDM enabled. Close the viewer, Analog and any
   open menus. Keep the goggles and transmitter on the bench, with cooling. The test
   temporarily takes over the display and restarts the receiver in RAM.
2. Use one OpenOFDM transmitter on a permitted channel and power. Use **720p60** for
   the complete matrix. Keep its channel, position and power constant throughout.
   The script only tunes the receiver. Leave the controls alone while it runs.
3. Connect via USB with root ADB enabled. Close any web app using the USB device.
   Remove the card with `OPENOFDM/test.txt` if present. Its overrides can change the
   receiver and invalidate the comparison.
4. Use the [N3 build environment](BUILD-N3.md), Python 3 and a current Android platform-tools
   installation. Run these commands from the OpenOFDM checkout. Set `CHANNEL` to your
   transmitter's channel label before using the commands.

```sh
python3 tools/adb_integration.py build
python3 tools/adb_integration.py plan --channel "$CHANNEL"
python3 tools/adb_integration.py run --channel "$CHANNEL"
```

`build` assumes the mod is two directories below Tinkerglass. Otherwise supply
`build --tg /path/to/tinkerglass`. It builds a temporary copy with `OPENOFDM_BENCH`
and writes `out/integration/bench-zv300.zip`. Rebuild after source changes.
This archive is only for the runner. It contains two executables, assets and a version
marker. The installed mod, menu configuration and normal release archive stay in place.

`plan` works offline. `run` checks the N3 build, stock radio service and USB device,
then stages the files under a unique `/data/local/tmp/ofdm-*` directory. It uses private
per-case settings, channel memory, scan results and logs. The settings page reads the
installed schema and current preferences. The injected navigation only changes tabs
and focus. The viewer shares the normal viewer lock. Each run has an on-device timeout.
The runner checks that the stock radio returns between cases and removes its staging
directory on exit. On USB loss or an interrupted process it may have to leave that directory
in place. Reconnect and verify that the viewer and scanner have exited before cleanup.

## Measurements and checks

| Test | What is measured |
|---|---|
| DSP, DSP 16-bit, DSP race, DSP ultra, E3T | Actual receiver and frequency, tuning sample rate and gain, mode, lock samples, EVM, completion rate and startup from viewer entry to the first complete, unhidden picture |
| DSP antennas and losses | A0–A3 RMS, gain, SNR and averaged dBm, demodulation rate, symbol power, lost symbols, skips, resets, ring drops, short and lost pictures |
| E3T antennas and losses | Shared gain, antenna selector, four raw power readings, peak, cyclic prefix, pilot, carrier offset, overruns, ring loss and queue drops |
| Output dimensions | Fullscreen 1920 pixels wide, 4:3 at 1440 pixels wide, native at the source dimensions. Scaled height can be 1072–1080 for whole-row output. Every completed picture is checked after a one-second settling interval. |
| Channel picker and settings | CPU while idle for four seconds and during 24 navigation events, time to first menu submission, median, p95 and maximum time from synthetic key dispatch through the next successful `tg_ui_present` |
| Scan | OK to first progress submission, wall time and CPU through the result redraw, all 17 saved channel results, signal hit and the channel chosen by the menu |

CPU is process CPU time divided by elapsed time, with 100% equal to one core. The scanner
child is measured separately after it exits. Other processes such as the display compositor
are excluded. The key events are injected inside the test app at 150 ms intervals plus
redraw time. Latencies exclude USB, physical button polling and panel scanout.

The viewer allows 25 seconds for the first picture, then measures for 10 seconds by
default. Each gap over 100 ms is counted, including a stall at the end. The longest gap
may be at most 1000 ms by default. Signal and decoder counters come from the receiver's
roughly two-second status reports and may omit a final partial interval. Lock losses
count observed locked-to-unlocked transitions. Keep the transmitter on throughout
for repeatable comparisons.

The N3 default weighting can make the 16-bit option fall back to 8 bits. Only the
16-bit case uses `weights=Faster` in its temporary development settings. It requires a
wideband signal. The suite checks which engine actually started and enables race
logging so the same counters are available for comparison.

By default the 4:3 case supplies the camera's 4:3 flag to the normal aspect selection
function. This checks output geometry on a single transmitter. Use `--real-43` with
a camera sending 4:3 to check the received flag too. A fixed 1080p30 source always
selects 16:9 in camera mode.

## Repeat or narrow a run

```sh
python3 tools/adb_integration.py run --channel "$CHANNEL" --only menus --repeat 3
python3 tools/adb_integration.py run --channel "$CHANNEL" --only video --engine e3t --engine dsp --gain 12 --seconds 30
python3 tools/adb_integration.py run --channel "$CHANNEL" --only video --aspect 4:3 --real-43
```

`--serial` selects a device. `--gain` sets the initial gain before automatic adjustment.
`--band` accepts `auto`, `wide` or `narrow`. Optional limits are `--max-gap-ms`,
`--max-startup-ms`, `--max-menu-ms` (navigation p95) and `--max-menu-cpu` (each phase,
menu process only). CPU and UI latency are reported without performance limits by default.

Read `out/integration/<UTC timestamp>/report.md` for the tables, `summary.json` for all
metrics and thresholds, and each case's `.log` for the original output. The exit code
is 0 for a pass, 1 for failed checks and 2 for a setup or execution error. An interrupted
suite has `complete: false`. Review logs for private data before sharing.

## Offline verification

`python3 tools/test/test_adb_integration.py` runs the trial scripts using a C compiler,
the N3 settings reader, the timing probes and simulated RF, UI and clock inputs.
It also exercises failure reporting and cleanup. Hardware measurements require a live run.
