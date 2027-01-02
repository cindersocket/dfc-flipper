#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Drive the app's development link on a connected Flipper, without a reader.

Build with DFC_LOOPBACK=1 first. Needs pyserial and cryptography.
"""

import argparse
import re
import sys
import tempfile
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "tests"))

import loopback_client as client  # noqa: E402
from app_build import convert  # noqa: E402
from tests.hardware.flipper import (  # noqa: E402
    FAP_PATH,
    TEST_DIRECTORY,
    Flipper,
)

ANSI = re.compile(rb"\x1b\[[0-9;?]*[A-Za-z]")


class Link:
    def __init__(self, flipper):
        self.storage = flipper.storage
        self.flipper = flipper

    def launch(self):
        deadline = time.monotonic() + 10
        while True:
            self.storage.send_and_wait_eol(f'loader open "{FAP_PATH}" --loopback\r')
            output = self.storage.read.until(self.storage.CLI_PROMPT)
            # The loader reports a closed app before it has let go of it.
            if b"locked" not in output or time.monotonic() > deadline:
                break
            time.sleep(0.2)
        if b"rror" in output or b"locked" in output:
            raise RuntimeError(output.decode(errors="replace"))
        self.flipper.app_running = True
        while self.lines("info")[-1:] != ["ERR nocard"]:
            if time.monotonic() > deadline:
                raise RuntimeError("the app did not register its command")
            time.sleep(0.2)

    def lines(self, line):
        """The `data`, OK and ERR lines a command answers with."""
        port = self.storage.port
        command = f"dfc {line}\r".encode()
        # Read along, or the echo of a long line stalls both ends.
        for offset in range(0, len(command), 64):
            port.write(command[offset : offset + 64])
            if port.in_waiting:
                self.storage.read.buffer.extend(port.read(port.in_waiting))
        output = bytes(self.storage.read.until(self.storage.CLI_PROMPT))
        found = []
        for raw in ANSI.sub(b"", output).split(b"\n"):
            text = raw.strip(b"\r ").decode(errors="replace")
            if text.startswith(("OK", "ERR", "data ")) or "could not find" in text:
                found.append(text)
        return found

    def send(self, line):
        answer = self.lines(line)
        if not answer:
            raise RuntimeError(f"no answer to {line[:40]}")
        return answer[-1]

    def heap(self):
        snapshot = self.flipper.heap_snapshot()
        return snapshot["free"], snapshot["largest"]


def deploy(flipper):
    fap = ROOT / "dist/dfc.fap"
    if not fap.is_file():
        raise RuntimeError(f"{fap} is missing; build first")
    flipper.storage.send_file(str(fap), FAP_PATH)


def switch_types(link, cycles):
    types = client.fields(link.send("types"))["types"].split(",")
    start = link.heap()
    print(f"app open, no card: free={start[0]} largest={start[1]}")
    failed = []
    for cycle in range(cycles):
        for name in types:
            answer = link.send(f"blank {name}")
            if answer.startswith("ERR"):
                if cycle == 0:
                    print(f"  {name}: DOES NOT LOAD, {answer}")
                    failed.append(name)
                continue
            client.fields(answer)
            selected = client.fields(link.send("select"))
            loaded = link.heap()
            if cycle == 0:
                print(
                    f"  {name}: uid={selected['uid']} sak={selected['sak']}"
                    f" free={loaded[0]} largest={loaded[1]}"
                )
        link.send("close")
        now = link.heap()
        print(f"after {cycle + 1} x {len(types)} types: free={now[0]} largest={now[1]}")
    return failed


def enciphered_read(link, binary):
    started = time.monotonic()
    try:
        client.upload(link.send, binary)
    except client.Refused as refused:
        print(f"enciphered read NOT RUN, the card was refused: {refused}")
        return False
    print(f"upload of {len(binary)} octets: {time.monotonic() - started:.2f} s")
    print(f"card open: free={link.heap()[0]} largest={link.heap()[1]}")
    client.fields(link.send("select"))
    card = client.Ev2(link.send)
    card.login()
    if card.read_enciphered(1, len(client.FILE_DATA)) != client.FILE_DATA:
        raise RuntimeError("the enciphered read returned other data")
    for instruction, length, microseconds in card.times:
        print(f"  {instruction:02X} ({length} octets in): {microseconds} us")
    return True


def save_and_open(link, binary):
    remote = f"{TEST_DIRECTORY}/loopback.dfcb"
    for extension in ("dfcb", "dfc"):
        path = f"{TEST_DIRECTORY}/loopback.{extension}"
        client.fields(link.send(f"save {path}"))
        if link.send(f"save {path}") != "ERR exists":
            raise RuntimeError("a save replaced a file unasked")
        client.fields(link.send(f"open {path}"))
    dump = link.lines("dump")
    octets = bytes.fromhex("".join(line.split()[2] for line in dump[:-1]))
    if zlib.crc32(octets) != int(client.fields(dump[-1])["crc32"], 16):
        raise RuntimeError("the dump does not match its checksum")
    print(f"saved, reopened and dumped {len(octets)} octets (sent {len(binary)}): {remote}")


def close_during_upload(link, binary, baseline):
    client.fields(link.send(f"put {len(binary)} {zlib.crc32(binary):08x}"))
    client.fields(link.send(f"data 0 {binary[:256].hex()}"))
    link.flipper.close_app()
    print(f"app closed during an upload: free={link.heap()[0]} (before launch {baseline[0]})")
    link.launch()
    client.fields(link.send("blank ev1-2k"))
    link.flipper.close_app()
    print(f"relaunched and closed with a card open: free={link.heap()[0]}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="auto")
    parser.add_argument("--cycles", type=int, default=3)
    parser.add_argument("--skip-deploy", action="store_true")
    options = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="dfc-loopback-") as temporary:
        source = Path(temporary) / "enciphered.dfc"
        source.write_text(client.fixture_text())
        compiled = source.with_suffix(".dfcb")
        if convert("dfc_text_import", source, compiled) != 0:
            raise RuntimeError("cannot compile the fixture")
        binary = compiled.read_bytes()

    with Flipper(options.port) as flipper:
        flipper.app_running = None
        flipper.close_app()
        if not options.skip_deploy:
            deploy(flipper)
        flipper.prepare_directory()
        try:
            link = Link(flipper)
            baseline = link.heap()
            print(f"before launch: free={baseline[0]} largest={baseline[1]}")
            link.launch()
            failed = switch_types(link, options.cycles)
            if not enciphered_read(link, binary):
                failed.append("enciphered read")
                client.fields(link.send("blank ev1-2k"))
                binary = (ROOT / "files/blank/blank-ev1-2k.dfcb").read_bytes()
            save_and_open(link, binary)
            client.fields(link.send("close"))
            close_during_upload(link, binary, baseline)
            after = link.heap()
            print(f"after all: free={after[0]} largest={after[1]}")
        finally:
            flipper.close_app()
            flipper.cleanup()
    if failed:
        print("FAILED: " + ", ".join(failed))
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
