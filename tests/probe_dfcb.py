#!/usr/bin/env python3
"""Send APDUs to a DESFire .dfcb through the app's own card plugins."""

from pathlib import Path
import subprocess
import sys
import tempfile

from app_build import HOST, build


DEFAULT_APDUS = ("9060000000", "90AF000000", "90AF000000", "906A000000")


def crc_a(data):
    crc = 0x6363
    for octet in data:
        octet ^= crc & 0xFF
        octet = (octet ^ octet << 4) & 0xFF
        crc = (crc >> 8) ^ (octet << 8) ^ (octet << 3) ^ (octet >> 4)
    return crc.to_bytes(2, "little")


def framed(data):
    return (bytes(data) + crc_a(data)).hex()


class Session:
    """A card plugin running on this computer, one frame at a time."""

    def __init__(self, executable, credential, changed=None):
        arguments = [str(executable), str(credential)] + ([str(changed)] if changed else [])
        self.process = subprocess.Popen(
            ["stdbuf", "-oL", *arguments] if sys.platform != "darwin" else arguments,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
        )

    def send(self, line):
        self.process.stdin.write(line + "\n")
        self.process.stdin.flush()
        reply = self.process.stdout.readline()
        if not reply:
            raise RuntimeError(self.process.communicate()[1])
        return reply.strip()

    def close(self):
        """What the plugin said about the card and its events."""
        errors = self.process.communicate()[1]
        if self.process.returncode:
            raise RuntimeError(errors)
        return errors


def exchange(session, apdu, block):
    """One command in ISO-DEP, its response chain put together."""
    reply = bytes.fromhex(session.send(framed([0x02 | block, *apdu])).strip("- "))
    result = b""
    while reply:
        assert reply[-2:] == crc_a(reply[:-2])
        result += reply[1:-2]
        if not reply[0] & 0x10:
            return result
        block ^= 1
        reply = bytes.fromhex(session.send(framed([0xA2 | block])).strip("- "))
    return None


def main():
    if len(sys.argv) < 2:
        print(f"usage: {sys.argv[0]} credential.dfcb [hex-apdu ...]", file=sys.stderr)
        return 2
    credential = Path(sys.argv[1])
    if not credential.is_file():
        print(f"credential not found: {credential}", file=sys.stderr)
        return 2

    with tempfile.TemporaryDirectory(prefix="dfc-probe-") as tmp:
        executable = Path(tmp) / "card_host"
        build("dfc_card_desfire_full", [HOST / "card_host.c"], executable, codec=True)
        session = Session(executable, credential)
        try:
            print("ATS", session.send(framed([0xE0, 0x80])).upper()[:-4])
            for number, apdu in enumerate(sys.argv[2:] or DEFAULT_APDUS):
                reply = exchange(session, bytes.fromhex(apdu), number & 1)
                print(apdu, "->", "silent" if reply is None else reply.hex().upper())
            session.close()
        except RuntimeError as error:
            print(error, file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
