#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
pm3_trace_to_vec.py -- offline converter: Proxmark3 .trace -> lib/core .vec

Companion to tools/pm3_capture_vectors.lua. That script drives a *real* DESFire
card through a full command lifecycle and saves, per run:

    run<N>.trace     binary RF trace (every on-air ISO14443 frame)
    run<N>.json      manifest: ordered steps, command strings, and the KNOWN keys
    session.log      human log

This converter reads run<N>.trace (plus run<N>.json for the keys), rebuilds the
ISO14443-4 (ISO-DEP) native DESFire exchanges, and emits a .vec file in the exact
grammar the lib/core conformance runner replays:

    exchange native-apdu <cmd-inf-hex> => <resp-inf-hex>

For every authentication it recovers the card-generated randoms (RndB, and the
EV2 transaction identifier TI) by decrypting the captured responses with the
known key, and emits the matching `inject-random` lines so the emulator's RNG
reproduces the exact session off-line.

What is VALIDATED vs BEST-EFFORT
--------------------------------
The random-recovery crypto is validated against genuine EV3/EV1 silicon captures
(see --self-test, which checks baked-in golden values from the repo's
hardware_genuine_*.vec):
  * AES native auth (0xAA)         -- RndB = AES-CBC-dec(key, IV=0, resp1[:16])
  * AuthenticateEV2First (0x71)    -- RndB as above; TI  = AES-CBC-dec(key, IV=0, resp2)[:4]
    with a cross-check that decrypt(key, IV=0, cmd2) == RndA || rotl8(RndB).
The DES / 2K3DES / 3K3DES legacy (0x0A) and ISO (0x1A) flows are implemented to
the documented CBC-decrypt(IV=0) pattern but are NOT validated here (the default
capture config uses AES). They emit the random with an inline `# WARNING`
comment; pass --strict to refuse them instead.

The pm3 binary trace layout (tracelog_hdr_t: u32 timestamp, u16 duration,
u16 data_len|isResponse<<15, frame[data_len], parity[ceil(data_len/8)], LE) is
stable across Iceman versions. If a real capture does not parse, run with
--inspect to dump records and adjust; the format constants are all in one place
(TraceRecord.parse).

Usage
-----
    python tools/pm3_trace_to_vec.py --self-test
    python tools/pm3_trace_to_vec.py run1.trace                 # -> run1.vec, keys from run1.json
    python tools/pm3_trace_to_vec.py dfc_vectors/ --out vectors/ # every run*.trace in a dir
    python tools/pm3_trace_to_vec.py run1.trace --inspect        # dump frames, write nothing
    python tools/pm3_trace_to_vec.py run1.trace \
        --key 000000:0=00000000000000000000000000000000 \
        --key 010203:0=00000000000000000000000000000000 \
        --key 010203:0=00000000000000000000000000000002   # extra candidate (post change-key)

Requires: pycryptodome (from Crypto.Cipher import AES, DES, DES3).
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path

try:
    from Crypto.Cipher import AES, DES, DES3
except ImportError:  # pragma: no cover - environment guard
    sys.stderr.write(
        "error: pycryptodome is required (pip install pycryptodome)\n"
    )
    raise

PICC_AID = "000000"


# ---------------------------------------------------------------------------
# small helpers
# ---------------------------------------------------------------------------
def rotl8(block: bytes) -> bytes:
    """Rotate a byte string left by one byte (DESFire RndB' convention)."""
    if not block:
        return block
    return block[1:] + block[:1]


def hx(data: bytes) -> str:
    return data.hex().upper()


# ---------------------------------------------------------------------------
# 1. Proxmark3 binary trace parsing
# ---------------------------------------------------------------------------
@dataclass
class TraceRecord:
    timestamp: int
    duration: int
    is_response: bool
    data: bytes

    #: tracelog_hdr_t = u32 timestamp, u16 duration, u16 (data_len | isResponse<<15)
    HEADER = struct.Struct("<IHH")

    @classmethod
    def parse(cls, buf: bytes) -> list["TraceRecord"]:
        """Parse a pm3 trace buffer into records, tolerating a trailing short read."""
        records: list[TraceRecord] = []
        off = 0
        n = len(buf)
        while off + cls.HEADER.size <= n:
            timestamp, duration, packed = cls.HEADER.unpack_from(buf, off)
            data_len = packed & 0x7FFF
            is_response = bool(packed & 0x8000)
            off += cls.HEADER.size
            # Guard against a corrupt / unexpected length running off the buffer.
            if data_len > 4096 or off + data_len > n:
                break
            data = buf[off : off + data_len]
            off += data_len
            # parity: ceil(data_len / 8) bytes follow the frame
            parity_len = (data_len + 7) // 8 if data_len else 0
            off += parity_len
            records.append(
                cls(timestamp=timestamp, duration=duration, is_response=is_response, data=data)
            )
        return records


# ---------------------------------------------------------------------------
# 2. ISO14443-4 (ISO-DEP) deframing
# ---------------------------------------------------------------------------
def is_iblock(pcb: int) -> bool:
    return (pcb & 0xE2) == 0x02


def is_rblock(pcb: int) -> bool:
    return (pcb & 0xE6) == 0xA2


def is_sblock(pcb: int) -> bool:
    return (pcb & 0xC7) == 0xC2


def iblock_chaining(pcb: int) -> bool:
    return bool(pcb & 0x10)


def iso_dep_inf(frame: bytes) -> bytes:
    """Strip the ISO-DEP I-block PCB (+ optional CID/NAD) and trailing CRC16."""
    if len(frame) < 1:
        return b""
    pcb = frame[0]
    idx = 1
    if pcb & 0x08:  # CID present
        idx += 1
    if pcb & 0x04:  # NAD present
        idx += 1
    body = frame[idx:]
    if len(body) >= 2:  # drop CRC16
        body = body[:-2]
    return body


@dataclass
class Exchange:
    """One logical reader-command / card-response pair at the native layer."""

    command: bytes  # reassembled INF (ISO7816-wrapped native APDU, e.g. 90AA...00)
    response: bytes  # reassembled INF (data + SW, e.g. ...91AF)


def extract_exchanges(records: list[TraceRecord]) -> list[Exchange]:
    """Rebuild native command/response pairs from ISO-DEP I-blocks.

    ISO14443-3 anticollision/RATS/ATS/PPS frames (not I-blocks) are skipped.
    Reader- and card-side chaining is reassembled across R(ACK) blocks; S-block
    (WTX) frames are transparent to the logical exchange.
    """
    exchanges: list[Exchange] = []
    cmd_buf = bytearray()
    resp_buf = bytearray()
    phase = "cmd"  # cmd -> resp -> cmd ...

    def flush() -> None:
        if cmd_buf and resp_buf:
            exchanges.append(Exchange(bytes(cmd_buf), bytes(resp_buf)))

    for rec in records:
        if not rec.data:
            continue
        pcb = rec.data[0]
        if is_sblock(pcb):
            continue  # WTX / DESELECT: no payload for the logical exchange
        if is_rblock(pcb):
            continue  # ACK/NAK for chaining: payload already carried by I-blocks
        if not is_iblock(pcb):
            continue  # ISO14443-3 layer (anticollision, RATS, PPS, ...)

        inf = iso_dep_inf(rec.data)
        chaining = iblock_chaining(pcb)

        if not rec.is_response:  # reader command
            if phase == "resp":
                # a new command starts: close the previous full exchange
                flush()
                cmd_buf.clear()
                resp_buf.clear()
                phase = "cmd"
            cmd_buf.extend(inf)
            if not chaining:
                phase = "resp"
        else:  # card response
            resp_buf.extend(inf)
            if not chaining:
                flush()
                cmd_buf.clear()
                resp_buf.clear()
                phase = "cmd"

    # trailing, in case the capture ends mid-pair
    flush()
    return exchanges


def segment_records_by_activation(records: list["TraceRecord"]) -> list[list["TraceRecord"]]:
    """Split a trace into per-activation segments at each RATS.

    Each Proxmark3 `hf mfdes` sub-command re-activates the card (WUPA/anticollision/
    RATS) and so starts a fresh DESFire session at PICC level, deauthenticated. A
    RATS is a reader frame beginning with 0xE0. Replaying every command in one
    continuous session would wrongly carry the selected application and auth across
    commands (e.g. a PICC-level 0x1A auth seen while still "in" an AES application
    is rejected). Segmenting here lets the converter wrap each command in its own
    scan/field-off cycle, which is how the card actually behaved.
    """
    segments: list[list[TraceRecord]] = []
    current: list[TraceRecord] = []
    for rec in records:
        is_rats = (not rec.is_response) and len(rec.data) >= 1 and rec.data[0] == 0xE0
        if is_rats and current:
            segments.append(current)
            current = []
        current.append(rec)
    if current:
        segments.append(current)
    return segments


# ---------------------------------------------------------------------------
# 3. native APDU view + auth random recovery
# ---------------------------------------------------------------------------
AUTH_LEGACY = 0x0A
AUTH_ISO = 0x1A
AUTH_AES = 0xAA
AUTH_EV2_FIRST = 0x71
CONTINUE = 0xAF  # 2nd handshake frame instruction / "additional frame"


def native_ins(command_inf: bytes) -> int | None:
    """Return the DESFire native instruction from an ISO7816-wrapped APDU (90 INS ..)."""
    if len(command_inf) >= 2 and command_inf[0] == 0x90:
        return command_inf[1]
    if len(command_inf) >= 1:  # bare native framing (no 90 wrapper)
        return command_inf[0]
    return None


def native_ins_data(command_inf: bytes) -> bytes:
    """Return the Lc data field of a 90-wrapped native command (keyno, ...)."""
    if len(command_inf) >= 5 and command_inf[0] == 0x90:
        lc = command_inf[4]
        return command_inf[5 : 5 + lc]
    return b""


def selected_aid_from(command_inf: bytes) -> str | None:
    """If this is SelectApplication (0x5A), return the AID as a 6-hex string."""
    if native_ins(command_inf) == 0x5A:
        aid = native_ins_data(command_inf)
        if len(aid) >= 3:
            # AID travels little-endian on the wire; keep the on-wire byte order as id.
            return hx(aid[:3])
    return None


def aes_cbc_dec(key: bytes, data: bytes, iv: bytes | None = None) -> bytes:
    return AES.new(key, AES.MODE_CBC, iv=iv or bytes(16)).decrypt(data)


def tdes_cbc_dec(key: bytes, data: bytes) -> bytes:
    """CBC-decrypt with IV=0 for DES / 2K3DES / 3K3DES (legacy/ISO flows).

    pycryptodome's DES3 accepts a 16-byte (two-key) key directly, expanding it to
    K1 K2 K1 internally; an 8-byte key uses single DES; 24 bytes is full 3-key.
    """
    iv = bytes(8)
    if len(key) == 8:
        return DES.new(key, DES.MODE_CBC, iv=iv).decrypt(data)
    if len(key) in (16, 24):
        return DES3.new(key, DES3.MODE_CBC, iv=iv).decrypt(data)
    raise ValueError(f"unsupported DES/3DES key length {len(key)}")


@dataclass
class RecoveredAuth:
    randoms: list[bytes]  # inject-random payloads, in emit order
    key_label: str
    warning: str | None = None


def recover_aes_or_ev2(
    ins: int,
    resp1: bytes,
    cmd2: bytes | None,
    resp2: bytes | None,
    candidates: list[tuple[str, bytes]],
) -> RecoveredAuth | None:
    """Recover RndB (and EV2 TI) for an AES/EV2 handshake, selecting the right key.

    For each candidate (label, key) tries RndB = AES-CBC-dec(key, IV0, resp1[:16]).
    When cmd2 is available it cross-checks decrypt(key, IV0, cmd2) == RndA||rotl8(RndB)
    to confirm the key; that is the reliable selector across change-key boundaries.
    """
    if len(resp1) < 16:
        return None
    ct1 = resp1[:16]
    for label, key in candidates:
        if len(key) != 16:
            continue
        rndb = aes_cbc_dec(key, ct1)
        verified = True
        if cmd2 is not None and len(cmd2) >= 32:
            pcd = aes_cbc_dec(key, cmd2[:32])
            # pcd = RndA(16) || RndB'(16); confirm the RndB' half matches our RndB.
            verified = pcd[16:32] == rotl8(rndb)
        if not verified:
            continue
        randoms = [rndb]
        if ins == AUTH_EV2_FIRST:
            if resp2 is not None and len(resp2) >= 16:
                # resp2 = E(key, IV0, TI(4) || RndA'(16) || PDcap2(6) || PCDcap2(6))
                ti_block = aes_cbc_dec(key, resp2[: (len(resp2) // 16) * 16])
                randoms.append(ti_block[:4])
            else:
                return RecoveredAuth(
                    randoms, label,
                    warning="EV2 TI not recoverable (second handshake frame missing)",
                )
        return RecoveredAuth(randoms, label)
    return None


def recover_legacy_or_iso(
    resp1: bytes,
    cmd2: bytes | None,
    candidates: list[tuple[str, bytes]],
    *,
    strict: bool = False,
) -> RecoveredAuth | None:
    """Recover RndB for a DES/2K3DES/3K3DES handshake (0x0A legacy / 0x1A ISO).

    RndB = DES/3DES-CBC-dec(key, IV=0, resp1). When the second handshake frame
    (0xAF) is present its data is E(key, IV=0, RndA || RndB') over an 8-byte
    block, so decrypt(key, cmd2)[8:16] == rotl8(RndB) confirms the key -- the same
    cross-check the AES path uses, and the selector that makes change-key
    boundaries resolve to the right key. Validated against genuine DESFire silicon
    (an EV3 virgin card, all-zero DES master key); see --self-test.
    """
    BLK = 8  # DES / 3DES block size (RndB is one block)
    if len(resp1) < BLK:
        return None
    ct1 = resp1[: (len(resp1) // BLK) * BLK]
    for label, key in candidates:
        if len(key) not in (8, 16, 24):
            continue
        try:
            rndb = tdes_cbc_dec(key, ct1)[:BLK]
        except Exception:
            continue
        if cmd2 is not None and len(cmd2) >= 2 * BLK:
            try:
                pcd = tdes_cbc_dec(key, cmd2[: 2 * BLK])
            except Exception:
                continue
            if pcd[BLK : 2 * BLK] != rotl8(rndb):
                continue  # wrong key for this auth -- try the next candidate
            return RecoveredAuth([rndb], label)  # cross-checked, validated
    # No candidate cross-checked (or there was no 2nd frame to check against).
    if strict:
        return None
    for label, key in candidates:  # fall back to the first usable key, flagged
        if len(key) in (8, 16, 24):
            try:
                rndb = tdes_cbc_dec(key, ct1)[:BLK]
            except Exception:
                continue
            return RecoveredAuth(
                [rndb], label,
                warning="DES/3DES RndB not cross-checked (no 2nd handshake frame); verify the key",
            )
    return None


# ---------------------------------------------------------------------------
# 4. UID extraction (best effort, from GetVersion frame 3)
# ---------------------------------------------------------------------------
def extract_uid(exchanges: list[Exchange]) -> str | None:
    """DESFire GetVersion (0x60) returns, on its 3rd frame, the 7-byte UID first."""
    getversion_frames: list[bytes] = []
    collecting = False
    for ex in exchanges:
        ins = native_ins(ex.command)
        if ins == 0x60:
            collecting = True
            getversion_frames = [ex.response]
        elif collecting and ins == CONTINUE:
            getversion_frames.append(ex.response)
            if len(getversion_frames) == 3:
                body = getversion_frames[2]
                payload = body[:-2] if len(body) >= 2 else body  # drop SW
                if len(payload) >= 7:
                    return hx(payload[:7])
                collecting = False
        else:
            collecting = False
    return None


def extract_uid_from_anticollision(records: list["TraceRecord"]) -> str | None:
    """Reassemble the UID from ISO14443-3 anticollision SELECT commands.

    The reader's SELECT carries the resolved UID in the command itself:
      cascade 1  `93 70 <CT|uid0 uid1 uid2> <bcc> <crc>`  (CT=0x88 for 7-byte UID)
      cascade 2  `95 70 <uid3 uid4 uid5 uid6> <bcc> <crc>`
    A 4-byte UID appears whole in cascade 1 with no CT. This works for every
    DESFire capture, unlike GetVersion (0x60), which our lifecycle never issues.
    """
    part1: bytes | None = None
    part2: bytes | None = None
    for rec in records:
        if rec.is_response or len(rec.data) < 2:
            continue
        sel, param = rec.data[0], rec.data[1]
        if param != 0x70:  # 0x70 = full SELECT (NVB=7); 0x20 is anticollision
            continue
        body = rec.data[2:-2] if len(rec.data) >= 4 else b""  # strip CRC16
        if len(body) < 5:
            continue
        uid_bcc = body[:5]  # 4 UID/CT bytes + BCC
        if sel == 0x93:
            part1 = uid_bcc[:4]
        elif sel == 0x95:
            part2 = uid_bcc[:4]
    if part1 is None:
        return None
    if part1[0] == 0x88 and part2 is not None:  # cascade tag -> 7-byte UID
        return hx(part1[1:4] + part2)
    return hx(part1)  # single-size 4-byte UID


# ---------------------------------------------------------------------------
# 5. build a .vec from exchanges + a keyring
# ---------------------------------------------------------------------------
@dataclass
class KeyRing:
    """Candidate keys per (aid, keyno). Many candidates allowed (change-key)."""

    by_scope: dict[tuple[str, int], list[tuple[str, bytes]]] = field(default_factory=dict)

    def add(self, aid: str, keyno: int, key: bytes, label: str) -> None:
        self.by_scope.setdefault((aid.upper(), keyno), []).append((label, key))

    def candidates(self, aid: str, keyno: int) -> list[tuple[str, bytes]]:
        out: list[tuple[str, bytes]] = []
        out += self.by_scope.get((aid.upper(), keyno), [])
        # also offer same-aid other-keyno and any-aid, so a mislabelled scope still resolves
        for (a, k), lst in self.by_scope.items():
            if (a, k) != (aid.upper(), keyno):
                out += lst
        return out


# native auth instruction -> (vec picc-auth-mode token, requires-feature tag).
# The mode names the key FAMILY (DES/3DES share "D40", AES its own); which
# handshake was used (legacy 0x0A vs ISO 0x1A) rides on the command bytes and the
# requires tag, matching the repo's genuine ISO-2K3DES vector (mode D40, key-len
# 16, requires auth-iso, command 0x1A).
AUTH_MODE = {
    AUTH_LEGACY: ("D40", "auth-d40"),
    AUTH_ISO: ("D40", "auth-iso"),
    AUTH_AES: ("AES", "auth-aes"),
    AUTH_EV2_FIRST: ("EV2", "ev2"),
}


def picc_auth_instruction(exchanges: list[Exchange]) -> int | None:
    """Return the auth instruction used at the PICC master AID (first PICC auth)."""
    current_aid = PICC_AID
    for ex in exchanges:
        sel = selected_aid_from(ex.command)
        if sel is not None:
            current_aid = sel
        ins = native_ins(ex.command)
        if ins in AUTH_MODE and current_aid == PICC_AID:
            return ins
    return None


def build_vec(
    segments: list[list[Exchange]],
    keyring: KeyRing,
    *,
    name: str,
    case_id: str,
    uid: str | None,
    generation: str | None,
    storage: int | None,
    source: str,
    strict: bool,
    do_random: bool,
    picc_key: str | None = None,
    picc_auth_mode: str | None = None,
    picc_key_settings_1: str | None = None,
    picc_key_settings_2: str | None = None,
    feature_version: int | None = None,
    picc_hw_version: str | None = None,
    picc_sw_version: str | None = None,
) -> tuple[str, list[str]]:
    """Return (vec_text, warnings).

    `segments` is a list of per-activation exchange groups (see
    segment_records_by_activation). Each non-empty group is emitted as its own
    scan/field-off cycle so the replayed session resets (deauth + PICC level)
    between Proxmark3 commands exactly as the re-activated card did. Persistent
    card state (created apps/files) survives field-off, so the lifecycle still
    builds up across groups.
    """
    warnings: list[str] = []
    lines: list[str] = []
    all_exchanges = [e for seg in segments for e in seg]
    lines.append(f"# PROVENANCE: Captured from a physical DESFire card via Proxmark3 ({source}).")
    lines.append(f"name: {name}")
    lines.append(f"case-id: {case_id}")
    lines.append("origin: physical-card")
    if feature_version is not None:
        lines.append(f"feature-version: {feature_version}")

    # `requires` lists the auth flavours actually exercised, so reduced-profile
    # runners know what they must support (feature tags from the format spec).
    req: list[str] = []
    for ex in all_exchanges:
        tag = AUTH_MODE.get(native_ins(ex.command), (None, None))[1]
        if tag and tag not in req:
            req.append(tag)
    if "ev2" in req:
        req.append("ev2-secure-messaging")
    if req:
        lines.append("requires: " + ",".join(req))
    lines.append(f"source: {source}")

    # PICC identity + master-key setup. The emulator re-runs the auth crypto with
    # picc-key and the injected RndB, so these headers are required for replay
    # (not just assertions): without uid `scan` reports "credential not detectable".
    if uid:
        lines.append(f"uid: {uid}")
    if generation:
        lines.append(f"picc-generation: {generation}")
    if storage:
        lines.append(f"picc-storage: {storage}")
    if picc_key_settings_1:
        lines.append(f"picc-key-settings-1: {picc_key_settings_1}")
    if picc_key_settings_2:
        lines.append(f"picc-key-settings-2: {picc_key_settings_2}")
    picc_ins = picc_auth_instruction(all_exchanges)
    if picc_ins is not None and picc_key:
        mode = picc_auth_mode or AUTH_MODE[picc_ins][0]
        key_bytes = len(bytes.fromhex(picc_key))
        lines.append(f"picc-auth-mode: {mode}")
        lines.append(f"picc-key-len: {key_bytes}")
        lines.append(f"picc-key: {picc_key}")
    if picc_hw_version:
        lines.append(f"picc-hardware-version: {picc_hw_version}")
    if picc_sw_version:
        lines.append(f"picc-software-version: {picc_sw_version}")

    global_i = 0  # exchange index across all segments, for stable warning labels
    for seg in segments:
        if not seg:
            continue
        lines.append("scan")
        current_aid = PICC_AID  # a fresh activation always starts at PICC level
        n = len(seg)
        i = 0
        while i < n:
            ex = seg[i]
            ins = native_ins(ex.command)

            sel = selected_aid_from(ex.command)
            if sel is not None:
                current_aid = sel

            is_auth = ins in (AUTH_LEGACY, AUTH_ISO, AUTH_AES, AUTH_EV2_FIRST)
            if do_random and is_auth:
                keyno = native_ins_data(ex.command)[:1]
                keyno_int = keyno[0] if keyno else 0
                cands = keyring.candidates(current_aid, keyno_int)
                # the 2nd handshake frame (0xAF) is the next exchange in this segment
                cmd2 = resp2 = None
                if i + 1 < n and native_ins(seg[i + 1].command) == CONTINUE:
                    cmd2 = native_ins_data(seg[i + 1].command)
                    r2 = seg[i + 1].response
                    resp2 = r2[:-2] if len(r2) >= 2 else r2  # drop SW for crypto
                resp1 = ex.response[:-2] if len(ex.response) >= 2 else ex.response

                rec: RecoveredAuth | None = None
                if ins in (AUTH_AES, AUTH_EV2_FIRST):
                    rec = recover_aes_or_ev2(ins, resp1, cmd2, resp2, cands)
                elif ins in (AUTH_LEGACY, AUTH_ISO):
                    rec = recover_legacy_or_iso(resp1, cmd2, cands, strict=strict)
                    if rec is None and strict:
                        warnings.append(
                            f"exchange {global_i}: DES/3DES auth (ins {ins:#04x}) not cross-checkable (--strict)"
                        )

                if rec is None:
                    w = (
                        f"exchange {global_i}: could not recover randoms for auth ins {ins:#04x} "
                        f"(aid {current_aid}, keyno {keyno_int}); add the right --key"
                    )
                    warnings.append(w)
                    lines.append(f"# {w}")
                else:
                    if rec.warning:
                        warnings.append(f"exchange {global_i}: {rec.warning}")
                        lines.append(f"# WARNING {rec.warning}")
                    lines.append(
                        f"# auth ins {ins:#04x} aid {current_aid} keyno {keyno_int} key={rec.key_label}")
                    for r in rec.randoms:
                        lines.append(f"inject-random {hx(r)}")

            lines.append(f"exchange native-apdu {hx(ex.command)} => {hx(ex.response)}")
            i += 1
            global_i += 1
        lines.append("field-off")

    return "\n".join(lines) + "\n", warnings


# ---------------------------------------------------------------------------
# 6. manifest + CLI key parsing
# ---------------------------------------------------------------------------
def keyring_from_manifest(manifest: dict | None) -> KeyRing:
    kr = KeyRing()
    if not manifest:
        return kr
    # the lua default app aid is 010203; expose app keys there at keyno 0.
    # Both the initial and post-ChangeKey keys are offered as candidates; the
    # AES/EV2 cross-check in recover_aes_or_ev2 selects the right one per auth.
    for field_name, aid, label in (
        ("picc_key", PICC_AID, "manifest.picc_key"),
        ("picc_key_new", PICC_AID, "manifest.picc_key_new"),
        ("app_key", "010203", "manifest.app_key"),
        ("app_key_new", "010203", "manifest.app_key_new"),
    ):
        hexval = manifest.get(field_name)
        if hexval:
            kr.add(aid, 0, bytes.fromhex(hexval), label)
    return kr


def add_cli_keys(kr: KeyRing, specs: list[str]) -> None:
    for spec in specs:
        # format: AID:KEYNO=HEX
        try:
            scope, hexkey = spec.split("=", 1)
            aid, keyno = scope.split(":", 1)
            kr.add(aid, int(keyno), bytes.fromhex(hexkey), f"cli:{scope}")
        except ValueError:
            raise SystemExit(f"bad --key spec {spec!r}; expected AID:KEYNO=HEX")


# ---------------------------------------------------------------------------
# 7. self-test: validate parser + deframer + crypto on golden silicon data
# ---------------------------------------------------------------------------
def _encode_trace(frames: list[tuple[bool, bytes]]) -> bytes:
    """Encode (is_response, data) frames into the pm3 trace byte layout."""
    out = bytearray()
    ts = 0
    for is_resp, data in frames:
        packed = (len(data) & 0x7FFF) | (0x8000 if is_resp else 0)
        out += TraceRecord.HEADER.pack(ts, 0, packed)
        out += data
        out += bytes((len(data) + 7) // 8 if data else 0)
        ts += 100
    return bytes(out)


def _with_crc(inf: bytes) -> bytes:
    """Append a dummy 2-byte CRC (value irrelevant: deframer only strips length)."""
    return inf + b"\x00\x00"


def self_test() -> int:
    failures: list[str] = []

    def check(cond: bool, label: str) -> None:
        if not cond:
            failures.append(label)
        print(f"  [{'OK ' if cond else 'FAIL'}] {label}")

    print("pm3_trace_to_vec self-test")
    print("- crypto recovery against genuine silicon captures:")

    # Golden #1: genuine EV3 AuthEV2First (hardware_genuine_ev3_4k_ev2_auth.vec),
    # default all-zero AES key.
    key0 = bytes(16)
    resp1 = bytes.fromhex("11BF855B5820E46DDF386781E8DB569C")  # E(RndB)
    cmd2 = bytes.fromhex(
        "FBEE76EE11DE1FBF27785C252183ED52DF7BD0A60AA7068DA19F171BAFD75165"
    )  # E(RndA||RndB')
    resp2 = bytes.fromhex(
        "05EEBB6C1CCC7D60A31FB20AEC29459A41BC96AA1E4366FD89FC9B9074775D6C"
    )  # E(TI||RndA'||caps)
    rec = recover_aes_or_ev2(AUTH_EV2_FIRST, resp1, cmd2, resp2, [("k0", key0)])
    check(rec is not None, "EV2First: key resolved")
    if rec:
        check(hx(rec.randoms[0]) == "E96B7B6DBCFF7A10511AF08DD5F8D827", "EV2First: RndB == golden")
        check(len(rec.randoms) == 2 and hx(rec.randoms[1]) == "09F9F6A7", "EV2First: TI == golden")

    # Golden #2: EV2 key cross-check must REJECT a wrong key.
    wrong = bytes([1] * 16)
    rec_wrong = recover_aes_or_ev2(AUTH_EV2_FIRST, resp1, cmd2, resp2, [("wrong", wrong), ("k0", key0)])
    check(rec_wrong is not None and rec_wrong.key_label == "k0", "EV2First: wrong key rejected, right key chosen")

    # Golden #3: genuine EV1 AES native auth (hardware_genuine_ev1_4k_aes_comm_modes.vec).
    aes_resp1 = bytes.fromhex("D4D5134446E75962C7B0286F9F93C424")
    rec_aes = recover_aes_or_ev2(AUTH_AES, aes_resp1, None, None, [("k0", key0)])
    check(
        rec_aes is not None and hx(rec_aes.randoms[0]) == "AE2BD60FC7707E4421AAAF22A96B57D9",
        "AES 0xAA: RndB == golden",
    )

    # Golden #4: genuine DESFire ISO/legacy DES auth (0x1A), captured from a virgin
    # EV3 (all-zero single-DES master key) via pm3_capture_vectors.lua. The 0xAF
    # frame carries E(RndA||RndB'); RndB' == rotl8(RndB) cross-checks the key.
    des_key0 = bytes(8)
    des_resp1 = bytes.fromhex("004DE0CD5D368E04")                   # E(RndB)
    des_cmd2 = bytes.fromhex("8D6FA8601A23FB2B0203FF76BAD986EE")    # E(RndA||RndB')
    rec_des = recover_legacy_or_iso(des_resp1, des_cmd2, [("k0", des_key0)])
    check(
        rec_des is not None and hx(rec_des.randoms[0]) == "D31C50E77F265004",
        "DES ISO 0x1A: RndB == golden (cross-checked)",
    )
    rec_des_wrong = recover_legacy_or_iso(
        des_resp1, des_cmd2, [("wrong", bytes([9] * 8)), ("k0", des_key0)], strict=True
    )
    check(
        rec_des_wrong is not None and rec_des_wrong.key_label == "k0",
        "DES ISO 0x1A: wrong key rejected, right key chosen",
    )

    print("- trace parser + ISO-DEP deframer round-trip:")
    # Build a synthetic ISO-DEP exchange, including an ISO14443-3 frame to skip,
    # an S-block (WTX) to ignore, and a reader+card I-block pair.
    cmd_inf = bytes.fromhex("9071000002000000")
    resp_inf = bytes.fromhex("11BF855B5820E46DDF386781E8DB569C91AF")
    frames = [
        (False, bytes.fromhex("E050")),  # RATS (ISO14443-3), not an I-block -> skipped
        (True, bytes.fromhex("0578807002")),  # ATS -> skipped
        (False, b"\x02" + _with_crc(cmd_inf)),  # reader I-block, block 0
        (True, bytes.fromhex("F2")),  # S-block WTX request (card) -> ignored
        (False, bytes.fromhex("F2")),  # S-block WTX response (reader) -> ignored
        (True, b"\x02" + _with_crc(resp_inf)),  # card I-block, block 0
    ]
    recs = TraceRecord.parse(_encode_trace(frames))
    check(len(recs) == len(frames), f"parser: {len(recs)} records == {len(frames)}")
    exs = extract_exchanges(recs)
    check(len(exs) == 1, f"deframer: 1 exchange (got {len(exs)})")
    if exs:
        check(hx(exs[0].command) == hx(cmd_inf), "deframer: command INF matches")
        check(hx(exs[0].response) == hx(resp_inf), "deframer: response INF matches")

    print("- reader-side chaining reassembly:")
    part_a = bytes.fromhex("AABBCC")
    part_b = bytes.fromhex("DDEEFF")
    chained = [
        (False, b"\x12" + _with_crc(part_a)),  # reader I-block, chaining bit set
        (True, bytes.fromhex("A2")),  # R(ACK) from card
        (False, b"\x03" + _with_crc(part_b)),  # reader I-block, last
        (True, b"\x03" + _with_crc(bytes.fromhex("9000"))),  # card response
    ]
    exs2 = extract_exchanges(TraceRecord.parse(_encode_trace(chained)))
    check(
        len(exs2) == 1 and hx(exs2[0].command) == hx(part_a + part_b),
        "chaining: reader command reassembled across R(ACK)",
    )

    print()
    if failures:
        print(f"SELF-TEST FAILED: {len(failures)} check(s): {failures}")
        return 1
    print("SELF-TEST PASSED")
    return 0


# ---------------------------------------------------------------------------
# 8. driver
# ---------------------------------------------------------------------------
def convert_one(trace_path: Path, args, keyring_cli: list[str]) -> list[str]:
    buf = trace_path.read_bytes()
    records = TraceRecord.parse(buf)

    if args.inspect:
        print(f"== {trace_path.name}: {len(records)} records ==")
        for idx, r in enumerate(records):
            arrow = "card->rdr" if r.is_response else "rdr->card"
            print(f"  [{idx:4}] {arrow} len={len(r.data):3} {hx(r.data)}")
        exs = extract_exchanges(records)
        print(f"  -> {len(exs)} native exchanges")
        for idx, e in enumerate(exs):
            print(f"     ({idx:3}) {hx(e.command)} => {hx(e.response)}")
        return []

    segments = [extract_exchanges(seg) for seg in segment_records_by_activation(records)]
    segments = [seg for seg in segments if seg]  # drop pure-anticollision activations
    exchanges = [e for seg in segments for e in seg]
    if not exchanges:
        return [f"{trace_path.name}: no ISO-DEP native exchanges found"]

    # keys: manifest beside the trace, then CLI additions
    manifest = None
    manifest_path = args.manifest or trace_path.with_suffix(".json")
    if Path(manifest_path).exists():
        manifest = json.loads(Path(manifest_path).read_text(encoding="utf-8"))
    keyring = keyring_from_manifest(manifest)
    add_cli_keys(keyring, keyring_cli)

    # UID: explicit override, else GetVersion (0x60), else the anticollision SELECT
    # (our lifecycle never issues GetVersion, so anticollision is the usual source).
    uid = args.uid or extract_uid(exchanges) or extract_uid_from_anticollision(records)
    picc_key = args.picc_key or ((manifest or {}).get("picc_key") if manifest else None)
    stem = trace_path.stem
    name = args.name or f"Captured lifecycle ({stem})"
    case_id = args.case_id or f"hardware-capture-{stem}"
    source = f"tools/pm3_trace_to_vec.py from {trace_path.name}"

    vec_text, warnings = build_vec(
        segments,
        keyring,
        name=name,
        case_id=case_id,
        uid=uid,
        generation=args.generation,
        storage=args.storage,
        source=source,
        strict=args.strict,
        do_random=not args.no_random,
        picc_key=picc_key,
        picc_auth_mode=args.picc_auth_mode,
        picc_key_settings_1=args.picc_ks1,
        picc_key_settings_2=args.picc_ks2,
        feature_version=args.feature_version,
        picc_hw_version=args.picc_hw_version,
        picc_sw_version=args.picc_sw_version,
    )

    out_dir = Path(args.out) if args.out else trace_path.parent
    out_dir.mkdir(parents=True, exist_ok=True)
    out_path = out_dir / f"{stem}.vec"
    out_path.write_text(vec_text, encoding="utf-8")
    print(f"{trace_path.name}: {len(exchanges)} exchanges -> {out_path}")
    return [f"{trace_path.name}: {w}" for w in warnings]


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description="Convert pm3 .trace captures to lib/core .vec vectors")
    ap.add_argument("input", nargs="?", help="a run*.trace file or a directory of them")
    ap.add_argument("--out", help="output directory (default: beside each .trace)")
    ap.add_argument("--manifest", help="override manifest JSON (default: <trace>.json)")
    ap.add_argument("--key", action="append", default=[], metavar="AID:KEYNO=HEX",
                    help="add a candidate key (repeatable; needed after change-key)")
    ap.add_argument("--uid", help="override card UID (hex); else parsed from the trace")
    ap.add_argument("--generation", help="picc-generation header (e.g. EV3)")
    ap.add_argument("--storage", type=int, help="picc-storage header (e.g. 4096)")
    ap.add_argument("--picc-ks1", dest="picc_ks1", default="0F",
                    help="picc-key-settings-1 header (default 0F = factory)")
    ap.add_argument("--picc-ks2", dest="picc_ks2", default=None,
                    help="picc-key-settings-2 header (optional)")
    ap.add_argument("--picc-key", dest="picc_key", default=None,
                    help="override the PICC master key for the header (e.g. the 16-byte "
                         "2TDEA key for a card whose manifest recorded an 8-byte DES alias)")
    ap.add_argument("--picc-auth-mode", dest="picc_auth_mode", default=None,
                    help="override picc-auth-mode (D40|AES|ISO); default derived from the auth command")
    ap.add_argument("--feature-version", dest="feature_version", type=int, default=None,
                    help="feature-version header (must match the vectors/desfire/v<N> directory)")
    ap.add_argument("--picc-hw-version", dest="picc_hw_version", default=None,
                    help="picc-hardware-version header (7-byte GetVersion HW frame, hex)")
    ap.add_argument("--picc-sw-version", dest="picc_sw_version", default=None,
                    help="picc-software-version header (7-byte GetVersion SW frame, hex)")
    ap.add_argument("--name", help="vec name: header")
    ap.add_argument("--case-id", dest="case_id", help="vec case-id: header")
    ap.add_argument("--inspect", action="store_true", help="dump frames/exchanges, write nothing")
    ap.add_argument("--strict", action="store_true", help="refuse unvalidated DES/3DES recovery")
    ap.add_argument("--no-random", action="store_true", help="emit exchanges only, no inject-random")
    ap.add_argument("--self-test", action="store_true", help="run offline validation and exit")
    args = ap.parse_args(argv)

    if args.self_test:
        return self_test()
    if not args.input:
        ap.error("input is required (a .trace file or directory), or use --self-test")

    target = Path(args.input)
    if target.is_dir():
        traces = sorted(target.glob("*.trace"))
        if not traces:
            print(f"no *.trace under {target}", file=sys.stderr)
            return 1
    else:
        traces = [target]

    all_warnings: list[str] = []
    for tp in traces:
        all_warnings += convert_one(tp, args, args.key)

    if all_warnings and not args.inspect:
        print("\nwarnings:")
        for w in all_warnings:
            print(f"  - {w}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
