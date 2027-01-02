#!/usr/bin/env python3
"""Run every card and text plugin on this computer, talking to them as a reader.

A card runs with the codec and the engine of one build in one program.
"""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import struct
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
import zlib

from app_build import HOST, ROOT, apps, build, codec_of
from probe_dfcb import Session, exchange, framed


BLANKS = ROOT / "files/blank"
# The builds of the card code, the smallest first.
BUILDS = ("desfire_ev1", "desfire", "desfire_full")
# What decides how the memory of a card is laid out, apart from the features.
LAYOUT = (
    "DFC_BUILD_PROFILE",
    "DFC_ENABLE_KEY_SETS",
    "DFC_MAX_APPS",
    "DFC_MAX_FILES",
    "DFC_MAX_KEYS",
    "DFC_FILE_POOL_SIZE",
    "DFC_KEY_POOL_SIZE",
    "DFC_MAX_FILE_DATA",
)
SOURCES = ROOT / "examples/blank_cards"
WUPA = "7 52"


class BuildTests(unittest.TestCase):
    @staticmethod
    def _device_apps():
        found = {}

        def app(**fields):
            found[fields["appid"]] = SimpleNamespace(**fields)

        manifest = ROOT / "application.fam"
        kinds = SimpleNamespace(EXTERNAL="external", PLUGIN="plugin")
        names = {
            "App": app,
            "Lib": lambda **fields: SimpleNamespace(**fields),
            "FlipperAppType": kinds,
            "app_manifest_path": str(manifest),
        }
        exec(compile(manifest.read_text(), str(manifest), "exec"), names, {})
        return found

    def test_every_app_uses_the_table_ciphers(self):
        # The computed S-boxes, the library's default, are too slow for the card
        # emulator to answer a long enciphered read inside the reader's FWT.
        # Reader plugins act as the PCD (no card-side FWT deadline) and use
        # constant-time S-boxes to save SRAM.
        for name, app in apps().items():
            expected_suffix = "CONSTANT_TIME" if name.startswith("dfc_reader") else "FAST"
            for cipher in ("AES", "DES"):
                with self.subTest(app=name, cipher=cipher):
                    mode = f"TC_{cipher}_SBOX_MODE"
                    values = [value for key, value in app.cdefines if key == mode]
                    self.assertEqual(values, [f"{mode}_{expected_suffix}"])

    def test_device_manifest_enables_unity_and_optimizations(self):
        device = self._device_apps()
        dfc_app = device["dfc"]
        self.assertLessEqual(dfc_app.stack_size, 4 * 1024)
        self.assertEqual(len(dfc_app.fap_private_libs), 1)
        app_lib = dfc_app.fap_private_libs[0]
        self.assertEqual(app_lib.name, "dfc_flipper_unity")
        self.assertEqual(app_lib.sources, ["unity_app.c"])
        for flag in (
            "-fwhole-program",
            "-fno-function-sections",
            "-fvisibility=hidden",
            "-fmerge-all-constants",
        ):
            self.assertIn(flag, app_lib.cflags)

        for name, app in device.items():
            if name == "dfc":
                continue
            defines = dict(app.cdefines)
            with self.subTest(plugin=name):
                expected_wide = "0" if name.startswith("dfc_reader") else "1"
                self.assertEqual(defines.get("TC_AES_WIDE_OPS"), expected_wide)
                self.assertEqual(defines.get("DFC_PORT_RANDOM_NO_RETRY"), "1")
                self.assertEqual(len(app.fap_private_libs), 1)
                core_lib = app.fap_private_libs[0]
                self.assertEqual(core_lib.name, "dfc_flipper_unity")
                self.assertEqual(len(core_lib.sources), 1)
                self.assertTrue(core_lib.sources[0].startswith("unity_"))
                for flag in (
                    "-mno-long-calls",
                    "-fwhole-program",
                    "-fno-function-sections",
                    "-fvisibility=hidden",
                    "-fmerge-all-constants",
                ):
                    self.assertIn(flag, core_lib.cflags)
                if name.startswith("dfc_card_desfire"):
                    self.assertEqual(defines.get("DFC_BYTEBUF_IN_UNITY"), "1")
                if name.startswith("dfc_reader"):
                    self.assertEqual(defines.get("DFC_ENABLE_EMULATOR"), "0")
                    self.assertEqual(defines.get("DFC_ENABLE_READER"), "1")

        for slim, full in (
            ("dfc_text_import", "dfc_text_import_full"),
            ("dfc_text_export", "dfc_text_export_full"),
        ):
            self.assertIn(slim, device)
            self.assertIn(full, device)
            self.assertEqual(dict(device[slim].cdefines).get("DFC_ENABLE_KEY_SETS"), "0")
            self.assertNotEqual(dict(device[full].cdefines).get("DFC_ENABLE_KEY_SETS"), "0")

    def test_version_is_semver_and_consistent(self):
        app = self._device_apps()["dfc"]
        version = app.fap_version
        self.assertRegex(version, r"^\d+\.\d+\.\d+$", "fap_version must be SemVer MAJOR.MINOR.PATCH")

        header = (ROOT / "dfc_i.h").read_text(encoding="utf-8")
        version_match = re.search(r'#define\s+DFC_VERSION\s+"([^"]+)"', header)
        self.assertIsNotNone(version_match, "dfc_i.h must define string fallback DFC_VERSION")
        self.assertEqual(version_match.group(1), version)

        url_match = re.search(r'#define\s+DFC_REPO_URL\s+"([^"]+)"', header)
        self.assertIsNotNone(url_match, "dfc_i.h must define DFC_REPO_URL")
        self.assertEqual(url_match.group(1), app.fap_weburl)

        about_src = (ROOT / "scenes/dfc_scene_about.c").read_text(encoding="utf-8")
        self.assertIn('"DFC " DFC_VERSION', about_src)

        changelog = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")
        heading_match = re.search(r"^v(\d+\.\d+(?:\.\d+)?):$", changelog, re.MULTILINE)
        self.assertIsNotNone(heading_match, "CHANGELOG.md must contain a versioned heading")
        self.assertEqual(heading_match.group(1), version)

    @staticmethod
    def _png_to_xbm(path: Path):
        raw = path.read_bytes()
        assert raw[:8] == b"\x89PNG\r\n\x1a\n", f"not a PNG: {path}"
        pos = 8
        idat = bytearray()
        palette = None
        w = h = bd = ct = 0
        while pos < len(raw):
            ln, typ = struct.unpack(">I4s", raw[pos : pos + 8])
            chunk = raw[pos + 8 : pos + 8 + ln]
            pos += 12 + ln
            if typ == b"IHDR":
                w, h, bd, ct, comp, flt, inter = struct.unpack(">IIBBBBB", chunk)
                assert comp == 0 and flt == 0 and inter == 0
            elif typ == b"PLTE":
                palette = [tuple(chunk[i : i + 3]) for i in range(0, len(chunk), 3)]
            elif typ == b"IDAT":
                idat.extend(chunk)
            elif typ == b"IEND":
                break
        data = zlib.decompress(bytes(idat))
        if ct == 0 and bd == 1:
            row_bytes, bpp = (w + 7) // 8, 1
        elif ct == 2 and bd == 8:
            row_bytes, bpp = w * 3, 3
        elif ct == 3 and bd == 8:
            row_bytes, bpp = w, 1
        else:
            raise AssertionError(f"unsupported PNG mode ct={ct} bd={bd} in {path}")
        prev = bytearray(row_bytes)
        rows = []
        idx = 0
        for _ in range(h):
            ftype = data[idx]
            idx += 1
            row = bytearray(data[idx : idx + row_bytes])
            idx += row_bytes
            for i in range(row_bytes):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                if ftype == 1:
                    row[i] = (row[i] + a) & 0xFF
                elif ftype == 2:
                    row[i] = (row[i] + b) & 0xFF
                elif ftype == 3:
                    row[i] = (row[i] + ((a + b) >> 1)) & 0xFF
                elif ftype == 4:
                    p = a + b - c
                    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                    pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                    row[i] = (row[i] + pr) & 0xFF
            rows.append(row)
            prev = row
        xbm_row = (w + 7) // 8
        out = bytearray(xbm_row * h)
        for y, row in enumerate(rows):
            for x in range(w):
                if ct == 0 and bd == 1:
                    is_black = ((row[x >> 3] >> (7 - (x & 7))) & 1) == 0
                elif ct == 2 and bd == 8:
                    is_black = (row[3 * x] * 299 + row[3 * x + 1] * 587 + row[3 * x + 2] * 114) < 128000
                else:
                    r, g, b = palette[row[x]]
                    is_black = (r * 299 + g * 587 + b * 114) < 128000
                if is_black:
                    out[y * xbm_row + (x >> 3)] |= 1 << (x & 7)
        return w, h, bytes(out)

    @staticmethod
    def _decode_ficon_frame(frame: bytes) -> bytes:
        if frame[0] == 0:
            return frame[1:]
        assert frame[0] == 1 and frame[1] == 0
        enc_len = frame[2] | (frame[3] << 8)
        assert len(frame) == 4 + enc_len
        src = frame[4:]
        bitpos = 0
        total_bits = len(src) * 8

        def get_bits(n):
            nonlocal bitpos
            if bitpos + n > total_bits:
                return None
            val = 0
            for _ in range(n):
                val = (val << 1) | ((src[bitpos >> 3] >> (7 - (bitpos & 7))) & 1)
                bitpos += 1
            return val

        win = bytearray(256)
        head = 0
        out = bytearray()
        while bitpos < total_bits:
            tag = get_bits(1)
            if tag is None:
                break
            if tag == 1:
                byte = get_bits(8)
                if byte is None:
                    break
                win[head & 0xFF] = byte
                head += 1
                out.append(byte)
            else:
                idx = get_bits(8)
                cnt = get_bits(4)
                if idx is None or cnt is None:
                    break
                dist = idx + 1
                for _ in range(cnt + 1):
                    byte = win[(head - dist) & 0xFF]
                    win[head & 0xFF] = byte
                    head += 1
                    out.append(byte)
        return bytes(out)

    def test_icons_match_sources(self):
        # Only the 10px file-browser glyphs stay baked into permanent dfc.fap .rodata.
        baked = sorted(p.name for p in (ROOT / "images").glob("*.png"))
        self.assertEqual(baked, ["Binary_10px.png", "Nfc_10px.png"])

        sources = sorted((ROOT / "icon_sources").glob("*.png"))
        compiled = sorted((ROOT / "files/icons").glob("*.ficon"))
        self.assertEqual([p.stem for p in sources], [p.stem for p in compiled])
        self.assertGreaterEqual(len(sources), 5)

        for png_path, ficon_path in zip(sources, compiled):
            with self.subTest(icon=png_path.stem):
                pw, ph, expected_xbm = self._png_to_xbm(png_path)
                raw = ficon_path.read_bytes()
                self.assertGreater(len(raw), 4)
                fw, fh = struct.unpack("<HH", raw[:4])
                self.assertEqual((fw, fh), (pw, ph))
                decoded = self._decode_ficon_frame(raw[4:])
                self.assertEqual(decoded, expected_xbm)


class PluginTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="dfc-plugins-")
        cls.work = Path(cls.temporary.name)
        names = [name for name in apps() if name.startswith(("dfc_card_", "dfc_text_", "dfc_reader"))]

        def make(name):
            kind = name.split("_")[1]
            build(name, [HOST / f"{kind}_host.c"], cls.work / name, codec=kind != "text")

        with ThreadPoolExecutor(max_workers=2) as pool:
            list(pool.map(make, names))

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def convert(self, direction, source, output):
        return subprocess.run(
            [self.work / f"dfc_text_{direction}", source, output], capture_output=True, text=True
        )

    def card(self, plugin, name):
        self.changed = self.work / f"{plugin}-{name}-changed.dfcb"
        return Session(self.work / f"dfc_card_{plugin}", BLANKS / f"blank-{name}.dfcb", self.changed)

    def text(self):
        output = self.changed.with_suffix(".dfc")
        self.assertEqual(self.convert("export", self.changed, output).returncode, 0)
        return output.read_text()

    def test_blanks_are_the_sources_compiled(self):
        self.assertEqual(
            {path.stem for path in SOURCES.glob("*.dfc")}, {path.stem for path in BLANKS.iterdir()}
        )
        for binary in sorted(BLANKS.iterdir()):
            with self.subTest(binary.stem):
                output = self.work / "blank.dfcb"
                result = self.convert("import", SOURCES / f"{binary.stem}.dfc", output)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(output.read_bytes(), binary.read_bytes())
                again = self.work / "blank.dfc"
                self.assertEqual(self.convert("export", binary, again).returncode, 0)
                self.assertEqual(self.convert("import", again, output).returncode, 0)
                self.assertEqual(output.read_bytes(), binary.read_bytes())

    def test_text_errors_name_the_line(self):
        broken = self.work / "broken.dfc"
        text = (SOURCES / "blank-ev3-8k.dfc").read_text()
        broken.write_text(text.replace("PICC Key Settings 1: 0F", "PICC Key Settings 1: 0G"))
        result = self.convert("import", broken, self.work / "broken.dfcb")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("line 7:", result.stderr)

    def test_unused_cards_do_not_change(self):
        for plugin in BUILDS:
            for path in sorted(BLANKS.iterdir()):
                name = path.stem[len("blank-") :]
                if plugin == "desfire_ev1" and not name.startswith("ev1"):
                    continue
                with self.subTest(plugin, name=name):
                    session = self.card(plugin, name)
                    session.send("off")
                    self.assertIn("changed 0", session.close())
                    self.assertEqual(self.changed.read_bytes(), path.read_bytes())

    def test_the_small_build_leaves_later_cards_to_the_next(self):
        for name in ("ev2-4k", "ev3-8k"):
            with self.subTest(name):
                session = self.card("desfire_ev1", name)
                with self.assertRaises(RuntimeError) as refused:
                    session.send("off")
                # DfcCardUnsupported, which makes the app try the next build.
                self.assertIn("status 2", str(refused.exception))

    def test_a_card_with_every_feature_is_for_the_last_build(self):
        card = ROOT / "tests/fixtures/every-feature.dfcb"
        for plugin in BUILDS[:-1]:
            with self.subTest(plugin):
                with self.assertRaises(RuntimeError) as refused:
                    Session(self.work / f"dfc_card_{plugin}", card).send("off")
                self.assertIn("status 2", str(refused.exception))
        changed = self.work / "every-feature-changed.dfcb"
        session = Session(self.work / f"dfc_card_{BUILDS[-1]}", card, changed)
        session.send(framed([0xE0, 0x80]))
        self.assertEqual(exchange(session, b"\x60", 0)[0], 0xAF)
        self.assertIn("changed 0", session.close())
        self.assertEqual(changed.read_bytes(), card.read_bytes())

    def test_full_text_plugins_round_trip_every_feature_card(self):
        card = ROOT / "tests/fixtures/every-feature.dfcb"
        exported = self.work / "every-feature.dfc"
        reimported = self.work / "every-feature-roundtrip.dfcb"

        slim_export = subprocess.run(
            [self.work / "dfc_text_export", card, exported], capture_output=True, text=True
        )
        self.assertNotEqual(slim_export.returncode, 0)

        full_export = subprocess.run(
            [self.work / "dfc_text_export_full", card, exported], capture_output=True, text=True
        )
        self.assertEqual(full_export.returncode, 0, full_export.stderr)

        slim_import = subprocess.run(
            [self.work / "dfc_text_import", exported, reimported], capture_output=True, text=True
        )
        self.assertNotEqual(slim_import.returncode, 0)

        full_import = subprocess.run(
            [self.work / "dfc_text_import_full", exported, reimported],
            capture_output=True,
            text=True,
        )
        self.assertEqual(full_import.returncode, 0, full_import.stderr)
        self.assertEqual(reimported.read_bytes(), card.read_bytes())

    def test_the_app_names_the_builds_of_the_manifest(self):
        catalog = (ROOT / "dfc_card_catalog.c").read_text()
        named = re.findall(r'\{"(dfc_codec_\w+)", "(dfc_card_\w+)", (?:"(\w+)"|NULL)\}', catalog)
        self.assertEqual([engine[len("dfc_card_") :] for _, engine, _ in named], list(BUILDS))
        for codec, engine, reader in named:
            self.assertEqual(codec, codec_of(engine))
            for name in filter(None, (codec, engine, reader)):
                self.assertIn(name, apps())
        # The capacities lay out the memory that the plugins of a build share.
        for codec, engine, reader in named:
            sized = [
                {key: value for key, value in apps()[name].cdefines if key in LAYOUT}
                for name in filter(None, (codec, engine, reader))
            ]
            self.assertTrue(all(one == sized[0] for one in sized), engine)

    def test_every_build_answers_as_the_card(self):
        for plugin in BUILDS:
            with self.subTest(plugin):
                self.check_desfire(plugin)

    def check_desfire(self, plugin):
        session = self.card(plugin, "ev1-2k")
        self.assertEqual(session.send(framed([0xE0, 0x80])), framed(bytes.fromhex("0565810280")).upper())
        # Only the rate the radio runs at may be chosen.
        self.assertEqual(session.send(framed([0xD0, 0x11, 0x00])), framed([0xD0]).upper())
        self.assertEqual(session.send(framed([0xD0, 0x11, 0x05])), "-")
        self.assertEqual(exchange(session, b"\x60", 0)[0], 0xAF)
        self.assertEqual(session.send("off"), "- sleep")

        session.send(framed([0xE0, 0x80]))
        self.assertEqual(exchange(session, bytes.fromhex("9060000000"), 0)[-2:].hex(), "91af")
        # Damage goes unanswered and does not end the session.
        self.assertEqual(session.send("0360000000"), "-")
        self.assertEqual(session.send(framed([0xC2])), framed([0xC2]).upper() + " sleep")
        self.assertEqual(session.send(WUPA), "- sleep")

        session.send(framed([0xE0, 0x80]))
        select = bytes.fromhex("00a4040007d276000085010000")
        self.assertEqual(exchange(session, select, 0)[-2:].hex(), "9000")
        events = session.close()
        self.assertIn("event 0", events)
        self.assertIn("changed 0", events)

    def test_transaction_timer_expires_and_rolls_back(self):
        # Build an EV3 card with a 1-second transaction timer (capability byte 5 = 0x01)
        # and a 16-byte Backup Data file (free read/write access EE EE).
        source = self.work / "timer_card.dfc"
        source.write_text(
            "Filetype: DFC Credential\n"
            "Version: 8\n"
            "Card Generation: EV3\n"
            "Card Storage: 4096\n"
            "UID: 04 11 22 33 44 55 66\n"
            "UID Provenance: Real\n"
            "PICC Key Settings 1: 0F\n"
            "PICC Key Settings 2: 01\n"
            "PICC Authentication Commands: D40\n"
            "PICC Preferred Authentication Command: D40\n"
            "PICC Key Count: 1\n"
            "PICC Key 00: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00\n"
            "PICC Key 00 Version: 00\n"
            "PICC File Count: 0\n"
            "Application Count: 1\n"
            "Application 00 AID: 01 02 03\n"
            "Application 00 Key Settings 1: 0F\n"
            "Application 00 Key Settings 2: 81\n"
            "Application 00 Authentication Commands: AES, EV2First\n"
            "Application 00 Preferred Authentication Command: AES\n"
            "Application 00 Key Count: 1\n"
            "Application 00 Key 00: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00\n"
            "Application 00 Key 00 Version: 00\n"
            "Application 00 File Count: 1\n"
            "Application 00 File 00 Number: 01\n"
            "Application 00 File 00 Type: Backup Data\n"
            "Application 00 File 00 Communication Settings: 00\n"
            "Application 00 File 00 Access Rights: EE EE\n"
            "Application 00 File 00 Size: 16\n"
            "Application 00 File 00 Data: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00\n"
            "Application 00 File 00 Data Complete: 1\n"
            "Application 00 Capability Data: 00 00 00 00 00 01 00 00 00 00\n"
        )
        card = self.work / "timer_card.dfcb"
        self.assertEqual(self.convert("import", source, card).returncode, 0)
        session = Session(self.work / "dfc_card_desfire", card)

        # 1) Write committed within 1 s succeeds and persists.
        session.send(framed([0xE0, 0x80]))
        self.assertEqual(exchange(session, bytes([0x5A, 3, 2, 1]), 0), b"\x00")
        self.assertEqual(
            exchange(session, bytes([0x3D, 1, 0, 0, 0, 4, 0, 0, 0xDE, 0xAD, 0xBE, 0xEF]), 1),
            b"\x00",
        )
        self.assertEqual(session.send("tick 400"), "ok")
        self.assertEqual(exchange(session, bytes([0xC7]), 0), b"\x00")
        self.assertEqual(
            exchange(session, bytes([0xBD, 1, 0, 0, 0, 4, 0, 0]), 1),
            b"\x00\xDE\xAD\xBE\xEF",
        )

        # 2) Write held > 1 s before CommitTransaction drops activation silently and rolls back.
        self.assertEqual(
            exchange(session, bytes([0x3D, 1, 0, 0, 0, 4, 0, 0, 0xCA, 0xFE, 0xBA, 0xBE]), 0),
            b"\x00",
        )
        self.assertEqual(session.send("tick 1100"), "ok")
        self.assertEqual(session.send(framed([0x02 | 1, 0xC7])), "- sleep")
        # Re-activate and verify the file still holds DE AD BE EF.
        session.send(framed([0xE0, 0x80]))
        self.assertEqual(exchange(session, bytes([0x5A, 3, 2, 1]), 0), b"\x00")
        self.assertEqual(
            exchange(session, bytes([0xBD, 1, 0, 0, 0, 4, 0, 0]), 1),
            b"\x00\xDE\xAD\xBE\xEF",
        )

        # 3) Long idle gap before activation and 32-bit tick wrap-around do not falsely expire.
        self.assertEqual(session.send("off"), "- sleep")
        self.assertEqual(session.send("settick 4294967200"), "ok")
        self.assertEqual(session.send("tick 5000"), "ok")
        self.assertEqual(session.send("settick 4294967200"), "ok")
        session.send(framed([0xE0, 0x80]))
        self.assertEqual(exchange(session, bytes([0x5A, 3, 2, 1]), 0), b"\x00")
        self.assertEqual(
            exchange(session, bytes([0x3D, 1, 0, 0, 0, 4, 0, 0, 0x11, 0x22, 0x33, 0x44]), 1),
            b"\x00",
        )
        # 200 ms across 32-bit wrap (4294967200 -> 104) must still commit.
        self.assertEqual(session.send("tick 200"), "ok")
        self.assertEqual(exchange(session, bytes([0xC7]), 0), b"\x00")
        self.assertEqual(
            exchange(session, bytes([0xBD, 1, 0, 0, 0, 4, 0, 0]), 1),
            b"\x00\x11\x22\x33\x44",
        )
        session.close()

    def test_chained_iso_dep_write_data_over_128_bytes(self):
        # Create an application and a 256-byte Standard Data file, then write all
        # 256 bytes in one chained ISO-DEP WriteData_ISO (0x8D) command (> 128 B)
        # split across 60-byte I-blocks with R(ACK) handshakes and read it back.
        session = self.card("desfire", "ev3-8k")
        session.send(framed([0xE0, 0x80]))
        block = 0

        def send_apdu(payload: bytes) -> bytes:
            nonlocal block
            reply = bytes.fromhex(session.send(framed([0x02 | block, *payload])).strip("- "))
            block ^= 1
            result = bytearray()
            while True:
                result.extend(reply[1:-2])
                if not (reply[0] & 0x10):
                    return bytes(result)
                reply = bytes.fromhex(session.send(framed([0xA2 | block])).strip("- "))
                block ^= 1

        # CreateApplication(AID=010203, KS1=0x0F, KS2=0x81), SelectApplication,
        # CreateStdDataFile(file=01, comm=00 plain, rights=EEEE, size=256).
        self.assertEqual(send_apdu(bytes([0xCA, 0x03, 0x02, 0x01, 0x0F, 0x81])), b"\x00")
        self.assertEqual(send_apdu(bytes([0x5A, 0x03, 0x02, 0x01])), b"\x00")
        self.assertEqual(
            send_apdu(bytes([0xCD, 0x01, 0x00, 0xEE, 0xEE, 0x00, 0x01, 0x00])),
            b"\x00",
        )

        # WriteData_ISO (0x8D): 8-byte header + 256-byte payload = 264 B (> 128 B).
        pattern = bytes((i * 13 + 7) & 0xFF for i in range(256))
        cmd = bytes([0x8D, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00]) + pattern
        chunks = [cmd[i : i + 60] for i in range(0, len(cmd), 60)]
        self.assertGreater(len(chunks), 2)
        for chunk in chunks[:-1]:
            ack = bytes.fromhex(session.send(framed([0x12 | block, *chunk])))
            self.assertEqual(ack[0], 0xA2 | block)
            block ^= 1
        final_reply = send_apdu(chunks[-1])
        self.assertEqual(final_reply, b"\x00")

        # ReadData back (0xBD) across DESFire 0xAF continuations and compare.
        part = send_apdu(bytes([0xBD, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00]))
        got = bytearray(part[1:])
        while part[0] == 0xAF:
            part = send_apdu(bytes([0xAF]))
            got.extend(part[1:])
        self.assertEqual(part[0], 0x00)
        self.assertEqual(bytes(got), pattern)
        events = session.close()
        self.assertIn("changed 1", events)

    def test_door_blank_proximity_check_and_enrollment_lifecycle(self):
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
        from cryptography.hazmat.primitives.cmac import CMAC

        def aes_cmac8(key: bytes, msg: bytes) -> bytes:
            mac = CMAC(algorithms.AES(key))
            mac.update(msg)
            full = mac.finalize()
            return bytes(full[1::2])

        def wrap(ins: int, data: bytes = b"") -> bytes:
            if not data:
                return bytes([0x90, ins, 0x00, 0x00, 0x00])
            return bytes([0x90, ins, 0x00, 0x00, len(data)]) + data + b"\x00"

        def make_sender(session):
            block = [0]

            def send_apdu(payload: bytes) -> bytes:
                reply = bytes.fromhex(
                    session.send(framed([0x02 | block[0], *payload])).strip("- ")
                )
                block[0] ^= 1
                result = bytearray()
                while True:
                    result.extend(reply[1:-2])
                    if not (reply[0] & 0x10):
                        return bytes(result)
                    reply = bytes.fromhex(
                        session.send(framed([0xA2 | block[0]])).strip("- ")
                    )
                    block[0] ^= 1

            return send_apdu, block

        # 1) Unauthenticated proximity checks + error boundaries on blank-ev3-8k-door.dfcb
        zero_key = bytes(16)
        session = self.card("desfire", "ev3-8k-door")
        session.send(framed([0xE0, 0x80]))
        send_apdu, block = make_sender(session)

        for splits in ((2, 2, 2, 2), (3, 5)):
            prep = send_apdu(wrap(0xF0))
            self.assertEqual(prep, bytes.fromhex("010320009190"))
            published = prep[:-2]
            transcript = bytearray()
            offset = 0
            for n in splits:
                rnd_c = bytes((0xA0 + offset + i) & 0xFF for i in range(n))
                reply = send_apdu(wrap(0xF2, bytes([n]) + rnd_c))
                self.assertEqual(reply[-2:], b"\x91\x90")
                self.assertEqual(len(reply) - 2, n)
                transcript.extend(reply[:-2])
                transcript.extend(rnd_c)
                offset += n
            reader_mac = aes_cmac8(zero_key, b"\xFD" + published + bytes(transcript))
            expected_card_mac = aes_cmac8(zero_key, b"\x90" + published + bytes(transcript))
            verify = send_apdu(wrap(0xFD, reader_mac))
            self.assertEqual(verify, expected_card_mac + b"\x91\x90")

        # Error boundaries: premature VerifyPC -> 91 0B; invalid round len -> 91 0C;
        # overflow -> 91 07; length mismatch -> 91 7E.
        self.assertEqual(send_apdu(wrap(0xF0))[-2:], b"\x91\x90")
        self.assertEqual(send_apdu(wrap(0xFD, bytes(8))), b"\x91\x0B")
        self.assertEqual(send_apdu(wrap(0xF0))[-2:], b"\x91\x90")
        self.assertEqual(send_apdu(wrap(0xF2, b"\x00")), b"\x91\x0C")
        self.assertEqual(send_apdu(wrap(0xF0))[-2:], b"\x91\x90")
        self.assertEqual(send_apdu(wrap(0xF2, b"\x05" + bytes(5)))[-2:], b"\x91\x90")
        self.assertEqual(send_apdu(wrap(0xF2, b"\x04" + bytes(4))), b"\x91\x07")
        self.assertEqual(send_apdu(wrap(0xF0))[-2:], b"\x91\x90")
        self.assertEqual(send_apdu(wrap(0xF2, b"\x04\x01\x02")), b"\x91\x7E")

        # Bad VerifyPC MAC returns 91 90 + 8 opaque bytes and latches 91 0B until reset.
        prep = send_apdu(wrap(0xF0))
        self.assertEqual(prep, bytes.fromhex("010320009190"))
        rnd_c = bytes(range(1, 9))
        pc = send_apdu(wrap(0xF2, b"\x08" + rnd_c))
        self.assertEqual(pc[-2:], b"\x91\x90")
        good_mac = aes_cmac8(zero_key, b"\xFD" + prep[:-2] + pc[:-2] + rnd_c)
        bad_mac = bytes([good_mac[0] ^ 0xFF]) + good_mac[1:]
        bad_verify = send_apdu(wrap(0xFD, bad_mac))
        self.assertEqual(bad_verify[-2:], b"\x91\x90")
        self.assertEqual(len(bad_verify), 10)
        self.assertEqual(send_apdu(wrap(0x45)), b"\x91\x0B")

        # Reset activation clears the failed-PC latch.
        self.assertEqual(session.send("off"), "- sleep")
        session.send(framed([0xE0, 0x80]))
        block[0] = 0
        self.assertEqual(send_apdu(wrap(0x45))[-2:], b"\x91\x00")

        # 2) Enroll EV2 AES app + 16-byte file on blank-ev3-8k-door, save & round-trip via .dfc.
        enrolled_data = bytes(range(0x30, 0x40))
        self.assertEqual(send_apdu(wrap(0xCA, bytes([3, 2, 1, 0x0F, 0x81]))), b"\x91\x00")
        self.assertEqual(send_apdu(wrap(0x5A, bytes([3, 2, 1]))), b"\x91\x00")
        self.assertEqual(
            send_apdu(wrap(0xCD, bytes([1, 0x01, 0xEE, 0x0E, 16, 0, 0]))), b"\x91\x00"
        )
        self.assertEqual(
            send_apdu(wrap(0x3D, bytes([1, 0, 0, 0, 16, 0, 0]) + enrolled_data)), b"\x91\x00"
        )
        events = session.close()
        self.assertIn("changed 1", events)

        exported_text = self.text()
        self.assertIn("PICC Proximity Option: 01", exported_text)
        self.assertIn("PICC Proximity Published Response Time: 800", exported_text)
        self.assertIn("PICC Proximity Bitrate: 00", exported_text)
        reimported_dfc = self.work / "door-enrolled.dfc"
        reimported_dfcb = self.work / "door-enrolled.dfcb"
        reimported_dfc.write_text(exported_text)
        self.assertEqual(self.convert("import", reimported_dfc, reimported_dfcb).returncode, 0)

        # 3) Re-emulate reloaded door card: AuthenticateEV2First -> ProximityCheck uses
        # KSesAuthMAC (not static key 0x21) and does NOT increment CmdCtr.
        session2 = Session(self.work / "dfc_card_desfire", reimported_dfcb)
        session2.send(framed([0xE0, 0x80]))
        send2, _ = make_sender(session2)
        self.assertEqual(send2(wrap(0x5A, bytes([3, 2, 1]))), b"\x91\x00")

        step1 = send2(wrap(0x71, bytes([0x00, 0x00])))
        self.assertEqual(step1[-2:], b"\x91\xAF")
        self.assertEqual(len(step1), 18)
        aes0 = Cipher(algorithms.AES(zero_key), modes.CBC(bytes(16)))
        dec = aes0.decryptor()
        rnd_b = dec.update(step1[:-2]) + dec.finalize()
        rnd_a = bytes(range(0x51, 0x61))
        rnd_b_rot = rnd_b[1:] + rnd_b[:1]
        enc = aes0.encryptor()
        token = enc.update(rnd_a + rnd_b_rot) + enc.finalize()
        step2 = send2(wrap(0xAF, token))
        self.assertEqual(step2[-2:], b"\x91\x00")
        self.assertEqual(len(step2), 34)
        dec2 = aes0.decryptor()
        plain2 = dec2.update(step2[:-2]) + dec2.finalize()
        ti = plain2[:4]
        self.assertEqual(plain2[4:20], rnd_a[1:] + rnd_a[:1])

        # Derive EV2 KSesAuthMAC (SV2 = 5A A5 00 01 00 80 || RndA[0..1] || (RndA[2..7]^RndB[0..5]) || RndB[6..15] || RndA[8..15])
        sv2 = (
            bytes.fromhex("5AA500010080")
            + rnd_a[:2]
            + bytes(a ^ b for a, b in zip(rnd_a[2:8], rnd_b[:6]))
            + rnd_b[6:]
            + rnd_a[8:]
        )
        cmac_sv2 = CMAC(algorithms.AES(zero_key))
        cmac_sv2.update(sv2)
        kses_mac = cmac_sv2.finalize()
        self.assertNotEqual(kses_mac, zero_key)

        prep = send2(wrap(0xF0))
        self.assertEqual(prep, bytes.fromhex("010320009190"))
        t2 = bytearray()
        for idx in range(2):
            rc = bytes((0x10 + idx * 4 + j) for j in range(4))
            r = send2(wrap(0xF2, b"\x04" + rc))
            self.assertEqual(r[-2:], b"\x91\x90")
            t2.extend(r[:-2])
            t2.extend(rc)
        ev2_reader_mac = aes_cmac8(kses_mac, b"\xFD" + prep[:-2] + bytes(t2))
        ev2_card_mac = aes_cmac8(kses_mac, b"\x90" + prep[:-2] + bytes(t2))
        self.assertEqual(send2(wrap(0xFD, ev2_reader_mac)), ev2_card_mac + b"\x91\x90")

        # Follow-up EV2 MAC'd GetKeySettings (0x45) still uses CmdCtr=0 (PC did not advance it).
        ks_mac = aes_cmac8(kses_mac, b"\x45\x00\x00" + ti)
        ks_reply = send2(wrap(0x45, ks_mac))
        self.assertEqual(ks_reply[-2:], b"\x91\x00")
        self.assertEqual(ks_reply[:2], b"\x0F\x81")
        # ReadData back (0xBD) with EV2 MAC at CmdCtr=1.
        rd_hdr = bytes([1, 0, 0, 0, 16, 0, 0])
        rd_mac = aes_cmac8(kses_mac, b"\xBD\x01\x00" + ti + rd_hdr)
        rd_reply = send2(wrap(0xBD, rd_hdr + rd_mac))
        self.assertEqual(rd_reply[-2:], b"\x91\x00")
        self.assertEqual(rd_reply[:16], enrolled_data)
        session2.close()

        # 4) EV1 build rejects PreparePC with 91 1C (ILLEGAL_COMMAND_CODE).
        ev1 = self.card("desfire_ev1", "ev1-2k")
        ev1.send(framed([0xE0, 0x80]))
        send_ev1, _ = make_sender(ev1)
        self.assertEqual(send_ev1(wrap(0xF0)), b"\x91\x1C")
        ev1.close()

    def test_ev3_pps_validation(self):
        session = self.card("desfire", "ev3-8k-door")
        # 2-byte PPS D0 01 right after RATS succeeds.
        session.send(framed([0xE0, 0x80]))
        self.assertEqual(session.send(framed([0xD0, 0x01])).upper()[:2], "D0")
        # Wrong CID (D1 11 00) and unsupported bitrate (D0 11 0A) are ignored silently.
        self.assertEqual(session.send("off"), "- sleep")
        session.send(framed([0xE0, 0x80]))
        self.assertEqual(session.send(framed([0xD1, 0x11, 0x00])), "-")
        self.assertEqual(session.send(framed([0xD0, 0x11, 0x0A])), "-")
        # 3-byte 106 kbps PPS (D0 11 00) right after RATS succeeds.
        self.assertEqual(session.send(framed([0xD0, 0x11, 0x00])).upper()[:2], "D0")
        # After an I-block exchange, mid-session PPS must be ignored silently.
        self.assertEqual(exchange(session, bytes.fromhex("9045000000"), 0)[-2:].hex(), "9100")
        self.assertEqual(session.send(framed([0xD0, 0x11, 0x00])), "-")
        session.close()

    def test_reader_reads_what_its_key_opens(self):
        content = bytes(i * 7 & 0xFF for i in range(700))
        for name, key_settings in (("DES", 0x01), ("3K3DES", 0x41), ("AES", 0x81)):
            for mode in (0, 1, 3):
                with self.subTest(name, mode=mode):
                    self.check_reader(content, key_settings, mode)

    def check_reader(self, content, key_settings, mode):
        session = self.card("desfire", "ev3-8k")
        session.send(framed([0xE0, 0x80]))
        sequence = 0

        def send(data):
            nonlocal sequence
            reply = exchange(session, bytes(data), sequence)
            self.assertEqual(reply[:1], b"\0", bytes(data).hex())
            sequence ^= 1

        send([0xCA, 1, 2, 3, 0x0F, key_settings])
        send([0x5A, 1, 2, 3])
        send([0xCD, 5, mode, 0xEE, 0xEE, *len(content).to_bytes(3, "little")])
        for at in range(0, len(content), 40):
            piece = content[at : at + 40]
            send([0x3D, 5, *at.to_bytes(3, "little"), *len(piece).to_bytes(3, "little"), *piece])
        session.close()

        # Only the first key may read the card. The credential does not know the data.
        text, count = re.subn(r"(Access Rights:) EE EE", r"\1 00 00", self.text())
        self.assertEqual(count, 1)
        empty, count = re.subn(
            r"(File 00 Data:)[ 0-9A-F]+", r"\1" + " 00" * len(content), text
        )
        self.assertEqual(count, 1)
        files = {}
        for label, version in (("card", text), ("credential", empty)):
            source = self.work / f"{label}.dfc"
            source.write_text(version)
            files[label] = source.with_suffix(".dfcb")
            self.assertEqual(self.convert("import", source, files[label]).returncode, 0)
        result = self.work / "read.dfcb"
        done = subprocess.run(
            [self.work / "dfc_reader", files["card"], files["credential"], result],
            capture_output=True,
            text=True,
        )
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertEqual(result.read_bytes(), files["card"].read_bytes())

        # Another key does not open it.
        wrong = re.sub(r"(Application 00 Key 00:) 00", r"\1 12", empty)
        self.assertNotEqual(wrong, empty)
        source.write_text(wrong)
        self.assertEqual(self.convert("import", source, files["credential"]).returncode, 0)
        done = subprocess.run([self.work / "dfc_reader", files["card"], files["credential"], result])
        self.assertEqual(done.returncode, 1)

    def test_desfire_changes_are_saved(self):
        for plugin in BUILDS:
            with self.subTest(plugin):
                session = self.card(plugin, "ev1-2k")
                session.send(framed([0xE0, 0x80]))
                self.assertEqual(exchange(session, bytes.fromhex("ca0102030f01"), 0), b"\0")
                self.assertIn("changed 1", session.close())
                self.assertIn("Application Count: 1", self.text())


CATALOG = r"""
#include <furi.h>
#include "dfc_card_catalog.h"

static DfcLoadStatus load(const char* text, DfcFileInfo* info) {
    return dfc_load_status_of_probe(
        dfc_file_probe((const uint8_t*)text, strlen(text), info), info);
}

int main(int argc, char** argv) {
    DfcFileInfo info;
    char text[64];
#define HEAD "Filetype: DFC Credential\n"
    assert(load(HEAD "Version: 8\nCard Type: MIFARE Classic 1K\n", &info) == DfcLoadNotDesfire);
    dfc_load_error_message(DfcLoadNotDesfire, &info, text, sizeof(text));
    assert(strstr(text, "MIFARE Classic 1K") && strstr(text, "DESFire only"));
    assert(load(HEAD "Version: 4\nCard Generation: EV2\n", &info) == DfcLoadOk);

    assert(load(HEAD "Version: 9\nCard Generation: EV3\n", &info) == DfcLoadNewerVersion);
    dfc_load_error_message(DfcLoadNewerVersion, &info, text, sizeof(text));
    assert(strstr(text, "version 9"));
    // Version 8 with card type 41.
    uint8_t unknown[] = {0x60, 0x0A, 0x80, 0x01, 0x08, 0xA1, 0x05, 0x80, 0x01, 0x41, 0x82, 0};
    assert(
        dfc_load_status_of_probe(dfc_file_probe(unknown, sizeof(unknown), &info), &info) ==
        DfcLoadUnknownCard);
    dfc_load_error_message(DfcLoadUnknownCard, &info, text, sizeof(text));
    assert(strstr(text, "type 41"));
    unknown[9] = DfcCardGen4;
    assert(
        dfc_load_status_of_probe(dfc_file_probe(unknown, sizeof(unknown), &info), &info) ==
        DfcLoadNotDesfire);
    assert(load("Filetype: Flipper NFC device\n", &info) == DfcLoadMalformed);

    // Every message must fit the buffer the app gives it.
    info = (DfcFileInfo){.version = 255, .card_type = DfcCardUltralightAes};
    for(int status = DfcLoadOpenFailed; status <= DfcLoadPluginMissing; status++) {
        dfc_load_error_message((DfcLoadStatus)status, &info, text, sizeof(text));
        assert(strlen(text) > 0 && strlen(text) < sizeof(text) - 1);
    }
    // Prints what must exist.
    for(size_t i = 0; i < dfc_blank_card_count; i++)
        printf("%s\n", dfc_blank_cards[i].file);
    return 0;
}
"""


class CatalogTests(unittest.TestCase):
    def test_every_blank_is_offered_and_every_error_has_its_words(self):
        with tempfile.TemporaryDirectory(prefix="dfc-catalog-") as temporary:
            source = Path(temporary) / "catalog.c"
            source.write_text(CATALOG)
            executable = Path(temporary) / "catalog"
            build("dfc", [source, ROOT / "dfc_card_catalog.c"], executable, plugin=False)
            names = subprocess.run(
                [executable], check=True, capture_output=True, text=True
            ).stdout.split("\n")[:-1]
        self.assertEqual(set(names), {f"blank/{path.name}" for path in BLANKS.iterdir()})


class AppTests(unittest.TestCase):
    """Parts of the app itself, each with a host program that stands in for the rest."""

    def run_host(self, main, sources, folders=()):
        with tempfile.TemporaryDirectory(prefix="dfc-app-") as temporary:
            work = Path(temporary)
            for folder in folders:
                (work / folder).mkdir(parents=True)
            sources = [HOST / main, HOST / "furi_string.c", *(ROOT / name for name in sources)]
            build("dfc", sources, work / "host", plugin=False)
            subprocess.run([work / "host"], check=True, cwd=work)

    def test_reading_and_saving_files(self):
        sources = ["dfc_credential_storage.c", "dfc_card_catalog.c"]
        self.run_host("storage_host.c", sources, ["data/folder"])

    def test_menus(self):
        scenes = [f"scenes/dfc_scene_{name}.c" for name in ("main_menu", "blank_card", "saved_menu")]
        self.run_host("menu_host.c", ["dfc_card_catalog.c", *scenes])


if __name__ == "__main__":
    unittest.main()
