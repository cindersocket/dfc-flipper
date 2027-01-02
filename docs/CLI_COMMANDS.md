# Flipper Zero CLI reference (DFC emulator)

Reference for the Flipper Zero serial command-line interface (CLI), as used when
developing and debugging the **DFC DESFire emulator** on hardware. The command list
and every usage block below were captured live from the device this project runs on
(custom firmware **Yiomc**, firmware API **88.2**, `hardware_target 7`); a different
firmware may add, rename or drop commands. Re-list them at any time with `help`.

> Scope note: this documents the **firmware CLI** (the shell you get over USB serial),
> not the DFC application's own UI. The commands most useful for this project are
> `log`, `loader`, `storage`, `device_info`, `free` / `free_blocks`, `sysctl` and
> `i2c`; see **DFC debugging recipes** at the end.

---

## Connecting

The Flipper exposes a USB CDC virtual serial port.

- **VID:PID** `0483:5740` (STMicroelectronics Virtual COM Port). On Windows it shows as
  `USB Serial Device (COMxx)`; the port number is not stable across reboots/replugs, so
  detect it by VID:PID rather than hard-coding `COM24`.
- **Baud rate** is irrelevant (CDC); any value works (115200 is conventional).
- Opening the port drops you at the prompt `>: `. Type a command and press Enter.
- End a streaming command (e.g. `log`, `top`) with **Ctrl-C** (byte `0x03`).

Detect the port with pyserial:

```python
import serial.tools.list_ports as lp
port = next(p.device for p in lp.comports() if (p.vid, p.pid) == (0x0483, 0x5740))
```

### Gotchas (learned the hard way on this project)

- **Never leave a command streaming.** If you open `log` and the host process dies
  without sending Ctrl-C, the CLI keeps streaming and stops consuming input; the next
  program's *writes* then block indefinitely. Recover with a USB replug, or a hard
  reboot (hold **← + BACK** ~5 s) if the port enumerates as "USB device not recognized".
- **`start_rpc_session` switches the CLI into binary RPC mode.** `ufbt` uses it to
  upload/launch. If an `ufbt` run is killed mid-session the CLI can be left in RPC mode,
  where plain-text commands are ignored — again, replug to recover.
- **Binary file transfer does not go through raw `storage write`** (it is a text
  append that stops on Ctrl-C). Use the firmware's `storage.py` helper instead
  (see **DFC debugging recipes**).

---

## Command index

Captured from `help` on this firmware:

```
bt  crypto  loader  js  nfc  exit  buzzer  input  neofetch  log  echo  onewire
device_info  free_blocks  top  factory_reset  uptime  ?  vibro  storage  ikey
!  start_rpc_session  power  subshell_demo  i2c  subghz  ir  update
reload_ext_cmds  hello_world  rfid  sleep  help  info  sysctl  gpio  date
free  led
```

`reload_ext_cmds` re-scans external (SD-card) commands if a newly added one is missing.

---

## System & info

### `help`  (alias `?`)
List all available commands. No arguments.

### `device_info`
Print hardware and firmware identity as `key : value` lines (model, `hardware_uid`,
region, `firmware_commit`, `firmware_branch`, `firmware_api_major/minor`, radio stack,
etc.). No arguments. Useful to confirm which firmware a bug reproduces on.

### `info <device|power|power_debug>`
Scoped device/power information. `info` with no (or an illegal) option prints its usage.

### `uptime`
Time since boot.

### `date [set <...>]`
Read the RTC; with arguments, set it.

### `free`
Heap statistics: total, free, and minimum-ever-free (low-water mark). **Key for DFC:**
the FAP is loaded into heap, so `free` tells you how much room is left for a credential
and the text-codec plugin.

### `free_blocks`
Dump the heap free-block map (fragmentation view). Relevant when a load fails with
"out of memory" even though total free looks sufficient — the ~14 KB text-codec plugin
needs one *contiguous* block.

### `sysctl <cmd> <args>`
- `sysctl debug <0|1>` — enable/disable system debug.
- `sysctl heap_track <none|main|tree|all>` — set heap-allocation tracking mode. Pair
  with `free` to attribute allocations when chasing a footprint regression.

### `top`
Live task/stack/heap-per-thread view (streams; Ctrl-C to exit).

### `neofetch` / `hello_world` / `echo <text>` / `subshell_demo`
Demo/diagnostic commands. `echo` prints its arguments back.

### `power <cmd>`
- `power off` — shut down.
- `power reboot` — reboot.
- `power reboot2dfu` — reboot into the DFU bootloader.
- `power 5v <0|1>` — enable/disable the external 5 V rail (GPIO pin 1).

### `factory_reset`
Wipe internal storage to factory state. **Destructive** — do not run while debugging.

### `sleep`
Put the device to sleep.

### `update <cmd>`
- `update install /ext/path/to/update.fuf` — verify & apply an update package.
- `update backup /ext/path/to/backup.tar` — back up internal storage.
- `update restore /ext/path/to/backup.tar` — restore internal storage.

---

## Logging & app control (most used for DFC)

### `log [level]`
Stream the firmware log (`FURI_LOG_*` output) until Ctrl-C. This is how the DFC
emulator's own traces are read on hardware — including the `DfcEmulator` / `DfcSceneEmulate`
lines and, in an instrumented build, the `TMG ...` per-command timing/status lines.
Default level is INFO. Because the DFC `TMG` lines are logged **after** each response is
sent, reading them does not perturb the ISO-DEP frame-waiting-time.

### `loader <cmd>`
- `loader list` — list installed applications.
- `loader open <Application Name>` — launch an app by name. For an external FAP you can
  pass its path, and the DFC app accepts a launch argument (see recipes).
- `loader info` — show loader state (reports whether an app is running; e.g. a running
  DFC app prints `Application "DFC" is running`).
- `loader close` — close the current app.
- `loader signal <signal:number> [arg:hex]` — send a signal to the running app.

---

## Storage

### `storage <cmd> <path> <args>`
Paths must start with `/int` (internal) or `/ext` (SD card).

| Sub-command | Purpose |
| --- | --- |
| `list <path>` | List files and dirs in a directory |
| `tree <path>` | Recursive listing |
| `stat <path>` | Info about a file or dir |
| `info <fs>` | Filesystem info (free space) |
| `read <path>` | Print a text file's size and content |
| `read_chunks <path> <bytes>` | Read a file in blocks of `<bytes>` |
| `write <path>` | Append text typed on the CLI; stops on Ctrl-C |
| `write_chunk <path> <bytes>` | Append `<bytes>` of raw data read from the CLI |
| `copy <src> <dst>` | Copy a file |
| `rename <src> <dst>` | Move/rename |
| `remove <path>` | Delete a file or directory |
| `mkdir <path>` | Create a directory |
| `md5 <path>` | MD5 of a file |
| `timestamp <path>` | Last-modification timestamp |
| `extract <tar> <dst>` | Extract a tar archive |
| `format` | Format the filesystem (**destructive**) |

For reliable **binary** uploads/downloads, prefer the bundled helper over raw
`write`/`read` (see recipes).

---

## Radio & peripherals

### `nfc`
Interactive NFC tool. Invoked bare it starts a **detect/read session** (it does not
print a usage block), so run it only when you intend to scan. Use it to sanity-check a
physical tag; it is not how you drive the DFC emulator (the DFC FAP owns the listener).

### `rfid <cmd>`
125 kHz LF cards.
- `rfid read [normal|indala]` — read in ASK/PSK mode.
- `rfid <write|emulate> <key_type> <key_data>`.
- `rfid raw_read <ask|psk> <filename>` / `rfid raw_emulate <filename>` /
  `rfid raw_analyze <filename>` — raw capture/replay/decode for protocol work.

### `subghz <cmd>`
- `subghz chat <freq Hz> <device 0=CC1101_INT|1=CC1101_EXT>`.
- `subghz tx <3-byte key hex> <freq Hz> <te us> <repeat> <device>`.
- `subghz rx <freq Hz> <device>` / `subghz rx_raw <freq Hz>`.
- `subghz decode_raw <RAW file>` / `subghz tx_from_file <file> <repeat> <device>`.
  **Only transmit on frequencies you are legally allowed to use.**

### `ir <cmd>`
- `ir rx [raw]` — receive.
- `ir tx <protocol> <address hex> <command hex>` — protocols: NEC, NECext, NEC42,
  NEC42ext, Samsung32, RC6, RC5, RC5X, SIRC, SIRC15, SIRC20, Kaseikyo, RCA, Pioneer.
- `ir tx RAW F:<freq> DC:<duty> <sample0> <sample1> ...` (freq 10000–1000000, duty 0–100,
  max 512 samples).
- `ir decode <input_file> [<output_file>]`.
- `ir universal <remote_name> <signal_name>` / `ir universal list <remote_name>`
  (remotes: ac, audio, projector, tv).

### `ikey <cmd>`
iButton / Dallas keys.
- `ikey read`.
- `ikey emulate <key_type> <key_data>`.
- `ikey write Dallas <key_data>`.
  Key types: Dallas (8 bytes), Cyfral (2 bytes), Metakom (4 bytes, parity-checked);
  `key_data` is hex.

### `onewire search`
Search the 1-Wire bus.

### `gpio <cmd>`
- `gpio mode <pin_name> <0|1>` — 0 = input, 1 = output.
- `gpio set <pin_name> <0|1>` — set output value.
- `gpio read <pin_name>` — read value.

### `i2c`
Scan the external I²C bus on `PC0 (SCL) / PC1 (SDA)` at 100 kHz, 7-bit addressing, and
print an address grid. No arguments.

### `led <r|g|b|bl> <0-255>`
Set an LED channel (red/green/blue/backlight) to a brightness 0–255.

### `vibro <0|1>` / `buzzer <freq>`
Haptics / tone output.

### `bt hci_info`
Bluetooth HCI information.

---

## Scripting & security

### `js <script.js>`
Run a JavaScript file through the firmware's JS engine.

### `crypto <cmd>`
Secure-enclave AES-256-CBC operations (keys never leave the enclave):
- `crypto encrypt <key_slot:int> <iv:hex>` — encrypt CLI plaintext, output hex.
- `crypto decrypt <key_slot:int> <iv:hex>` — decrypt hex to plaintext.
- `crypto has_key <key_slot:int>` — check whether a slot holds a key.
- `crypto store_key <key_slot:int> <key_type> <key_size:int> <key_data:hex>` —
  **non-reversible**; read the firmware manual first.

### `input <cmd>`
- `input dump` — dump input (button) events.
- `input send <key> <type>` — synthesize an input event (useful to drive a FAP's UI
  from the host; `key` e.g. `up/down/left/right/ok/back`, `type` e.g. `press/release/short/long`).

### `start_rpc_session`
Switch the CLI into the binary RPC protocol (used by `ufbt`/qFlipper). Not for manual
use; see the RPC gotcha above.

### `!`
Repeat/previous-command helper. `exit` closes the CLI session.

---

## DFC debugging recipes

Concrete workflows this project relies on.

### Launch the DFC emulator and confirm it loaded
```
loader open "/ext/apps/NFC/dfc.fap"
loader info            # -> Application "DFC" is running  == launch OK
```
The DFC FAP also accepts a launch argument used by the test harness to emulate a card
path directly, e.g. `loader open "/ext/apps/NFC/dfc.fap" --emulate /ext/apps_data/dfc/<card>`:
success means the app runs; a load failure makes it exit.

### Capture emulator logs during a reader exchange
```
log
# ... present the emulated card to the reader ...
# DfcSceneEmulate / DfcEmulator lines stream here; Ctrl-C to stop.
```
In an instrumented build (`DFC_DEBUG_TIMING=1`) each processed command prints a line like
`TMG cmd=<hex> rx=<n> proc_us=<µs> st=<native status> ch=.. chlen=..`, logged
after the response is sent (FWT-safe). `proc_us` well under ~77 000 means processing is
not the bottleneck; `st` is the native DESFire status byte (`00` OK, `AF` additional
frame, else an error code).

### Check heap headroom before/after loading a credential
```
free                              # total / free / min-ever-free
free_blocks                       # contiguous-block map
sysctl heap_track all             # attribute allocations, then re-run free
```
Every plugin needs one contiguous block while it is loaded. A text `.dfc` load pulls
in the ~22 KB text import plugin and then the 13 to 20 KB codec plugin; a binary `.dfcb`
needs only the codec. Emulation loads the 57 to 87 KB engine. If a load fails with "out
of memory", `free_blocks` shows whether it is fragmentation or a hard shortfall.

### Inspect / manage credential files on the device
```
storage list /ext/apps_data/dfc          # the DFC app's saved cards
storage stat /ext/apps_data/dfc/<card>
storage md5  /ext/apps_data/dfc/<card>
storage remove /ext/apps_data/dfc/<card>
```

### Transfer a card file (binary-safe)
Raw `storage write` is text-only. Use the firmware helper bundled with the SDK:
```
python <sdk>/scripts/storage.py -p <PORT> send <local.dfcb> /ext/apps_data/dfc/<name>.dfcb
python <sdk>/scripts/storage.py -p <PORT> list /ext/apps_data/dfc
```
With `ufbt`, `<sdk>/scripts/` is under `~/.ufbt/current/scripts/`.
