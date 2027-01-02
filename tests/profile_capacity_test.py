#!/usr/bin/env python3
"""Exercise the observed multi-application enrollment shape at app limits."""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from app_build import ROOT, build, flipper_defines


class ProfileCapacityTests(unittest.TestCase):
    def test_flipper_capacity_contract(self):
        definitions = dict(value[2:].split("=", 1) for value in flipper_defines())
        self.assertEqual(definitions["DFC_MAX_APPS"], "16")
        self.assertEqual(definitions["DFC_MAX_FILES"], "30")
        self.assertEqual(definitions["DFC_MAX_KEYS"], "8")
        self.assertEqual(definitions["DFC_FILE_POOL_SIZE"], "4096")
        self.assertEqual(definitions["DFC_KEY_POOL_SIZE"], "1024")
        self.assertEqual(definitions["DFC_MAX_FILE_DATA"], "2048")

    def test_sixteen_apps_twenty_eight_files_round_trip(self):
        with tempfile.TemporaryDirectory(prefix="dfc-profile-") as tmp:
            temporary = Path(tmp)
            builder = temporary / "make_stress_dfcb"
            credential = temporary / "multi-app.dfcb"
            build("dfc_codec_desfire", [ROOT / "tests/make_stress_dfcb.c"], builder, plugin=False)

            generated = subprocess.run(
                [str(builder), str(credential), "16", "3740", "3", "28"],
                capture_output=True,
                text=True,
            )
            self.assertEqual(generated.returncode, 0, generated.stderr)
            self.assertIn("16 apps, 28 files, 3740 file bytes", generated.stdout)
            self.assertLess(credential.stat().st_size, 16 * 1024)

            replay = subprocess.run(
                [
                    sys.executable,
                    str(ROOT / "tests/probe_dfcb.py"),
                    str(credential),
                    "906A000000",
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(replay.returncode, 0, replay.stderr)

            over_limit = subprocess.run(
                [str(builder), str(temporary / "too-many.dfcb"), "16", "3740", "3", "31"]
            )
            self.assertNotEqual(over_limit.returncode, 0)

    def test_stress_a8_d4096_two_2k_files_round_trip(self):
        with tempfile.TemporaryDirectory(prefix="dfc-stress-2k-") as tmp:
            temporary = Path(tmp)
            builder = temporary / "make_stress_dfcb"
            credential = temporary / "stress-a8-d4096.dfcb"
            text = temporary / "stress-a8-d4096.dfc"
            rebuilt = temporary / "stress-a8-d4096-rt.dfcb"
            build("dfc_codec_desfire", [ROOT / "tests/make_stress_dfcb.c"], builder, plugin=False)

            generated = subprocess.run(
                [str(builder), str(credential), "8", "4096", "3"],
                capture_output=True,
                text=True,
            )
            self.assertEqual(generated.returncode, 0, generated.stderr)
            self.assertIn("8 apps, 2 files, 4096 file bytes", generated.stdout)

            replay = subprocess.run(
                [
                    sys.executable,
                    str(ROOT / "tests/probe_dfcb.py"),
                    str(credential),
                    "906A000000",
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(replay.returncode, 0, replay.stderr)

            decompiled = subprocess.run(
                [sys.executable, str(ROOT / "tests/decompile_dfcb.py"), str(credential), str(text)],
                capture_output=True,
                text=True,
            )
            self.assertEqual(decompiled.returncode, 0, decompiled.stderr)
            recompiled = subprocess.run(
                [sys.executable, str(ROOT / "tests/compile_dfcb.py"), str(text), str(rebuilt)],
                capture_output=True,
                text=True,
            )
            self.assertEqual(recompiled.returncode, 0, recompiled.stderr)
            self.assertEqual(rebuilt.read_bytes(), credential.read_bytes())


if __name__ == "__main__":
    unittest.main()
