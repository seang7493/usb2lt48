# CLAUDE.md - working notes for Claude on USB2LT48

Read this first in every session. The project itself is described in
`README.md`; the specifications are in `docs/specs/`, and reviews, findings,
the test plan and firmware notes in `docs/notes/`.

## What the project is

Run the LabTool-48 (LT48) programmer software `LT48WDR.exe` on Windows XP
through current Windows, using a USB2LPT 1.7 adapter (Cypress FX2,
CY7C68013A) and a custom driver board instead of a PC parallel port.

- **Shim DLL** (`shim/`, see its README): loaded into `LT48WDR.exe` by a small loader,
  which patches only the exe's import table. Translates WinDriver kernel
  plug-in calls into USB2LT48 protocol packets sent through the stock
  `USB2LPT.SYS` driver. Also usable as a normal DLL with Windows-identical
  signatures (`U48_CreateFileA` etc.). Architecture: shim spec section 5.
- **Firmware extension** (`firmware/`): 8051 assembly (ASEM-51), loaded at
  run time into the FX2's RAM of the stock firmware USB2LPT2 of
  2011-09-22: code from 2800h, above the stock firmware; in the vector
  area only the version block (0008h), the hooks (002Fh, 0036h) and an
  LJMP at 0026h. Nothing is ever flashed.
- **Driver board** (`driver_board/`): designed and built by the owner.

## Ground rules from the owner (always follow)

- **Nothing proprietary or third-party goes into the repository.** The
  USB2LPT sources, ASEM-51 and the LT48 software live in `third_party/`,
  which is git-ignored. Never commit or copy from it into the repo. Reading
  the USB2LPT sources to learn behaviour is fine.
- **Clean-room principle (non-binding, do not formalise it):** the owner
  holds an analysis of the LT48 firmware; Claude works only from the
  behaviour-level specifications. Don't ask for or work from disassembly.
- **Ask before changing the layout of any structure** (packet formats,
  WinDriver structures, field order) in the specs.
- **Keep the existing IOCTL names** in the driver spec. Jungo/WinDriver
  structure and field names are used where they match Jungo's public
  documentation.
- **Specs state only what is known.** Don't put guesses or unverified
  history in them (e.g. don't claim which Windows version last ran the
  original driver). Mark open values T.B.D. / T.B.C. / FIXME / TENTATIVE.
- **Implementation notes don't belong in the specs.** Measurements and
  driver findings go to `docs/notes/usb2lpt-findings.md`, how-to-write-the-
  firmware notes to `docs/notes/extension-notes.md`, details for one place
  into source comments.
- **Reader-friendly code.** Do NOT copy the style of the USB2LPT sources
  (German, cryptic labels, `makros.i51` shorthand). Use English, named
  constants, meaningful labels, a header on every routine (what, in, out,
  registers changed, cycle counts on critical paths). Plain 8051
  instructions; our own `fx2.inc` with Cypress register names.
- **Windows XP (32-bit) is the minimum target.** Link only functions that
  exist on XP; look up newer ones at run time with a fallback. Use SetupAPI,
  not the Vista `DEVPKEY` Configuration Manager calls. The XP build:
  `tools\build_xp.cmd` (VS Build Tools 2022 with the WinXP component,
  v141 tools, Windows 7.1A SDK, UCRT 10.0.10240; `tools/check_xp.py`
  checks every image; a new import must be confirmed for XP SP3 and added
  to its list).
- **Hardware IDs are compared as whole strings**, never parsed. Device
  instance IDs are opaque. Extra IDs via env var `USB2LT48_ACCEPT_HWID`.
- **Git:** the owner commits and pushes. Use the GitHub noreply e-mail
  address, never a personal one. Remind the owner to commit after
  significant changes. Line endings: LF everywhere (owner, 2026-12-06),
  in the repository and every working tree, set by `.gitattributes`
  (not core.autocrlf); only `.cmd`/`.bat` are CRLF (cmd.exe misses
  labels in LF batch files). ASEM-51, MSVC, rc (also the XP SDK's) all
  read LF. Write new files with LF; `.editorconfig` and
  `.vscode/settings.json` tell editors the same.
- Logic family matters, manufacturer names don't (the board uses 74LVC07A
  open-collector drivers and a 74LVC02A latch).

## Hardware cautions

- **Never write the USB2LPT feature register** (port offset +407h, opcode
  0Fh): every change is burned into the boot EEPROM.
- **IOCTL_VLPT_AbortPipe:** pass only pipe 0 or 1 (no range check in the
  driver; other values can crash Windows), and always give a 4-byte dummy
  output buffer (else error 87). It is the only way to finish a posted read
  whose reply never comes; without it, closing the handle hangs until the
  adapter is unplugged.
- **CTL0..2 (GPIF) and PA0/PA1/PA3 drive the same pins**: never enable both
  at once. Hand over with idle levels set in both places first.
- **PD1 powers the driver board.** Only switch it on after the detection
  checks (PD0 follows nStrobe, PD2 high). Hardware description section 5.
- **The extension lives in RAM only**: unplugging or PC sleep loses it;
  run the loader again. A brief cable bump once left it in RAM (a USB
  reset without power loss), so it can also survive, possibly damaged:
  CHECK_EXTENSION tells.
- The stock firmware discards opcodes >= 21h with no reply unless the
  extension is hooked in, so a read waiting for a reply would never finish.

## Build, load, test (from the repository root, PowerShell or cmd)

```
tools\build_firmware.cmd                      assemble -> build\usb2lt48.hex/.lst (ASEMW), add the CRC
python firmware\test\test_extension.py        8051 emulator tests on the PC
python firmware\test\measure_turnaround.py [HEX] [BUSY_US]   Busy low -> next strobe, per schedule
tools\msvc.cmd x86 cl /nologo /W4 /O2 /D_CRT_SECURE_NO_WARNINGS /I tools\common /Fo:build\ /Fe:build\usb2lt48_load.exe tools\usb2lt48_load\usb2lt48_load.c tools\common\usb2lpt_dev.c tools\common\u48_ext.c
build\usb2lt48_load.exe                       load + verify + self-test (--unload, --test-only, --no-test,
                                              --force-firmware);
                                              the shim loads its own copy, so only for firmware work
tools\msvc.cmd x86 cl /nologo /W4 /O2 /D_CRT_SECURE_NO_WARNINGS /I tools\common /Fo:build\ /Fe:build\usb2lt48_stress.exe tools\usb2lt48_stress\usb2lt48_stress.c tools\common\usb2lpt_dev.c
build\usb2lt48_stress.exe                     loopback stress test (--seconds, --full, --depth, --busy US,
                                              --inject-faults N, --inject-timeouts N,
                                              --inject-drops N; Ctrl+C stops)
tools\msvc.cmd x86 cl /nologo /W4 /O2 /D_CRT_SECURE_NO_WARNINGS /I tools\common /Fo:build\ /Fe:build\usb2lt48_speed.exe tools\usb2lt48_speed\usb2lt48_speed.c tools\common\usb2lpt_dev.c tools\common\u48_ext.c
build\usb2lt48_speed.exe [full|high]           which USB speed; connect again at full or high speed
                                              (in RAM only; then load the extension again)
python firmware\test\test_usb_speed.py        emulator test of its FX2 routine
tools\msvc.cmd x86 cl /nologo /W4 /O2 /D_CRT_SECURE_NO_WARNINGS /I tools\common /Fo:build\ /Fe:build\usb2lt48_send.exe tools\usb2lt48_send\usb2lt48_send.c tools\common\usb2lpt_dev.c
build\usb2lt48_send.exe "31 01 0B 00," "..."    send packets by hand, print the replies (quote the
                                              hex in PowerShell: unquoted 00 becomes 0)
tools\msvc.cmd x86 cl /nologo /W4 /O2 /D_CRT_SECURE_NO_WARNINGS /I tools\common /Fo:build\ /Fe:build\usb2lpt_probe.exe tools\usb2lpt_probe\usb2lpt_probe.c tools\common\usb2lpt_dev.c
build\usb2lpt_probe.exe --list | --no-timing | --overlapped   (also --force-firmware)
tools\build_shim.cmd                          shim DLL, launcher and tests (32-bit)
build\test_shim.exe [N] [SEED]                shim vs. reference model of the old driver (no hardware)
python shim\test\test_capture.py [build\xp]    the pass-through capture in the LT48's and the 48XP's
                                              LtTransfer_t layouts (no hardware)
build\test_guard.exe [hw]                     what the 48XP's software may send to an LT48
                                              (USB2LT48_XP_ON_LT48, shim/README.md; hw: on the LT48)
build\test_adapters.exe                       which adapter the shim uses, simulated adapters (no hardware)
build\test_shim_hw.exe                        the real LT48 through the DLL (ZIF socket empty)
build\lt48_debug.exe ["dac vccp 5.00V" "connect vccp 40" ...]   LT48 hardware debugging: DACs,
                                              routing (break before make), memory; no args = prompt;
                                              no LT48 reset, nothing undone on exit (tools/lt48_debug)
build\test_shim_stress.exe [--seconds N] [--seed S]   LT48 stress test through the DLL, every
                                              byte checked (ZIF socket empty; Ctrl+C stops)
build\usb2lt48_run.exe [--extension HEX] [LT48WDR.exe]   the application with the shim
                                              (--log FILE / USB2LT48_LOG=file logs; USB2LT48_EXTENSION=HEX;
                                              --force-firmware / USB2LT48_FORCE_FIRMWARE=1:
                                              load even on an unrecognised stock firmware;
                                              --capture / USB2LT48_CAPTURE=file.pcapng: capture, shim/README.md;
                                              from a shortcut: tools/usb2lt48_setup/README.md)
python tools\u48_capture_dump.py CAP.pcapng [--usb] [--notes]   a capture as text (or Wireshark
                                              with tools\wireshark\usb2lt48.lua)
build\usb2lt48_run.exe --passthrough --capture real.pcapng   on a PC with the real driver and a
                                              parallel port: nothing taken over, calls recorded
python tools\u48_capture_compare.py A.pcapng B.pcapng [--ignore cba]   transfers lined up by
                                              request, results compared (real driver vs shim)
tools\msvc.cmd x86 cl /nologo /W4 /O2 /D_CRT_SECURE_NO_WARNINGS /I tools\common /Fo:build\ /Fe:build\lt48_extract.exe tools\lt48_extract\lt48_extract.c tools\common\is3_archive.c version.lib
build\lt48_extract.exe --extract SETUP.EXE DIR   the application's files out of its InstallShield 3
                                              installer, not run (--probe, --list, --all, --group;
                                              output stays out of the repo, e.g. third_party\)
tools\build_xp.cmd                            everything for Windows XP into build\xp\, then
                                              tools\check_xp.py checks the images (headers, imports)
tools\build_setup.cmd [--no-shim]              build\usb2lt48_setup.exe: installs the application from
                                              its original installer with the shim, per user
                                              (Start menu, Add/Remove Programs; --quiet for tests)
                                              DLL, launchers and setup carry a version (VERSIONINFO,
                                              log): 1.0.<git commit count> (commit), extension;
                                              tools/make_version.py, BASE_VERSION for releases
py tools\build_release.py [--allow-dirty]      the files of a release into build\release\
                                              (clean tree; notes: docs\release-notes.md)
python firmware\test\test_lt48_timing.py      emulator tests of the LT48 test handlers (soft opcodes 71/72)
build\test_timing.exe controls | check        LT48 pin timing check on the loaded firmware (ZIF socket empty)
build\test_fpga_bus.exe compare | seq [--addr NN] HEX... | addrscan | illegal | pullup DAC EN BYTE | toggle A B C ROUNDS [REPEAT]   the FPGA at F000h
                                              from the LT48's MCU (soft opcodes 73h/74h; --no-reset after the command)
python tools\timing_sweep.py [--delay D] [--label CABLE]   margin test: firmware variants per
                                              cycle count; --set a=N,b=N --rounds R soaks one
python firmware\test\measure_delays.py [HEX]  pin delays of a build in FX2 cycles
tools\msvc.cmd x86 cl /nologo /W4 /O2 /D_CRT_SECURE_NO_WARNINGS /I tools\common /Fo:build\ /Fe:build\usb2lt48_busy_probe.exe tools\usb2lt48_busy_probe\usb2lt48_busy_probe.c tools\common\usb2lpt_dev.c tools\common\u48_ext.c
python tools\busy_probe.py [--from N] [--to N] [--step N] [--samples N] [--label CABLE]
                                              nStrobe released -> Busy high, by the FX2 itself
                                              (SET_BUSY_PROBE builds; ZIF socket empty, shim not running)
python firmware\test\test_busy_probe.py       emulator test of the probe builds
```

Linux (WSL2 Ubuntu, adapter attached with `usbipd attach --wsl --busid
1-3`; Windows loses it until `usbipd detach`): build and run in Ubuntu
with `gcc -Wall -Wextra -O2 -o /tmp/usb2lt48/usb2lpt_fingerprint
tools/linux/usb2lpt_fingerprint.c $(pkg-config --cflags --libs
libusb-1.0)`: hardware ID, firmware fingerprint, speed, extension
(reads only). `tools/linux/usb2lpt_bulk_test.c` (same build line):
stock read opcodes 10h..12h through the bulk pipes, round trips timed,
synchronous and with posted reads at 1..8 in flight (never sends
00h..0Fh). The Linux loader, from the repository root:

```
gcc -Wall -Wextra -O2 -I tools/linux -I tools/common -o /tmp/usb2lt48/usb2lt48_load tools/linux/usb2lt48_load.c tools/linux/usb2lpt_dev_linux.c tools/common/u48_ext.c $(pkg-config --cflags --libs libusb-1.0)
/tmp/usb2lt48/usb2lt48_load [HEX]             as build\usb2lt48_load.exe: load + verify + self-test
                                              (--unload, --test-only, --no-test, --force-firmware)
```

The stress test on Linux (same options except `--index` and
`--accept-hwid`):

```
gcc -Wall -Wextra -O2 -I tools/linux -o /tmp/usb2lt48/usb2lt48_stress tools/usb2lt48_stress/usb2lt48_stress.c tools/linux/usb2lpt_dev_linux.c $(pkg-config --cflags --libs libusb-1.0)
```

The LT48 stress test on Linux runs the shim's core and session directly
over a libusb transport (`tools/linux/u48_usb_linux.c`; no DLL, no
driver interface; loads build/usb2lt48.hex, or `--extension HEX`;
`--server PORT` goes through the LT48 server instead):

```
gcc -Wall -Wextra -O2 -I shim -I tools/linux -I tools/common -I server -o /tmp/usb2lt48/test_shim_stress shim/test/test_shim_stress.c server/u48_client.c shim/u48_session.c shim/u48_core.c tools/linux/u48_usb_linux.c tools/linux/usb2lpt_dev_linux.c tools/common/u48_ext.c tools/common/u48_msgpack.c $(pkg-config --cflags --libs libusb-1.0)
```

The LT48 server and its tests: `server/README.md`.

`u48_ext.c` builds unchanged on both: `u48_ext.h` takes
`tools/linux/usb2lpt_dev_linux.h` (the same calls through libusb)
when not `_WIN32`. The self-test table is shared in
`tools/common/u48_selftest.h`. The packet size: Linux takes the bulk IN
endpoint's wMaxPacketSize from libusb (the host's descriptors); Windows
reads the FX2's USBCS (USB2LPT.SYS gives no descriptors).

Every count sent to the LT48 (Nn, Nl:Nm) is the number of items minus one
(parallel spec, section 8); only returned counts (No) are not. Try a new
command with a length with a data-mode byte after it, so a wrong length
goes to the FPGA, not the command interpreter. A lost or extra byte inside a command makes
the following bytes opcodes.

`tools\msvc.cmd` finds Visual Studio with vswhere and sets up the compiler
environment. ASEM-51 for Windows is in `third_party\asem51\` (use
`ASEMW.EXE`; `ASEM.EXE`/`ASEMX.EXE` are DOS programs). `.vscode\tasks.json`
has build tasks.

Don't run `usb2lpt_probe --overlapped-abort` casually: if recovery fails it
can hang until the adapter is unplugged.

## Where things stand (2026-12-05)

- Specs: round-2 review complete (`docs/notes/spec-review-2.md`, all items
  resolved). Recent decisions: a bit on every USB2LT48 opcode incl.
  configuration; SequenceNumber in configuration packets; BAD_PACKING when
  replies would not fit; 21h-2Fh are one-parameter no-ops;
  ChangeOperatingMode and HighOrderWordForNext allowed any time;
  RECOVERY_RESYNC (bit 3) = full re-init without power-cycling a powered
  board; LOOPBACK (bit 2) for testing without hardware; monitoring of driver
  board and LT48 power while powered (state machine in the main loop).
- Adapter characterised: discovery, timing, OVERLAPPED, decoupled
  OUT-only writes + pool of IN-only 512-byte reads matched by sequence
  number (`docs/notes/usb2lpt-findings.md`).
- **Firmware extension v0.3 loaded and self-tested on the real adapter**:
  USB2LT48_MODE in LOOPBACK only (no pins), config values with defaults,
  "a" bit rule incl. RECOVERY_RESYNC, and data transfers end to end in
  loopback (schedules, nibbles, assertion tests, BAD_PACKING, a full
  512-byte reply). Decided for this: AssertionCheckCounter counts only
  ArrayTest strobes; PacketLength 1 (no OutBytes) is allowed only with
  StrobeCount 0; in loopback only strobed bytes become the last sent byte
  (all in the shim spec, with the largest-InBytes table in 4.7.2).
  Decided: BusyDurationTimeout default 20000 (the app's own default, same
  units); a non-zero HighOrderWordForNext is BAD_PARAMETER for every word
  value (all options except BusyDurationTimeout and ChangeOperatingMode).
  Both are in the shim spec, section 4.4.
- **USB stress test** (`tools/usb2lt48_stress`, test plan 7.1) written and
  clean on the adapter (60 s mixed, full-packet runs at depth 1..8,
  injected faults recovered). Loopback is FX2-bound at ~7.7 us per strobe
  (`docs/notes/usb2lpt-findings.md`). A 3.6 h run (6.15 million
  packets, 2.5 GB) had no faults.
- **Extension v0.4: simulated Busy and BUSY_TIMEOUT** (test plan 7.1's
  "later extension"), self-tested and stress-tested on the adapter.
  Decided: new configuration opcode 36h/3Eh **LoopbackBusyDuration** (WORD,
  microseconds per strobe, FFFFh = never clears, only in loopback, else
  BAD_PARAMETER; shim spec 4.4.1 "Loopback"). Busy waits are timed with
  Timer 0 (free in the stock firmware) in 64 us TH0 steps; new variables in
  internal RAM 60h..7Fh. BUSY_TIMEOUT_SCALE is 4 in the firmware for now
  (still T.B.D. in the spec, to be measured against the old driver).
- **Extension v0.5: the pin mode, end to end with the real LT48**
  (`docs/notes/usb2lpt-findings.md`, "First contact with the LT48"). Takes
  the pins over and hands them back, detects and powers the Driver Board,
  monitors it (main-loop hook at 0036h, which the loader now writes; the
  loader also makes a loaded extension leave the mode before unhooking it),
  byte loop with nCommand per the "cc" options and both nibbles. The LT48
  answered NOP, Set LEDs, Echo, Echo Many (254 strobes, all exact) and its
  version string "LabTool-48 Firmware Version 2.20". Found: **BackMux
  pin 17 high selects bits 3..0** (the parallel spec's sentence matches the
  inverted PC register bit, not the pin). The byte loop is not optimised
  yet: ~20 us per strobe. The emulator now models the pins, the Driver
  Board and an LT48 (`firmware/test/sim_hw.py`) and checks for hazards and
  timing violations.
- **Shim DLL written** (`shim/README.md`): core (TT to operations and
  back), session (packing, 3 packets in flight, the opcode "a" bit, settings cache), USB
  transport, driver interface (`u48_driver_if.c`) with the `U48_` exports, import-table hooks
  and launcher. `test_shim` compares it with a reference model of the old
  driver written from the driver spec's phase table and pseudo-code (all
  TTs, hangs, resumes, sequences on one session): 270,000 transfers, all
  equal. (The one known difference, CheckBitsActual after a 2D timeout,
  is gone since extension v0.26, below.)
  `test_shim_hw` passes on the real LT48 (version string, echo, 500-strobe
  Echo Many in 9.6 ms, a real timeout with code 6 and its resume).
  Decisions for shim spec 5.8 (T.B.D. there) are listed in the README.
- **The application runs through the shim** (DataMan-48, the owner's
  copy; the LabTool-48 installer is `wadv467.exe`, AEC/OEM 4.67, found
  2026-12-07, first run on Linux, below): it finds the programmer
  and shows the LT48 firmware ID, every transfer succeeds. Needed: a
  non-zero hCard from IOCTL_55 (card lock), WD_CARD_REGISTER layout
  (driver spec 3.3), and closing the session in DLL_PROCESS_DETACH
  (DataMan-48 exits without KP_CLOSE; pending reads would keep the
  process from ending). Stale FX2 replies are drained on open.
  DataMan-48 also read an EEPROM (488 transfers, one code-2 retry).
- **Extension v0.6**: with StrobeCount 0, FinalTest/FinalRead test or
  read the "over" byte (the over byte is also the last one); FinalSkip and
  FinalWait still only wait. Shim spec 4.5 and 4.7.2. The shim reads the
  over byte with FinalRead and needs v0.6.
- **Extension v0.7: the critical path** (Busy low to the next strobe).
  One tight loop per "mid" action on the pins (`strobes_on_pins`); all
  per-strobe work moved after the release, into the T_rise + T_send
  window. Emulator at 4.5 us busy: 7.2 / 9.2 / 11.8 us per strobe for
  wait / read / test-every-byte (v0.6: 14.6 / 20.7 / 22.5). Real LT48:
  Echo Many 500 strobes 5.1 ms (was 9.5). `firmware/test/
  measure_turnaround.py` measures it. The pin delays (strobe low, T_back,
  T_mux) are ~2x the LT48 minimum until measured on a scope.
- **LT48 stress test** (`test_shim_stress`): 4 hours, 1.1 billion strobes
  through the DLL, every byte checked, no failures; all 1 million planted
  failing vectors reported exactly. LT48 interpreter facts (Busy
  clears on fetch; a strobe is a read or a write; T_sreset 240 ms) are in
  the parallel interface spec (5.1, 7) and `docs/notes/usb2lpt-
  findings.md`. Test padding is D0h, as the vendor's (spec 5.1). As FPGA
  data no byte is harmless: 00h pulls socket pin 1 low, and D0h socket
  pin 37 (pin numbers 48..63 act as 32..47), so keep the ZIF socket
  empty. A byte with nCommand
  high goes to the FPGA: read the parallel spec's command reference and
  FPGA sections before probing the LT48. The loader drains stale FX2
  replies (`usb2lpt_drain`).
- **Timing sweep** (`tools/timing_sweep.py`, LT48 soft opcodes 71/72):
  direct cable, every pin delay passes at 0 extra cycles. 10 m cable: the
  send window (SEND_EXTRA_CYCLES) fails at 0..2, passes from 3; with 4 the
  other delays pass at 0. Shipped values unchanged until the scope
  measurements and other cables (`docs/notes/usb2lpt-findings.md`).
- **Extension v0.8: CHECK_EXTENSION** (ChangeOperatingMode bit 4,
  EXTENSION_CORRUPT 09h): CRC-16 over the extension's fixed bytes, stored
  by `tools/add_crc.py` in the build; 21 ms. The loader tests it with a
  flipped bit, the shim sets it on every mode entry and needs v0.8.
  `docs/notes/extension-notes.md`.
- **The shim manages the extension** (bundled in the DLL from
  build\usb2lt48.hex, or USB2LT48_EXTENSION / `usb2lt48_run --extension`;
  loaded unless the same one is there, reloaded after EXTENSION_CORRUPT)
  and **reconnects after a disconnect** (Retry / Ignore box,
  `shim/README.md`). Loading code shared with the loader:
  `tools/common/u48_ext.c`.

- **Scope captures** (test plan 7.3, OWON VDS6104A by script): power,
  detection, A1/A2/B1/B2 at 0 m and the 10 m cable
  (`docs/notes/usb2lpt-findings.md`). All pin delays are well above the
  LT48's needs at 0 m. On 10 m a falling data line pulled the slowly
  rising nStrobe down by up to 2.4 V. **Extension v0.9** puts each byte
  out while nStrobe is held low (same delays, same turnaround): no dips
  left, 60 s stress clean at 10 m. **v0.10** gives data bits going high
  a head start (released right after the previous strobe, old OR new);
  only falling bits wait for the strobe. Clean at 0 m. Probe ground: the
  FX2 USB connector's shell, never the cable backshell. Cable length:
  `docs/notes/cable-length.md`: decided, at most 2 m of parallel cable
  (hardware description 5.2); 1.8 m passes with every delay at its
  shortest (proven only on 2026-12-01, see below). Distance through USB. **v0.11** trims T_back and BackMux
  to 1.5..2x the spec (read loops about 9% faster); strobe low and the
  first Busy sample still at the old values.
- **A3 (nCommand vs nStrobe, probes held by hand)**: on v0.11 the
  setup for nCommand going high was only 148..172 ns (T_setup 100 ns).
  **v0.12** gives nCommand going high a head start after the previous
  strobe (it only ever rises within an operation; the latch holds it
  until Busy falls): setup 1.11..1.40 us, strobe-low path 4 cycles
  shorter, first Busy sample 3 cycles later (~3% per strobe until strobe
  low is trimmed). Findings, "Extension v0.12". **v0.13** trims strobe
  low to 8 cycles (0.67 us at the FX2; 0.88 us at 1.5 V at the board end
  of the 1.8 m cable, T_strobe 500 ns). All pin delays are now trimmed;
  the first Busy sample has no padding left. **v0.14**: the loops' error
  exits are ajmp, so the sweep's long delays assemble. Cables with v0.13:
  0.3 m, 1.2 m, 2.1 m, 3 m pass the 10 min stress each with the shipped
  delays (their timing sweeps did not run the variants: see the
  2026-12-01 bullet); **10 m does not work** (release-candidate build:
  fails in the first round; longer delays not tried for real;
  findings, "10 m cable: does not work"). The limit lies between 3 m
  and 10 m.
- **12-hour stress run on v0.14** over 1.8 m (2026-11-28/29): 3.45
  billion strobes through the DLL, every byte checked, no failures; all
  3.1 million planted failing vectors reported exactly.
- **Extension v0.15: the vector area kept free** (owner, 2026-11-29).
  Code from 2800h (stock ends 1DE4h; must stay below 3000h for
  ACALL/AJMP, the assembler checks); opcode hook 002Fh = AJMP to an LJMP
  at 0026h, main-loop hook 0036h = LJMP; CRC covers all of them. Any
  unknown stock firmware can be forced: `--force-firmware` (loader,
  usb2lt48_run) or USB2LT48_FORCE_FIRMWARE=1 (shim spec section 2).
  Emulator tests, self-test, test_shim_hw, timing check and a 120 s
  stress run pass on the adapter; the force path is not tried on a
  foreign firmware.
- **Stock firmware checked against the boot EEPROM** (shim spec section
  2, step 6): the shim (every connect, and after EXTENSION_CORRUPT) and
  the loader read the C2 image (IOCTL_VLPT_EepromRead, read only; ~140
  ms) and compare RAM, skipping the hooks and the bytes the stock
  firmware rewrites itself (PatchW/PatchR LCALL targets, rev-2 LED
  operands). A difference in the known build stops with "unplug and
  replug". Unmasked, the adapter differed in exactly the expected bytes;
  the loader's self-test shows a changed byte is found. The
  EXTENSION_CORRUPT path is not exercised on hardware.
- **Extension v0.16: LT48_RESET** (ChangeOperatingMode bit 5, needs bits 0
  and 1; new ReturnCode 0Ah LT48_RESET_FAILED; shim spec 4.4.1): 4 nReset
  pulses, 66 ms wait, NOP, Busy must last 150..450 ms (TENTATIVE), up to 3
  attempts; result in XRAM 3F00h (v0.19 adds a soft reset, below). Measured: a strobe within 33..41 ms of
  the pulses is lost, Busy clears ~326 ms after them, DONE (FPGA load) low
  87..117 ms; 330 resets all confirmed at the first attempt, resets during
  the bootstrap harmless (findings, "Hard reset of the LT48"). One hang
  (stuck in the bootstrap), most likely the DONE probe (owner): watch for
  it in future runs. The code now has
  a second 2 KB page (3000h, the reset; LCALL/LJMP between the pages).
- **Reset circuit on the scope** (owner's probes inside the LT48;
  findings, "The reset circuit on the scope"): the falling edge of nReset
  starts the reset; the transistor resetting the capacitor turns on after
  5.4 us and off by itself ~79 us after the edge, even with nReset still
  low; the capacitor's Schmitt trigger is low for 47 ms. Pulse count and
  length do not matter. **Extension v0.17** sends one pulse per attempt
  (30 resets confirmed at the first attempt, Busy ~289 ms).
- **Reset capacitor on the scope** (findings, "The reset capacitor's
  level"): it peaks at 3.37 V when the transistor turns off, below the
  80C51 RST VIH1 of 0.7 Vcc (~3.5 V; T.B.C. for the IS80C32): the MCU
  resets here only because its real threshold is lower. Edges after the
  turn-off add nothing. Failure would be per unit, not per attempt; a hung
  MCU keeps Busy high after the NOP (450 ms limit, 1.55 s for 3 attempts).
  Design kept (owner): one 10 us pulse, 66 ms, 450 ms, 3 attempts.
- **Driver Board power and the LT48 inputs** (findings, "No glitches on
  nReset or nStrobe"): entering and leaving the mode (board on and off)
  never dipped nReset or nStrobe below 4.0 V (hardware trigger, 10 cycles
  each) and started no LT48 reset.
- **Extension v0.18: power-good hold** (shim spec 4.4.1, "LT48
  unpowered"): after the monitor sees PD2 high again, the LT48 counts as
  unpowered (LT48_UNPOWERED) until PD2 has been high for 500 ms
  (TENTATIVE; 521 checks): strobes in its first ~40 ms would be lost
  silently, then it boots. On the LT48 (findings, "LT48 power-on and the
  power-good hold"): first NOP 545 ms after power-on, taken at once;
  power-on boot = nReset boot (DONE +137 ms).
- **Shim idle watcher thread** (`shim/README.md`, "When the adapter
  disappears"): twice a second while no IOCTL runs (TryEnterCriticalSection)
  it notices an unplug (posted reads fail) and closes the adapter quietly,
  and connects it again as soon as it is back; the transport's `prepare`
  then makes the next transfer enter the mode again. No box when nothing
  was in flight (owner); a transfer that finds it still gone asks Retry /
  Ignore without "failed", and runs if it comes back. Tried on the
  adapter.
- **The shim resets the LT48** (shim spec 5.7): with LT48_RESET when the
  first session of the process opens (KP_OPEN about 0.6 s; a reopen in
  the same process does not reset, ~0.3 s), and when the application asserts
  nReset through the control register (IOCTL_02 WP_BYTE to base + 2, bit
  1 from 0 to 1: the pin's falling edge, as on the LT48; the application
  is not known to do this).
  `test_shim_hw` checks both.

- **Reset blackout and v0.19** (2026-11-30; findings, "The reset blackout
  and component tolerance"): strobes are lost until the CPLD's Schmitt
  trigger on the reset capacitor is back at rest, an RC time that differs
  per unit. The 66 ms wait stays: a lost first NOP is confirmed at the
  second attempt (a pulse during a reset does not restart it) for
  blackouts up to ~133 ms; 100 ms was tried and breaks that. The MCU
  (ISSI RST: high >= 0.7 Vcc, low <= 0.2 Vcc) and the CPLD may leave reset
  in either order, so the bootstrap's first peripheral writes may be lost:
  **extension v0.19** follows every confirmed hard reset with a soft reset
  (LABTOOL_OP_50, AA, 55) and a NOP whose Busy must last 150..450 ms (shim
  spec 4.4.1 step 5; diagnostics word at 3F08h). 230 resets on the LT48,
  all confirmed at the first attempt, soft Busy 239.0 ms; a reset takes
  ~0.57 s (KP_OPEN 848 ms). The shim allows 3 s more for that reply.

- **Extension v0.20: the adapter's LEDs in the pin mode** (2026-11-30,
  owner): the stock firmware only writes PA4/PA5 levels and drives an LED
  that is off high. Entering the pin mode now points its seven LED bit
  instructions at shadow bits (internal RAM 2Fh.0/.1, unused by the stock
  firmware), holds PA4/PA5 at 0 and sets their output enables from the
  shadow bits in the main-loop hook: the LEDs work, open drain, never
  high. Only if all seven are exactly the known build's
  (`usb2lpt_stock.inc`); restored on leaving. Shim spec 4.4.1 step 4;
  `docs/notes/extension-notes.md`. Code in the second page (the first is
  full). Found on the scope (owner's probes on both LEDs): **on the FX2 a
  read-modify-write of IOx (setb/clr/anl/orl/mov bit) writes the PIN level
  of inputs into their latches**, so an input's latch cannot hold a level;
  set the latch bit right before enabling the output. The emulator models
  this now. Findings, "The adapter's LEDs in the pin mode".

- **Extension v0.21: the ArrayTest loop** (2026-12-01): scope pictures of
  Echo Many and FPGA bytes (`docs/images/scope-echo-*.svg`, findings
  "Echo Many on the scope"). With a test on every FPGA byte the work
  after the release ran past Busy (4.8 us): the count is now one `inc` of
  `test_count` (counter - period) per strobe, given back to check_counter
  on every exit, and each nibble is tested as read against a mask
  (`test_loop_setup`, second page). Emulator 11.08 -> 9.67 us per tested
  byte; through the DLL 13.55 -> 11.30 us. New emulator checks pass on
  v0.20 too. Self-test, test_shim_hw, timing check, 120 s stress pass.
  The emulator now has `rr A`.

- **Timing sweep fixed, setup and hold at 1.8 m** (2026-12-01, test plan
  7.4): from 2026-11-27 12:06 the DLL put its bundled extension back over
  every sweep variant, so sweeps since then tested only the shipped build
  (corrections in the findings and `cable-length.md`). `timing_sweep.py`
  now passes the variant via USB2LT48_EXTENSION, and `test_timing` opens
  without the LT48 reset (its phases build on each other). New test-only
  variants `setup`, `late`, `hold` (shipped build unchanged). At 1.8 m:
  every delay at its shortest passes (300,000 strobes); the LT48 takes
  the byte 500..583 ns after the FX2 releases nStrobe: data may change up
  to the release, must hold 7 cycles (583 ns). Scope captures and the
  scope's sample interval: findings, "Timing characterisation at 1.8 m".
  **0 m** (same day): the LT48 takes the byte 167..250 ns after the
  release; rising edges about 0.45 us (1.05 us at 1.8 m, about +0.3 us per
  metre); 2-cycle strobe and every shortest delay pass at both lengths.
  Margin rule (owner): 150 % of the measured average, rounded up to FX2
  cycles; the spec's limits and `extension-notes.md` ("Pin timing in FX2
  cycles") use it. **Extension v0.22**: LT48_RESET waits 74 ms (T_blackout
  71 ms with the margin; was 66 ms); 30 resets confirmed at the first try.
  **Extension v0.23**: new byte loops (owner's design): nCommand fixed
  after the first strobe, a loop per kind of read (send, low, high, both,
  test), bits 3..0 with the Busy sample, inline fetch/store, pin timing
  from the 150 % table; emulator LT48 model checks those limits. Command
  bytes up to ~50 % faster (emulator), stress echo38 6.05 us per strobe
  (was 10.99); FPGA bytes on the pins 7.25 -> 6.50 us per strobe (scope,
  as the emulator), through the DLL 9.69 -> 8.65; about 0.5 ms with no
  strobes between two calls (USB and the PC side). **v0.24**: ArrayTest
  with period 1 without counting (`loop_every`), "due" in C otherwise, a
  shorter test: test every byte 6.43 -> 5.44 us at Busy 2 us (emulator).
  **v0.25**: less work between operations (Driver Board check 3.2 us by
  the 150 % rule, no over-wait when Busy is low, inline reply header):
  69.6 -> 56.1 us per boundary (emulator); through the DLL a short call is
  ~260 us of USB round trip, so it hardly shows. **Overnight on v0.25**
  (2026-12-01/02, 8 h, 1.8 m): 3.33 billion strobes through the DLL, every
  byte checked, no failures, 3,026,076 planted failures reported exactly;
  448 million FPGA strobes clean.
  Test plan 7.4 done at both lengths (findings, "Timing characterisation
  at 0 m, and per metre of cable"); 7.5 is the before/after performance.

- **XP build** (2026-11-30): VS Build Tools 2022 side by side with 2026
  (VS 2026 has no WinXP component). `tools/msvc_xp.cmd`: v141 (14.16),
  the 7.1A SDK first, the UCRT of SDK 10.0.10240 (newer static UCRTs import
  FlsAlloc and InitializeCriticalSectionEx), `_WIN32_WINNT` 0x0501,
  `/SUBSYSTEM:...,5.01`, the command line passed whole (`%*`: a comma
  splits batch arguments). `build_shim.cmd` / `build_setup.cmd` take
  `--xp`. `tools/check_xp.py`: OS/subsystem version <= 5.01, and every
  import in a reviewed XP SP3 list (the 7.1A headers declare some Vista
  functions even for XP, so they cannot decide). 16 images pass; minimum
  XP SP3 (DecodePointer is SP2). The XP build passes test_shim, the loader
  self-test, test_shim_hw and a 60 s stress run on Windows 10.

- **Installer helper** (`tools/lt48_extract`, 2026-11-29): takes the
  application's files out of its InstallShield 3 installer without running
  it (DCL explode written from the public format). The DataMan-48
  installer's Group1 extracted; DatamanWDR.exe starts from it (owner).
  **usb2lt48_setup** (owner's design, 2026-11-29): file-open dialog for
  the original installer, per-user install into %LOCALAPPDATA%\Programs\
  USB2LT48\<Name> with usb2lt48.dll and the windowed launcher named
  after the application (which, without arguments, starts the known exe
  beside it), Start menu shortcut, Add/Remove Programs entry, uninstall
  from a manifest. Quiet install/uninstall tried with a synthetic
  installer; the owner installed DataMan-48 with it and starts it from the
  Start menu (AVG held the launcher's first start while it checked it).
  Not tried on XP. Setup first checks the USB2LPT driver
  (`usb2lpt_driver_state`: service key, present devices by hardware ID,
  device interface) and warns if it is missing or no adapter is ready.

- **Capture files** (2026-12-02, for reports from later LabTool-48
  models): `USB2LT48_CAPTURE=file` writes pcapng (`shim/u48_capture.c`,
  format in `u48_capture.h`): driver interface records on LINKTYPE_USER0
  (opens, IOCTLs with buffers, TTs with LtTransfer_t and buffer bytes
  before/after over the TT's extent from the core, `u48_buffer_extent`,
  checked against the reference model in test_shim; log lines) and the USB
  packets in the USBPcap layout. Pointers are followed only if not NULL and
  VirtualQuery shows readable memory without PAGE_GUARD (owner). Other
  `\\.\` device names pass to Windows as before but are recorded (log and
  capture). Readers: `tools/u48_capture_dump.py`; Wireshark Lua dissector
  `tools/wireshark/usb2lt48.lua`, tried with Wireshark 4.6.10 (installed
  2026-12-02, file-only, no Npcap; `C:\Program Files\Wireshark\tshark.exe`). Tried: test_shim_hw with capture, a test of the other paths
  (other device, unknown IOCTL, undefined TT, NULL / unset / guard-page
  pointers); XP build passes (GetVersionExA, VirtualQuery added to the
  reviewed list). **Pass-through** (owner, for compatibility checks):
  `usb2lt48_run --passthrough` / USB2LT48_PASSTHROUGH=1 sends \\.\WINDRVR to
  the real driver and records its calls the same way (KP_CALL decoded as
  TTs); `tools/u48_capture_compare.py` lines up two captures' transfers by
  request and compares the results. Tried with \\.\NUL standing in for the
  driver and two shim captures; not yet on a PC with the real driver.
- **Rail DACs** (2026-12-02): the four DACs at the regulator test points,
  findings "The four rail DACs at the regulator test points". VHH1A feeds
  the even socket pins, VHH1B the odd ones (2026-12-04; the spec's section 8
  had DAC numbers 1 and 2 and the pin lists swapped).
- **Extension v0.26: the ArrayTest reply byte** (2026-12-02, owner): every
  executed ArrayTest reply carries exactly one InByte, the byte of its last
  test as received (ignored bits included), or 00h if it made none; none
  when rejected before starting. The shim works out from the strobes
  whether a test was made (`tested_in_op`; CheckBitsIgnore FFh allowed),
  drops its trailing FinalRead, and now matches the old driver's
  CheckBitsActual after timeouts too (test_shim checks it always; shim and
  stress tool need 0.26). Cost: test every byte at Busy 2 us 5.44 -> 5.69
  us per strobe (emulator); shim spec 4.2, `extension-notes.md`.
  **Overnight on v0.26** (2026-12-02/03, 8 h, 1.8 m): 3.83 billion strobes
  through the DLL, every byte checked, no failures; 3,478,845 planted
  failing vectors reported exactly.
- **Extension v0.27** (2026-12-03, owner): **SequenceNumbers are checked**
  in USB2LT48_MODE (shim spec 4.3): +1 for each USB2LT48 packet, from 0
  again after every error; a gap (a USB packet lost on its way to the FX2)
  gives SEQUENCE_ERROR (0Bh) and the usual abort; RECOVERY_RESYNC accepts
  any number and starts from it. Only a ChangeOperatingMode outside the
  mode, or with RECOVERY_RESYNC, may have any number: keep this in mind
  when sending packets by hand. The ArrayTest count is one djnz count
  (`strobes_left`) on every path (`extension-notes.md`). Shim and stress
  tool need 0.27; `usb2lt48_stress --inject-drops N` tries lost packets.
  Self-test, test_shim_hw, timing check and 5 min of LT48 stress pass.

- **One program per adapter** (2026-12-04, owner): USB2LPT.SYS ignores the
  share mode, so the DLL and the tools claim an adapter with a named semaphore
  per instance ID, held by the process until it ends (`usb2lpt_claim`).
  The card lock IOCTL is left alone: how the real one works is not known.
  The DLL stays with its adapter, remembers it per program (HKCU), takes
  the next free one if it is in use, and passes over adapters without a
  Driver Board (shim spec section 2). Not tried: two real adapters.
- **USB full speed works** (2026-12-04): `usb2lt48_speed full` makes the
  FX2 connect again at 12 Mbit/s (64-byte packets) without a USB 1.1 hub;
  self-test, loopback stress, `test_shim_hw` and 10 min of LT48 stress pass
  (findings, "Full speed on the real adapter"). Reads are one USB packet
  long.

- **The FPGA over the LT48's own bus** (2026-12-05, first device-engine
  experiment; findings, same title; parallel spec section 6 updated).
  - Test soft opcodes 73h (sequence) and 74h (toggle):
    `firmware/lt48_test/lt48_fpga_bus.a51`, and `build\test_fpga_bus.exe
    compare | seq [--addr NN] | addrscan | illegal | pullup | toggle`,
    which takes `--no-reset` after the command. An OP_73 byte takes 5 us
    (10 machine cycles), the reply read 1 us after the write. All 64
    addresses F000h..F03Fh act the same: the default image ignores
    A5..A0.
  - With the default logic-map, P2 bytes the MCU writes to F000h give the
    same replies as FPGA bytes from the port.
  - Over the bus a change takes effect at the write itself, low as well
    as high.
  - Scope on socket pin 1: one write every 1.5 us; 11 machine cycles take
    5.50 us (24 MHz, 12 clocks per cycle).
  - **State 0** drives the pin low. **State 1** puts it at the pull-up
    DAC level (OP_0F: about 1.06 V + 0.32 V per step, up to about
    5.25 V), whatever the enable.
  - **States 2 and 3** are the same: an input weakly biased by the
    pull-up enable (OP_11: 0 pulls down, 1.1 us from high to 2.5 V; F
    pulls up to the DAC level). `test_fpga_bus pullup DAC EN BYTE`.
    An undriven input's edge, 10..90 %: up 4.0 us at Vp F and 1.3 us at
    Vp 8 (enable on), down 4.2 us (enable off). Wait about 5 us before
    reading a pin nothing drives.
  - **Pin numbers 48..63 act as 32..47** (`illegal`): bit 4 is ignored
    when bit 5 is set. So the padding byte D0h, as FPGA data, pulls
    socket pin 37 low (spec 5.1 and 6).
  - **No compare in the default image.** Only reply bit 0 carries
    information, and in states 2 and 3 it is the pin's level. Bits 1..7
    are not driven: the 1s are the bus's idle level (owner). States 0
    and 1 reply the state written.
  - Socket pins bridged by the owner (the protection networks make that
    safe):
    - A state 0 pin and a state 1 pin together sit at about 2.5 V.
    - The reply threshold is below about 2.4 V. The spec's old figure,
      3.6..5.2 V, came from a pin that was already falling.
  - So assertion testing needs either a compare in 8051 code or a
    different FPGA image.
  - Scope lessons: a single-sweep shot counts only with status STOP; a
    shot with status READY is the previous waveform. The record is 500
    samples per division (4 ns at 2 us/div, 20 ns at 10 us/div). For a
    timed edge, trigger CH2 on another socket pin written a known number
    of OP_73 bytes earlier.

- **Linux through WSL2** (2026-12-05): Ubuntu 26.04 with WSLg, Wine 10.0
  (32-bit too; `test_shim.exe` passes under it), usbipd-win 5.3.0 (uses
  VirtualBox's VBoxUSB drivers), udev rule for the adapter (group
  plugdev). The USB requests behind each IOCTL are worked out (findings,
  "On the wire"); `tools/linux/usb2lpt_fingerprint.c` reads the
  fingerprint through libusb. The extension stays loaded across
  attach/detach (no power loss). `usb2lpt_bulk_test.c`: the first bulk
  packets through libusb, correct; a synchronous round trip over usbip is
  ~650 us median (Windows ~100 us), two usbip round trips per packet.
  Posted reads (async, 1..8 in flight): one read 403 us; full packets
  FX2-bound from 4 in flight (357 us, Windows 351), small ones stay
  usbip-bound (187 us at 8, Windows 28). Findings, "Posted reads".
  The extension's self-test passes through libusb (33 packets, timed
  ones too). **The extension loads from Linux** (`tools/linux/
  usb2lt48_load.c`, the same `u48_ext.c`): EEPROM check, leave, load,
  read back, self-test, damage test, unload and reload all pass, also
  into a freshly powered adapter (replugged, attached to Linux before
  Windows ran anything: RAM random, load 22 ms). **The loopback stress
  test runs on Linux** (`tools/usb2lt48_stress` builds on both; only
  its I/O is per system): 10 min mixed, 174,942 packets, no faults, at
  Windows' throughput (67/51 KB/s, FX2-bound); injected faults
  recovered; full packets at depth 8 83 KB/s each way. XP build still
  passes. **The LT48 stress test runs on Linux**: the shim's core and
  session over a libusb transport (`tools/linux/u48_usb_linux.c`, no
  reconnection then), `test_shim_stress` built natively; 10 min, 41.3
  million strobes, no failures, 37,423 planted failing vectors reported
  exactly; per strobe echo38 10.6 / vectors 13.1 us (Windows 6.05 /
  7.57): every call pays the usbip round trip. `u32` is 32 bits off
  Windows. **DataMan-48 runs under Wine** through its launcher (needs
  `winetricks -q mfc42`): hooks in, whole start-up against the shim, which
  finds no adapter (Retry / Ignore), then Demo Mode; the adapter needs
  the LT48 server on Linux. The launcher now reports a program whose DLLs fail to
  load (status, e.g. C0000135h). From PowerShell, `wsl -- ...` eats
  backslashes (use `Z:/...`), and `/tmp` is a tmpfs emptied when WSL
  stops the distribution (findings, "The application under Wine").
- **Linux LT48 server `lt48d`, first cut** (2026-12-06, `server/README.md`):
  LT48 Server RPC Protocol draft 0.4 (owner: a transfer's result carries only
  the fields it wrote, marked by the core in `U48Transfer.written` and
  checked by `test_shim`; ReturnData as its byte; no output-only fields in
  requests), MessagePack-RPC on 127.0.0.1:14848
  (name: owner's, 2026-12-08; first `u48usbd`, "the helper", then
  `u48burnerd`, "the burner", now the word for the programmer; port
  14848 since 2026-12-08, owner: was 48480, inside Linux's range for
  outgoing ports (32768..60999); 14848 is below every system's range and
  unassigned at IANA), our own codec
  (`tools/common/u48_msgpack.c`), one client and one thread (forks
  per connection since 0.2, below; unplugs: below). `test_shim_stress --server 48480` (then the port): 10 min,
  38.4 million strobes, no failures (60 s again on 0.4);
  `test_server_protocol` 30 checks pass.
- **The shim's remote back end** (2026-12-06, `shim/README.md`, "Two
  back ends"): the DLL reaches an LT48 server through `server/u48_client.c`
  (Winsock, XP imports reviewed: ws2_32 by ordinal). `USB2LT48_SERVER`
  = HOST[:PORT] or `local` (launcher `--server`); unset: the LT48 server at
  127.0.0.1:14848 under Wine, USB otherwise. `test_shim_hw` and 60 s of
  LT48 stress pass through the LT48 server from Windows and under Wine
  (echo38 ~14.5 us per strobe); 10 min under Wine: 31.2 million strobes,
  no failures; local USB unchanged. Run the LT48 server
  without `-v` when timing (findings). **DataMan-48 runs under Wine
  through the LT48 server** with the real LT48 (owner: "worked beautifully";
  443 transfers, as on Windows).
- **The LT48 server reconnects an unplugged adapter** (2026-12-06,
  `server/README.md`): the Linux transport closes a lost adapter and
  opens it again at the same instance ID (firmware check, extension
  reloaded if gone, `prepare` re-enters the mode); the LT48 server answers
  NO_ADAPTER while it is missing, `adapter_lost` in the transfer result,
  watches it while idle (poll, 10 times a second; opened again only after
  0.5 s listed without a gap, not under the lost device's USB address
  until that is forgotten: nothing listed there, or 2 s) and sends `adapter_gone` /
  `adapter_back`. The shim asks Retry / Ignore on both, Retry pressing
  itself via `status` from the box's watcher thread. Tried with `usbipd
  detach`/`attach` (stress and idle) and real unplugs under Wine
  (owner); the first real try found Retry never pressing itself (the
  LT48 server's adapter check starved by the box's `status` polls), fixed.
  A bump that is not an unplug (a read error, adapter still there) left
  the IN pipe halted and hung the LT48 server (FX2 replies piled up, 120 s
  write timeouts): the transport now clears the halt (findings). The
  stock firmware's I2C loops wait without a time limit, so the LT48 server
  reads the boot EEPROM once per adapter place and keeps the image
  (read again only if the RAM differs from it); Windows not yet.
  WSL drops the USB/IP attachment when it stops its VM after an idle
  minute: `usbipd attach --wsl --busid 1-3` again.
- **Extension v0.28: recovery from a halted pipe on Windows** (2026-12-06,
  owner's design): a failed bulk transfer halts Windows' end of the pipe
  and USB2LPT.SYS cannot reset it (an injected EP6 STALL hung the shim:
  120 s per send). The FX2's main loop keeps running then (it serves
  control requests itself, and takes no EP2 packet while EP6 is full), so
  the main-loop hook now watches DISCON: the shim sets it by an A3h write
  (only with its own extension 0.28+ hooked in, on the known stock
  build), the hook waits 100 ms (TENTATIVE; holds the main loop, or the
  stock firmware would sleep on the suspend request), resets the stock USB
  state and reconnects; Windows builds new pipes and the shim goes on as
  after a bump (shim spec 4.4.1 "Reconnecting", 5.8). Injected stall
  during LT48 stress: back in 0.78 s, one failed transfer. A pipe halted
  before a process opens the adapter still hangs the extension load.
  Replies and requests waiting in EP6/EP2 survive the reconnect and come
  out complete and in order (experiment, findings), so **a transfer
  carries on after a dropout** when the extension is still loaded
  (2026-12-06, owner; shim spec 5.8 "Dropouts"): the replies in flight
  are read as usual, only the packet whose send failed is in doubt (sent
  again if no reply and EP2CS empty), a duplicate reply is dropped, no
  box. The DLL searches 2 s, the LT48 server waits up to 3 s (`--resume-wait`).
  Local soak: 30 of 30 carried on, no stress failures (91 before).
  Through the LT48 server under WSL: 29 of 29 carried on cleanly by the
  protocol, but 10 stress failures with the LT48 a byte out of step;
  found: a phantom strobe from the stock USB suspend (v0.29, below).
  **A handle held across a reconnect leaves USB2LPT.SYS's interface
  disabled until an unplug** (the device still "OK" in Windows): close a
  gone adapter's handle at once. The shim's "recovered" box now has its
  own thread (it held the handle while waiting for OK). Soak test, 10
  min, DISCON every 5..15 s during LT48 stress: 51 of 51 recovered
  quietly, ~0.8 s each (findings).
- **Extension v0.29: the Driver Board off during USB suspend**
  (2026-12-06/07, owner's choice; findings, "The phantom strobe of a USB
  suspend"; shim spec 4.4.1 "USB suspend"). The stock `HandleUsbSleep`
  makes every port pin an input while it sleeps; the floating lines gave
  the LT48 one strobe the FX2 never made (a byte out of step). The
  owner's explanation: **PA7 low switches a transistor that pulls every
  FX2 connector pin but PD0..PD2 to 5 V through 4.7K** (hardware
  description, section 4, footnote 5; PA6 bridged to PA7 after rev 2);
  the stock Feature byte 05h has it on. Now in the pin mode: the pull-up
  transistor is off (PA6/PA7 inputs, latches restored on leaving: a RMW
  of IOA copies pin levels), and `suspend_watch` in the main-loop hook
  switches a powered board off on USBIRQ.SUSP or a 2.5 ms SOF gap
  (TENTATIVE), on again with detection at the first SOF or data
  operation, checked again after the power-up. **The gap needs
  USBCS.NOSYNSOF**: with it clear the FX2 makes up missing SOFs and the
  frame number never stops (1 handover in 3..6 still slipped through on
  SUSP alone); set in the pin mode, cleared on leaving. Scope (two
  clipped probes, trigger on a strobe nobody sent): 8 of 8 handovers
  clean after the fix. Trace build: `/DEFINE:SET_SUSPEND_TRACE:1`,
  counters at XRAM 3F20h. A data operation running over the start of a
  suspend is not covered (FIXME in extension-notes). Rail with the
  pull-ups off: 3.44..3.52 V (was about 3.6 V). LT48 server soak under WSL
  again (10 min, DISCON every 5..15 s): no byte out of step (was 10); 2
  of 28 disconnects failed with result 2: the Linux transport took an
  adapter just leaving for a halted pipe, the halt clear failed (5 s)
  and it did not wait for the adapter. Fixed (it now waits); 27 of 27
  carried on, and 8 of 8 forced (`U48_TEST_HALT_RACE=1`, trace build).
- **The 3.3 V rail in USB suspend** (2026-12-08, calculated; findings,
  "The 3.3 V rail and current fed into it"): the LT48's Busy and
  BackData feed the 4.7K common node, which clamps through the O/Z pins
  (CTL0..2, CLKOUT) into the rail. Worst case, Busy and all BackData
  high: up to 530 uA into the rail, ~0.13 mA per pin (pins ~0.1 V over
  VCC + 0.5 V); Busy low: at most ~0.1 mA. The 1117 only sources, so the
  rail rises only if that exceeds the rail's load: the FX2 draws 500 uA
  typical in suspend (owner, datasheet). **This adapter is safe**: an
  adjustable 1117 with R1 = 200 ohm, R2 = 360 ohm (owner) draws 6.25 mA
  through its divider, and the rail stays at 3.53 V. **Open:** builds
  to the official schematic (fixed-output regulators, no divider) could
  reach 3.6..4.0 V in the Busy-high case; options (measure one, a 2.2K
  bleeder on the adapter) not decided. Side finding: the divider alone
  is over USB's 2.5 mA suspend limit, and hosts have not minded.
- **LabTool-48 on native Linux** (2026-12-07; findings, same title):
  bare-metal Ubuntu 26.04.1, Wine 10.0, adapter on local USB, set up by
  following `docs/linux.md` as a home user would. The first run of the
  LabTool-48 software (`LT48WDR.exe` from `wadv467.exe`), the first
  native-Linux run, and the first chip read and verify through the
  LT48 server (shim 1.0.204, lt48d 0.1, extension 0.29); the read is a
  correct Award BIOS image. The chip's ID mismatch is the chip's and
  the application's matter, not Linux's, most likely outside this
  project (owner). Carried back from that
  run: `docs/linux.md` rewritten (install folder `~/usb2lt48-run`, apart
  from the clone; the LT48 server as a systemd user service,
  `server/lt48d.service`; high DPI, `WINESERVER`, the menu entry's
  `dosdevices/e:` path, wow64 message, drive letters); `usb2lt48_setup`
  detects Wine (no driver check, Linux paths through
  `wine_get_unix_file_name`, applications menu, start the LT48 server first;
  tried with a quiet install and uninstall under Wine); the shim's
  "link to the LT48 server failed" box asks whether lt48d still runs;
  the release's tools zip gains `lt48_extract.exe` and `usb2lt48.hex`.
  The walkthrough again with the release's own files: done
  (walkthrough 2, below). A second copy of the application hung
  under Wine (the LT48 server served one client at a time): fixed in
  lt48d 0.2, below.
- **The burner is now the LT48 server** (owner, 2026-12-08): daemon
  `lt48d` (was `u48burnerd`), systemd unit `lt48d.service`, folder
  `server/`, protocol "LT48 Server RPC Protocol" (RPC kept: the server
  may speak more protocols later), `USB2LT48_SERVER` / `--server` (were
  `USB2LT48_BURNER` / `--burner`; no alias). In prose always qualified
  where it could be confused: "the LT48 server" on Linux, "the LT48
  service" for a Windows build. "Burner", "programmer", LabTool-48,
  DataMan-48 and the other model names mean the physical device. The
  findings keep the old names in entries before this date. Wire-level
  names (methods, fields) did not change.

- **First device programmed** (2026-12-08, owner): DataMan-48 on
  Windows 10 through the DLL programmed and verified an SST PH29EE010
  (as SST 29EE010) with 131,072 bytes of seeded random data, under
  ~10 s; only the chip's usual ID mismatch warning. Findings, same
  title.
- **Process titles for lt48d** (2026-12-08): the listener shows
  `lt48d: listening on ADDRESS`, each connection process (comm
  `lt48d-conn`) `lt48d: ADAPTER for CLIENT (PEER)`, "no adapter" until a
  claim (`set_title`: argv and environ space, environ copied first;
  `prctl(PR_SET_NAME)`). Seen with `ps` under WSL during a stress run;
  `systemctl --user status` not looked at.
- **Socket activation for lt48d** (2026-12-08): `server/lt48d.socket`
  (ListenStream 127.0.0.1:14848) starts `lt48d.service` at the first
  connection; lt48d takes fd 3 when LISTEN_PID/LISTEN_FDS name it
  (`systemd_socket`, no libsystemd) and binds its own socket otherwise.
  Tried under WSL with a test copy of the units: the service inactive
  until `test_server_protocol` connected, then 34 checks pass. Not tried
  on native Linux. `docs/linux.md` now installs the socket unit.
- **lt48d 0.2: a process per connection; Abort in the shim**
  (2026-12-08, owner): `lt48d` forks on accept (up to 32; the parent
  never touches libusb), so a second client is answered at once: the
  kernel's interface claim gives IN_USE for a held adapter, another
  adapter can be claimed. The EEPROM images move to files under
  `$XDG_RUNTIME_DIR/lt48d/` (`u48_usb_linux_keep_images_in`), shared by
  the processes. The shim asks Abort / Retry / Ignore when the adapter
  is in use (IN_USE, or Windows' one program per adapter) and when no
  LT48 server answers; Abort ends the program. `hello`'s answer must
  come within 5 s (`select`, ws2_32 #18 added to the XP list). Tried
  without hardware: builds (XP too), test_shim, test_adapters, forks
  seen in the log, the 5 s limit against a silent listener. On the
  adapter under WSL: `test_server_protocol` 34 checks pass (a second
  client gets IN_USE, then claims after the release); a second stress
  client got IN_USE while the first ran clean; other connections' processes
  took the EEPROM image from its file ("EEPROM not read"). **Not yet
  tried:** the Abort box on Windows.
- **Linux walkthrough 2** (2026-12-08, owner; findings, "Linux
  walkthrough 2"): the release candidate's files (1.0.215) on the
  bare-metal Ubuntu PC; **LabTool-48 programmed and verified** the 29EE010
  under Wine through lt48d (socket-activated). `docs/linux.md` reordered:
  `wineboot --init`, then the DPI with `winecfg` before setup (owner's
  decision: winecfg, no value picked for the user); the tools zip
  unpacked (lt48d needs `usb2lt48.hex`; the DLL's copy is Windows only);
  no DLL copy with the new setup; the `dosdevices/e:` WINEPREFIX check as
  a main step (Wine's winemenubuilder wrote it again); full paths for the
  unit files; `u48burnerd.service` upgrade note. lt48d stops cleanly on
  SIGHUP. Open: one hang closing the first copy after a second copy's
  Abort (IN pipe errors, not reproduced with `-v`); a bundled extension
  in lt48d (idea). Idle exit: an option since 2026-12-08, `lt48d.service`
  stays always-on (owner). Uninstall now removes Wine's menu entry
  (its `MenuFiles` records, the desktop icon, the empty USB2LT48 menu
  folder; findings, "Uninstall removes Wine's menu entry"; tried under
  WSL, not on the native PC).
  **Setup repairs Wine's menu entries** (same day): winemenubuilder
  writes them only after setup ends, through the first drive letter
  reaching the Wine folder; setup's installed copy runs
  `--fix-wine-entries` after it and puts the part before `/dosdevices/`
  in. `tools/usb2lt48_setup/test_wine_entries.c`; tried under WSL with an
  `e:` link to `/` (test and quiet install), not yet on the native PC.
  The cause (owner, to be checked against their notes): that PC boots
  Linux from a removable drive, and Wine gives it a letter besides `Z:`.
- **Linux walkthrough 3** (2026-12-08, owner, release candidate 1.0.217;
  findings, same title): **DataMan-48 programmed and verified** the
  29EE010 under Wine. `/` is the second partition of a USB disk, so Wine
  named it `F:` (the EFI partition took `E:`); the links stay after
  `wineserver -k`. The repair worked with `F:`; GNOME's menu still ran
  the pre-repair entry until a new login (docs now say so). Two-copy
  hang not reproduced. Uninstall left Wine's `.menu` file: setup now
  also removes it by place (`test_wine_entries --no-records`), and
  writes Publisher / DisplayVersion into the Add/Remove entry. Docs:
  wineboot's noise, a `sudo tee` line for the udev rule, any drive
  letter. Wine's DPI (owner): the user still chooses it in `winecfg`;
  docs step 2 first sets a readable starting `LogPixels` from `xrandr`'s
  screen height if unset (>= 1600: 192, >= 1200: 144), before setup,
  since Wine reads it only at its start; tried under WSL only.
  Open: what removed the `f:` link once.
- **lt48d without systemd** (2026-12-08, owner): `--daemon`, `--pidfile`,
  `--syslog`, `--user`, `--image-dir`, and `server/lt48d.init` (SysV,
  system-wide as `LT48D_USER`). Tried under WSL as an ordinary user;
  not as root, on a SysV system or with the adapter (findings, same
  title). Then (owner: no script per system, a daemon any script can
  drive) `--inetd` (socket on stdin, "wait" service), `--idle-exit
  SECONDS`, `--ready-fd N`; `server/README.md`, "Service managers",
  maps systemd, SysV, OpenRC, runit, s6, dinit and inetd onto them.
  Tried under WSL with an inetd stand-in and `systemd-socket-activate`.
- **Release 1.1 prepared** (2026-12-08, owner): BASE_VERSION 1.1, Linux
  as the headline. Specs with substantive changes since v1.0 are 1.1,
  each with a "Changes in 1.1" section: Parallel Interface (VHH1A/B
  swap, section 6), Hardware Description (5 V tolerance, PA7 pull-up),
  Shim DLL (one program per adapter, several adapters, full speed,
  suspend, reconnect, dropouts); the Driver Interface spec stays 1.0.
  The RPC draft is 0.5 (port 14848); lt48d and the client send [0, 5].
  **Release branch `release-1.1`** (2026-12-12/13, owner: releases get
  their own branch; the 48XP work stays on main for now): from
  `7b76291`, without the 48XP research, plus the release notes and the
  Linux guide's changes from walkthrough 5 (`b22fc4f`, 1.1.225).
  Its 1.1.223 build (same code) passed test_shim_hw and 10
  min of LT48 stress on Windows, and **Linux walkthrough 5** (2026-12-13,
  findings, same title): installed, read, programmed and verified the
  29EE010 under Wine; the uninstall left nothing of setup's. Tagged
  `v1.1` and pushed (2026-12-13), merged back into main (`c6f9cd7`).

## Next steps

1. Pin timing on the scope and the delay trims: done (v0.13). Test plan
   7.2/7.3: done (cable checks, 12 h stress run on v0.14 over 1.8 m).
   Hub, other USB traffic and CPU load: not run (owner: outside our
   control). More of the application
   through the shim (owner runs it): programming a device: done once
   (2026-12-08, below), and under Wine (walkthrough 2); EPROMs and MCUs not yet. The XP build
   is made and checked (2026-11-30), not yet run on XP.
2. USB faults: done and tried with real bumps and unplugs (findings,
   2026-11-27). Decided: an unrecoverable USB fault looks to the
   application like a pulled parallel cable (timeout at the first
   unconfirmed wait; unrecoverable: FX2 state lost, replies not
   accounting for every packet, or the adapter not back: Ignore in the
   DLL, 3 s in the LT48 server; owner, 2026-12-07, shim spec 5.8); the
   shim does not resynchronise the LT48 (soft opcodes make cut commands
   unknowable); the application recovers. The idle watcher thread is
   done (2026-11-29): an unplug while idle is noticed and the adapter
   connected again before the next transfer, with no box (owner);
   findings, "Unplugging while idle".
3. Tools: every one uses `tools/common/usb2lpt_dev.c` for discovery, the
   hardware ID check and the firmware fingerprint (`usb2lpt_probe` too,
   since 2026-11-29; it keeps its synchronous OutIn, which it measures).
4. Other platforms (ideas only, 2026-12-05): ReactOS, a cut-down driver,
   WinUSB, Wine through a native Linux LT48 server (owner's preferred
   direction), the LT48 server over the network (any OS as client), layers
   for native programs and more programmers, a transfer-level RPC first
   (owner wants proof-of-concept tests with MessagePack-RPC, shim <->
   Linux daemon / Windows service),
   choosing the adapter through the application's port setting
   (`docs/notes/lpt-port-map.md`, proposal, needs a log run first),
   and a thought bubble: a programming instrument (library + programmer +
   LT48, clean-room, community library):
   `docs/notes/broader-platform-support.md`.
5. The LabTool-48XP (owner, 2026-12-11): **its software runs against the
   real LT48 through the shim** (2026-12-12, experiment,
   `USB2LT48_XP_ON_LT48`): finds it as a 48XP in EPP mode and uses
   LTKPE1; bus protocol, reset sequence and start-up are in the scoping
   note. **It read a whole SST 29EE010 on the LT48** (same day, run 19,
   131,072 bytes in 1.5 s; the data not yet compared with the LT48's own
   software: 16-bit sum 5CA9h). Guarded (`shim/u48_guard.h`,
   shim/README.md): no VHH, no EEPROM writes; the supply (VCCP to one
   pin, at most 5.5 V) and its uploaded programs only when allowed by
   `USB2LT48_XP_SUPPLY` and `USB2LT48_XP_RUN` (fingerprints). Support is out of scope for now, but the 48XP is in
   the LT48's situation (unsupported WinDriver driver; the 48UXP stays
   out, still sold). Needs a new driver board. Scoping note
   `docs/notes/lt48xp-scoping.md`, filled from the owner's
   behaviour-level description only (clean room). Preferred board
   design: 4 x 74LVC02A + 1 x 74LVC00A logic (16 NOR, 4 NAND, none
   spare), 2 x 74LVC06A open-drain drivers, 74LVC541A read buffer;
   rests on the 48XP having pull-ups. Schematics are drawn
   by the owner, not put in the repository by Claude; nothing is built
   until there is evidence the 48XP works as described.
   - **The board's schematic** (2026-12-14, owner): KiCad 10 project in
     `driver_board_xp/` (laid out like `driver_board/`; in git since
     2026-12-18, Gerbers and placement files included; its datasheets,
     KiCad's `.history/` and `.dsn` exports stay out). Claude only reads and
     checks it, never edits it: `kicad-cli sch export netlist --format
     kicadxml` (`C:\Program Files\KiCad\10.0\bin\kicad-cli.exe`) into
     the scratchpad, every gate compared with the scoping note's
     equations. Checked 2026-12-14 after the owner's fixes (latch E
     input, nAStrb/nDStrb inputs, PD0 divider, R7): it matched the note
     then. The 2026-12-15 design below, redrawn, checked the same day:
     every gate matches; the note now uses the schematic's numbers
     (Q1..Q5, R2..R4; R4 kept in Q1's gate). Net names in kicad-cli's
     export carry a "/" sheet prefix: not part of the name, not active
     low. Since then (checked 2026-12-18): supply (R1 100R from PD1,
     100 nF per IC, 1 uF bulk), footprints (BSS138BKW in SOT-323),
     gates and pins reshuffled for layout (every function unchanged),
     X renamed nWOE, R4 1K (Q1 must beat nOE pulling G high; race
     calculated in the note), R8 (JW1) 100R, and 10K pulldowns on
     pins 1, 14, 16, 17 (the CTL0..2/CLKOUT nets: at most 3.57 V with
     the PA7 pull-ups on, inside VCC + 0.5 V).
     2026-12-19 (owner): the BOM `USB2LT48_XP.csv` comes from the
     schematic editor's BOM export (comma-separated; the PCB editor's
     Fabrication Outputs BOM always uses semicolons). R9 keeps the
     value `D.N.P.` on purpose, so the schematic shows that R8 and R9
     are never both fitted; it also has the DNP attribute, which keeps
     it out of the 3D render. 3D render `USB2LT48_XP Render3D.png` (cropped to
     the board, flattened: KiCad 10 saves it with stray alpha).
     `*.kicad_pro.lck` ignored (KiCad's lock files only hold host and
     user name).
   - **Manufacturing files** (owner; checked against the saved boards,
     committed): Gerbers, drill files, BOM, placement file, and a zip of
     them for the board maker in each board's folder. **Ready to order,
     not yet ordered** (2026-12-27): the XP board (20261226) and the two
     emulator boards, RP2350 and XP_AFE (20261227). The D-subs have real part numbers
     (ITT Cannon ZDB25P/S, ZDE9P/S; P = plug, S = socket). Substitutes
     are expected, but must be solder cup, to straddle the 1.6 mm board
     edge. The zips don't state the thickness: it goes on the order
     form. The connector pads are 0.25 mm from the board edge on purpose
     (`.kicad_dru`). R9 is set to stay out of the
     XP board's placement file, like its shell pads. Each board folder has
     a README. When checking a new export: KiCad takes "exclude from
     position files" from the PCB, not the schematic (run Update PCB
     after ticking it), and compare the teardrops with the last version
     (they once vanished from the emulator board unnoticed).
   - **Detailed BOMs for all the boards** (2026-12-26): `<board> BOM.csv`
     beside KiCad's `<board>.csv`, with manufacturer and orderable part
     number. Owner's makers: Nexperia (ICs, MOSFETs), ITT Cannon (D-subs),
     Yageo 1 % thick film, KEMET. Written by hand: a changed part means
     updating it and the zip too. The XP and emulator boards' zips have
     it; the LT48 board's release zip stays as built. Sizes are written
     "0603 (1608 metric)", as Excel drops a leading zero. The module is the RP2350-Plus-M (4 MB, pin
     headers fitted). The LT48 board's schematic still calls U1/U2 74LCX07
     and U3 SN74LVC02APWR; its BOMs have the right parts (74LVC07APW,
     74LVC02APW). Stock not checked for an order: 74LVC06APW and ZDE9P
     had conflicting active/discontinued listings.
   - Decided 2026-12-14/15 (owner; scoping note, net names as in the
     schematic): **pin 1 nStb_nReset and pin 14 nOE, both active low**
     (rest high; the strobe stays on pin 1, where the detection 100K
     must be); pin 17 RnW_DnA. 16 NOR + 4 NAND: g = NOR(nStb_nReset,
     nOE), ng = NAND(g, g), X = NAND(E, WnR), **Write = NOR(RnW,
     Choose(nOE, ng))**: 0R JW1 (nWrite follows the output enable,
     default) or JWS (follows the write strobe); all NOR would cost a
     package. **Hold** G = nOE AND NOT nStb_nReset: R 100K from nOE,
     one FET on nStb_nReset (no enable FET), G's time constant about
     15 us (TENTATIVE), so about 50..100 us into the hold. **PD0/PD2
     swapped against the LT48 board**: 100K from PD2 to pin 1,
     100K/200K divider from 48XP pin 17 (nAStrb) to PD0; PD2 and PD0
     checked in idle before the hold (PD2 reads low in it). **Presence
     check** while powered: pull PD2 low, see the 100K bring it back
     high (a short can only pull low).
   - **nWait as the EPP handshake** (owner, 2026-12-19, working
     assumption): the 48XP drives nWait (real EPP mode ends each cycle
     on it; the software's byte mode without feedback is a shortcut to
     save time). Levels confirmed on a 48XP (2026-12-24), timing not;
     board, firmware and GPIF work are designed on it. Scoping note, "Protocol".
   - **The 48XP's reset: answered on a real 48XP** (2026-12-24; scoping
     note, "The reset sequence and the XP board"): a 48XP owner ran the
     tests of `tools/xp_reset_test/` (their own Windows variant). It needs
     pins 14, 17 and 16 (both strobes and nInit) low together, in any
     order, nWrite high; no single pin or pair does it. The same run
     confirmed nWait's levels (high while a strobe is low; timing not
     measured) and echo and reads in byte mode. The first XP board
     (tag `xp-board-20261222`) cannot pull both strobes low: **don't order
     it.**
   - **Draft interface spec** (2026-12-24): `docs/specs/LabTool-48XP to PC
     Parallel Interface Specification (draft).md`, 0.1. Every statement is
     marked C (confirmed on a 48XP), S (seen from the software), D
     (described) or A (assumed); no timing yet. New facts about the
     interface go there.
   - **The new XP board** (owner, 2026-12-24): replaced the first one in
     `driver_board_xp/` on 2026-12-26, under the same name (`USB2LT48_XP`,
     rev 20261226). It was drawn as `driver_board_xp2/`, which may still be
     on the owner's PC, ignored by git: no longer the current copy.
     Schematic checked; laid out and routed, checked 2026-12-26: matches
     the schematic, nothing unconnected, no DRC errors. Not simulated,
     ordered or built. `Custom_Symbols.kicad_sym` (edited KiCad library
     symbols) stays out of git: the schematic embeds what it uses.
     Pin 16 is **nInitSel, active low** (the stock firmware idles it
     high): low pulls both strobes low, and RnW_DnA high then also pulls
     nInit low, so the software's staged reset works. Q6 holds nInit off
     while the board powers up: a FET on purpose, a gate could glitch.
     nInitSel high and RnW_DnA low before PD1. U9 has no 100 nF of its own
     on purpose (owner: one small gate, enough capacitors around it). U9 is
     a 74LVC1G02GW (SOT353, pinout checked in Nexperia's datasheet).
     **Shell ground pads** (owner, 2026-12-26): TP1 and TP3 beside J2, TP2
     beside J1, plated 0.7 mm holes on GND1, to ground the connector
     shells with a short hand-soldered wire. Not parts: marked DNP and
     kept out of the BOM and the placement file.
     Manufacturing files exported again with the pads and checked against
     the saved board 2026-12-26, zip rebuilt: ready to order (a zip of the
     same name from before `d8323b6` lacks the pads).
     The BOM in the zip is the detailed one (above). The LT48's board
     has no shell pads. Scoping note, "The reset sequence and the XP
     board".
   - **An EPP host to test the emulator against** (owner's idea,
     2026-12-23; nothing bought; scoping note, "An EPP host to test
     the stand-in against"):
     a USB printer cable first (print strobes only; one with a CH341 inside
     might be converted to EPP: product ID 5584h, then 5512h), an old PC
     with an EPP port as the better reference. The stock USB2LPT's EPP is
     a wiring check, not a reference (owner). IEEE 1284-2000 judges every
     host.
   - **GPIF bench harness** (owner's idea, 2026-12-19; untried; scoping
     note, "A bench harness for the GPIF"): to design and scope the
     access-type waveforms on the adapter alone. One BC547 on a DB25
     plug: base pin 1, collector pin 11 (nWait, RDY0), emitter pin 18;
     no resistors, the adapter's PA7 pull-ups on; CTL0 open-drain
     (GPIFCTLCFG), so a strobe (pin 1 low) turns it off and nWait rises.
     Or a wire from pin 1 to pin 11. The FX2 must not sleep while the
     pull-ups are on (the 3.3 V rail could rise); never with the XP
     board. The stock firmware has no GPIF code (`Gpif` 0): the harness
     firmware sets up IFCONFIG (port B becomes the GPIF bus), WAVEDATA,
     single read/write via XGPIFSGLDATLX/NOX, and restores everything.
     Simulated Busy: INTRDY (GPIFREADYCFG bit 7) from the CPU, later
     RDY1; every wait on nWait needs a time limit. Register details are
     from memory of the TRM, to be checked.
   - **Emulator board** (owner, 2026-12-21): two PCBs, two
     KiCad 10 projects in `emulator_board/` (one until 2026-12-27), laid
     out, not yet ordered or built. A Waveshare RP2350-Plus stands in for the 48XP, to test the XP board and its
     firmware before anyone with a 48XP is asked (scoping note, "A 48XP
     stand-in on an RP2350 board"). As for the XP board, Claude only
     reads and checks it.
     - Its data goes through a **second XP board**, turned round: JWS
       fitted and nStb_nReset kept high, so that board never drives the
       strobes; nOE and RnW_DnA set the direction. The strobes are wired
       direct. So the setup needs two XP boards, the second with R9
       fitted and R8 off (an assembly house fits R8). Status lines are
       open drain with 1K to 5 V (VBUS): the RP2350 never drives a 5 V
       line high, and its pins are 5 V tolerant only while it is powered
       (GP26..28 never).
     - GPIO: GP0..7 data; GP8 nAStrb, GP9 nDStrb, GP10 nWrite, GP11
       nInit; GP12 nWait, GP13 nBusy, GP14 Intr, GP15 UD3/Select, GP16
       UD2/nError; GP17 nOE, GP18 RnW_DnA, GP19 nStb_nRst, GP20
       PeerSense (PD0), GP21 DrvSense (PD2), GP22 nPresent, GP26 DrvPwr
       (PD1); GP27 nInitSel (J1 pin 16, push-pull, so the board can play
       either end of the link); GP28 spare. VSYS unconnected, no battery.
     - Connectors: J1 to the second XP board's FX2 side, J3 to its 48XP
       side; J5 to the board under test (male-to-male cable); J2 and J4
       joined 1-to-1 by an external cable. GND (RP2350) and GND1 (front
       end) are separate nets on purpose, joined through J2/J4 and the
       XP board.
     - RP2350 firmware (not written): drive nStb_nRst, nOE and nInitSel
       high before switching DrvPwr on, or the pulldowns look like an
       address strobe or a reset. Load by UF2 drive or `picotool`; test data over USB
       serial on the same cable. GPIO map checked against the PIO's
       pin groups (scoping note, "The emulator board"); 5 V tolerance
       checked in the datasheet (owner, 2026-12-22; not the ADC pins
       GP26..28), erratum E9 still to be checked there. No example
       of an EPP peripheral found; PicoGUS's ISA PIO code is the
       nearest model.
     - Checked 2026-12-21: netlist as intended; DRC finds only
       silkscreen, nothing unconnected; ERC nothing that matters.
       2026-12-22: breakaway tabs (mouse bites), probe points for GP27,
       GP28 and ground, C18/C19 X7R 10 V; checked again, still good.
       No 1:1 print test (owner: no printer or module yet; the module
       is on a 0.1 inch grid, very low risk).
     - **Version 20261227**, still one PCB: J1 pin 16 on GP27 (its probe point gone),
       shell ground pads TP26, TP27, TP30..TP32, test points kept out of
       the placement file.
     - **Split into two boards** (owner, 2026-12-27: PCBWay charges much
       more for breakaway tabs): `emulator_board/rp2350/` and
       `emulator_board/xp_afe/`, a KiCad project and manufacturing files
       each, one README. Same reference designators, circuit and layout;
       checked against the combined board, zips built: ready to order.
       Two equivalent forms, each tagged with its manufacturing files:
       `emulator-board-20261227-split` (two PCBs, the current files) and
       `emulator-board-20261227` (one PCB with breakaway tabs, for
       another board maker; later fixes don't reach it). Table in the
       README, "Two ways to order it".
