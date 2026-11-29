#!/usr/bin/env python3
"""The shipped blank credentials compile within the firmware's feature limits.

compile_dfcb.py builds the credential with the app's exact cdefines, so a blank
that no longer fits the lean build (a pool too small, a disabled feature) fails
here instead of silently on the device. Set CC=gcc on Windows.
"""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
BLANKS = ROOT / "examples/blank-cards"
COMPILE = ROOT / "tests/compile_dfcb.py"


def compile_dfc(source: Path, output: Path) -> subprocess.CompletedProcess:
    return subprocess.run(
        [sys.executable, str(COMPILE), str(source), str(output)],
        capture_output=True,
        text=True,
    )


class ExampleBlankTests(unittest.TestCase):
    def setUp(self):
        self.sources = sorted(BLANKS.glob("*.dfc"))
        self.assertTrue(self.sources, "no blank .dfc under examples/blank-cards")

    def test_every_blank_compiles_within_firmware_limits(self):
        with tempfile.TemporaryDirectory(prefix="blank-test-") as tmp:
            for source in self.sources:
                output = Path(tmp) / (source.stem + ".dfcb")
                result = compile_dfc(source, output)
                if result.returncode != 0 and "cc" in result.stderr.lower() and (
                    "not found" in result.stderr.lower()
                    or "no such file" in result.stderr.lower()
                ):
                    self.skipTest("no C compiler (set CC): " + result.stderr.strip())
                self.assertEqual(
                    result.returncode, 0, f"{source.name} failed: {result.stderr}"
                )
                self.assertTrue(output.exists() and output.stat().st_size > 0)

    def test_door_blank_carries_proximity_config(self):
        door = BLANKS / "blank-ev3-8k-door.dfc"
        text = door.read_text()
        for field in (
            "PICC Proximity Key:",
            "PICC Proximity Option: 01",
            "PICC Proximity Published Response Time: 800",
            "PICC Proximity Bitrate: 00",
        ):
            self.assertIn(field, text, f"{door.name} missing '{field}'")

        # The proximity config is the only difference from the plain EV3 blank, so
        # the door blank must encode to strictly more bytes than it.
        with tempfile.TemporaryDirectory(prefix="blank-test-") as tmp:
            plain_out = Path(tmp) / "plain.dfcb"
            door_out = Path(tmp) / "door.dfcb"
            plain = compile_dfc(BLANKS / "blank-ev3-8k.dfc", plain_out)
            if plain.returncode != 0 and "cc" in plain.stderr.lower():
                self.skipTest("no C compiler (set CC): " + plain.stderr.strip())
            self.assertEqual(plain.returncode, 0, plain.stderr)
            self.assertEqual(compile_dfc(door, door_out).returncode, 0)
            self.assertGreater(door_out.stat().st_size, plain_out.stat().st_size)


if __name__ == "__main__":
    unittest.main()
