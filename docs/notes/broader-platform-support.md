# Broader platform support: ideas note

Status: ideas only (owner, 2026-12-05). Nothing decided, nothing written
or tried. Direction liked by the owner: a native Linux USB helper (option
3 below), as the path to Wine, native Linux programs and more programmers,
and to an adapter used over the network from any OS.

## Where we are

Everything runs on Windows (XP SP3 and later) through the stock
`USB2LPT.SYS`. Above the USB transport all of our code is user mode: the
shim takes the WinDriver calls over at the import table, so the old
WinDriver kernel driver is never needed. `u48_session.c` already sits
behind a transport interface (`u48_usb.c` is the only one today).

What we use of `USB2LPT.SYS` (`usb2lpt-findings.md`, "Driver interface"):

| Call | On the wire |
|---|---|
| `IOCTL_VLPT_OutIn` | bulk EP2 OUT, replies on bulk EP6 IN |
| `IOCTL_VLPT_AbortPipe` | ends a posted read whose reply never comes |
| `IOCTL_VLPT_XramRead` / `XramWrite` | vendor request A3h (extension load and check) |
| `IOCTL_VLPT_EepromRead` | vendor request A2h (stock firmware check) |
| `IOCTL_VLPT_GetLastError` | last USBD status, for error reports |
| `IOCTL_VLPT_UserCfg` (read only) | `usb2lpt_probe` only: is it really `USB2LPT.SYS` |

## ReactOS

Not tried. Our images pass the XP SP3 import check, and ReactOS aims at
NT 5.2 compatibility, so the user-mode side has a fair chance. The risk is
`USB2LPT.SYS` on ReactOS's USB stack: several bulk transfers in flight,
AbortPipe, the EEPROM read, re-enumeration. Full speed is a fallback if
its EHCI driver is the problem. ReactOS does not check driver signatures.

First tries, in order: `usb2lpt_probe --list` / `--no-timing`, the loader
self-test, a short `usb2lt48_stress` with `--inject-timeouts`,
`test_shim_hw`, the application. Use the XP build. Real hardware rather
than a VM (VM USB passthrough is one more unknown).

Watch the driver's port trapping (debug registers, IDT): off by default
on NT/XP according to its change log, but `Usb2lpt.c` around line 1442
sets defaults including the debug-register flag. Check it is off.

## A cut-down driver

If the driver ever had to change (ReactOS, Wine option 1):

- Keep: the calls in the table above, PnP, power, create/close. Range
  check AbortPipe's pipe number.
- Drop: port trapping (most of `Vlpt.c`, likely `amd64.asm`), the
  parallel port class interface (`IOCTL_INTERNAL_*`, the LPT number),
  `EepromWrite`, `AnchorDownload`, `RamRead/RamWrite` (confirm first),
  `AccessCnt`, WMI, the write cache. Refusing feature register writes
  (opcode 0Fh) in OutIn would make the EEPROM caution impossible to break.
- Same IOCTL codes and buffers, so every tool works with either driver;
  same interface GUID or `usb2lpt_dev.c` looks for both. Same VID/PID, so
  it is one driver or the other per adapter (own INF).
- Its own name (e.g. `u48usb.sys`), not one that reads as a USB2LPT
  release. It would be a derived work: sharing it needs the author's
  agreement (no licence statement found in the sources). Never in this
  repository.
- 64-bit Windows Vista and later need a signed driver (Windows 10/11:
  Microsoft attestation signing, EV certificate): realistically a
  ReactOS / 32-bit option only.

Alternative: WinUSB (Microsoft's signed generic driver, XP SP2+ through
its co-installer) covers everything in the table with our own user-mode
code: bulk pipes, `WinUsb_AbortPipe`, the A2h/A3h vendor requests. No
third-party driver, no signing, no licence question. A larger change to
the "through the stock driver" design; WinUSB on ReactOS not checked.

## Wine on Linux

Three routes:

1. Run `USB2LPT.SYS` inside Wine's kernel emulation on its libusb-based
   USB bus driver. Incomplete URB support, no real ring 0: fragile. No.
2. A Wine DLL with a Unix side calling libusb directly. Lean, but built
   on Wine internals that are not a stable interface.
3. **A native Linux helper (`u48usbd`, libusb) that the shim reaches
   over a local socket.** Our own interface, any Wine version. The socket
   adds tens of microseconds per call against ~260 us of USB round trip.

### Option 3 in more detail

Helper:
- Finds the adapter by VID/PID; builds the same `USB\VID_...&PID_...&REV_...`
  strings from the descriptors, so the whole-string hardware ID rule and
  `USB2LT48_ACCEPT_HWID` still hold. Instance IDs stay opaque.
- Claims the interface (exclusive: "one program per adapter").
- EP2 OUT writes, a pool of EP6 IN reads (libusb async), A3h XRAM and
  A2h EEPROM reads (check the request details in the driver source).
  Cancelling a transfer replaces AbortPipe.
- Hotplug for unplug and replug (the idle watcher's logic), including the
  re-enumeration after `usb2lt48_speed`.
- Never writes the EEPROM or the feature register.
- A udev rule for non-root access. Local TCP on 127.0.0.1 is the safest
  socket across Wine versions (AF_UNIX support in Wine is newer).
- `usb2lt48_run` can start it (Wine can start a Unix program), or it
  runs as a user service.

Shim:
- `u48_wine.c` next to `u48_usb.c`, the same transport calls sent to the
  helper. Chosen at run time: Wine detected through `wine_get_version` in
  ntdll by GetProcAddress (XP rule kept), or an env var. The Windows path
  and the XP build stay as they are.
- Extension loading and the EEPROM comparison go through the same calls
  (`u48_ext.c` reused).
- The same backend switch in `usb2lpt_dev.c` brings the loader, stress,
  speed and send tools to Wine.
- Capture files: driver interface records unchanged; the USB layer from
  Linux usbmon in Wireshark unless the helper records it.

Install: `usb2lt48_setup` and `lt48_extract` are plain Win32; the
InstallShield 3 installer (16-bit) never has to run. Wine makes desktop
entries from Start menu shortcuts.

Unknown: whether the application runs well under Wine (owner tries).

First experiment, before any code: `test_shim.exe` and
`test_adapters.exe` under Wine (no hardware), then the application
through `usb2lt48_run`, which should start and show the "no adapter" box.
That checks the launcher, the import table patch and the GUI.

## Over the network

Idea (owner, 2026-12-05): the helper on a small Linux box (a NUC, a
Raspberry Pi) next to the programmer, every client (the Windows shim,
Wine, macOS, native programs) reaching it over the LAN. With the socket
interface of option 3 this costs little more than a remote address.

- Timing: all pin timing and Busy timeouts run in the FX2, so network
  jitter cannot cause a bad strobe or a false timeout on the LT48. The
  box needs nothing real-time.
- Speed: the application makes one synchronous call per transfer, so
  each reply costs a round trip: wired LAN about 0.2..0.5 ms on top of
  ~260 us of USB (DataMan-48's 488-transfer EEPROM read: roughly 0.25 s
  more). Bulk work with 3 packets in flight hardly changes. Wi-Fi works
  but is slower and jumpier: the shim's reply timeouts need margin.
- Failures: a lost link is handled like an unplug (timeout at the first
  unconfirmed wait, the Retry / Ignore box: to the application a pulled
  parallel cable). The idle watcher's reconnect becomes a reconnect to
  the server.
- Security: a network service that can switch programming voltages onto
  a socket.
  - Off by default; listens only when configured, only on the LAN.
  - A shared key or pairing, or no invented protocol at all: SSH port
    forwarding to a helper that listens on localhost only.
  - One client at a time (the claim rule across the network).
  - The helper itself refuses EEPROM and feature register writes,
    whatever a client sends.
- Finding the server: an address in the registry or an env var first,
  maybe mDNS later. The server reports the adapter's own ID strings; the
  shim compares them whole as before.

### Trying it without new hardware

- **USB/IP, no code**: Linux `usbip` exports the adapter, usbip-win2
  attaches it on Windows as if local, so the stock `USB2LPT.SYS` and our
  whole Windows stack run against a remote adapter. Shows the latency and
  whether AbortPipe survives the trip. Check usbip-win2's driver signing
  and stability first. If good enough it may cover the Windows case on
  its own; the helper is still needed for Wine, macOS and native programs.
- **WSL2 + usbipd-win** (the opposite direction: Windows exports a local
  USB device to WSL2 over USB/IP): the real Linux helper with libusb on
  this PC, no second machine. Exercises libusb, hotplug and USB/IP too.
- **A Windows build of the helper** (on `usb2lpt_dev.c` and the stock
  driver) with a Linux VM as the client over the virtual network: tests
  the socket protocol and the client side without USB passthrough. It
  also lets other machines use an adapter plugged into a Windows PC.
- A VM with USB passthrough (VirtualBox, VMware; Hyper-V has none) for
  the Linux helper: works too, one more USB layer to doubt.

### Remote access for other developers

The need (owner, 2026-12-05): a developer adding LT48 support to their
own application has no LT48 to test against. With the helper they could
use the owner's, across the internet.

- Reaching it: no port opened on the router. A VPN between the two
  (WireGuard, or a service such as Tailscale), or SSH port forwarding to
  a helper listening on localhost only. The owner decides when it is
  reachable.
- Speed: an internet round trip is ~20..100 ms instead of ~0.3 ms, so a
  program making one call per transfer slows down a lot (the 488-transfer
  EEPROM read: tens of seconds). Fine for checking that the code talks to
  the LT48 correctly, not for daily use. Safety is unchanged: the FX2
  still does all the pin timing.
- The hardware stays the owner's: for early testing the ZIF socket is
  empty or holds a chip that does not matter, and the hardware cautions
  are enforced in the helper, not left to the client. Much can be checked
  with an empty socket (`test_shim_hw`, the stress tests). A camera on the
  LEDs helps.
- What the client talks to: this makes the interface public for the
  first time, so it must be stable, versioned and documented.
  - The session library (layer 2): the client sends LT48 operations and
    gets replies; framing, sequence numbers and recovery handled for it.
    The friendlier interface for an outside developer.
  - Raw packets (layer 1): the client implements the USB2LT48 protocol
    itself.
  Licensing of the library: owner's decision, T.B.D.

## Layers for what comes after

1. **Adapter service** (`u48usbd`): USB2LPT transport only. Raw packets,
   XRAM, EEPROM read, cancel, hotplug, claim. Nothing about the LT48, no
   packets or sequence numbers. A small versioned socket protocol. libusb,
   so macOS too.
2. **Session and core library**: `u48_session.c`, `u48_core.c`, extension
   loading. Plain C, the one place that knows the USB2LT48 protocol, linked
   into the Windows shim, the Wine transport and native programs. Not in
   the helper: two copies of the hardest code would drift.
3. **Front ends**: the shim (driver interface for the vendor application);
   native tools (loader, stress, `lt48_debug` built for Linux); later our
   own programs.
4. **Firmware handlers**: the extension's opcode table. Target-specific
   timing belongs here, the only place with microsecond control.

Settle 1's protocol and keep 2 portable before any Wine-specific code.

### Native Linux programs

The tools come almost free with the backend switch. A native programming
application is a different size of job: device algorithms, a device list
and a UI, all written by us from the specs. That is where the work is.

### More programmers

- Other LabTool models with a related parallel protocol: a new or changed
  byte loop in the extension and a new core, same helper and session. The
  current product line stays out of scope.
- Handshaking programmers (byte out, Busy back, like the LT48) fit the
  model directly: a handler in the extension and a front end.
- Bit-banging programmers (the PC software toggles pins and does the
  timing with raw port I/O) expect a real port with PC timing; over USB
  that is slow. Either their port I/O is hooked and batched into FX2
  sequences (per application), or a native program moves the timing loop
  into an FX2 handler. Each is a small project of its own.
