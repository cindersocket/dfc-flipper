#!/usr/bin/env python3
"""Run the app's development link and the card plugins on this computer."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest
import zlib

from app_build import HOST, ROOT, apps, build, convert
import loopback_client as client


BLANKS = ROOT / "files/blank"


class Link:
    """The app on this computer, one CLI command at a time."""

    def __init__(self, executable, directory):
        self.process = subprocess.Popen(
            [str(executable), str(ROOT / "files"), str(directory)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            bufsize=0,
        )

    def lines(self, line):
        self.process.stdin.write(line.encode() + b"\n")
        answer = []
        while True:
            reply = self.process.stdout.readline()
            if not reply:
                raise RuntimeError(self.process.communicate()[1].decode())
            if reply == b"=\n":
                return answer
            assert reply.endswith(b"\r\n"), reply
            answer.append(reply[:-2].decode())

    def send(self, line):
        answer = self.lines(line)
        assert answer, f"no answer to {line[:40]}"
        return answer[-1]

    def raw(self, text):
        self.process.stdin.write(text.encode() + b"\n")

    def close(self):
        errors = self.process.communicate()[1].decode()
        if self.process.returncode:
            raise RuntimeError(errors)


class GateTests(unittest.TestCase):
    def test_the_link_is_left_out_unless_asked_for(self):
        previous = os.environ.pop("DFC_LOOPBACK", None)
        try:
            for name, app in apps().items():
                self.assertNotIn("DFC_ENABLE_LOOPBACK", dict(app.cdefines), name)
        finally:
            if previous is not None:
                os.environ["DFC_LOOPBACK"] = previous


class LinkTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.previous = os.environ.get("DFC_LOOPBACK")
        os.environ["DFC_LOOPBACK"] = "1"
        cls.temporary = tempfile.TemporaryDirectory(prefix="dfc-loopback-")
        cls.work = Path(cls.temporary.name)

        sources = [
            HOST / "loopback_host.c",
            HOST / "furi_string.c",
            ROOT / "dfc_loopback.c",
            ROOT / "dfc_card_host.c",
            ROOT / "dfc_card_catalog.c",
            ROOT / "lib/dfc-core/src/dfc_loopback_line.c",
        ]
        build("dfc_card_desfire", sources, cls.work / "link", codec=True)

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()
        if cls.previous is None:
            del os.environ["DFC_LOOPBACK"]
        else:
            os.environ["DFC_LOOPBACK"] = cls.previous

    def link(self):
        self.directory = Path(tempfile.mkdtemp(dir=self.work))
        link = Link(self.work / "link", self.directory)
        self.addCleanup(link.close)
        return link

    def test_every_blank_opens_and_answers(self):
        names = sorted(path.stem[len("blank-") :] for path in BLANKS.iterdir())
        link = self.link()
        types = client.fields(link.send("types"))["types"].split(",")
        self.assertEqual(sorted(types), names)
        for name in names:
            with self.subTest(name):
                client.fields(link.send(f"blank {name}"))
                self.assertIn("ats", client.fields(link.send("select")))
                info = client.fields(link.send("info"))
                self.assertEqual(info["name"], f"blank-{name}.dfcb")
                self.assertEqual(info["dirty"], "0")
                self.assertEqual(client.fields(link.send("close")), {})
        self.assertEqual(link.send("info"), "ERR nocard")
        link.raw("!missing")
        self.assertEqual(link.send(f"blank {names[0]}"), "ERR noplugin")

    def test_apdus_native_commands_and_frames(self):
        link = self.link()
        client.fields(link.send("BLANK EV1-2K"))
        version = client.fields(link.send("native 60"))
        self.assertTrue(version["rx"].startswith("AF"))
        self.assertIn("us", version)
        # A command in the middle of a chain is refused, so start over.
        client.fields(link.send("select"))
        self.assertTrue(client.fields(link.send("apdu 90 60 00 00 00"))["rx"].endswith("91AF"))
        self.assertEqual(link.send("apdu 9"), "ERR hex")
        self.assertEqual(link.send("nonsense"), "ERR usage")
        client.fields(link.send("field off"))
        self.assertEqual(link.send("native 60"), "ERR state")

    def test_upload_save_and_dump(self):
        link = self.link()
        data = (BLANKS / "blank-ev1-2k.dfcb").read_bytes()
        client.upload(link.send, data, piece=10)
        answer = link.lines("dump")
        self.assertEqual(
            bytes.fromhex("".join(line.split()[2] for line in answer[:-1])), data
        )
        self.assertEqual(client.fields(answer[-1])["crc32"], f"{zlib.crc32(data):08X}")
        client.fields(link.send("save /ext/card.dfcb"))
        self.assertEqual((self.directory / "card.dfcb").read_bytes(), data)
        self.assertEqual(link.send("save /ext/card.dfcb"), "ERR exists")
        client.fields(link.send("save /ext/card.dfcb force"))
        self.assertEqual(link.send("save /ext/../card.dfcb"), "ERR usage")
        # A text save puts the card down and takes it up again.
        client.fields(link.send("save /ext/card.dfc"))
        self.assertEqual(client.fields(link.send("info"))["name"], "card.dfc")
        client.fields(link.send("open /ext/card.dfcb"))
        self.assertEqual(link.send("open /ext/none.dfcb"), "ERR nofile")
        self.assertEqual(link.send("info"), "ERR nocard")
        client.fields(link.send("put 72 00000000"))
        self.assertEqual(link.send(f"data 0 {data.hex()}"), "ERR crc")

    def test_authenticated_enciphered_read(self):
        source = self.work / "enciphered.dfc"
        source.write_text(client.fixture_text())
        binary = self.work / "enciphered.dfcb"
        self.assertEqual(convert("dfc_text_import", source, binary), 0)
        link = self.link()
        client.upload(link.send, binary.read_bytes())
        card = client.Ev2(link.send)
        card.login()
        self.assertEqual(card.read_enciphered(1, 1024), client.FILE_DATA)

    def test_unplugged_and_closed_while_busy(self):
        link = self.link()
        data = (BLANKS / "blank-ev1-2k.dfcb").read_bytes()
        client.fields(link.send("blank ev3-8k"))
        link.raw("!broken")
        self.assertEqual(link.lines("info"), [])
        client.fields(link.send("info"))
        # Closing with a card open and an upload half done must free both.
        client.fields(link.send(f"put {len(data)} {zlib.crc32(data):08x}"))
        client.fields(link.send(f"data 0 {data[:20].hex()}"))


if __name__ == "__main__":
    unittest.main()
