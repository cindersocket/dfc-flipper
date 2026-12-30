#!/usr/bin/env python3
"""Behavioral tests for the host-side conversion and probe tools."""

from contextlib import redirect_stderr
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / "tools"
sys.path.insert(0, str(TOOLS))


def load_tool(name: str):
    path = TOOLS / f"{name}.py"
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader
    spec.loader.exec_module(module)
    return module


DFC2PM3 = load_tool("dfc2pm3")
DFC2PM3_WRITE = load_tool("dfc2pm3_write")


class Dfc2Pm3Tests(unittest.TestCase):
    def test_storage_codes_match_card_capacities(self):
        self.assertEqual(DFC2PM3.storage_code(2048), 0x16)
        self.assertEqual(DFC2PM3.storage_code(4096), 0x18)
        self.assertEqual(DFC2PM3.storage_code(8192), 0x1A)

    def test_blank_builds_a_loadable_image(self):
        source = ROOT / "examples/blank_cards/blank-ev3-8k-door.dfc"
        values = DFC2PM3.parse_dfc(source.read_text())
        values["_ats"] = "0565810280"
        image = DFC2PM3.build_image(values)

        self.assertEqual(image["FileType"], "mfdes v1")
        self.assertEqual(image["Card"]["UID"], "04000000000001")
        self.assertEqual(image["Card"]["ATS"], "0565810280")
        self.assertEqual(image["Card"]["VersionHW"][6:10], "3300")
        self.assertEqual(set(image["Applications"]), {"000000"})

    def test_cli_writes_json_and_honors_captured_ats(self):
        source = ROOT / "examples/blank_cards/blank-ev3-8k.dfc"
        with tempfile.TemporaryDirectory(prefix="dfc2pm3-") as tmp:
            output = Path(tmp) / "card.json"
            with redirect_stderr(io.StringIO()):
                result = DFC2PM3.main(
                    ["dfc2pm3.py", str(source), str(output), "--ats", "05 65 81 02 80"]
                )
            self.assertEqual(result, 0)
            image = json.loads(output.read_text())
            self.assertEqual(image["Card"]["ATS"], "0565810280")


class Dfc2Pm3WriteTests(unittest.TestCase):
    @staticmethod
    def credential(access_rights="01F0"):
        return {
            "Card Generation": "EV3",
            "Card Storage": "8192",
            "UID": "04010203040506",
            "Application Count": "1",
            "Application 00 AID": "010203",
            "Application 00 Key Settings 1": "0F",
            "Application 00 Key Settings 2": "80",
            "Application 00 Key Count": "2",
            "Application 00 Key 00": "11" * 16,
            "Application 00 Key 00 Version": "01",
            "Application 00 Key 01": "22" * 16,
            "Application 00 Key 01 Version": "02",
            "Application 00 File Count": "1",
            "Application 00 File 00 Number": "00",
            "Application 00 File 00 Type": "Backup Data",
            "Application 00 File 00 Communication Settings": "03",
            "Application 00 File 00 Access Rights": access_rights,
            "Application 00 File 00 Size": "2",
            "Application 00 File 00 Data": "AABB",
        }

    def test_creates_files_then_changes_key_zero_last_then_writes(self):
        script = DFC2PM3_WRITE.emit(self.credential())
        create = script.index("hf mfdes createfile")
        key_one = script.index("--newkeyno 1")
        key_zero = script.index("--newkeyno 0")
        write = script.index("hf mfdes write")

        self.assertLess(create, key_one)
        self.assertLess(key_one, key_zero)
        self.assertLess(key_zero, write)
        self.assertIn(f"-n 1 -t aes -k {'22' * 16}", script)
        self.assertIn("-d AABB --commit", script)
        self.assertNotIn("-d 00 --commit", script)

    def test_write_with_key_zero_uses_its_configured_value(self):
        script = DFC2PM3_WRITE.emit(self.credential(access_rights="00F0"))
        self.assertIn(f"-n 0 -t aes -k {'11' * 16}", script)

    def test_change_key_numbers_are_decimal(self):
        credential = self.credential()
        credential["Application 00 Key Count"] = "11"
        credential["Application 00 Key 0A"] = "AA" * 16
        script = DFC2PM3_WRITE.emit(credential)
        self.assertIn("--newkeyno 10 ", script)
        self.assertNotIn("--newkeyno 0A ", script)


class Pm3ProbeTests(unittest.TestCase):
    def test_probe_payload_is_deterministic_with_explicit_nonce(self):
        result = subprocess.run(
            [
                sys.executable,
                str(TOOLS / "pm3_probe.py"),
                "D3494F",
                "--candidate",
                "16909060",
                "--rndb",
                "00" * 16,
                "--overall",
                "1000",
                "--continuation",
                "100",
            ],
            capture_output=True,
            text=True,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        payload = result.stdout.strip().removeprefix("hf mfdes sim --probe ")
        self.assertEqual(len(bytes.fromhex(payload)), 33)
        self.assertTrue(payload.startswith("4F49D3FF0304030201" + "00" * 16))
        self.assertTrue(payload.endswith("00000000E8036400"))

    def test_probe_rejects_invalid_timeout(self):
        result = subprocess.run(
            [sys.executable, str(TOOLS / "pm3_probe.py"), "D3494F", "--overall", "999"],
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("--overall must be 1000..60000", result.stderr)


if __name__ == "__main__":
    unittest.main()
