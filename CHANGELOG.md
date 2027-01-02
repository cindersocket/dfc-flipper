v2.0.0:

- Load card codecs, emulators, readers, and text converters as mutually
  exclusive embedded `.fal` plugins so `dfc.fap` stays at ~17 KB while an open
  card holds only 8 to 9.4 KB of model memory between operations.
- Split engine plugin cold paths into `.code2`, compile engine/reader plugins
  as unity translation units, allocate UI views and the NFC radio worker on
  demand, and remove the TX BitBuffer allocation on device so `_ev1` (52 KB),
  standard (62 KB), and `_full` (81 KB) emulators all run cleanly on Flipper
  Zero hardware with higher contiguous free heap and lower RF response latency.
- Support full-profile EV2/EV3 cards (key sets, transaction MAC, secure dynamic
  messaging, static signature, virtual card, delegated applications) in both
  `.dfcb` and `.dfc` text formats via on-demand `dfc_text_import_full` and
  `dfc_text_export_full` fallback plugins.
- Drive the DESFire transaction timer on device from `furi_get_tick()` deltas,
  dropping activation and rolling back uncommitted writes on timeout.
- Clamp outgoing ISO-DEP I-blocks to 64 B (`FSDI=5`) after RATS so large
  `READ_DATA_ISO` / `READ_RECORDS_ISO` replies stay within Flipper's 10 ms
  ST25R3916 TX timeout.
- Add a development USB CLI loopback build (`DFC_LOOPBACK=1`) for driving card
  types, credentials, APDUs, native commands, raw frames, and timings without a
  radio (left out of release builds).
- Answer all ISO 7816 commands supported by `dfc-core`, not only SELECT, and
  report non-DESFire MIFARE files distinctly.
- Read and write credential format version 8 (older versions load and save as
  version 8) with distinct error messages for unknown cards, newer versions,
  missing plugins, and out-of-memory conditions.
- Write files atomically before replacing the original loaded file.
- Replace the legacy reader with `dfc-core`'s portable reader (`dfc_reader*.fal`)
  supporting 3K3DES keys, multi-frame reads, and **Read Card** in the saved
  card menu (leaving the open card untouched on failure).
- Offer **Credential Type** and **Load** from the main menu, with unified save,
  save-copy, delete, and dirty-card save prompts.
- Enforce credential name limits, copy loaded card names as literal strings,
  validate allocation and buffer-capacity boundaries, and securely wipe keys
  and session buffers before freeing.
- Update submodules to `dfc-core` `flipper-v2.3.0` and `tiny-crypto-c`
  `flipper-v5.0.0`.

v1.1.1:

- Reset the full DESFire activation when the reader field turns off or the
  ISO-DEP session ends. A new activation now starts at PICC level instead of
  retaining the previously selected application.

v1.1:

- Add full EV3 emulation with EV1 and EV2 commands, up to four applications,
  16 files, and 3 KiB of file data while keeping editable `.dfc` credentials.
- Correct ATQA and ISO-DEP framing so the ACR1552 reader detects and exchanges
  commands with emulated credentials.
- Reduce emulation and credential-loading memory use. Transaction snapshots
  and incoming command chains are allocated only when needed. Load the text
  codec only while importing or saving editable `.dfc` files.
- Add host credential compilation and repeatable protocol and memory probes.
- Use the consolidated tiny-crypto-c backend and dfc-core v1.2.0.

v1.0:

- Initial DFC release.
- Read and emulate generic MIFARE DESFire-compatible credentials.
- Support legacy DES, ISO 3DES, and AES authentication.
- Load .dfc and compiled .dfcb credentials.
- Create and save writable blank-card credentials.
- Support standard, backup, value, and record files.
