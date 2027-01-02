# SPDX-License-Identifier: AGPL-3.0-or-later
"""Interpret the bench markers and the receiver's regular two-second status lines."""
import json
import math
import re
from statistics import median

if __package__:
    from . import flight_report as flight
else:
    import flight_report as flight


def markers(log, name):
    return [dict(re.findall(r"(\w+)=(\S+)", line))
            for line in log.splitlines() if line.startswith("BENCH " + name + " ")]


def series(values):
    values = [v for v in values if v is not None]
    if not values:
        return None
    return dict(min=min(values), median=median(values), max=max(values))


def telemetry(log):
    rows, levels, powers, gain4, tunes = [], [], [], [], []
    for line in log.splitlines():
        tune = re.search(r"tuned (\d+) MHz .*?([\d.]+) MS/s.*?gain[= ](-?\d+) dB", line)
        if tune:
            antenna = re.search(r"(?:\d+-ant mask=0x[0-9a-f]+|\w+ antenna \d+)", line)
            tunes.append(dict(mhz=int(tune[1]), sample_msps=float(tune[2]), gain_db=int(tune[3]),
                              antenna=antenna[0] if antenna else None))
        d = flight.read_line(line)
        if d:
            for field in ("g", "ant", "pk", "cp", "cf", "pil", "rt", "frames", "rep", "level"):
                d[field] = flight.value(line, field)
            mode = re.search(r" mode=(.*?) frames=", line)
            d["mode"] = mode[1] if mode else "?"
            rows.append(d)
            p = re.search(r" apwr=(\d+,\d+,\d+,\d+)\b", line)
            if p:
                powers.append(list(map(int, p[1].split(","))))
        if "level rms/gain A0" in line:
            antennas = re.findall(r"A(\d) (\d+)/([+-]\d+)", line)
            snr = re.search(r"snr (\d+) (\d+) (\d+) (\d+), shown (-?\d+) dBm, avg ([-\d ]+)", line)
            if [a[0] for a in antennas] == list("0123") and snr:
                avg = list(map(int, snr[6].split()))
                if len(avg) == 4:
                    levels.append([dict(rms=int(r), gain_db=int(g), snr_db=int(snr[i + 1]), avg_dbm=avg[i])
                                   for i, (_, r, g) in enumerate(antennas)])
        match = re.search(r"N3 per-antenna gain: .* dB=([-\d,]+)", line)
        if match:
            gain4.append(list(map(int, match[1].split(","))))

    # DSP reports flow losses per interval. Radio and decoder counters are cumulative.
    totals = {}
    for key in ("frames", "shown", "drop", "rep", "rdrop", "rlost", "qdrop", "ovr"):
        if rows and all(d[key] is not None for d in rows):
            totals[key] = int(sum(flight.since(d, rows[i-1] if i else None, key) for i, d in enumerate(rows)))
    for key in ("lost", "skips", "resets", "short", "lostpic"):
        if rows and all(d[key] is not None for d in rows):
            totals[key] = int(sum(d[key] for d in rows))

    locked = [d for d in rows if d["locked"] == 1]
    signal = {label: series(d[key] for d in locked) for label, key in (
        ("evm_db", "evm"), ("power_db", "pwr"), ("bad_symbols_pct", "ng"), ("realtime_pct", "rt"),
        ("gain_db", "g"), ("peak", "pk"), ("cyclic_prefix", "cp"), ("carrier_khz", "cf"),
        ("pilot", "pil"), ("level", "level"))}
    antennas = {}
    for i in range(4):
        if levels:
            antennas[f"A{i}"] = {k: series(a[i][k] for a in levels) for k in levels[0][i]}
        elif powers:
            antennas[f"A{i}"] = {"raw_power": series(a[i] for a in powers)}
    losses = sum(a["locked"] == 1 and b["locked"] == 0 for a, b in zip(rows, rows[1:]))
    return dict(samples=len(rows), locked_samples=len(locked), sampled_lock_losses=losses, tunes=tunes,
                frequencies_mhz=sorted({d["freq"] for d in rows}),
                receivers=sorted({d["engine"] for d in rows}),
                modes=sorted({d["mode"] for d in locked}),
                signal={k: v for k, v in signal.items() if v}, antennas=antennas,
                antenna_selectors=sorted({int(d["ant"]) for d in rows if d["ant"] is not None}),
                gain4_changes_db=gain4, counters=totals)


def actual_engine(log, receivers):
    if len(receivers) != 1:
        return None
    if receivers[0].startswith("E3T "):
        return "e3t"
    if receivers[0] != "DSP4" or "N3 DSP engine: weights " not in log:
        return None
    for marker, engine in (("16-bit samples of all 4 antennas", "dsp16"),
                           ("DSP race, 8 symbols", "race"), ("DSP ultra, 4 symbols", "ultra")):
        if "N3 DSP engine: " + marker in log:
            return engine
    return "dsp"


def video(log, case, opts, errors):
    info = telemetry(log)
    engine = info["engine"] = actual_engine(log, info["receivers"])
    if engine != case["engine"]:
        errors.append("requested engine did not run")
    if info["frequencies_mhz"] != [case["mhz"]]:
        errors.append("missing or unexpected frequency")
    if not info["tunes"] or info["tunes"][0]["mhz"] != case["mhz"]:
        errors.append("missing or unexpected tuning record")
    if not info["locked_samples"] or not info["counters"].get("shown"):
        errors.append("no locked video in receiver log")
    if "evm_db" not in info["signal"] or "drop" not in info["counters"]:
        errors.append("missing signal or loss statistics")
    e3t = case["engine"] == "e3t"
    required = "raw_power" if e3t else "gain_db"
    if (len(info["antennas"]) != 4 or any(required not in a for a in info["antennas"].values())
            or (e3t and ("gain_db" not in info["signal"] or not info["antenna_selectors"]))):
        errors.append("missing gain or antenna statistics")
    stats = markers(log, "video")
    if len(stats) != 1 or stats[0].get("elapsed") != "1":
        errors.append("viewer exited early or measurement incomplete")
        return info
    m = stats[0]
    info.update(startup_ms=int(m["startup_us"]) / 1000, pictures=int(m["pictures"]),
                gaps_over_100ms=int(m["gaps"]), max_gap_ms=int(m["max_gap_us"]) / 1000,
                input=m["input"], output=m["output"], forced_43=bool(int(m["forced"])),
                wrong_size=int(m["wrong_size"]))
    if not info["pictures"]:
        errors.append("no complete picture within 25 s")
        info["startup_ms"] = None
        return info
    info["fps"] = round((info["pictures"] - 1) / opts.seconds, 2)
    aspect = case["aspect"]
    expected = {"16:9": "0", "native": "1", "4:3": "2"}[aspect]
    w, h = map(int, m["output"].split("x"))
    good_size = (m["input"] == m["output"] if aspect == "native" else
                 w == (1440 if aspect == "4:3" else 1920) and 1072 <= h <= 1080)
    if (not good_size or m["aspect"] != expected or info["wrong_size"] or
            info["forced_43"] != case["force43"]):
        errors.append("unexpected aspect or output size")
    if info["startup_ms"] <= 0 or info["startup_ms"] > 25000:
        errors.append("invalid startup time")
    if info["pictures"] < 2 or info["max_gap_ms"] > opts.max_gap_ms:
        errors.append("picture gap exceeds limit or video stalled")
    if opts.max_startup_ms is not None and info["startup_ms"] > opts.max_startup_ms:
        errors.append("startup exceeds limit")
    return info


def menu(log, case, opts, channels, errors):
    result = {"cpu": {}}
    for marker in markers(log, "cpu"):
        wall = int(marker["wall_us"])
        if wall <= 0:
            errors.append("invalid CPU interval")
            continue
        parent, child = int(marker["self_us"]), int(marker["child_us"])
        result["cpu"][marker["phase"]] = dict(duration_ms=wall / 1000, menu_pct=round(100 * parent / wall, 2),
                                              scanner_pct=round(100 * child / wall, 2),
                                              total_pct=round(100 * (parent + child) / wall, 2))
    scan = case["kind"] == "channels"
    phases = {"idle", "navigation", "scan"} if scan else {"idle", "navigation"}
    cpu = result["cpu"]
    if set(cpu) != phases or cpu["idle"]["duration_ms"] < 4000:
        errors.append("incomplete menu CPU measurement")
    if opts.max_menu_cpu is not None and any(c["menu_pct"] > opts.max_menu_cpu for c in cpu.values()):
        errors.append("menu CPU exceeds limit")
    opens = markers(log, "open")
    keys = sorted(int(m["us"]) / 1000 for m in markers(log, "key"))
    if len(opens) != 1 or len(keys) != 24:
        errors.append("incomplete menu navigation")
    else:
        result.update(open_ms=int(opens[0]["us"]) / 1000, key_samples=len(keys),
                      key_p50_ms=median(keys), key_p95_ms=keys[math.ceil(0.95 * len(keys))-1], key_max_ms=max(keys))
        if opts.max_menu_ms is not None and result["key_p95_ms"] > opts.max_menu_ms:
            errors.append("menu p95 exceeds limit")
    if scan:
        feedback = markers(log, "feedback")
        if len(feedback) == 1:
            result["scan_feedback_ms"] = int(feedback[0]["us"]) / 1000
        else:
            errors.append("missing scan feedback")
        if not cpu.get("scan", {}).get("scanner_pct"):
            errors.append("no scanner CPU time")
        picks = markers(log, "scan")
        if len(picks) == 1:
            result["picker"] = picks[0]
        if (len(picks) != 1 or int(picks[0]["count"]) != len(channels)
                or picks[0]["best"] != opts.channel):
            errors.append("scan menu did not select the expected transmitter")
        # Only the renamed result file counts. A partial sweep still prints progress to stderr.
        results = {}
        for label, mhz, dbm, cp17, cp27, hit, side in re.findall(
                r"^([A-Z]\d) (\d+) (-?\d+) ([\d.]+) ([\d.]+) ([012]) (-?[\d.]+)$", log, re.M):
            results[label] = dict(mhz=int(mhz), estimated_dbm=int(dbm), cp17=float(cp17),
                                  cp27=float(cp27), hit=int(hit), side_db=float(side))
        result["channels"] = results
        if {k: v["mhz"] for k, v in results.items()} != channels:
            errors.append("did not scan every channel")
        if not results.get(opts.channel, {}).get("hit"):
            errors.append("no OFDM hit on selected channel")
    return result


def analyze(log, case, opts, channels):
    errors = []
    end = markers(log, "exit")
    if "BENCH interrupted" in log:
        errors.append("manual input during measurement")
    if "stock O4 radio firmware did NOT come back" in log:
        errors.append("stock radio recovery failed")
    if len(end) != 1 or end[0].get("rc") != "0":
        errors.append("program failed or timed out")
    try:
        if case["kind"] == "video":
            data = video(log, case, opts, errors)
        else:
            data = menu(log, case, opts, channels, errors)
    except (ValueError, KeyError, IndexError) as exc:
        data = {}
        errors.append(f"invalid telemetry ({exc})")
    return dict(case=case, metrics=data, errors=errors)


def save(dest, report):
    (dest / "summary.json").write_text(json.dumps(report, indent=2) + "\n")
    rows = report["results"]
    opts = report["options"]
    passed = sum(not r["errors"] for r in rows)
    state = "Complete" if report["complete"] else "Incomplete"
    lines = [
        f"# OpenOFDM {report['version']} on N3 build {report['n3_build']}",
        "", f"{state}. {passed} of {report['expected_cases']} cases passed.",
        f"Channel {opts['channel']}, {opts['band']} band, starting gain {opts['gain']} dB, "
        f"{opts['seconds']} seconds per video after startup.",
        "4:3 uses " + ("transmitter metadata." if opts["real_43"] else "a synthetic camera flag."),
        "", "## Video", "",
        "| Case | Result | Mode | Input → output | Startup ms | FPS | EVM dB | Locked samples | Drops | Gaps >100 ms | Longest ms |",
        "|---|---|---|---|---:|---:|---:|---:|---:|---:|---:|",
    ]
    radio, menus, problems = [], [], []
    for row in rows:
        case, d, errors = row["case"], row["metrics"], row["errors"]
        name = case["name"]
        link = f"[{name}]({name}.log)"
        status = "FAIL" if errors else "PASS"
        if errors:
            problems.append(f"- {link} — {', '.join(errors)}")
        if case["kind"] == "video":
            signal = d.get("signal", {})
            evm = signal.get("evm_db", {}).get("median", "–")
            lines.append(f"| {link} | {status} | {', '.join(d.get('modes', []))} | "
                         f"{d.get('input', '–')} → {d.get('output', '–')} | {d.get('startup_ms') or '–'} | "
                         f"{d.get('fps', '–')} | {evm} | {d.get('locked_samples', 0)}/{d.get('samples', 0)} | "
                         f"{d.get('counters', {}).get('drop', '–')} | {d.get('gaps_over_100ms', '–')} | "
                         f"{d.get('max_gap_ms', '–')} |")
            antennas = []
            for a in d.get("antennas", {}).values():
                if "raw_power" in a:
                    antennas.append(str(a["raw_power"]["median"]))
                else:
                    antennas.append(" / ".join(str(a[k]["median"]) for k in ("gain_db", "rms", "snr_db")))
            if antennas:
                gain = signal.get("gain_db", {}).get("median", "per antenna")
                radio.append(f"| {name} | {gain} | " + " | ".join(antennas) + " |")
        else:
            for phase, cpu in d.get("cpu", {}).items():
                menus.append(f"| {link} | {status} | {phase} | {cpu['duration_ms']} | {cpu['menu_pct']} | "
                             f"{cpu['scanner_pct']} | {cpu['total_pct']} | {d.get('open_ms', '–')} | "
                             f"{d.get('key_p50_ms', '–')} | {d.get('key_p95_ms', '–')} | "
                             f"{d.get('scan_feedback_ms', '–')} |")
    if radio:
        lines += ["", "## Antenna medians", "",
                  "DSP columns give gain in dB / RMS / SNR in dB. E3T gives raw power with a shared gain.", "",
                  "| Case | Gain dB | A0 | A1 | A2 | A3 |", "|---|---|---|---|---|---|", *radio]
    if menus:
        lines += ["", "## Menus", "",
                  "CPU is relative to one core. Latencies are per menu and end at UI submission.", "",
                  "| Case | Result | Phase | Time ms | Menu % | Scanner % | Total % | Open ms | Key p50 ms | Key p95 ms | Scan feedback ms |",
                  "|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|", *menus]
    if problems:
        lines += ["", "## Failures", "", *problems]
    lines += ["", "See [summary.json](summary.json) for signal, loss, limits and all scan results."]
    (dest / "report.md").write_text("\n".join(lines) + "\n")
