Unreleased:

- A development build (`DFC_LOOPBACK=1`) drives the emulated card over the USB CLI
  without a radio: card type, credentials, APDUs, native commands, raw frames and the
  time of each exchange. A normal build leaves it out.
- Say so when a file holds a MIFARE card other than DESFire.
- Load the card code as plugins. The app itself went from about 100 KB of memory
  to 17 KB. A small plugin reads and writes the file, and the emulator is loaded
  only while a card is on air: 57 KB for an EV1 card, 72 KB for EV2 and EV3. An
  open card that is not emulated costs 8 to 9 KB.
- Start the radio only for emulation.
- Open cards with a transaction MAC, secure dynamic messaging, a static signature,
  a virtual card or delegated applications from `.dfcb` files, with a larger build
  of the emulator (87 KB). Not yet tried on a device.
- Offer to save after any write of a reader, also one that put back what was there.
- Answer every ISO 7816 command the engine knows, not only SELECT. Commands that
  follow the reader's own framing reach the engine unchanged.
- Read and write format version 8. Older files load and are saved as version 8. An
  unknown card, a newer version, a missing plugin and a lack of memory each have
  their own message.
- Write a file completely before it replaces the old one, and never replace another
  file than the one that was loaded.
- Read a real card with the core's reader. 3K3DES keys and files longer than one
  frame now work. **Read Card** in the menu of an open card fills that card from a
  real one that its keys open. A read that fails leaves the card as it was.
- Choose the credential type of a new card from the main menu, where **Load** opens a
  saved one. Both lead to the same menu, which can now save as well.
- Limit saved card names to the credential model's 32-character capacity.
- Treat loaded card names as literal text instead of printf format strings.
- Reject invalid buffer capacities and handle reader, listener, and secure-session allocation failures.
- Clear credential keys and reader session keys before releasing their memory.
- Update dfc-core and tiny-crypto-c.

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
