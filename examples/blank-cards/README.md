# Blank credentials

Blank DESFire credentials to emulate an un-provisioned card so an access-control
**enrollment** reader can personalize it live (create its applications, files and
keys on the emulated card).

| File | Card | Storage | PICC auth |
| --- | --- | --- | --- |
| `blank-ev1-2k` | EV1 | 2 KB | D40, ISO |
| `blank-ev2-4k` | EV2 | 4 KB | AES, EV2First, EV2NonFirst, ISO7816 |
| `blank-ev3-8k` | EV3 | 8 KB | ISO, ISO7816 |
| `blank-ev3-8k-door` | EV3 | 8 KB | ISO, ISO7816 + **proximity-check config** |

Each card ships in two encodings:

- `*.dfc` — human-readable text (the editable source).
- `*.dfcb` — the same card compiled to the compact binary.

## Load the `.dfcb`, not the `.dfc`

Loading a text `.dfc` makes the app load its ~14 KB text-codec plugin first. On the
lean firmware build that allocation can fail once the heap is fragmented, and the app
reports **"Text codec could not load"**. The binary `.dfcb` is decoded directly (no
plugin), so it always loads. Prefer the `.dfcb` on the device.

## `blank-ev3-8k-door`: pre-provisioned for the door reader

A plain enrollment writes the card's application, file and keys — but **not** the
PICC-level **proximity-check** configuration. A door/operational reader runs an
anti-relay proximity check (PCDC); without that config the final `VerifyPC` MAC can
never match and the door stays closed, even though the application is correct.

`blank-ev3-8k-door` carries the proximity config up front:

```
PICC Proximity Key: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
PICC Proximity Option: 01
PICC Proximity Published Response Time: 800
PICC Proximity Bitrate: 00
```

Enroll this blank and the reader writes the application on top while the proximity
config survives, so the enrolled card opens the door. Confirmed on hardware against a
genuine enrollment reader + door reader.

What a door reader checks, in order (the application is only the middle gate):

1. **RF identity** — genuine-NXP `SAK 0x24` + `ATS TA1` + a WUPA re-wake. This comes
   from a patched Flipper NFC firmware, not from the credential.
2. **Application auth** — `SelectApplication` then `AuthenticateEV2First` on the
   enrolled app. Written by the enrollment reader.
3. **Proximity check** — `PreparePC`/`ProximityCheck`/`VerifyPC`. Needs the PICC
   proximity config above.

## Regenerate a `.dfcb`

The `.dfcb` is compiled with the firmware's exact feature limits, so a card that
exceeds them is rejected at compile time (not silently on the device):

```sh
# CC=gcc on Windows (WinLibs/ProxSpace mingw)
CC=gcc python ../../tests/compile_dfcb.py blank-ev3-8k-door.dfc blank-ev3-8k-door.dfcb
```
