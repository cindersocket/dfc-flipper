# DFC

Flipper app for reading and emulating cards compatible with MIFARE DESFire EV1 to EV3.
It loads `.dfc` and `.dfcb` files that hold a DESFire card, and names the card in any
other.

> **Note:** This project is a fork of Eric Betts' excellent
> [seos_compatible](https://github.com/bettse/seos_compatible) Flipper Zero
> application. We thank bettse and other contributors for laying the groundwork
> for NFC credential reading and emulation on the Flipper. See also Eric Betts'
> [Seader](https://github.com/bettse/seader), a related Flipper credential-reading
> project. Seader is credited separately from this app's `seos_compatible` ancestry.

## 🔑 Keys

**The app uses an all-zero DES key at the PICC level by default** (the
standard DESFire factory default). If you know a card's application AID,
ISO AID, key settings, authentication mode, and keys, save them as a
`.dfc` credential file (see `example.dfc`) and place it into
`SD Card/apps_data/dfc/`. A pre-compiled `.dfcb` file is also accepted. Files of
older format versions load as they are and are saved in the current one.

- **No saved credential**: the app uses the all-zero DES key at key 0, PICC
  level (AID `00 00 00`) for blank-card emulation.
- **Saved credentials** (`.dfc` files): once a card has been read (or a
  credential authored by hand from known keys), it's saved with its own
  AID, key settings, authentication mode, and per-slot keys/files — see
  `example.dfc`.
- **New credentials**: choose **Credential Type** and a DESFire card. Its menu then
  offers to emulate, save or describe a blank card of that type.
- **Load** opens a file from the SD card. The same menu then has **Save Copy** and
  **Delete** as well.

If a reader changes a card during emulation, leaving the emulation screen prompts to
save it.

## Credential Limitations

A credential must use a 7-byte UID beginning with `04`.

The DESFire plugin uses the full EV3 core profile, including EV1 and EV2
commands. It includes D40 DES, ISO 3DES, AES and EV2 authentication, ISO 7816
commands, and standard, backup, value, and record files. A credential can hold
at most 16 applications, 30 files across the card, 8 keys per application or at
the PICC level, 4 KiB of file payload in total, 2 KiB in one file, and 1 KiB of
key material. Binary `.dfcb` files are limited to 16 KiB and streamed `.dfc`
text files to 64 KiB.
These are model limits; a particular credential must also fit the device's
available heap. Compile large text credentials to `.dfcb` on the host with
`tests/compile_dfcb.py` to leave more heap available during loading.

The Flipper's radio answers wake-up and anticollision itself and does not report
the parity of received frames, so a frame with wrong parity counts as right. The
listener uses a 64 byte ISO-DEP frame and transmits at 106 kbit/s. An ATS
must name that frame size, FWI 8 or greater, and no NAD; optional higher-rate
capability bytes are preserved for readers that remain at or negotiate down to
106 kbit/s. CID is supported. EV2 and EV3 hardware command coverage is still
being measured with physical readers.

**Read Card**, in the menu of an open card, fills that card from a real one: load
or create a credential that names the application and holds its key, then hold the
card to the Flipper. The reader authenticates with key 0 in the primary application
and reads its data files; values and records stay as the credential has them. A read
that fails leaves the open card as it was. Emulation uses only keys embedded in the selected
credential. These limits are build capacities; the hardware cases in
[tests.md](tests.md) still need physical verification.

## Disclaimer

DFC is an independent, third-party implementation of the MIFARE DESFire
native command protocol. It is not developed, authorized, licensed, or
endorsed by NXP Semiconductors. "DESFire" is used here solely to describe
protocol compatibility, not to claim affiliation.

No guarantee of compatibility or functionality is made. This implementation
may not work with all DESFire-enabled systems, and its performance,
security, and reliability are not assured. Users assume all risks
associated with its use.

MIFARE and DESFire are trademarks of NXP B.V. This software is not
associated with, sponsored by, or endorsed by NXP in any way.

## Build and tests

The portable engine is the pinned [CinderSocket dfc-core](https://github.com/cindersocket/dfc-core)
submodule at `lib/dfc-core`, as the source package made for Flipper apps.
Initialize the dependencies after cloning or pulling:

```sh
git submodule sync --recursive
git submodule update --init --recursive
```

Run every plugin on the computer, with a small stand-in for the firmware
(requires Python `cryptography` for `loopback_test.py`):

```sh
python3 -m unittest discover -s tests -p '*_test.py'
```

The tests log in, read and write as a reader would, and check how files are loaded,
converted and saved. The engine has its own test suites in its repository.

Probe a `.dfcb` through the app's own plugin. The default APDUs read the
version and application IDs; additional hex APDUs run in order in one card session.
The other two tools convert a card with the app's text plugins:

```sh
python3 tests/probe_dfcb.py path/to/card.dfcb
python3 tests/probe_dfcb.py path/to/card.dfcb 9060000000 90AF000000
python3 tests/compile_dfcb.py path/to/card.dfc path/to/card.dfcb
python3 tests/decompile_dfcb.py path/to/card.dfcb path/to/card.dfc
```

These run neither the app's screens nor the radio, so they say nothing about timing
or a physical reader.

On macOS with a PC/SC reader, start emulating a `.dfc` credential on the Flipper,
then run the authenticated read probe (requires Python `cryptography`):

```sh
python3 tests/probe_pcsc_mac_read.py path/to/card.dfc
```

The probe selects application 0, authenticates with ISO 2K3DES key 1, reads
all data from file 0 through any DESFire continuation frames, and verifies
both the data and response MAC. Use `--application`, `--file`, `--key`, or
`--reader` for another credential or reader. This is a manual hardware gate;
the host test suite cannot establish radio compatibility.

Build the Flipper application with an installed `ufbt` SDK:

```sh
ufbt
```

The app itself recognises files, shows the screens and owns the memory of the
open card. Everything that knows DESFire is in a plugin, packed into the app by
`ufbt`. Only one is loaded at a time:

| Plugin | Job | Code and constants |
| --- | --- | --- |
| (the app) | Files, screens, choice of plugin | 17 KB |
| `dfc_codec_desfire_ev1`, `dfc_codec_desfire`, `dfc_codec_desfire_full` | `.dfcb` bytes to the card in memory and back | 13, 13, 19 KB |
| `dfc_card_desfire_ev1`, `dfc_card_desfire`, `dfc_card_desfire_full` | Emulation: native, wrapped and ISO 7816 commands (split `.text` + `.code2`) | 52, 62, 81 KB |
| `dfc_text_import`, `dfc_text_export` | `.dfc` text to `.dfcb` bytes and back (standard profile) | 18, 15 KB |
| `dfc_text_import_full`, `dfc_text_export_full` | `.dfc` text fallback for full-profile features | 25, 22 KB |
| `dfc_reader_ev1`, `dfc_reader`, `dfc_reader_full` | Reads a card with the keys of a loaded credential | 18, 21, 22 KB |

A codec is loaded while a file is opened or saved, and an engine only while the
card is emulated. Between the two, the card is 8 to 9.4 KB of memory and no
plugin is loaded. The radio's worker is started for emulation and stopped after
it, and UI views (`Submenu`, `Widget`, `TextInput`, `FileBrowser`) are allocated
only while their scene is open. This leaves contiguous heap available when
loading plugins or saving text.

The card code comes in three builds, and a card gets the smallest that takes
it:

| Build | For | Memory of a card |
| --- | --- | --- |
| `_ev1` | An EV1 card | 7.9 KB |
| (no suffix) | EV2 and EV3 with proximity check and transaction timer | 8.5 KB |
| `_full` | A card that also has key sets, a transaction MAC, secure dynamic messaging, a static signature, a virtual card or delegated applications | 9.4 KB |

All three builds support both `.dfc` and `.dfcb` files: standard credentials
use `dfc_text_import` / `dfc_text_export`, and full-profile credentials fall
back on demand to `dfc_text_import_full` / `dfc_text_export_full`. Engine
plugins split cold paths into `.code2` so the largest single contiguous
allocation stays at 31, 39, and 48 KB respectively, allowing `_ev1`, standard,
and `_full` emulation to run on Flipper Zero hardware.

`dfc_card_plugin.h` is all a card plugin shares with the app. The codec and the
engine of one build pass the card as memory, and refuse one that another build
laid out. `port/` supplies the Flipper's platform services to the engine.

The firmware linker assigns 192 KiB of SRAM1, shared with the firmware and
loaded apps; its heap is smaller after the firmware starts. The emulator
allocates transaction snapshots and chained-command storage only when needed.
A text plugin is unloaded before a card plugin is loaded.

The current limits are sized for an observed 16-application, 28-file credential
with 3,740 bytes of file data. The host suite builds, encodes, decodes, and
probes that shape. Earlier physical testing loaded and answered a
four-application EV3 credential with 3 KiB of file data while qFlipper screen
streaming was active, but 4 KiB binary credentials could not be loaded reliably
on that older build. The larger current shape still needs a closed-loop device
run before it is considered physically validated.


### Loopback link

A development build can be driven over the USB CLI, without a radio: change the card
type, install a credential, and send APDUs, native DESFire commands or raw ISO 14443-3
frames to the emulated card, with the time each took. It is off unless asked for, and a
normal build does not change.

```sh
DFC_LOOPBACK=1 ufbt launch
```

Then close it and start it in loopback mode from the CLI (`ufbt cli`):

```
loader close
loader open /ext/apps/NFC/dfc.fap --loopback
dfc types
dfc blank ev1-2k
dfc select
dfc native 60
dfc open /ext/apps_data/dfc/card.dfc
dfc save /ext/apps_data/dfc/copy.dfcb
dfc close
```

The other commands are `put`, `data` and `dump` to move `.dfcb` bytes over the line,
`info`, `field on|off`, `apdu`, `frame`, `advance <ms>` and `random`. Every command
ends in one `OK` or `ERR <word>` line. Exchanges answer `rx=` and `us=`, the
microseconds the card took, without parsing or printing. The radio is never started
in this mode, and Back leaves the app. Whoever can reach the CLI can read and change
the open card, so do not give such a build to others.

A plugin swap needs one large free block of memory. A build with the link has about
8 KB less for it, and the CLI keeps the lines typed, so send long uploads in short
pieces.

## License boundary

The **Flipper application is AGPL v3** (`AGPL-3.0-only`). It inherits that
license from `bettse/seos_compatible`; inherited code and assets retain their
upstream notices. Original CinderSocket contributions use the same license.
See [LICENSE](LICENSE). Seader is credited above as a related project.

The portable **`lib/dfc-core` remains GPL-2.0-or-later** under
[its own license](lib/dfc-core/LICENSE). It does not depend on Flipper firmware.
Its GPL v3 option permits combination with the AGPL v3 application without
changing the core's separate license. The tiny-crypto-c library remains
GPL-2.0-or-later under its own license.

Flipper firmware/SDK code is separately licensed under GPL v3, with component
exceptions. Copied or adapted Flipper code and artwork retain their upstream
licenses and attribution. This application's license does not relicense SDK
components, artwork, logos, or trademarks. The inherited artwork in `images/`
and `icon_sources/` comes from the official Flipper Zero firmware repository
and remains under its GPL v3 license.

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for component notices and
upstream sources. Distribute the applicable license texts, notices, and
corresponding source for the application and included dependencies with a
binary release, including the exact submodule revisions and build instructions.
