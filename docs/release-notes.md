# Release notes

## 1.1

To update, run the new setup over the installed version.

### New

- **One program per adapter.** Two programs can no longer use the same
  adapter at once and disturb each other. A second copy of the application
  takes another free adapter, or says that the adapter is in use and
  offers Abort to end it (a program started twice by mistake). Copies
  installed with 1.0 do not take part: update all of them.
- **Several adapters.** Each installed application remembers its adapter and
  uses the same one the next time. An adapter without a USB serial number is
  remembered by its USB port.
- **Programming tried.** DataMan-48 on Windows 10 programmed and verified
  an SST 29EE010 flash chip (128 KB of random data). Other kinds of
  device are still untried: start with one you can afford to lose.
- **Linux, under Wine (experimental).** The Windows application runs under
  Wine with the shim, and reaches the adapter through `lt48d`, a small
  program on the Linux side that drives the adapter through libusb
  ([how to set it up](https://github.com/seang7493/usb2lt48/blob/main/docs/linux.md)).
  Tried with the real LT48 and Wine 10.0 on Ubuntu 26.04: LabTool-48
  and DataMan-48 each read, programmed and verified a flash chip on a PC
  running Linux, and DataMan-48 under WSL2 starts, finds the programmer
  and recovers from unplugging the adapter. Setting it up is still by
  hand; the LT48 server can run as a systemd user service, started when
  the application connects. Under Wine, setup no
  longer asks for the USB2LPT driver and speaks of Linux paths and the
  applications menu.
- **The LT48 server without systemd.** `lt48d` can go into the
  background, write a PID file, log to syslog and run as a given user,
  and comes with an example SysV init script. It can also take its
  socket from inetd, end itself when unused, and report when it is ready,
  so a script for OpenRC, runit, s6 or dinit can be written too
  (`server/README.md`, "Service managers"). Tried only by the developer,
  not yet on such a system.
- **Linux: a readable Wine from the start.** The setup steps now give
  Wine a starting size from the screen's resolution before anything else
  runs, so its windows, setup and `winecfg` included, are not tiny on a
  high-resolution screen; choose your own size in `winecfg` afterwards.
- **Add/Remove Programs** now shows the publisher and version of an
  installation.
- **`usb2lt48_tools.zip`** now also holds `lt48_extract.exe` (takes the
  application's files out of its installer without running it; also under
  Wine) and `usb2lt48.hex`, the firmware extension the LT48 server on Linux loads.

### Fixed

- **Linux: the menu entry did nothing** when Linux runs from a removable
  drive (a USB stick or external disk):
  Wine named its folder in the entries through a drive letter. Setup now
  puts the plain path into the menu entry and the desktop icon, a moment
  after it closes. The desktop icon works at once; log out and in once
  before using the menu entry (the menu keeps the entry it read first).
- **Linux: uninstalling left the menu entry behind.** Uninstall now also
  removes the menu entry and desktop icon Wine made, its menu file, and
  the USB2LT48 menu folder once it is empty. Wine's extracted icons stay.

- **USB full speed (12 Mbit/s)**, as on a USB 1.1 port or hub: a reply of
  exactly 64 bytes could get stuck.

- **A test-vector timeout cleared the upper half of ReturnData_ResumeData.**
  The resume position now goes into its low 16 bits only, the part used
  for it; the rest of the field is left as the application set it.

### Tested

- Full speed: 10 minutes with the LT48, 65 million bytes exchanged, every one
  checked, with no failures.
- Windows 10 with this release's DLL: the hardware test with the LT48, and
  10 minutes of LT48 stress (72 million strobes, every byte checked, no
  failures).
- Linux (Ubuntu 26.04.1 on a PC, Wine 10.0), set up from the start by
  following `docs/linux.md` with this release's setup and tools:
  DataMan-48 installed, then read, programmed and verified a 29EE010
  through the LT48 server; uninstalling removed everything setup had
  installed.

### Not tried yet

- Two real adapters on one PC (only simulated ones).
- Linux: distributions other than Ubuntu 26.04, Wine versions other than
  10.0, and init systems other than systemd.

## 1.0

The first release. It runs the LabTool-48 programmer from its original
Windows software through a USB2LPT 1.7 adapter and the Driver Board,
without the original parallel-port driver. [The README](https://github.com/seang7493/usb2lt48/blob/main/README.md) tells
what hardware you need and how to install it.

**Please test programming.** Finding the programmer and reading a device
work. Programming a device has not been tried yet: start with one you can
afford to lose, and report how it went.

### Files

| File | For |
|---|---|
| `usb2lt48_setup.exe` | current Windows |
| `usb2lt48_setup_xp.exe` | Windows XP SP3 |
| `usb2lt48_tools.zip` | `usb2lpt_probe` (is my adapter a real USB2LPT 1.7?) and `usb2lt48_run` (start the application from an unpacked folder) |
| `SHA256SUMS.txt` | checksums of the files above |

You also need the [USB2LPT driver](https://heha.fwh.is/usb/USB2LPT/index.en.htm)
and the LabTool-48 or DataMan-48 software's own installer. Neither is part
of this project.

### Tested

- LabTool-48 (top board Rev B1.0, firmware 2.20) on 64-bit Windows 10, with
  the DataMan-48 and AEC versions of the 4.67 software.
- Billions of bytes exchanged with the LT48 over a 1.8 m cable, every one
  checked, with no failures.

### Not tried yet

- Programming a device.
- Windows XP: the files are checked for functions XP lacks, but have not run
  on it. Windows 11 has not been tried either.
- The other programmers marked "Maybe" in the README. The 48XP and 48UXP
  are not supported.

### Good to know

- The parallel cable between the Driver Board and the LT48 may be at most
  2 m long. For more distance, use a longer USB cable.
- The programs are not signed, so Windows or a virus scanner may warn about
  them or hold them back at the first start.
- For a problem report, a log helps:
  [Logs and captures](https://github.com/seang7493/usb2lt48/blob/main/tools/usb2lt48_setup/README.md#logs-and-captures).
