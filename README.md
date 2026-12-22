# USB2LT48

Run the **LabTool-48 (LT48)** IC programmer from its original Windows
software (`LT48WDR.exe`) on Windows XP through to current 64-bit Windows,
without the original kernel-mode parallel-port driver, using a **USB2LPT**
adapter (Cypress FX2LP, CY7C68013A) and a custom open-collector driver board.

> Status: release 1.0 ([release notes](docs/release-notes.md)). Working with
> the real LT48, with the DataMan-48 and AEC versions of the 4.67 software.
> One device has been programmed and verified (an SST 29EE010 flash chip,
> DataMan-48 on Windows 10); other kinds of device need beta testers with
> devices to program. The Windows XP build
> is made and checked, but not yet tried on XP. Public domain (CC0-1.0,
> see [License](#license)).

Discussion: [the announcement on the EEVblog forum](https://www.eevblog.com/forum/reviews/chipmaster-6000-aka-labtool-48-dataman-48-48lv-48xp-teardown-a-request/msg6418791/#msg6418791).

## How it works

```
LT48WDR.exe ──(driver calls)──▶ shim DLL ──IOCTL──▶ USB2LPT.SYS ──USB──▶ FX2 firmware
  (no source)                    (intercepts,         (stock driver)       (stock USB2LPT +
                                  translates)                               LT48 extension) ──▶ driver board ──▶ LT48
```

- **Shim DLL** (`shim/`): loaded into `LT48WDR.exe` by a small loader, which
  patches the program's import table so its calls on the old WinDriver device
  go to the DLL. The DLL turns each transfer into USB2LT48 operations and
  sends them through `IOCTL_VLPT_OutIn`, with several packets in flight and
  replies matched by sequence number. It can also be used as an ordinary DLL
  with the same call signatures as the Windows functions, so other code
  written for the old driver can use it directly.
- **Firmware extension** (`firmware/`): an 8051 module (ASEM-51) uploaded at
  run time into free RAM above the stock USB2LPT firmware (from 2800h)
  with `IOCTL_VLPT_XramWrite`, and hooked into its opcode handler (opcodes
  ≥ 21h) and its main loop. It runs the byte-by-byte handshake with the LT48 on the FX2, so a
  whole block costs one USB round trip instead of one per byte. Nothing is
  flashed: unplug the adapter and it's back to stock.
- **Driver board** (`driver_board/`): sits between the adapter and the LT48.
  74LVC07 open-collector drivers towards the LT48, a latch on nCommand,
  and detection of the board and of a powered LT48. The open-collector
  drivers keep the LT48's 1 kOhm pull-ups from feeding the FX2's 3.3 V
  supply, never drive an LT48 that is switched off, and sink the pull-ups'
  current instead of the FX2's ports, which are rated for 10 mA per
  8-pin port (hardware description, section 5).

## Nomenclature

The names used in this project's documents, code and messages:

| Name | Means |
|---|---|
| **USB2LT48** | This project. Also the name of its protocol between the shim and the firmware extension (USB2LT48 packets), and of the extension's pin mode (USB2LT48_MODE) |
| **LT48**, **programmer**, **burner** | The physical IC programmer: the LabTool-48 and the same programmer under other names (DataMan-48, and the others in [Compatible programmers](#compatible-programmers)). "LT48" is used for the whole family |
| **The application** | The programmer's original Windows software: `LT48WDR.exe` (LabTool-48, AEC) or `DatamanWDR.exe` (DataMan-48). Not part of this project |
| **The original driver** | The application's kernel-mode parallel-port driver (Jungo WinDriver with the programmer's kernel plug-in, LTKP), which no longer runs on current Windows. "WinDriver" names only Jungo's own product |
| **The driver interface** | The calls the application makes on the original driver (`\\.\WINDRVR` and its IOCTLs), which the shim takes over |
| **Transfer** | One call of the application on the kernel plug-in through the driver interface: a transfer type (TT) with its `LtTransfer_t` fields and buffer |
| **USB2LPT adapter**, **the adapter** | The USB2LPT 1.7 USB-to-parallel adapter (Cypress FX2, CY7C68013A), with its stock firmware and its Windows driver `USB2LPT.SYS`. Third-party |
| **FX2** | The adapter's USB microcontroller |
| **Firmware extension**, **the extension** | Our 8051 code, loaded into the FX2's RAM beside the stock firmware at run time; never flashed |
| **Driver Board** | Our board between the adapter and the LT48 |
| **Shim**, **shim DLL** | `usb2lt48.dll`: takes the place of the original driver inside the application |
| **Launcher** | `usb2lt48_run.exe`, or the copy named after the application that setup installs: starts the application with the shim hooked in |
| **LT48 server** | `lt48d`, the daemon next to the adapter on Linux: owns the adapter and runs the shim's transfers for it, for example for the application under Wine. A Windows build would be the **LT48 service**. Always "LT48 server", never just "server", where another server could be meant |
| **LT48 Server RPC Protocol** | The MessagePack-RPC protocol between the LT48 server and its clients (the shim, other programs). "RPC" is part of the name: the server may speak other protocols later |

## Current state

| Part | State |
|---|---|
| Specifications | Device driver interface, parallel interface, USB2LPT hardware description and USB2LT48 protocol written, two reviews closed, updated with the measurements (`docs/specs/`) |
| USB2LPT adapter | Driver and firmware behaviour checked on hardware: discovery, fingerprint, timing, overlapped I/O, decoupled reads; the stock firmware is checked against its boot EEPROM (`docs/notes/usb2lpt-findings.md`) |
| Driver board | Designed and built (KiCad files in `driver_board/`). Detection, power-up and monitoring work; power-up, pin timing and crosstalk measured on a scope. Parallel cable at most 2 m (0.3 to 3 m tested) |
| Firmware extension | v0.27: the byte handshake with the LT48 on the pins, pin delays trimmed after scope measurements, a faster assertion-test loop, a CRC check of its own code, a check for lost USB packets, hard reset of the LT48 through nReset followed by a soft reset, a power-good hold after the LT48 is switched on, the adapter's LEDs kept working. Stress runs over 1.8 m, every byte checked, no failures: 12 hours (v0.14, 3.45 billion strobes) and 8 hours (v0.26, 3.83 billion) |
| Shim DLL | Written (`shim/`): all transfer types, matched against a reference model of the old driver in 270,000 random transfers. Runs the DataMan-48 and AEC software with the real LT48; DataMan-48 has read an EEPROM. Loads the extension itself, resets the LT48, reconnects after an unplug, keeps two programs off the same adapter. Works at USB high and full speed |
| Tools | Setup that installs the application from its original installer with the shim; LT48 debugging tool; loader, stress tests, probe, timing sweep (see the layout below) |
| Tests | Emulator, reference model, stress and pin timing tests done (`docs/notes/test-plan.md`). Still to do: programming more kinds of device, Windows XP, Windows 11 |

## Getting the hardware

You need two boards: a USB2LPT 1.7 adapter and the Driver Board.

### USB2LPT 1.7 adapter

The adapter was designed by Henrik Haftmann
([USB2LPT home page](https://heha.fwh.is/usb/USB2LPT/index.en.htm)). His
own stock is sold out, but his page links to clones on Taobao and
AliExpress, and similar adapters appear on eBay. The one this project was
developed on came from AliExpress.

**What to look for.** The original comes in a modified DB25 clamshell
enclosure. Note the two holes drilled for the LEDs and the oversized
opening around the USB mini connector:

![USB2LPT 1.7 in its enclosure](docs/images/usb2lpt-enclosure.jpg)

If the listing shows the bare board, look for the CY7C68013A, the large
chip in the [photo below](#driver-board). The SSOP package (shown) and the
QFN package are equally good.

**What to avoid.** Other USB2LPT releases will not work: each release is
built around a different microcontroller, and USB2LT48 needs the CY7C68013A
of Release 1.7. Some adapters sold as "USB2LPT" are plain USB printer
adapters, which cannot be used here either. If the listing doesn't show the
features above, ask the seller whether the adapter has a CY7C68013A.

**When it arrives.** Most adapters are already programmed: install the
USB2LPT driver and check that `usb2lpt_probe --list` finds the adapter. If
it doesn't, [docs/usb2lpt-bringup.md](docs/usb2lpt-bringup.md) shows how to
tell what you have, and how to program a blank board. That also works for a
CY7C68013A development board.

The stock firmware should be the build of 2011-09-22. The shim checks for
it, and loads on any other only with `--force-firmware`. A clone's wiring
to the D-Sub connector may differ from the Release 1.7 schematic. Reports
are welcome.

### Driver Board

Build it from the KiCad files, Gerbers and BOM in `driver_board/`, or order
it from the
[PCBWay shared project](https://www.pcbway.com/project/shareproject/W13110ASS82_USB2LT48_1V0_250411_0302183b.html)
(Gerbers and BOM; the pick-and-place files are in `driver_board/`).

The USB2LPT 1.7 (left, out of its enclosure) plugged into the Driver Board
("LabTool-48 to USB2LPT 1V0"), with the cable to the LT48 on the right:

![USB2LPT 1.7 and Driver Board, component side](docs/images/usb2lpt-driver-board-component-side.jpg)

![USB2LPT 1.7 and Driver Board, solder side](docs/images/usb2lpt-driver-board-solder-side.jpg)

## Compatible programmers

**Not supported: 48XP and 48UXP.** USB2LT48 replaces the driver used by
the 4.67 software (LabTool-48 / DataMan-48), which runs the LabTool-48
and 48LV (Dataman-48 / 48LV). The 48XP and 48UXP are later models with
their own software and their own use of the parallel port, and are
outside this project. A 48XP or 48UXP converted from a 48LV with an
upgrade kit is no longer a 48LV in this sense.

Programmers that have worked with USB2LT48 ("Works"), and the same
programmer sold under other names, which should work but have not been
tried ("Maybe"):

| Works? | Manufacturer | Model (as on the label) | Top board revision | Programmer firmware | Software used | Reported by |
|---|---|---|---|---|---|---|
| Works | Advantech | LabTool-48 (no suffix) | Rev B1.0 | 2.20 | DataMan-48 4.67 (installer `Dataman48SoftwareWindows.exe`); AEC (OEM) software 4.67 (package `wadv467.exe`, the last release known to be compatible with this model). No known problems with either | project owner |
| Maybe | Advantech | LabTool-48LV | | | | |
| Maybe | Advantech | LabTool-48 with an older top board (Rev A3.0 or earlier) | A3.0 or earlier | 1.9 | | |
| Maybe | Dataman | Dataman-48 | | | | |
| Maybe | Dataman | Dataman-48LV | | | | |
| Maybe | American Reliance | Spectrum-48 | | 2.10 | | |
| Maybe | | Chipmaster 6000 (parallel port; not the Chipmaster 6000USB) | | | | |

If USB2LT48 works with your programmer, please add a row, or turn a
"Maybe" into "Works": open a pull request that edits this table, or an
issue with the details. Give the
name and model exactly as printed on the unit, with any suffix. If you
can, also give the revision printed in a corner of the top circuit
board inside: units with the same label can have different boards.
The firmware version is shown by the application when it finds the
programmer (for example "LabTool-48 Firmware Version 2.20"). Also say
which application and version you used, and what you did with it, for
example read or programmed a device. Reports of programmers that did *not*
work are just as welcome: please open an issue, ideally with a log or
capture made with `--log` / `--capture`
([tools/usb2lt48_setup/README.md](tools/usb2lt48_setup/README.md),
"Logs and captures").

## Installing and using

You need the LT48 application's own installer (LabTool-48 or DataMan-48,
the old InstallShield setup). It is not part of this project.

1. **Install the USB2LPT driver** from the
   [USB2LPT home page](https://heha.fwh.is/usb/USB2LPT/index.en.htm) and
   plug in the adapter. `usb2lt48_setup --check-driver` tells whether the
   driver is installed and an adapter is ready.
2. **Run `usb2lt48_setup.exe`** (on Windows XP `usb2lt48_setup_xp.exe`),
   from the [releases page](https://github.com/seang7493/usb2lt48/releases),
   and pick the application's original
   installer in the file dialog (for example `wadv467.exe` or
   `Dataman48SoftwareWindows.exe`). The installer is not run:
   setup takes the application's files out of it and installs them for the
   current user, together with the shim DLL and a launcher, under
   `%LOCALAPPDATA%\Programs\USB2LT48\<Name>\`, with a Start menu shortcut
   and an entry in Add/Remove Programs (which uninstalls it again). No
   administrator rights are needed, and the original parallel-port driver
   is not installed.
3. **Connect** the adapter to the Driver Board and the Driver Board to the
   LT48 (parallel cable at most 2 m), switch the LT48 on, and start the
   application from the Start menu. The shim loads the firmware extension
   into the adapter, powers the Driver Board and resets the LT48 when the
   application opens the programmer. Unplugging the adapter does no harm:
   the shim connects it again, and asks Retry / Ignore only if a transfer
   was running.

**On Linux**, the application runs under Wine with the same shim
(experimental; LabTool-48 and DataMan-48 tried, a chip read and verified):
[docs/linux.md](docs/linux.md).

To build it yourself, use `tools\build_setup.cmd`, or for Windows XP SP3
and later `tools\build_xp.cmd` (`build\xp\`). Without the setup, `usb2lt48_run.exe` starts `LT48WDR.exe` (or `DatamanWDR.exe`)
from an unpacked application folder with the shim (`shim/README.md`).

## Repository layout

| Path | Contents |
|---|---|
| `docs/specs/` | Project specifications (see `docs/specs/README.md`) |
| `docs/notes/` | Reviews, findings and measurements, test plan, notes for writing the firmware |
| [`driver_board/`](driver_board/README.md) | Driver board design: KiCad project, schematic, Gerbers, BOM |
| [`driver_board_xp/`](driver_board_xp/README.md) | Experimental driver board for the LabTool-48XP (not tested; the 48XP is not supported) |
| [`emulator_board/`](emulator_board/README.md) | Test equipment: stands in for a 48XP to test that board |
| `firmware/` | FX2 extension module (8051 assembly, ASEM-51) |
| `shim/` | Shim DLL and loader for `LT48WDR.exe` |
| `tools/usb2lpt_probe/` | Probe: adapter discovery, firmware fingerprint, registers, timing, overlapped I/O tests |
| `tools/usb2lt48_load/` | Loads the firmware extension into the adapter's RAM and self-tests it |
| `tools/usb2lt48_stress/` | USB transport stress test in loopback (test plan section 7.1) |
| `tools/usb2lt48_send/` | Sends packets given in hex and prints the replies, for bringing things up by hand |
| `tools/usb2lt48_speed/` | Makes the adapter connect at USB full or high speed, for tests |
| `tools/lt48_debug/` | LT48 hardware debugging tool: DACs, supply routing, shift registers, memory (through the shim DLL). Experimental, for professional use only: improper use could damage the LT48 |
| `tools/usb2lt48_setup/` | Installs the application from its original installer together with the shim, so it starts like a normal program |
| `tools/lt48_extract/` | Takes the application's files out of its old InstallShield 3 installer without running it |
| `tools/u48_capture_dump.py`, `tools/u48_capture_compare.py`, `tools/wireshark/` | Reading and comparing capture files (`shim/README.md`) |
| `tools/common/` | Adapter discovery and access, and the InstallShield 3 reader, shared by the tools |
| `tools/msvc.cmd` | Runs a command with the Visual Studio C/C++ build environment set up |
| `third_party/` | Local copies of third-party sources and tools, **not committed** (see below) |

## Building

- **A release:** `py tools\build_release.py` builds and checks its files
  into `build\release\`.
- **C tools and the DLL:** Visual Studio Build Tools (MSVC). From VS Code,
  the build task in `.vscode/tasks.json` runs the compiler through
  `tools/msvc.cmd`.
- **Windows XP build:** `tools\build_xp.cmd` builds everything into
  `build\xp\` with `tools/msvc_xp.cmd`, then checks every image with
  `tools/check_xp.py` (XP-compatible header, only functions XP SP3 has).
  It needs Visual Studio Build Tools 2022 with the v141 compiler and "C++
  Windows XP Support for VS 2017 (v141) tools", which brings the Windows
  7.1A SDK and an XP-capable C runtime. Visual Studio 2026 no longer
  offers that component, but the two install side by side:

  ```
  vs_buildtools.exe --installPath "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools" --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.v141.x86.x64 --add Microsoft.VisualStudio.Component.WinXP --passive --norestart --wait
  ```

  (`vs_buildtools.exe` from https://aka.ms/vs/17/release/vs_buildtools.exe.)
  The XP build needs Windows XP SP3 and runs on later Windows too.
- **Firmware:** ASEM-51 v1.3. Put the Windows version in
  `third_party/asem51/` and use `ASEMW.EXE`, the 32-bit console build
  (`ASEM.EXE` and `ASEMX.EXE` are DOS programs).

## Third-party material

The USB2LPT firmware, driver and their include files are by
haftmann#software and are not part of this repository. Keep local copies in
`third_party/` (ignored by git) and refer to them by name and version. The
same goes for ASEM-51. The proprietary LabTool-48 software and its original
driver are never committed.

## License

CC0 1.0 Universal (SPDX: CC0-1.0), see [LICENSE](LICENSE): the whole
project (software, firmware, documentation and the driver board design) is
dedicated to the public domain. Third-party material keeps its own terms.
