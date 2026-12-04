#!/usr/bin/env python3
"""Exercise the observed multi-application enrollment shape at app limits."""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from probe_dfcb import ROOT, build_tool


class ProfileCapacityTests(unittest.TestCase):
    def test_sixteen_apps_twenty_eight_files_round_trip(self):
        with tempfile.TemporaryDirectory(prefix="dfc-profile-") as tmp:
            temporary = Path(tmp)
            builder = temporary / "make_stress_dfcb"
            credential = temporary / "multi-app.dfcb"
            build_tool(ROOT / "tests/make_stress_dfcb.c", builder)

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


if __name__ == "__main__":
    unittest.main()
