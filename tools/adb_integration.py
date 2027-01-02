#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build and run the OpenOFDM integration suite on an idle N3 (01.00.1500)."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import uuid
import zipfile

if __package__:
    from . import bench_report
else:
    import bench_report

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "out" / "integration"
BUNDLE = OUT / "bench-zv300.zip"
MOD = json.loads((ROOT / "mod.json").read_text())
BUILD = json.loads((ROOT / "contract.json").read_text())["stock_menu"]["build"]["zv300"]
CHANNELS = {label: int(mhz) for label, mhz in re.findall(
    r'\{\s*"([A-Z]\d)",\s*(\d+),', (ROOT / "view/ofdm_channels.h").read_text())}
ENGINES = {"dsp": "DSP (recommended)", "dsp16": "DSP 16-bit (test)", "race": "DSP race",
           "ultra": "DSP ultra", "e3t": "E3T"}
ASPECTS = {"16:9": "16:9 Fullscreen", "4:3": "Camera aspect ratio", "native": "Native (1:1)"}

# Use the same toolchain, contract generation and compiler flags as tg dev pack.
# The transient pack is never installed. Only the two programs and assets travel.
PACK = """
import {build} from './host/cli/src/build.ts';
import {resolve} from 'node:path';
const result = await build(process.cwd(), {externalMod: process.argv[1],
    out: process.argv[2], platform: 'zv300', includeLocalReleases: false});
console.log(resolve(result.zip));
"""


def build(tg):
    OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        work = Path(tmp)
        src = work / "open_ofdm"
        for name in ("src", "view", "fw", "assets", "gen", "fonts", "test/bench"):
            shutil.copytree(ROOT / name, src / name)
        shutil.copyfile(ROOT / "contract.json", src / "contract.json")
        manifest = json.loads((ROOT / "mod.json").read_text())
        manifest["description"] = "Temporary OpenOFDM integration test for N3 1500."
        bins = manifest["build"]["bins"]
        bins["channels"]["src"].append("test/bench/menu.c")
        for program in ("channels", "open_ofdm_view"):
            bins[program].setdefault("cflags", []).append("-DOPENOFDM_BENCH=1")
        (src / "mod.json").write_text(json.dumps(manifest))
        result = subprocess.run(["node", "--import", "tsx", "--input-type=module", "-e", PACK,
                                 str(src), str(work / "pack")], cwd=tg, text=True,
                                stdout=subprocess.PIPE, check=True)
        with zipfile.ZipFile(result.stdout.strip().splitlines()[-1]) as pack, \
                zipfile.ZipFile(work / "bench.zip", "w", zipfile.ZIP_DEFLATED) as bench:
            prefix = "files/mods/open_ofdm/"
            for name in pack.namelist():
                if not name.startswith(prefix):
                    continue
                rel = name[len(prefix):]
                if rel in ("bin/channels", "bin/open_ofdm_view") or rel.startswith("assets/"):
                    bench.writestr("mods/open_ofdm/" + rel, pack.read(name))
            for program, probe in (("channels", b"BENCH cpu"), ("open_ofdm_view", b"BENCH video")):
                if probe not in bench.read("mods/open_ofdm/bin/" + program):
                    raise RuntimeError(f"Instrumentation missing from {program}")
            for image in ("ap_ofdm4w_lv", "cp_ofdm4w", "l1c_ofdm4wn", "dsp_rpc4w", "radio_hook"):
                bench.getinfo("mods/open_ofdm/assets/" + image + ".bin")
            bench.writestr("bench.json", json.dumps({"version": MOD["version"], "build": BUILD}))
        (work / "bench.zip").replace(BUNDLE)
    print(BUNDLE)


def cases(opts):
    if (set(ENGINES.values()) != set(MOD["config"]["engine"]["options"]) or
            set(ASPECTS.values()) != set(MOD["config"]["aspect"]["options"])):
        raise RuntimeError("Engine or aspect choices changed. Update the integration matrix.")
    for repeat in range(1, opts.repeat + 1):
        if opts.only != "video":
            for kind in ("settings", "channels"):
                yield dict(kind=kind, name=f"{repeat:02}-{kind}")
        if opts.only != "menus":
            for engine in opts.engine or ENGINES:
                for aspect in opts.aspect or ASPECTS:
                    name = f"{repeat:02}-{engine}-{aspect.replace(':', 'x')}"
                    yield dict(kind="video", name=name, engine=engine, aspect=aspect,
                               force43=aspect == "4:3" and not opts.real_43, mhz=CHANNELS[opts.channel])


# The USB shell on N3 cannot see every process via pidof. Check the service and
# the radio's USB identity as well, both before and after each receiver session.
READY = """
[ "$(getprop ro.product.device)" = e3t_zv300 ] || { echo 'Expected Goggles N3'; exit 2; }
[ "$(getprop ro.build.version.incremental)" = %s ] || { echo 'Expected N3 firmware 1500'; exit 2; }
[ "$(id -u)" = 0 ] || { echo 'Root ADB shell required'; exit 2; }
current=/vendor/tinkerglass/current
[ -r "$current/settings" ] && [ -d "$current/lib/ui" ] && [ -d /data/tinkerglass/run/open_ofdm ] ||
    { echo 'Tinkerglass and OpenOFDM must be running on the N3'; exit 2; }
[ ! -e /mnt/media_rw/sdcard0/OPENOFDM/test.txt ] || { echo 'SD test.txt overrides bench settings'; exit 2; }
! pidof channels open_ofdm_view >/dev/null || { echo 'OpenOFDM already active'; exit 2; }
[ "$(getprop init.svc.dji_sdrs_agent)" = running ] || { echo 'Stock radio service unavailable'; exit 2; }
found=0
for dev in /sys/bus/usb/devices/*; do
    [ -r "$dev/idProduct" ] && [ "$(cat "$dev/idProduct")" = 1020 ] &&
        [ "$(cat "$dev/idVendor")" = 2ca3 ] && found=1
done
[ "$found" = 1 ] || { echo 'Stock radio USB device unavailable'; exit 2; }
""" % BUILD


class Adb:
    def __init__(self, serial):
        self.command = ["adb"] + (["-s", serial] if serial else [])

    def call(self, *args, timeout=30):
        result = subprocess.run(self.command + list(args), stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, errors="replace", timeout=timeout)
        if result.returncode:
            raise RuntimeError(f"adb {args[0]} failed. {result.stdout.strip()[-500:]}")
        return result.stdout

    def shell(self, script, timeout=30):
        return self.call("shell", "-T", script, timeout=timeout)


def trial_script(remote, case, opts):
    config = ["recording=Off", "iq_live=0", "scan_open=0", "race_log=1", "osd=1"]
    extra = ""
    if case["kind"] == "video":
        config += ["engine=" + ENGINES[case["engine"]], "aspect=" + ASPECTS[case["aspect"]]]
        extra = f"export OFDM_BENCH_SECONDS={opts.seconds}\n"
        if case["engine"] == "dsp16":
            # N3 defaults to Steadier (short), which silently selects the 8-bit images.
            extra += 'echo weights=Faster >> "$TG_DATA_DIR/dev.conf"\nexport OFDM_BENCH_DEV="$TG_DATA_DIR/dev.conf"\n'
        if case["force43"]:
            extra += "export OFDM_BENCH_43=1\n"
        # Share the installed viewer's lock, but keep the test's logs and channel memory private.
        extra += 'ln -s /data/tinkerglass/run/open_ofdm/view.lock "$TG_RUN_DIR/view.lock"\n'
        command = f'open_ofdm_view -f {case["mhz"]} --gain {opts.gain} --band {opts.band} --osd 1'
        limit = opts.seconds + 65
    else:
        command = "channels --settings" if case["kind"] == "settings" else "channels"
        limit = 100
    # The menu always starts on Raceband, independent of the VTX channel.
    conf = shlex.quote("\n".join(config) + "\n")
    script = f"""
set -e
cd {remote}
mkdir {case['name']}
export TG_CURRENT_DIR={remote} TG_MOD_ID=open_ofdm TG_RUN_ROOT=/data/tinkerglass/run
export TG_UI_FONTS=/vendor/tinkerglass/current/lib/ui
export TG_RUN_DIR=$PWD/{case['name']}/run TG_DATA_DIR=$PWD/{case['name']}/data
export TG_CONFIG_FILE=$PWD/{case['name']}/config
mkdir "$TG_RUN_DIR" "$TG_DATA_DIR"
printf '%s' {conf} > "$TG_CONFIG_FILE"
printf 'channel=R2\\nfreq_mhz=5695\\n' > "$TG_DATA_DIR/open_ofdm.conf"
printf 'gain={opts.gain}\\n' > "$TG_DATA_DIR/dev.conf"
{extra}
touch active
rc=0
timeout -k 35 {limit} ./mods/open_ofdm/bin/{command} 2>&1 || rc=$?
if [ -f "$TG_RUN_DIR/open_ofdm.log" ]; then cat "$TG_RUN_DIR/open_ofdm.log"; fi
if [ -f "$TG_DATA_DIR/scan-results.txt" ]; then cat "$TG_DATA_DIR/scan-results.txt"; fi
printf '\\nBENCH exit rc=%s\\n' "$rc"
rm -f active
"""
    return script, limit + 60


def run(opts, matrix, adb):
    if not BUNDLE.is_file():
        raise RuntimeError("Build the test first with python3 tools/adb_integration.py build")
    adb.shell(READY + "\ntimeout -k 1 2 true")
    remote = "/data/local/tmp/ofdm-" + uuid.uuid4().hex[:12]
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ")
    dest = OUT / stamp
    dest.mkdir()
    print(f"Results in {dest}", flush=True)
    report = dict(timestamp_utc=stamp, version=MOD["version"], n3_build=BUILD,
                  bench_sha256=hashlib.sha256(BUNDLE.read_bytes()).hexdigest(),
                  options={k: v for k, v in vars(opts).items() if k not in ("serial", "tg", "command")},
                  expected_cases=len(matrix), results=[], complete=False)
    adb.shell(f"mkdir -m 700 {remote}")
    try:
        with tempfile.TemporaryDirectory() as tmp, zipfile.ZipFile(BUNDLE) as bench:
            if json.loads(bench.read("bench.json")) != {"version": MOD["version"], "build": BUILD}:
                raise RuntimeError("Bench version mismatch. Rebuild before testing.")
            bench.extractall(tmp)
            adb.call("push", str(Path(tmp) / "mods"), remote + "/", timeout=120)
        adb.shell(f"cd {remote} && chmod 700 mods/open_ofdm/bin/* && ln -s /vendor/tinkerglass/current/settings settings")
        for idx, case in enumerate(matrix, 1):
            print(f"[{idx}/{len(matrix)}] {case['name']}", flush=True)
            adb.shell(READY)
            script, timeout = trial_script(remote, case, opts)
            log = adb.shell(script, timeout=timeout)
            (dest / (case["name"] + ".log")).write_text(log)
            result = bench_report.analyze(log, case, opts, CHANNELS)
            report["results"].append(result)
            try:
                adb.shell(READY)
            except RuntimeError:
                result["errors"].append("N3 not ready after run")
                raise
            if "BENCH interrupted" in log:
                raise RuntimeError("Physical menu input detected. Stopping the suite.")
            if re.search(r"BENCH exit rc=(?!0\b)|stock O4 radio firmware did NOT come back", log):
                raise RuntimeError("Program failed or radio did not recover. Stopping the suite.")
            print("  " + (", ".join(result["errors"]) or "PASS"), flush=True)
            bench_report.save(dest, report)
        report["complete"] = True
    finally:
        try:
            adb.shell(f"test ! -e {remote}/active && rm -rf {remote} && test ! -e {remote}")
        except (RuntimeError, subprocess.TimeoutExpired, OSError) as exc:
            report["complete"] = False
            raise RuntimeError(f"Cleanup not confirmed. Check the N3 and {remote} after timeout.") from exc
        finally:
            bench_report.save(dest, report)
    return int(any(r["errors"] for r in report["results"]))


def arguments(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    builder = sub.add_parser("build", help="build a test-only package without installing")
    builder.add_argument("--tg", type=Path, default=ROOT.parents[1], help="Tinkerglass checkout")
    for action in ("plan", "run"):
        p = sub.add_parser(action)
        p.add_argument("--channel", choices=CHANNELS, type=str.upper, required=True, help="bench transmitter channel")
        p.add_argument("--only", choices=("all", "video", "menus"), default="all")
        p.add_argument("--engine", choices=ENGINES, action="append", help="repeat to select multiple engines")
        p.add_argument("--aspect", choices=ASPECTS, action="append", help="repeat to select multiple shapes")
        p.add_argument("--band", choices=("auto", "wide", "narrow"), default="auto")
        p.add_argument("--gain", type=int, default=12, help="initial RF gain in dB (-40 to 40)")
        p.add_argument("--seconds", type=int, default=10, help="seconds after first complete picture (6 to 300)")
        p.add_argument("--repeat", type=int, default=1)
        p.add_argument("--real-43", action="store_true", help="use received camera aspect for 4:3 checks")
        p.add_argument("--max-gap-ms", type=int, default=1000)
        p.add_argument("--max-startup-ms", type=int)
        p.add_argument("--max-menu-ms", type=int, help="p95 key-to-present limit")
        p.add_argument("--max-menu-cpu", type=float, help="menu process CPU limit, percent of one core")
        if action == "run":
            p.add_argument("--serial", help="select one ADB device")
    opts = parser.parse_args(argv)
    if opts.command != "build":
        if not (6 <= opts.seconds <= 300 and -40 <= opts.gain <= 40 and 1 <= opts.repeat <= 100):
            parser.error("Expected seconds 6..300, gain -40..40, repeat 1..100")
        for selected in (opts.engine, opts.aspect):
            if selected and len(set(selected)) != len(selected):
                parser.error("Use --repeat to repeat a selection")
        if any(v is not None and not 0 < v < float("inf") for v in
               (opts.max_menu_ms, opts.max_gap_ms, opts.max_startup_ms, opts.max_menu_cpu)):
            parser.error("Measurement limits must be positive and finite")
        if opts.only == "menus" and (opts.engine or opts.aspect):
            parser.error("Engine and aspect filters apply to video")
    return opts


def main(argv=None):
    opts = arguments(argv)
    if opts.command == "build":
        build(opts.tg)
    else:
        matrix = list(cases(opts))
        if opts.command == "plan":
            print(json.dumps(matrix, indent=2))
        else:
            return run(opts, matrix, Adb(opts.serial))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError, zipfile.BadZipFile) as exc:
        print(exc, file=sys.stderr)
        sys.exit(2)
