#!/usr/bin/env python3
"""Behavioral tests for the host-side conversion and probe tools."""

from contextlib import redirect_stderr
import importlib.util
import io
import json
from pathlib import Path
import struct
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


def _load_check_fap_elf():
    path = ROOT / "tests/check_fap_elf.py"
    spec = importlib.util.spec_from_file_location("check_fap_elf", path)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def _build_minimal_arm_elf(
    *,
    sym_value: int,
    sym_type: int,
    rel_type: int,
    fast_rel_bytes: bytes | None = None,
    rodata_bytes: bytes | None = None,
    fapmeta_bytes: bytes | None = None,
) -> bytes:
    """Construct a minimal 32-bit little-endian ARM ELF with .text, .code2, .rel.text."""
    text = b"\x00\xf0\x00\xf8"  # placeholder Thumb BL
    code2 = b"\x70\x47\x00\xbf"  # bx lr; nop
    strtab = b"\x00target_fn\x00"
    # Sym 0: null; Sym 1: target in section 2 (.code2)
    symtab = struct.pack("<IIIBBH", 0, 0, 0, 0, 0, 0)
    symtab += struct.pack("<IIIBBH", 1, sym_value, 4, sym_type & 0x0F, 0, 2)
    rel_text = struct.pack("<II", 0, (1 << 8) | (rel_type & 0xFF))

    extra_sections: list[tuple[bytes, int, int, bytes]] = []
    if fast_rel_bytes is not None:
        extra_sections.append((b".fast.rel.text", 1, 0, fast_rel_bytes))
    if rodata_bytes is not None:
        extra_sections.append((b".rodata", 1, 0x2, rodata_bytes))
    if fapmeta_bytes is not None:
        extra_sections.append((b".fapmeta", 1, 0, fapmeta_bytes))

    shstr_names = [b"", b".text", b".code2", b".strtab", b".symtab", b".rel.text", b".shstrtab"]
    shstr_names.extend(name for name, _, _, _ in extra_sections)
    shstr = b""
    name_offsets = []
    for name in shstr_names:
        name_offsets.append(len(shstr))
        shstr += name + b"\x00"

    payloads = [b"", text, code2, strtab, symtab, rel_text, shstr]
    payloads.extend(data for _, _, _, data in extra_sections)

    body = bytearray(52)  # ELF header placeholder
    offsets = []
    for data in payloads:
        offsets.append(len(body))
        body.extend(data)

    shoff = len(body)
    shdrs = [
        (name_offsets[0], 0, 0, 0, 0, 0, 0, 0, 0, 0),
        (name_offsets[1], 1, 0x6, 0, offsets[1], len(text), 0, 0, 2, 0),
        (name_offsets[2], 1, 0x6, 0, offsets[2], len(code2), 0, 0, 2, 0),
        (name_offsets[3], 3, 0, 0, offsets[3], len(strtab), 0, 0, 1, 0),
        (name_offsets[4], 2, 0, 0, offsets[4], len(symtab), 3, 2, 4, 16),
        (name_offsets[5], 9, 0x40, 0, offsets[5], len(rel_text), 4, 1, 4, 8),
        (name_offsets[6], 3, 0, 0, offsets[6], len(shstr), 0, 0, 1, 0),
    ]
    for idx, (_name, sh_type, sh_flags, data) in enumerate(extra_sections, start=7):
        shdrs.append((name_offsets[idx], sh_type, sh_flags, 0, offsets[idx], len(data), 0, 0, 1, 0))
    for sh in shdrs:
        body.extend(struct.pack("<IIIIIIIIII", *sh))

    ehdr = struct.pack(
        "<16sHHIIIIIHHHHHH",
        b"\x7fELF\x01\x01\x01" + b"\x00" * 9,
        1,  # ET_REL
        40,  # EM_ARM
        1,
        0,
        0,
        shoff,
        0,
        52,
        0,
        0,
        40,
        len(shdrs),
        6,  # .shstrtab
    )
    body[:52] = ehdr
    return bytes(body)


class CheckFapElfTests(unittest.TestCase):
    def test_accepts_odd_thumb_func_cross_section_call(self):
        checker = _load_check_fap_elf()
        with tempfile.TemporaryDirectory(prefix="dfc-elf-") as tmp:
            artifact = Path(tmp) / "sample.fal"
            artifact.write_bytes(
                _build_minimal_arm_elf(sym_value=1, sym_type=2, rel_type=10)
            )
            summary, errors = checker.verify_elf(artifact, check_budgets=False)
            self.assertEqual(errors, [])
            self.assertEqual(summary.reloc_count, 1)
            self.assertEqual(summary.code2_size, 4)

    def test_rejects_stt_section_and_even_thumb_targets(self):
        checker = _load_check_fap_elf()
        with tempfile.TemporaryDirectory(prefix="dfc-elf-") as tmp:
            sec_elf = Path(tmp) / "sec.fal"
            sec_elf.write_bytes(_build_minimal_arm_elf(sym_value=0, sym_type=3, rel_type=10))
            _, errors = checker.verify_elf(sec_elf, check_budgets=False)
            self.assertTrue(any("STT_SECTION" in e for e in errors), errors)

            even_elf = Path(tmp) / "even.fal"
            even_elf.write_bytes(_build_minimal_arm_elf(sym_value=0, sym_type=2, rel_type=30))
            _, errors = checker.verify_elf(even_elf, check_budgets=False)
            self.assertTrue(any("even symbol" in e for e in errors), errors)

            bad_type_elf = Path(tmp) / "badtype.fal"
            bad_type_elf.write_bytes(_build_minimal_arm_elf(sym_value=1, sym_type=2, rel_type=99))
            _, errors = checker.verify_elf(bad_type_elf, check_budgets=False)
            self.assertTrue(any("unsupported relocation type 99" in e for e in errors), errors)

            # Fast-rel encoding of an even local R_ARM_THM_CALL target.
            fast_rel = struct.pack("<BIBIIIBBB", 1, 1, 0x80 | 10, 2, 0, 1, 0, 0, 0)
            fast_elf = Path(tmp) / "fast.fal"
            fast_elf.write_bytes(
                _build_minimal_arm_elf(
                    sym_value=1, sym_type=2, rel_type=10, fast_rel_bytes=fast_rel
                )
            )
            _, errors = checker.verify_elf(fast_elf, check_budgets=False)
            self.assertTrue(any("would emit ARM BLX" in e for e in errors), errors)

    def test_version_gate_accepts_match_and_rejects_mismatch(self):
        checker = _load_check_fap_elf()
        with tempfile.TemporaryDirectory(prefix="dfc-ver-") as tmp:
            root = Path(tmp)
            (root / "application.fam").write_text('App(appid="dfc", fap_version="2.0.0")\n')
            (root / "dfc_i.h").write_text('#define DFC_VERSION "2.0.0"\n')

            def make_fapmeta(major: int, minor: int, stack_size: int = 4096) -> bytes:
                return struct.pack(
                    "<4sIIhhI32s?32s",
                    b"HDGR",
                    1,
                    (88 << 16) | 2,
                    7,
                    stack_size,
                    (major << 16) | minor,
                    b"DFC",
                    False,
                    b"",
                )

            good = root / "dfc.fap"
            good.write_bytes(
                _build_minimal_arm_elf(
                    sym_value=1,
                    sym_type=2,
                    rel_type=10,
                    rodata_bytes=b"DFC 2.0.0\x00",
                    fapmeta_bytes=make_fapmeta(2, 0),
                )
            )
            _, errors = checker.verify_elf(good, check_budgets=True, repo_root=root)
            self.assertEqual(errors, [])

            # Mismatched .fapmeta version, oversized stack, and stale About .rodata must fail.
            bad = root / "dfc.fap"
            bad.write_bytes(
                _build_minimal_arm_elf(
                    sym_value=1,
                    sym_type=2,
                    rel_type=10,
                    rodata_bytes=b"DFC 1.1.1\x00",
                    fapmeta_bytes=make_fapmeta(1, 1, stack_size=5120),
                )
            )
            (root / "dfc_i.h").write_text('#define DFC_VERSION "1.1.1"\n')
            _, errors = checker.verify_elf(bad, check_budgets=True, repo_root=root)
            self.assertTrue(any("dfc_i.h DFC_VERSION" in e for e in errors), errors)
            self.assertTrue(any(".fapmeta app_version" in e for e in errors), errors)
            self.assertTrue(any(".fapmeta stack_size" in e for e in errors), errors)
            self.assertTrue(any("About title" in e for e in errors), errors)


class CheckCryptoPinTests(unittest.TestCase):
    @staticmethod
    def _load_checker():
        spec = importlib.util.spec_from_file_location(
            "check_crypto_pin", ROOT / "tests/check_crypto_pin.py"
        )
        module = importlib.util.module_from_spec(spec)
        sys.modules[spec.name] = module
        spec.loader.exec_module(module)
        return module

    def test_pinned_submodules_pass_pin_check(self):
        checker = self._load_checker()
        errors = checker.verify_pins(ROOT / "lib/dfc-core", ROOT / "lib/tiny-crypto-c")
        self.assertEqual(errors, [])

    def test_rejects_downgraded_or_incomplete_crypto(self):
        checker = self._load_checker()
        with tempfile.TemporaryDirectory(prefix="dfc-pin-") as tmp:
            core = Path(tmp) / "core"
            crypto = Path(tmp) / "crypto"
            core.mkdir()
            (crypto / "src/tiny_crypto").mkdir(parents=True)
            (core / "manifest.json").write_text(
                json.dumps(
                    {
                        "schema": 1,
                        "version": "2.3.0",
                        "plugins": {"p": {"tiny_crypto_sources": ["src/crc.c"]}},
                    }
                )
            )
            (crypto / "src/tiny_crypto/common.h").write_text(
                "#define TC_VERSION_MAJOR 2\n"
                "#define TC_VERSION_MINOR 0\n"
                "#define TC_VERSION_PATCH 0\n"
            )
            errors = checker.verify_pins(core, crypto)
            self.assertTrue(any("tiny-crypto-c version" in e for e in errors), errors)
            self.assertTrue(any("src/crc.c" in e for e in errors), errors)
            self.assertTrue(any("config_aes.h" in e for e in errors), errors)


if __name__ == "__main__":
    unittest.main()
