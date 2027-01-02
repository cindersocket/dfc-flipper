# Closed-loop hardware tests

On macOS, connect the Flipper over USB and place it on an ACR1552. Quit
qFlipper so the test can own the serial port, then run:

```sh
python3 tests/hardware/run_closed_loop.py --suite smoke
```

The command builds and installs the FAP, compiles and verifies each fixture,
uploads it below `/ext/apps_data/dfc/.hardware-test/`, launches directly into
emulation, exercises it through PC/SC, writes console, JSON, and JUnit results,
then removes only that test directory. Use `--suite matrix` for the 1 KiB
authenticated/MACed read plus the 2 KiB plain-read stress case.

The default is 10 smoke cycles or 3 matrix cycles. `--cycles N` overrides the
count. Timing data is recorded but is not gated until a physical baseline has
been accepted. In hardware-test mode the JSON report also separates the
initial ReadData preparation and transmission time from the preparation and
transmission time of each ReadData continuation. Output defaults to
`artifacts/hardware/`.

Prerequisites are uFBT, cryptography, an SD card, and a reader whose
PC/SC name contains `ACR1552`. Use `--reader` and `--port` to override device
selection. `--skip-deploy` reuses an already installed FAP.

# Loopback tests without a reader

`tests/loopback_test.py` runs the app's link and the card plugins on the computer. On a
Flipper, with no reader, build the link in and drive it over USB (needs `pyserial` and
`cryptography`, and no other program on the port):

```sh
DFC_LOOPBACK=1 ufbt
python3 tests/hardware/loopback.py
```

The script installs the FAP, switches through every blank card three times, printing free
heap and the largest block, logs in to an EV3 card and reads 1024 enciphered octets with
the time of each exchange, saves and reopens the card, and closes the app in the middle of
an upload. It writes only below `/ext/apps_data/dfc/.hardware-test/` and removes it. A
card type that does not open is listed at the end and fails the run.

# Failures and forced exits

`tests/fault_test.py` runs the whole app on this computer with AddressSanitizer and
UndefinedBehaviorSanitizer. `tests/faults/fault_sim.c` stands in for the firmware: the
app's own `dfc_app` and scenes, and each plugin as a library that is unloaded for real,
so a pointer kept into one faults. A script plays the user, the reader and the CLI.

```sh
python3 tests/fault_test.py
DFC_FAULT_VERBOSE=1 python3 tests/fault_test.py   # also list the allocations below
```

It makes each thing that can fail (the free-memory check, a plugin load, a file
operation) fail, once and then from that point on, closes the app after every step as
`loader close` does, lets a random user press anything, and runs `clang --analyze`. A
run fails on a fault, a leak, a record or file left open, the radio or CLI command left
behind, or a failure that changes the outcome without telling anyone. It also fails when
two plugins are loaded where one should be, when a file is read or written while the
radio's worker is held, and when a card is given to another build than the smallest
that takes it. It takes about half
a minute.

It does not model the stack, the radio's timing, the firmware's own GUI threads, or a
plain `malloc` or firmware object allocation running out of memory: the firmware stops
the device then. `DFC_FAULT_VERBOSE=1` lists those reached while a card is open. The
loopback link is included only when `lib/dfc-core` has its line half.

# Manual hardware test matrix

## Memory limit run

Generate the credential ladder, then copy the `.dfcb` files into
`SD Card/apps_data/dfc/`:

```sh
python3 tests/generate_stress_dfcb.py /tmp/dfc-stress
```

Build and launch the app with `ufbt launch`. The file picker accepts both
`.dfc` and `.dfcb` files. Compile larger text credentials on the host to keep
the Flipper's heap available for emulation:

```sh
python3 tests/compile_dfcb.py card.dfc card.dfcb
```

Also close the app and reopen it from the Flipper's NFC application menu.
Load a `.dfc`, start and stop emulation, then return to the file picker and
load it again. When a credential has been modified, verify that saving it as
`.dfc` also succeeds. These checks cover codec loading when the application
menu is still using memory.

The Flipper build accepts at most 16 applications, 30 files, 8 keys per
application or at the PICC level, 4 KiB of total file payload, 2 KiB in one
file, and 1 KiB of key material. Its ATS must advertise a 64 byte frame size,
FWI at least 8, and no NAD support. The radio transmits at 106 kbit/s, though an
ATS may retain higher-rate capability bytes. A 4 byte random UID needs ATQA
`04 03` on air; a 7 byte UID uses `44 03` by default.

Keep qFlipper screen streaming active throughout the run. For each credential
in ascending payload and application count, load it, start emulation, send the
same reader APDUs, and leave emulation. Record whether the app loads, emulates,
responds, or resets. Repeat each passing case five times. The `DfcMemory` log
lines report free heap, minimum free heap, and largest free block before and
after the allocations; a final "before" line without its matching "after"
identifies the failing stage.

The ladder reaches the current 4 KiB payload cap and includes the observed
16-application, 28-file, 3,740-byte shape as
`stress-a16-f28-d3740.dfcb`. After selecting a generated fixture on the Flipper,
repeat the file-read check with `python3 tests/probe_pcsc_stress.py` on macOS.

With qFlipper streaming active on 2026-09-25, an earlier higher-capacity build
loaded and emulated a four-application EV3 credential with 3 KiB of data and
returned four AIDs through an ACR1552 reader. Its 2 KiB file also read correctly
in 36 frames. The 4 KiB binary cases were rejected at load on that build. This
is historical evidence for the memory boundary, not the current supported
capacity or a proven crash threshold. Increase the build capacities and repeat
before claiming a larger supported configuration.

The 1,428-byte `H10301-FC69-CN420-field.dfc` loaded through the import plugin
with qFlipper connected and emulated through an ACR1552 on 2026-09-25. PC/SC
completed all three GetVersion frames, listed and selected AID `4F49D3`, listed
file `0F`, and read its file settings. Unauthenticated ReadData returned `91AE`
because this file requires authentication.

Protocol framing, crypto, and credential-file parsing are covered by the
engine's own test suites and the app's host tests (see README). The scenarios
below require a physical DESFire-compatible card and Flipper hardware, so
they're tracked manually here instead.

| Auth cipher         | Key length | Comm mode  | Result |
| -------------------- | ---------- | ---------- | ------ |
| Legacy DES (0x0A)    | 8 bytes    | Plain      |        |
| Legacy DES (0x0A)    | 8 bytes    | MAC        |        |
| 2K3DES (0x0A)        | 16 bytes   | MAC        |        |
| ISO 3DES (0x1A)      | 16 bytes   | Enciphered |        |
| 3K3DES (0x1A)        | 24 bytes   | Enciphered |        |
| AES (0xAA)           | 16 bytes   | MAC        |        |
| AES (0xAA)           | 16 bytes   | Enciphered |        |

Also verify:
- **Read Card** in an open credential's menu authenticates with the configured
  primary application key and reads its data files from a physical card.
- Emulating a saved credential is accepted by a real reader configured with
  the same AID/key.
- Emulating a saved credential triggers DESFire authentication and file reads
  instead of fallback application probing.
- `hf 14a info` on Proxmark3 identifies the emulator as the selected EV1, EV2,
  or EV3 generation.
