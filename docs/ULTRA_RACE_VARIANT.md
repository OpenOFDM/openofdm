# OpenOFDM Ultra-Race Variant (`v0.2.3-ultrarace`, earlynerd 4-Antenna Calibrated RF + 4 Ultra-Low-Latency Levers)

This variant builds directly on the calibrated 4-antenna Race Mode build (`feat/race-mode-earlynerd-rf`) — preserving earlynerd's dual-port live RC calibration, factory Band 4 RFIC gain trims, analog DCOC, `-92 kHz` / `-58 kHz` LO offset, 4-antenna dynamic MRC weights, and 60 Hz / 90 Hz native OLED scanline matching — while adding **4 additional latency-elimination levers** to close the remaining gap toward hardware-minimum scanline-raced FPV latency.

> **Important Note on Verification:** Latency deltas below are based on pipeline physics and closed-loop `test/genlock_test.c` simulations; live hardware optical Glass-to-Glass (G2G) verification on DJI Goggles 3 (`240 fps` rig) is pending.

## The 4 Ultra-Race Levers

| # | Lever | Default | Escape Hatch (`dev.conf` / env) | Analytical Delta vs Race Mode |
|---|---|---|---|---|
| **1** | **Front-Buffer Beam Racing (`direct=1`)** | ON (60/90 fps; auto-off at 1080p30) | `direct=0` in `dev.conf` | **-1.2 to -1.75 ms** (removes `BEAM_LATCH` page-flip wait) |
| **2** | **Closed-Loop `media0_pll` Fractional Pixel-Clock Genlock (`pll_lock=1`)** | ON (Goggles N3: in the code, not tried on the goggles) | `pll_lock=0` in `dev.conf` | **-0.43 to -1.2 ms** (`GL_AHEAD` `680 -> 250 us`, zero thermal drift / zero mid-flight re-blanking) |
| **3** | **Zero-Hop Inline DSP Row Decode + Short-Spin `ps_wait` (`inline_row=1`)** | ON (DSP 4-ant front-buffer path; auto-falls back when USB ring depth >= 16 or `c2d` / `shot` / signal-loss recovery active) | `inline_row=0` in `dev.conf` | **-0.25 to -0.35 ms** (eliminates `ps_row` memcpy + `SYS_futex` wake + cross-core cache bounce) |
| **4** | **4-Symbol Single-Bank Sparrow2 USB Micro-Chunks (`S2_DEMOD_ULTRA_CHUNK`)** | ON (`4` syms = `156.4 us` @ 27M / `248.5 us` @ 17M; `1,920 B` normal / `2,368 B` with doubts, zero ZLP) | `OFDM_NO_ULTRA_CHUNK=1` (falls back to `8`-sym `312.9 us`), `OFDM_NO_FAST_CHUNK=1` (`32`-sym) | **-0.16 to -0.31 ms** (cuts AP->Host chunking latency in half again) |

**Combined analytical reduction vs Race Mode:** ~`2.1 – 3.5 ms` additional latency savings across `720p60` and `540p90 @ 90 Hz`, targeting **~11–13 ms** on `720p60` and **~8.5–10.5 ms** on `540p90 @ 90 Hz` (subject to independent 240 fps optical G2G verification).

## Safety & Fallbacks

1. **Receive-Only RF Integrity:** Strictly zero TXDFE or RFIC TX mutations. Preserves earlynerd's full dual-port RC calibration, factory Band 4 trims, analog DCOC, and `17/27 MS/s` auto-band LO offset.
2. **Hardware-Verified `media0_pll` Guard (`view/trim.c`):** Before mapping `/dev/mem`, verifies `/proc/device-tree/clocks/media0_pll` (`dji,clk-version == 32`, `dji,no-change-rate`, `M/N/P1/P2`, nominal rate). Writes only the 24-bit fractional register (`0.001 ppm/step`, clamped to `±200 ppm` inside `±250 ppm` `TRIM_MOST`, slew-limited to `4 ppm/tick`). Restores exact nominal `0 ppm` via `trim_own()` / `trim_close()` on `panel_set()`, `screen_own_rate()`, `screen_away()`, `screen_close()`, and crash signals (`SIGSEGV`/`SIGBUS`/`SIGABRT`). The Goggles N3 uses it too, with the same checks (not tried on the goggles).
3. **Zero-Race Inline Decode Gate:** Inline front-buffer decode only activates at frame start when `ps_idle(&w->ps)` guarantees `oo_pic` is asleep, `s2_radio_depth() < 16`, `direct=1`, `!c2d`, `!shot`, `!panel_hides()`, `!avi`, `mode->frame <= 600`, and `screen_front()` matches `shown_mode`. Any backlog, signal-loss recovery, resolution change, or DJI camera-view transition seamlessly falls back to `pic_worker_fn`.
4. **SHARERAM Budget (`ant4/hook/ap_ofdm.c`):** Ultra-chunk mode uses 4 TX slots at `0x1000` (`4 KiB`) stride (`0x73300000..0x73303fff`), leaving `48 KiB` below `GPRE` (`0x73310000`) untouched.

## Telemetry Fields Added to `open_ofdm.log`

- `inl=<N>`: number of frames decoded via the zero-hop inline DSP front-buffer path in the 2 s window.
- `pll=<±X.X>ppm`: active closed-loop `media0_pll` fractional pixel-clock trim when `pll_lock` is engaged.
- `chunks/2s=<N>`: automatically reflects `4`-symbol chunks (~`12,784/2s` at 27 MS/s, ~`8,050/2s` at 17 MS/s) when `S2_DEMOD_ULTRA_CHUNK` is active.

## Ultra at 3.25 ms

`DSP ultra` now also turns on three changes on the goggles' side and a later genlock percentile. Each has its own `dev.conf`
key, so any one can be turned off again (`lat_pin=0` and so on). Measured on Spacebug's photodiode bench, 720p60
([RESULTS.md](RESULTS.md#dsp-ultra-with-the-timing-changes-spacebug-26-and-27-dec)): first change **5.03 → 3.249 ms** (installed on the goggles), HDZero
goggles 3.823 ms on the same bench.

| Change | `dev.conf` | What it does | Measured |
|---|---|---|---|
| **Threads on cores of their own** | `lat_pin=1` | The receiving thread (DSP rows and their decode) alone on core 3, the USB reader on core 2, the picture threads on core 1, HUD and OSD on core 0. Looked at again every 3 s. Before, the decode thread (94 % of a core) was preempted about 2,900 times a second by the reader and picture threads | **−1.2 ms**, the largest |
| **USB interrupt beside the reader** | `lat_irq=1` | Every interrupt on the G3 starts on core 0. The USB host controller's (`xhci-hcd`) goes to core 2, where the reader waits for it, through `/proc/irq/N/smp_affinity`. Not put back on exit; a restart of the goggles does | Torn pictures halved |
| **Panel scan matched to the rows** | `lat_match=1` | With `pll_lock` the PLL takes up a rate a little off, so `gl_timing` picks the line count that makes the panel scan as fast as rows come in over the air (within 150 ppm) instead of the one nearest the camera's rate. A faster panel only waits on its last rows | **−0.35 ms**, refresh start spread 0.47 → 0.11 ms |
| **Genlock percentile** | `pll_pct=95` (was 90) | The sync goes after 95 % of what pictures needed instead of 90 % | Fewer torn pictures for little latency |
| **Receiving threads above DJI's** | `lat_prio=1` | The receiving thread at real-time priority 40, the USB reader at 41 (were 6 and 10). DJI's own real-time threads (camera, MIPI, sockets, DSP messages, 23 to 49) may run on every core and preempted both: a row then waited up to 1.3 ms for the core. Threads the receiving thread starts afterwards go back to 6 | Torn 0.30 → 0.04 % (30 min), −0.04 ms |
| **Margin 150 µs** | `pll_ahead=150` with `lat_prio` (250 without) | With rows no longer waiting for the core, less margin is needed; 100 µs tears 0.42 % | 0.045 % torn (30 min), **−0.09 ms** |
| **The two seconds' line between pictures** | none | The stats line and the home status took 0.35–0.45 ms of the receiving thread every 2 s (the home status also with the logs off). Now right after a picture ends, in the 17 symbols (0.66 ms) before the next one's rows | Most of the remaining torn pictures |

`lat_match` acts only with `pll_lock` (on in ultra). `lat_pin` and `lat_irq` change only open_ofdm_view's own threads and
the one interrupt; nothing is written to `/system`, `/vendor` or flash. `DSP (recommended)` and `DSP race` are unchanged.

Measured 2026-12-28 on the photodiode bench (A-B-A, 150 flashes an arm, level 13 / 50 / 300 ms) and in 30-minute soaks counted
with `race_log=1 rx_log=1`. The radio itself, timed in the extra reception log (stall words 26 to 30), never fell more than about
210 µs behind in those soaks: the torn pictures came from the goggles' side.

**Chunks sent a bank earlier (`S2_ULTRA_EARLY`, in the ultra radio images `assets/ap_ofdm4f2.bin` and the extra-log
`ap_ofdm4fl2.bin`).** In ultra a chunk waited for its last DSP step (ROT_SLICE) in the next bank's batch and went to USB two
banks after it came. Now the AP kicks that step on its own as soon as the DSP is free, it runs while the AP waits for the next
samples, and the chunk goes out the moment it is done. The 8- and 32-symbol modes are unchanged (the code is only in the ultra
path). −0.13 ms in A-B-A; with the line between pictures, 0.026 % torn over 30 minutes at `pll_ahead=150`.
The two images are built from the source they shipped from before (449c31a's `fw/ant4`, NDK r28.2, its build stamp kept) with
only this change, not from dev's newer `fw/ant4` headers: without `S2_ULTRA_EARLY` that source gives the old images byte for byte.

Tradeoffs: core 3 is reserved for the receiving thread, so work added to it (lossless recording, for instance) takes the gain
back; recording was off in the soaks. The remaining torn pictures (about 0.25 %; 0.36 % in the 26 Dec soaks) come mostly from the radio sometimes holding a
chunk for up to 1.3 ms; `pll_ahead=420` cuts them to about 0.11 % for +0.44 ms.

The same build also decodes the sequence and block-check of each symbol with NEON (`view/bad_carriers.h`,
`view/ofdm_rx_dsp.c`): bit-exact against the C versions (`test/seq_bc_test.c`), less time on the receiving core.

### On the Goggles N3

Latency not measured. Run once on one N3: `lat_irq` moved the interrupt to core 2, and with *Panel at camera rate* on the
panel locked to the camera. The NEON decoding and `pll_pct=95` apply as they are. `lat_pin` and `lat_irq` are
on with `DSP ultra` as on the Goggles 3. The N3 has four cores too and its USB interrupt is also `xhci-hcd`, on core 0; it
blocks `/proc/interrupts`, so `lat_irq` looks in `/proc/irq` (it says so in the log when it moves the interrupt). Whether the
N3's threads have the same names is not checked. `lat_match` has no effect: the N3's panel
timing stays as DJI set it, only its clock is trimmed. The figures above are from the Goggles 3.
