#!/usr/bin/env python3
"""Run every card and text plugin on this computer, talking to them as a reader.

A card runs with the codec and the engine of one build in one program.
"""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import subprocess
import tempfile
from types import SimpleNamespace
import unittest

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
        self.assertLessEqual(device["dfc"].stack_size, 5 * 1024)

        for name, app in device.items():
            if name == "dfc":
                continue
            defines = dict(app.cdefines)
            with self.subTest(plugin=name):
                expected_wide = "0" if name.startswith("dfc_reader") else "1"
                self.assertEqual(defines.get("TC_AES_WIDE_OPS"), expected_wide)
                self.assertEqual(defines.get("DFC_PORT_RANDOM_NO_RETRY"), "1")
                core_lib = app.fap_private_libs[0]
                self.assertEqual(len(core_lib.sources), 1)
                self.assertTrue(core_lib.sources[0].startswith("ports/flipper/unity_"))
                self.assertIn("-fwhole-program", core_lib.cflags)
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
