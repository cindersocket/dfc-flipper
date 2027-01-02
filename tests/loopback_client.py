# SPDX-License-Identifier: AGPL-3.0-only
"""What a client of the development link needs, over a serial port or a host
build: uploads, and an EV2 login with an enciphered read."""

import os
import re
import zlib

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.cmac import CMAC


KEY = bytes(range(0x10, 0x20))
AID = bytes.fromhex("010203")
FILE_DATA = bytes((index * 7 + 3) % 251 for index in range(1024))


def fixture_text():
    """An EV3 card with one AES application and a full 1 KB enciphered file."""

    def hexes(data):
        return " ".join(f"{octet:02X}" for octet in data)

    lines = [
        "Filetype: DFC Credential",
        "Version: 6",
        "Card Generation: EV3",
        "Card Storage: 8192",
        "UID: 04 00 00 00 00 00 01",
        "UID Provenance: Random",
        "PICC Key Settings 1: 0F",
        "PICC Key Settings 2: 81",
        "PICC Authentication Commands: EV2First, EV2NonFirst",
        "PICC Preferred Authentication Command: EV2First",
        "PICC Key Count: 1",
        "PICC Key 00: " + hexes(bytes(16)),
        "PICC Key 00 Version: 00",
        "PICC File Count: 0",
        "Application Count: 1",
        "Application 00 AID: " + hexes(AID[::-1]),
        "Application 00 Key Settings 1: 0F",
        "Application 00 Key Settings 2: 81",
        "Application 00 Authentication Commands: EV2First, EV2NonFirst",
        "Application 00 Preferred Authentication Command: EV2First",
        "Application 00 Key Count: 1",
        "Application 00 Key 00: " + hexes(KEY),
        "Application 00 Key 00 Version: 00",
        "Application 00 File Count: 1",
        "Application 00 File 00 Number: 01",
        "Application 00 File 00 Type: Standard Data",
        "Application 00 File 00 Communication Settings: 03",
        "Application 00 File 00 Access Rights: 00 00",
        f"Application 00 File 00 Size: {len(FILE_DATA)}",
        "Application 00 File 00 Data: " + hexes(FILE_DATA),
        "Application 00 File 00 Data Complete: 1",
    ]
    return "\n".join(lines) + "\n"


class Refused(RuntimeError):
    pass


def fields(answer):
    """The name=value pairs of an OK line."""
    if not answer.startswith("OK"):
        raise Refused(answer)
    return dict(re.findall(r"(\w+)=(\S*)", answer))


# Short lines: the CLI keeps what was typed, which is memory a card plugin needs.
def upload(send, data, piece=256):
    """Install `.dfcb` bytes. `send` takes a line and returns the final answer."""
    fields(send(f"put {len(data)} {zlib.crc32(data):08x}"))
    for offset in range(0, len(data), piece):
        answer = send(f"data {offset} {data[offset : offset + piece].hex()}")
        fields(answer)
    return answer


def _crypt(key, data, iv=bytes(16), decrypt=False):
    cipher = Cipher(algorithms.AES(key), modes.CBC(iv))
    context = cipher.decryptor() if decrypt else cipher.encryptor()
    return context.update(data) + context.finalize()


def _mac(key, data):
    context = CMAC(algorithms.AES(key))
    context.update(data)
    return context.finalize()[1::2]


class Ev2:
    """EV2 secure messaging as a reader does it, over the `native` line."""

    def __init__(self, send):
        self.send = send
        self.times = []

    def native(self, command):
        answer = fields(self.send(f"native {command.hex()}"))
        self.times.append((command[0], len(command), int(answer["us"])))
        return bytes.fromhex(answer["rx"])

    def login(self, key=KEY, number=0):
        assert self.native(b"\x5a" + AID)[:1] == b"\x00"
        reply = self.native(bytes([0x71, number, 0]))
        assert reply[:1] == b"\xaf", reply.hex()
        theirs = _crypt(key, reply[1:], decrypt=True)
        ours = os.urandom(16)
        reply = self.native(b"\xaf" + _crypt(key, ours + theirs[1:] + theirs[:1]))
        assert reply[:1] == b"\x00", reply.hex()
        answer = _crypt(key, reply[1:], decrypt=True)
        self.identifier = answer[:4]
        assert answer[4:20] == ours[1:] + ours[:1]
        mixed = bytes(a ^ b for a, b in zip(ours[2:8], theirs[:6]))
        tail = b"\x00\x01\x00\x80" + ours[:2] + mixed + theirs[6:] + ours[8:]
        session = []
        for label in (b"\xa5\x5a", b"\x5a\xa5"):
            context = CMAC(algorithms.AES(key))
            context.update(label + tail)
            session.append(context.finalize())
        self.cipher_key, self.mac_key = session
        self.counter = 0

    def read_enciphered(self, number, length):
        """ReadData in full mode, its chain followed. Returns the plain octets."""
        header = bytes([number]) + bytes(3) + length.to_bytes(3, "little")
        counter = self.counter.to_bytes(2, "little")
        mac = _mac(self.mac_key, b"\xbd" + counter + self.identifier + header)
        reply = self.native(b"\xbd" + header + mac)
        body = reply[1:]
        while reply[:1] == b"\xaf":
            reply = self.native(b"\xaf")
            body += reply[1:]
        assert reply[:1] == b"\x00", reply[:1].hex()
        self.counter += 1
        counter = self.counter.to_bytes(2, "little")
        encrypted, mac = body[:-8], body[-8:]
        assert mac == _mac(self.mac_key, b"\x00" + counter + self.identifier + encrypted)
        start = _crypt(self.cipher_key, b"\x5a\xa5" + self.identifier + counter + bytes(8))
        plain = _crypt(self.cipher_key, encrypted, start, decrypt=True)
        assert plain[length:][:1] in (b"", b"\x80")
        return plain[:length]
