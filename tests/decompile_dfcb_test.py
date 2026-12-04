#!/usr/bin/env python3
"""decompile_dfcb turns a binary .dfcb back into readable text .dfc.

A credential the device could only save as binary must still be readable on a PC,
so the decoder has to produce valid text that round-trips. Set CC=gcc on Windows.
"""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
DECOMPILE = ROOT / "tests/decompile_dfcb.py"
DOOR_DFCB = ROOT / "examples/blank_cards/blank-ev3-8k-door.dfcb"


class DecompileDfcbTests(unittest.TestCase):
    def test_decodes_binary_to_readable_text(self):
        with tempfile.TemporaryDirectory(prefix="decompile-test-") as tmp:
            out = Path(tmp) / "out.dfc"
            result = subprocess.run(
                [sys.executable, str(DECOMPILE), str(DOOR_DFCB), str(out)],
                capture_output=True,
                text=True,
            )
            if result.returncode != 0 and "cc" in result.stderr.lower() and (
                "not found" in result.stderr.lower()
                or "no such file" in result.stderr.lower()
            ):
                self.skipTest("no C compiler (set CC): " + result.stderr.strip())
            self.assertEqual(result.returncode, 0, result.stderr)

            text = out.read_text()
            self.assertIn("Filetype: DFC Credential", text)
            self.assertIn("Card Generation: EV3", text)
            # The proximity config survives the binary round-trip.
            self.assertIn("PICC Proximity Option: 01", text)
            self.assertIn("PICC Proximity Published Response Time: 800", text)


if __name__ == "__main__":
    unittest.main()
