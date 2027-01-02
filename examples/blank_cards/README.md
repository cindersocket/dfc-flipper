# Blank credentials

The app's **Credential Type** menu offers these, compiled into `files/blank/`. After
changing one here, compile it again; a test compares the two.

Blank DESFire credentials to emulate an un-provisioned card so an access-control
**enrollment** reader can personalize it live (create its applications, files and
keys on the emulated card).

| File | Card | Storage | PICC auth |
| --- | --- | --- | --- |
| `blank-ev1-2k` | EV1 | 2 KB | D40, ISO, ISO7816 |
| `blank-ev2-4k` | EV2 | 4 KB | AES, EV2First, EV2NonFirst, ISO7816 |
| `blank-ev3-8k` | EV3 | 8 KB | ISO, ISO7816 |
| `blank-ev3-8k-door` | EV3 | 8 KB | ISO, ISO7816 + **proximity-check config** |

The `.dfc` files here are the editable source. The compiled `.dfcb` of each is in
`files/blank/`. Both load on the device. The `.dfcb` needs less memory, because the
text plugin is not loaded for it.

## `blank-ev3-8k-door`: pre-provisioned for the door reader

A plain enrollment writes the card's application, file and keys — but **not** the
PICC-level **proximity-check** configuration (`VCProximityKey` `0x21` and published
timing/bitrate parameters). When a door/operational reader runs an unauthenticated
(or D40/ISO) anti-relay proximity check (`PreparePC` / `ProximityCheck` / `VerifyPC`)
before EV2 authentication, it uses that PICC proximity config; without it,
`PreparePC` returns `91 0B`. Inside an active EV2 (or EV1 AES) session, `VerifyPC`
instead uses the session MAC key (`KSesAuthMAC` / EV1 AES session key).

`blank-ev3-8k-door` carries the default factory proximity config up front:

```
PICC Proximity Key: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
PICC Proximity Option: 01
PICC Proximity Published Response Time: 800
PICC Proximity Bitrate: 00
```

Enroll this blank and the reader writes the application on top while the proximity
config survives, so both unauthenticated and EV2-session proximity checks work.
Confirmed on hardware against a genuine enrollment reader + door reader.

What a door reader checks, in order (the application is only the middle gate):

1. **RF identity** — genuine-NXP `SAK 0x24` + `ATS TA1` + a WUPA re-wake. Custom
   `PICC ATS` (with `TA1`, `FSCI=5`, `FWI>=8`, no NAD) and `PICC SAK` fields can
   also be placed in `.dfc`, while low-level radio/anticollision behavior depends
   on Flipper NFC firmware.
2. **Application auth** — `SelectApplication` then `AuthenticateEV2First` on the
   enrolled app. Written by the enrollment reader.
3. **Proximity check** — `PreparePC` / `ProximityCheck` / `VerifyPC`. Uses the PICC
   proximity config above when unauthenticated, or `KSesAuthMAC` when inside an
   active EV2 session.

## Regenerate a `.dfcb`

The `.dfcb` is compiled with the app's own import plugin, so a card that
exceeds them is rejected at compile time (not silently on the device):

```sh
# CC=gcc on Windows (WinLibs/ProxSpace mingw)
CC=gcc python ../../tests/compile_dfcb.py blank-ev3-8k-door.dfc ../../files/blank/blank-ev3-8k-door.dfcb
```
