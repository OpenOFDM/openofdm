# Lossless recordings to a video, on the goggles

**State:** the Goggles 3 encoder makes a good MP4 of test pictures, 57 a second at 720p, beside DJI's media server
([probe](#the-probe), 2026-12-24). Two real 720p60 recordings were converted from the menu
there and play on a Mac; the longer one (569 MB, a 70 s video) took between two and two and a half minutes, with a live
view of the goggles running beside it. N3: nothing tried.
On a computer, `tools/cells2video.py` does the same job.

What it does: reads `OFDM_nnnn.cells` from the card, hides broken blocks as *Glitch cleanup* is set, draws the OSD and the HUD in
as they were in flight (the recording says it, `view/cells_hud.h`; one made before that gets the OSD as it is set now),
makes the pixels square, encodes, and writes the video next to the recording. The recording is only ever read.

## Try it

**Apps → OpenOFDM → Recordings**, below OSD. The last recording is on top; RIGHT, then **Export MP4** converts it, BACK stops. `convert=0` in
[`dev.conf`](SETTINGS.md#development-devconf) hides the page.

On the N3 the button says **Export MOV** (Motion JPEG): the H.264 encoder has not been tried there. To try it, run the
[probe](#the-probe) first. The N3's page has not been tried on the goggles yet.

| `convert=` | Makes | With |
|---|---|---|
| `1`, `auto` | `.mp4`, or `.mov` if the H.264 encoder cannot be had | `h264`, then `jpeg` |
| not set | Goggles 3: as `auto`. N3: as `jpeg` | |
| `h264` | `.mp4` (H.264) | the goggles' encoder through OpenMAX (`view/venc_omx.c`) |
| `jpeg` | `.mov` (Motion JPEG) | the processor (`view/jpeg_sw.c`) |
| `ienc` | `.mov` (Motion JPEG) | the goggles' JPEG encoder (`view/venc_ienc.c`), as the AVI recorder on the N3 |

A Motion JPEG file is **not an MP4** and is never called one: the pages say MOV.

By hand, over USB: `open_ofdm_view convert --last --backend jpeg` (all options: `view/convert_run.h`).

## How it behaves

- **Rate:** every picture goes where its time stamp puts it at the camera's 60, 90 or 30 a second, as in `tools/cells.c`
  (both use `view/cells_read.h`). Missing pictures show the last one; a hole of more than 60 s is left out.
- **Size:** 1280x720, 960x536 (540p), 1920x1080. The recording does not say if the camera was 4:3; it is taken for 16:9.
- **Colours:** H.264 in BT.709, limited range; JPEG as the camera sends them (BT.601, full range).
- **Files:** `OFDM_0006.mp4`; if there is one, `OFDM_0006-v2.mp4`. Above 3.9 GB it goes on in `_2`. It is `.part` until it is
  whole. Stop, error or a full card leave nothing; what a crash left is deleted at the next start.
- **Refused:** while OpenOFDM or Analog receives, while DJI's recorder writes, battery below 20 % and not charging, not
  enough space (300 MB stay free), a second conversion.
- **Ended:** when one of these begins, battery below 10 %, card full or gone. OpenOFDM opened meanwhile wins.
- **Waits:** from 80 °C on the hottest sensor until 72 °C. The Goggles 3 have no thermal zones (until 2026-12-30 it never waited there); it
  reads `f8046000.omc/temp0` and on instead: 37 °C after power-on, 58 °C after several conversions. **These two numbers are guesses**, to be set from a real run.
- A battery level or temperature that cannot be read does not stop it; the log says so.

## Where the time goes

A real 720p60 export (Goggles 3, 2026-12-24, 478 pictures) took 52 ms a picture: decode 11.1, draw 10.4, encode and write 30.8.
Most of the
last was not the encoder: its output was searched for start codes byte by byte, three times, in memory that is slow to read. Now
it is copied once and the copy is looked at; scaling and the luma's colour step use NEON.

Reading, drawing and encoding now go on at once (`view/cells_convert.c`), and the encoder is told 120 pictures a second for a video
of 60: its clock goes by that (200 to 280 MHz, 9.9 to 6.1 ms a picture; 240 is refused). The file has its own times.

Goggles 3, 2026-12-30, 348 pictures of a real 720p60 recording, by the converter alone from the USB shell, files on the internal memory:

| | A picture, all | decode | draw | encode and write |
|---|---|---|---|---|
| before | 47.5, 48.1 ms | 8.8, 9.4 | 7.7, 7.8 | 27.7, 27.1 |
| output copied once, NEON | 20.2 to 20.4 ms | 7.9 to 9.5 | 3.3 to 4.4 | 3.7 to 4.3 |
| and all at once | 12.0 to 14.9 ms | 6.7 to 7.0 | 3.6 to 3.7 | 7.1 to 7.7, meanwhile |

From the menu and the card, the second state: OFDM_0087, 6138 pictures (102 s, 1.06 GB) in 105 s, with a live view of the goggles running
over USB. Such a view takes much of the processor: with it the last state needed 17 to 21 ms a picture. The last state, without it:
OFDM_0086, 381 MB, 2199 pictures (36.7 s) in 26.2 s, 11.9 ms a picture (from the encoder's clock in the kernel log). While it runs, a
line every 10 s in `open_ofdm.log` tells its pace, the temperature and how busy the processor is.

What is left is the processor: some 20 ms of its time a picture, and DJI's own programs keep about one of the four cores busy. Scaling each
row right after decoding it did not help (12.7 to 15.8 ms).

Two runs of the same program do not give the same file: the encoder's choice, not ours; the pictures it is given are the same as before,
bit for bit. The log line `venc: h264, ...` at the end tells wait, copies and writing apart.

## The encoders compared

Measured on an Apple M5 Pro, one thread, 1199 pictures of a real, noisy 720p60 night flight. PSNR is luma against the
picture that went in. The columns for the goggles are **estimates**: 18 times the Mac's time, from decoding (0.54 ms on the
Mac, some 10 ms on a core of the goggles), spread over four cores where the encoder can.

| | Mac, a picture | Size a minute | PSNR | Goggles, a minute of 720p60 | Plays |
|---|---|---|---|---|---|
| **Hardware H.264** (OpenMAX) | not run | 125 MB as set (16.6 Mbit/s) | not measured | about 1 min (Goggles 3, 300 test pictures: 17.6 ms each) | everywhere |
| **Hardware JPEG** (`ienc`) | not run | about 470 MB (N3: 130 KB a picture, synthetic) | not measured | the encoder alone 4.8 ms a picture (Goggles 3) | as JPEG |
| **Processor JPEG**, quality 85 | 2.1 ms | 460 MB | 44.7 dB | about 1 min | QuickTime, VLC, editors; many phones and web pages do not |
| Processor JPEG, quality 75 | 1.9 ms | 342 MB | 41.7 dB | about 1 min | the same |
| x264 `ultrafast` | 3.4 ms | 123 MB | 39.4 dB | 1 to 1.5 min | everywhere |
| x264 `veryfast` | 12.9 ms | 124 MB | 40.8 dB | 4 to 5 min | everywhere |
| minih264, speed 10 | 2.4 ms | 111 MB | 37.2 dB | 2 to 3 min (one thread) | everywhere |

The recording itself is 620 MB a minute.

- **x264** is GPL-2.0-or-later, which this mod's AGPL-3.0 can take, but the source is large. **openh264** (BSD-2) was not
  measured. **minih264** is one CC0 file of 12,000 lines and the worst picture here. H.264 is also covered by patents,
  whoever writes the encoder. None of the three is in the repository.
- **Recommendation:** hardware H.264 if the probe says yes. If not, x264 `ultrafast` as a library of its own is the way to a
  real MP4 on the goggles; Motion JPEG is only the stopgap that works without it.

Checked: ffmpeg and macOS' own player framework (QuickTime's) decode every picture of a 70 s Motion JPEG `.mov` from this
converter, and of `.mp4` files whose H.264 came from x264 and minih264 through `view/mov_write.c`.

## The probe

`tools/venc_probe` answers the open question. It is one program for the USB shell of both goggles; nothing is installed.

```sh
ANDROID_NDK_HOME=<Android SDK>/ndk/28.2.13676358 tools/venc_probe/build.sh <tinkerglass checkout> <output folder>
cd <output folder>
D=/data/local/tmp/vprobe
adb -d shell "mkdir -m 700 $D" && adb -d push venc_probe $D/ && adb -d shell "chmod 700 $D/venc_probe"
```

**Stage 1, only looks.** Opens no device, loads no library:

```sh
adb -d shell "$D/venc_probe look" | tee look.txt
```

It lists the device nodes with owner and label, the libraries' exports for `venc`, `ienc` and `OMX` (read from the file), DJI's
own test tools, who has the encoder open, its interrupts, memory and temperatures. Go on only if `libOmxCore.so` has
`OMX_Init` and `OMX_GetHandle`, and `libOmxVC8000Enc.so` is there.

**Stage 2, encodes.** OpenOFDM, Analog and DJI's live view closed, no recording. In this order, each only if the one before
said `RESULT ... ok` (the first: `opens and closes`):

```sh
adb -d shell "cd $D && timeout 90 ./venc_probe encode --yes --codec h264 -n 0"      # open, port data, close
adb -d shell "cd $D && timeout 90 ./venc_probe encode --yes --codec h264 -n 5"
adb -d shell "cd $D && timeout 90 ./venc_probe encode --yes --codec h264 -n 300"    # speed
adb -d shell "cd $D && timeout 90 ./venc_probe encode --yes --codec jpeg -n 60"     # N3 known to work; Goggles 3 not
adb -d shell "cd $D && timeout 90 ./venc_probe encode --codec sw -n 120"            # the processor, for the estimates above
adb -d shell "$D/venc_probe look" | tee after.txt                                    # nothing of ours still open
adb -d pull $D/venc_probe.mp4 . ; adb -d pull $D/venc_probe.h264 .
adb -d shell "rm -r $D; ls -A /data/local/tmp"
```

Then see that DJI's own recording still works. If it does not: restart the goggles.

The work is done in a child process. If it hangs it is ended after 30 s and more, and the kernel closes its devices.
Whether the encoder's firmware takes a hard end well is not known: that is why `-n 0` comes first.

**Is the picture right?** On the computer (the first line builds the same pictures; about 40 dB is good, below 25 means a wrong
stride or colour order):

```sh
./venc_probe-host pattern -n 300 > p.nv12
ffmpeg -i venc_probe.mp4 -f rawvideo -pix_fmt nv12 -s 1280x720 -framerate 60 -i p.nv12 \
  -lavfi "[0]settb=1/60,setpts=N,format=yuv420p[a];[1]settb=1/60,setpts=N,format=yuv420p[b];[a][b]psnr" -f null -
```

### What the answers mean

| Seen | Then |
|---|---|
| H.264 `ok`, PSNR good | `convert=h264` in `dev.conf`, a real recording, then the menu entry |
| `OMX_GetHandle` fails, or `open` never ends | the media server keeps the encoder, or it needs a service first: see below |
| `ports are not as expected`, `not the standard's` | the component differs from OpenMAX 1.1: `look.txt` and the `omx:` lines tell where |
| works in the shell, not from the menu | SELinux: apps run as `u:r:dji_services:s0`; read the denials in the kernel log |
| only `--codec jpeg` works | `convert=ienc`: a `.mov`, no MP4 |

**If OpenMAX does not give the encoder**, the other way is DJI's HAL (`duss_hal_*`, device names `/dev/venc0`, `/dev/venc3`), as
for JPEG. Its structures are **not known**; none are guessed here. They have to be read from these files, pulled for that
purpose and kept out of the repository: `/system/lib64/libduml_vcodec.so`, `libvenc_util.so`, `libduml_hal.so`,
`libOmxVC8000Enc.so`, `/system/etc/omx_config.json`, `codec_debug_conf.json`, and any `/system/bin/test_*enc*` that stage 1 lists.
To derive: the attach/detach pair of the H.264 encoder, its start configuration, the stream struct's offsets (address,
length, valid, key picture), how SPS and PPS come out, and how to ask for a key picture.

## Still open

- A real recording on goggles: speed, heat, battery, the card's speed for reading and writing at once, and whether the
  encoder can be had from the mod's own SELinux domain (the probe ran from the USB shell).
- The N3's encoder.
- Whether the goggles go to sleep during a long conversion. `stock_ui.c` keeps them awake while the viewer runs; the
  converter does not hold that yet.
