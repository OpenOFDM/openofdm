# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run the actual trial scripts against a host fixture, without USB or an NDK."""
import contextlib
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import adb_integration as suite

report = suite.bench_report


class LocalBench:
    """Only trial commands run in sh. Mock the N3 checks and staging separately."""
    def __init__(self, path, fail=False):
        self.path = path
        self.fail = fail
        self.cleaned = False
        self.remote = None

    def call(self, operation, src, dest, timeout):
        assert operation == "push" and dest == self.remote + "/"
        shutil.copytree(src, self.path / "mods")
        for exe in (self.path / "mods/open_ofdm/bin").iterdir():
            exe.chmod(0o700)

    def shell(self, script, timeout=30):
        if script.startswith(suite.READY):
            subprocess.run(["sh", "-n", "-c", script], check=True)
        elif script.startswith("mkdir -m 700"):
            self.remote = script.split()[-1]
        elif "rm -rf " in script:
            assert f"test ! -e {self.remote}/active && rm -rf {self.remote} " in script
            self.cleaned = True
        elif "touch active" in script:
            if self.fail:
                raise RuntimeError("ADB disconnected")
            return subprocess.check_output(["sh", "-c", script.replace(self.remote, str(self.path))],
                                           text=True, timeout=5)
        else:
            assert "chmod 700" in script
        return ""


class Integration(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name)
        cls.bundle = cls.work / "fixture.zip"
        exe = cls.work / "fixture"
        subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-DTG_TUNE_LAYOUT=2",
                        "-Iview", "test/bench/host.c", "view/settings.c", "-o", str(exe), "-pthread", "-lm"],
                       cwd=suite.ROOT, check=True)
        with zipfile.ZipFile(cls.bundle, "w") as archive:
            for name in ("channels", "open_ofdm_view"):
                archive.write(exe, "mods/open_ofdm/bin/" + name)
            archive.writestr("bench.json", json.dumps(dict(version=suite.MOD["version"], build=suite.BUILD)))
        cls.opts = suite.arguments(["run", "--channel", "R5", "--serial", "test-serial"])
        cls.matrix = list(suite.cases(cls.opts))
        adb = LocalBench(cls.work)
        with patch.object(suite, "BUNDLE", cls.bundle), patch.object(suite, "OUT", cls.work), \
                contextlib.redirect_stdout(io.StringIO()):
            cls.rc = suite.run(cls.opts, cls.matrix, adb)
        cls.cleaned = adb.cleaned
        cls.dest = next(cls.work.glob("*/summary.json")).parent
        cls.summary = json.loads((cls.dest / "summary.json").read_text())

    def read(self, name):
        return (self.dest / ("01-" + name + ".log")).read_text()

    def check_log(self, name, log, opts=None):
        case = next(c for c in self.matrix if c["name"] == "01-" + name)
        return report.analyze(log, case, opts or self.opts, suite.CHANNELS)

    def test_matrix(self):
        self.assertEqual(len(self.matrix), 17)
        self.assertEqual(len(suite.CHANNELS), 17)
        self.assertTrue(self.summary["complete"] and self.cleaned)
        self.assertNotIn("test-serial", json.dumps(self.summary))
        self.assertEqual(self.rc, 0, (self.dest / "report.md").read_text())
        self.assertIn("17 of 17 cases passed", (self.dest / "report.md").read_text())
        for row in self.summary["results"][2:]:
            m, case = row["metrics"], row["case"]
            self.assertEqual(m["startup_ms"], 750)
            self.assertEqual(m["max_gap_ms"], 20)
            self.assertEqual(m["engine"], case["engine"])
            self.assertEqual(m["output"], {"native": "960x720", "16:9": "1920x1080", "4:3": "1440x1080"}[case["aspect"]])

    def test_menu(self):
        settings, channels = [r["metrics"] for r in self.summary["results"][:2]]
        self.assertEqual(settings["key_p50_ms"], 9)
        self.assertEqual(settings["key_p95_ms"], 9)
        self.assertEqual(channels["key_samples"], 24)
        self.assertEqual(channels["scan_feedback_ms"], 9)
        self.assertEqual(channels["cpu"]["scan"]["menu_pct"], 10)
        self.assertGreater(channels["cpu"]["scan"]["scanner_pct"], 39)
        self.assertGreater(channels["cpu"]["scan"]["total_pct"], 49)
        self.assertEqual(channels["channels"]["R5"]["hit"], 2)
        log = self.read("settings").replace("BENCH key us=9000", "BENCH key us=19000", 1)
        menu = self.check_log("settings", log)["metrics"]
        self.assertEqual((menu["key_p95_ms"], menu["key_max_ms"]), (9, 19))

    def test_scan_failure(self):
        log = self.read("channels")
        self.assertTrue(self.check_log("channels", log.replace("best=R5", "best=F4"))["errors"])
        partial = log.replace("L8 5621", "incomplete")
        self.assertIn("did not scan every channel", self.check_log("channels", partial)["errors"])
        missing = log.replace("0.80 2 ", "0.80 0 ")
        self.assertIn("no OFDM hit on selected channel", self.check_log("channels", missing)["errors"])
        self.assertTrue(self.check_log("channels", log.replace("BENCH feedback", "broken"))["errors"])
        self.assertTrue(self.check_log("channels", log.replace("BENCH key", "broken", 1))["errors"])

    def test_signal_and_counters(self):
        e3t = report.telemetry(self.read("e3t-native"))
        self.assertEqual(e3t["signal"]["gain_db"]["median"], -6)
        self.assertEqual(e3t["tunes"][0]["antenna"], "quad antenna 3")
        self.assertEqual(e3t["tunes"][0]["gain_db"], 12)
        self.assertEqual(e3t["antennas"]["A3"]["raw_power"]["median"], 245920)
        self.assertEqual(e3t["signal"]["carrier_khz"]["median"], -2)
        log = self.read("race-native")
        dsp = report.telemetry(log + log.replace("drop=3(", "drop=4(") + log.replace("drop=3(", "drop=2("))
        self.assertEqual(dsp["tunes"][0]["antenna"], "4-ant mask=0xf")
        self.assertEqual(dsp["antennas"]["A3"]["gain_db"]["median"], -1)
        self.assertEqual(dsp["antennas"]["A0"]["snr_db"]["min"], 5)
        self.assertEqual(dsp["counters"]["drop"], 6)  # 3, +1, reset then +2
        self.assertEqual(dsp["counters"]["lost"], 6)
        self.assertEqual(dsp["counters"]["lostpic"], 3)
        self.assertEqual(dsp["counters"]["rdrop"], 1)

    def test_failure_markers(self):
        log = self.read("dsp16-4x3")
        for old, new in (("16-bit samples", "fallback"), ("output=1440", "output=1920"),
                         ("wrong_size=0", "wrong_size=1"), ("locked=1", "locked=0"),
                         ("elapsed=1", "elapsed=0"), ("5806MHz", "5820MHz"), ("rc=0", "rc=124"),
                         ("level rms/gain", "unavailable"), ("max_gap_us=20000", "max_gap_us=2000000"),
                         ("pictures=500", "pictures=0"), ("startup_us=750000", "startup_us=?")):
            with self.subTest(field=old):
                self.assertTrue(self.check_log("dsp16-4x3", log.replace(old, new))["errors"])
        self.assertTrue(self.check_log("dsp16-4x3", "")["errors"])

    def test_filters_and_limits(self):
        opts = suite.arguments(["run", "--channel", "r5", "--only", "video", "--engine", "e3t", "--aspect", "4:3",
                                "--real-43", "--repeat", "2", "--max-menu-cpu", "8", "--max-menu-ms", "5",
                                "--max-startup-ms", "500"])
        selected = list(suite.cases(opts))
        self.assertEqual(len(selected), 2)
        self.assertNotIn("OFDM_BENCH_43", suite.trial_script("tmp", selected[0], opts)[0])
        self.assertEqual(len(self.check_log("settings", self.read("settings"), opts)["errors"]), 2)
        self.assertIn("startup exceeds limit", self.check_log("e3t-native", self.read("e3t-native"), opts)["errors"])

    def test_disconnect(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(suite, "OUT", Path(tmp)), \
                patch.object(suite, "BUNDLE", self.bundle), contextlib.redirect_stdout(io.StringIO()):
            adb = LocalBench(Path(tmp), fail=True)
            with self.assertRaisesRegex(RuntimeError, "disconnected"):
                suite.run(self.opts, self.matrix, adb)
            self.assertTrue(adb.cleaned)
            self.assertFalse(json.loads(next(Path(tmp).glob("*/summary.json")).read_text())["complete"])


if __name__ == "__main__":
    unittest.main()
