# USB2LPT: findings from the sources

Read from `USB2LPT2.A51` (firmware, 2011-09-22) and `Usb2lpt.c` / `Usb2lpt.h`
(driver, 2004–2015), and measured on the development adapter with
`tools/usb2lpt_probe` (sections marked with a date). The normative rules
that follow from these findings are in the shim spec §2; this file keeps
the evidence.

## Driver interface (user mode)

| IOCTL | Code | Input buffer | Output buffer |
|---|---|---|---|
| `IOCTL_VLPT_UserCfg` | 0x00222008 | config to set (leave empty to only read!) | `TUserCfg` (6 bytes) |
| `IOCTL_VLPT_OutIn` | 0x00222010 | bulk OUT bytes (microcode) | bulk IN bytes (replies) |
| `IOCTL_VLPT_GetLastError` | 0x0022205C | – | `DWORD` last USBD status |
| `IOCTL_VLPT_XramRead` | 0x0022228E | `WORD` address | data (vendor request A3h, IN) |
| `IOCTL_VLPT_XramWrite` | 0x0022228D | `WORD` address | data (vendor request A3h, OUT) |
| `IOCTL_VLPT_EepromRead/Write` | 0x0022228A / 0x00222289 | `WORD` address (+ `WORD` wIndex) | data (A2h) |

- Device: the driver links `\DosDevices\LPTn` → `\Device\ParallelN-1` from its own
  instance count, which need not match the LPT name Windows displays (dev PC:
  shown as LPT3, opens as LPT1). Don't open by LPT name: find the adapter via
  SetupAPI, which works on XP (interface class `GUID_DEVINTERFACE_PARALLEL`,
  service `usb2lpt`, hardware ID `USB\VID_16C0&PID_06B3&REV_4620/4621`), open
  the interface path, then check the firmware fingerprint. See shim spec §2.
- `OutIn` passes the bytes through untouched, so extension opcodes reach the
  firmware. It flushes the driver's write cache first.
- Port trapping (debug registers / `READ_PORT_UCHAR` hook) is x86-only and
  fragile; not used by this project.

## How the USB2LPT tools open the device

- The API documentation [3] tries `\\.\LPT9` down to `\\.\LPT1` and keeps
  the first one that opens. Rejected for USB2LT48: it opens, and sends
  private IOCTLs to, ports served by other drivers.
- The property-page DLL gets the device instance from the property sheet
  request, then the interface path with `CM_Get_Device_Interface_List`
  (GUID_DEVINTERFACE_PARALLEL), and opens that path.
- Development PC: Device Manager shows "h#s USB to LPT converter (LPT3)",
  but the device opens as `\\.\LPT1`. The SetupAPI discovery in the shim
  spec finds it as REV_4621 and the firmware fingerprint matches
  (2026-11-24, also after the switch from the CM DEVPKEY calls to SetupAPI
  for XP support).
- The firmware date at 0006h is a FAT date; [3] shows how to display it
  with DosDateTimeToFileTime / FileTimeToSystemTime / GetDateFormat.

## OutIn behaviour (from the source)

- The driver checks the OUT length against `MaximumTransferSize` = 65535,
  not the packet size; longer buffers are split into packets by the USB
  stack. The firmware answers per packet, so one call = one packet.
- `USBD_SHORT_TRANSFER_OK` is always set on the IOCTL path.
- An IN buffer smaller than the packet received is a data overrun: the call
  fails, nothing is silently dropped.
- METHOD_BUFFERED shares one kernel buffer; OUT and IN are started together.
- Superseded rule (before the decoupled-read tests): "ask for exactly as
  many IN bytes as the packet produces". The adopted design posts IN-only
  reads of one max packet instead.

## On the wire: the USB requests behind each IOCTL (2026-12-05)

Read from `Usb2lpt.c` (`ProcessIOCTL`, `OutIn`, `StartDevice`,
`SelectInterfaces`) and `USB2LPT2.A51` (`HandleSUD`, `LongEP0`,
`EReqInit`), for a burner that talks to the adapter through libusb instead
of `USB2LPT.SYS`.

| IOCTL | On the wire | libusb |
|---|---|---|
| `OutIn`, OUT part | bulk OUT on the interface's first pipe: EP 02h | transfer to 02h |
| `OutIn`, IN part | bulk IN on the second pipe: EP 86h, short transfer OK | transfer from 86h |
| `XramRead` | control IN: bmRequestType C0h, bRequest A3h, wValue = address, wIndex 0, wLength = length | `libusb_control_transfer(h, 0xC0, 0xA3, addr, 0, buf, len, t)` |
| `XramWrite` | control OUT: 40h, A3h, wValue = address, wIndex 0 | `(h, 0x40, 0xA3, addr, 0, buf, len, t)` |
| `EepromRead` | control IN: C0h, A2h, wValue = EEPROM address, wIndex 0 (boot EEPROM) | `(h, 0xC0, 0xA2, addr, 0, buf, len, t)` |
| `AbortPipe(n)` | nothing: URB_FUNCTION_ABORT_PIPE only cancels on the host; n = 0 the OUT pipe, 1 the IN pipe | `libusb_cancel_transfer` |
| `GetLastError` | nothing: the last failed URB's USBD status, kept by the driver | the transfer's own status |
| `UserCfg` | nothing: the driver's port-trapping settings | not needed |

- **The vendor requests** come from one piece of driver code for all of
  A0h..A3h: bRequest is the IOCTL's function code, the direction its
  transfer method (METHOD_OUT_DIRECT = IN), wValue the low WORD and wIndex
  the high WORD of the IOCTL's up to 4 input bytes, wLength the whole
  output buffer, as one control transfer. Our tools pass a WORD address, so
  wIndex is 0.
- **The firmware takes A2h and A3h only with bmRequestType exactly 40h or
  C0h** (vendor, device, no other recipient); anything else stalls.
  It moves the data in 64-byte EP0 packets (`LongEP0`). Its comment says
  lengths of FF00h and more do not work on purpose, and control transfers
  are limited to 1000h (4 KB). The tools use 1 KB (`u48_ext.c`,
  `XRAM_CHUNK`).
- **A3h reaches all of XDATA**, the FX2's registers too: `usb2lt48_speed`
  writes USBCS and CT1 with it, and the fingerprint reads code RAM.
  wIndex is not read for A3h.
- **A2h with wIndexL 0** picks the boot EEPROM and its address length
  itself (`EReqInitBoot`). A non-zero wIndexL is another I2C address, with
  wIndexH giving the address length and paging. Not used. EEPROM writes
  (`EepromWrite`, 40h A2h) stay out of the burner, as out of the tools.
- **On start-up** the driver only reads the device and configuration
  descriptors and selects the configuration with the first interface,
  alternate setting 0; on stop it deconfigures. No vendor request, nothing
  on the bulk pipes. Under Linux the kernel has configured the device
  already; a burner claims interface 0 and starts.
- **OutIn's write-cache flush** sends only bytes that port trapping put in
  the cache. This project never turns trapping on, so it sends nothing.
- The same code also serves `AnchorDownload` (A0h, the FX2's own firmware
  load request, answered by the chip itself) and `RamRead/RamWrite` (A1h).
  This project uses none of them.

### First libusb contact through WSL2 (2026-12-05)

Ubuntu 26.04 in WSL2, the adapter passed through with usbipd-win 5.3.0. It
enumerates at high speed. Linux binds `usblp` to interface 1 (printer) and
`usbhid` to interface 2 (HID); interface 0 (class FFh, bulk 02h OUT and
86h IN, 512 bytes) has no driver, and a libusb test program claimed and
released it without sending anything. Interface 1 has three alternate
settings, the second and third with a bulk IN endpoint 88h. The device node
was `root:lp`, mode 0664; a udev rule (VID 16C0h, PID 06B3h, group
`plugdev`, mode 0660) gives the user access without root.

**The first reads through libusb** (`tools/linux/usb2lpt_fingerprint.c`,
same day): A3h IN requests as in the table above. Hardware ID built from
the descriptors as `USB\VID_16C0&PID_06B3&REV_4621&MI_00`, accepted; the
fingerprint matches (USB2LPT2 of 2011-09-22); USBCS 82h (high speed);
**extension v0.27 still loaded**: usbipd-win's bind and attach move the
adapter between Windows and Linux by re-enumerating it, without a power
loss, so its RAM is kept. The whole run took 13 ms.

**The packet size from the host** (2026-12-06): the Linux tools take the
bulk IN endpoint's wMaxPacketSize from libusb
(`libusb_get_max_packet_size`, the descriptors the host holds) instead of
reading the FX2's USBCS. At high speed 512, at full speed (after
`usb2lt48_speed full` on Windows) 64, as USBCS said (82h / 02h). At full
speed the loader's self-test, 20 s of mixed and 10 s of full-packet
loopback stress, and 20 s of LT48 stress direct and through the burner
pass; the same at high speed. Windows keeps reading USBCS: USB2LPT.SYS
gives no descriptors, and asking the parent hub
(IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX, as USBView does) would
give the same answer for more code.

**The first packets through libusb** (`tools/linux/usb2lpt_bulk_test.c`,
same day; stock read opcodes only, extension v0.27 loaded but not in its
mode). No stale replies to drain. `10 11 12` -> `04 F7 C6` (data, status,
control registers). Round trips, synchronous (`libusb_bulk_transfer` OUT,
then IN for one packet), 300 runs each, high speed:

| Test | min | median | p99 | max |
|---|---|---|---|---|
| 1 status read | 616 us | 685 us | 1632 us | 8567 us |
| 60 status reads | 628 us | 694 us | 2526 us | 10432 us |

Windows through `USB2LPT.SYS`, 2026-11-23: 100 us and 460 us median. Here
60 reads cost only 9 us more than one: each packet waits for two usbip
round trips one after the other (the IN is asked for only after the OUT
has finished), about 340 us each, and the FX2 has finished the 60 reads
(~350 us) long before the IN request arrives. `OutIn` starts both
transfers at once. These times are the WSL2 / usbipd-win path (TCP to the
Windows host), not a native Linux USB host.

**Posted reads** (same day, same program): a pool of IN transfers of one
packet each submitted before any OUT (libusb's async API, as the shim's
read pool), 1..8 packets in flight, 300 runs each, every reply checked
for its length; all passed. Latency is from submitting the OUT to its
reply; "per packet" is the whole run divided by the packets. A second run
of the synchronous tests the same minute gave medians of 626 and 659 us.

| Test | in flight | latency median | p99 | per packet | Windows per packet (2026-11-23) |
|---|---|---|---|---|---|
| 1 status read | 1 | 403 us | 1004 us | 468 us | 117 us |
| 1 status read | 2 | 509 us | 1129 us | 288 us | 56 us |
| 1 status read | 4 | 722 us | 7327 us | 226 us | 38 us |
| 1 status read | 8 | 1224 us | 3356 us | 187 us | 28 us |
| 60 status reads | 1 | 725 us | 1384 us | 801 us | 479 us |
| 60 status reads | 2 | 753 us | 1418 us | 420 us | 351 us |
| 60 status reads | 4 | 1374 us | 2149 us | 357 us | 351 us |
| 60 status reads | 8 | 2782 us | 10763 us | 375 us | 351 us |

- A posted read saves one usbip round trip: 1 read 626 -> 403 us median.
- With 60 reads one at a time, posting is slower (725 against 659 us):
  the reply can only come after the FX2's ~350 us of work, which the
  synchronous IN request's own trip used to hide.
- **Full packets reach the FX2's limit from 4 in flight** (357 us per
  packet, Windows 351 us from 2): for long LT48 operations usbip costs
  next to nothing once enough is in flight.
- **Small packets stay usbip-bound**: 187 us per packet at 8 in flight,
  against 28 us on Windows. Short calls (an echo, a status read) will be
  several times slower than through `USB2LPT.SYS`, unless a native Linux
  host does better; not measured.
- p99 and max jump by several ms now and then (7.3 ms at depth 4, 10.8 ms
  with full packets at depth 8): the TCP path's scheduling, most likely
  (not proven).

**The extension's self-test through libusb** (same day, first with a
separate test program, now `tools/linux/usb2lt48_load --test-only`; the
loader's table, now shared in `tools/common/u48_selftest.h`): extension
v0.27, loaded from Windows earlier and kept across the attach. All 33 packets got the expected
replies, twice: modes, configuration, errors, SequenceNumber gaps,
loopback data transfers, a full 512-byte reply, and the timed ones
(CHECK_EXTENSION 37.3 ms; simulated Busy 302.0 ms for 300; BUSY_TIMEOUT
102.2 and 102.5 ms for 100; the resume 3.8 ms). The only pin-mode step
keeps the Driver Board unpowered. So the whole USB2LT48 protocol works
over usbip and libusb with the plain synchronous calls.

**Loading the extension from Linux** (same day, `tools/linux/
usb2lt48_load.c`): the same loading code as on Windows
(`tools/common/u48_ext.c`, unchanged) on a libusb layer with the same
calls (`tools/linux/usb2lpt_dev_linux.c`). Over the v0.27 already there:
stock firmware against the boot EEPROM 143 ms (3,565 bytes, compare
18 ms; the changed-byte check found its one difference), leave the mode,
load and read back 172 ms, self-test and damage test passed. Then
`--unload` (stock hooks back; `--test-only` then found no extension),
a load from the stock hooks (29 ms) and the self-test again: passed.

**Into a freshly powered adapter** (same day): unplugged and plugged in
again, nothing run on Windows, attached to Linux (a new device number;
the udev rule applied again). Stock hooks, and the RAM outside the boot
image was random: 16 of the extension's 3,252 code bytes equal to the
HEX image (about 13 expected by chance), the version block `50 F6 27`.
The Linux loader: stock firmware against the EEPROM passed, load and
read back 22 ms, self-test (33 packets) and damage test passed. The
extension's variables start random after power-on; the self-test's first
packet (leave with RECOVERY_RESYNC) brings it to a known state, as on
Windows.

**The loopback stress test from Linux** (same day, extension v0.27,
high speed): `tools/usb2lt48_stress` now builds on both systems; only
its I/O is written per system (Linux: libusb async transfers, a pool of
posted reads, cancelling in place of AbortPipe). All runs without a
fault, every reply byte checked:

| Run | Packets | Out / in | Result |
|---|---|---|---|
| 30 s mixed, depth 4 | 8,873 | 68 / 51 KB/s | no faults |
| 30 s, injected faults every 97th, timeouts every 89th, lost packets every 83rd | 3,081 | 23 / 16 KB/s | 95 injected, all recovered (285 discarded after them); no faults |
| 20 s full 512-byte packets, depth 8 | 3,235 | 83 / 83 KB/s | no faults |
| 600 s mixed, depth 4 | 174,942 (40.0 MB out, 30.3 MB in) | 67 / 51 KB/s | no faults |

Mixed packets run as fast as on Windows (68 / 52 KB/s on 2026-12-04):
the FX2 sets the pace, not usbip. Reply latency in the 600 s run
(OUT submitted to reply in, 4 packets in flight): most 10..50 ms, 174
over 50 ms, the longest 194 ms; no Windows figure from the same run to
compare. gcc found that `check_reply` returned before setting
`*injected` for a reply matching no packet in flight, so `recover()`
read an unset flag (it could count such a recovery as injected); fixed
for both systems.

**The LT48 stress test from Linux** (same day, extension v0.27, high
speed, 1.8 m, ZIF socket empty): `test_shim_stress` builds on Linux too
and runs the shim's core and session directly (no DLL, no driver
interface) over a libusb transport (`tools/linux/u48_usb_linux.c`: 4
posted reads, 3 packets in flight, cancelling in place of AbortPipe). It
opens as the first KP_OPEN does: stock firmware against the EEPROM,
mode entry with LT48_RESET (flags 003Bh). `u32` in `u48_protocol.h` is
now 32 bits off Windows (64-bit Linux makes `unsigned long` 64 bits; the
core's resume arithmetic assumes 32).

- 60 s: 4.25 million strobes, no failures, 3,794 of 3,794 planted failing
  vectors reported exactly.
- 600 s (seed 1796490853): 41.3 million strobes, every byte checked, no
  failures; 37,423 of 37,423 planted failing vectors reported exactly.
  Throughput flat over the run (about 68,000 strobes per second).

| Round | Rounds | Strobes | us/strobe, Linux | Windows (2026-12-01, v0.23, 120 s) |
|---|---|---|---|---|
| echo38 | 75,389 | 19,734,262 | 10.62 | 6.05 |
| vectors | 75,129 | 19,521,116 | 13.10 | 7.57 |
| ver2E | 24,952 | 923,261 | 49.97 | |
| ver35 | 25,165 | 931,105 | 50.58 | |
| echo23 | 50,146 | 150,438 | 275.03 | |

Each round waits for its replies before the next call, so every round
pays the usbip round trip (Posted reads, above): echo23 is almost all
round trip. The loopback test kept pace with Windows because it keeps
packets in flight across calls. Not tried: Wine and the DLL's driver
interface, reconnection after an unplug (the Linux transport has none
yet; it came on 2026-12-06 with the burner, "The burner and an unplugged
adapter").

**The application under Wine** (same day, DataMan-48 as installed by
`usb2lt48_setup` on 2026-12-03, its shim 0.1.123; Wine 10.0 in Ubuntu
26.04, which runs 32-bit programs in its "experimental wow64 mode"; the
adapter attached to Linux):

- `test_shim.exe` and `test_adapters.exe` pass under Wine (no hardware).
  The launcher hooks our own `usb2lpt_probe.exe` (3 import entries), both
  the console build and the installed windowed copy, and the shim's log
  is written.
- Started directly, the application did nothing visible. With
  `WINEDEBUG=err+module`: `MFC42.DLL` not found, importing failed with
  status C0000135h. Wine does not ship MFC; `winetricks -q mfc42` puts it
  into the Wine prefix (the application's folder is unchanged).
- Through the launcher, before MFC: "The hooks could not be installed
  (no CreateFileA/DeviceIoControl imports found) (Win32 error 5)". Under
  Wine the first thread in a new process sets the process up; the remote
  LoadLibraryA thread died with C0000135h, and the launcher took that exit
  code for the DLL's base address. The launcher now accepts only a 64 KB
  aligned base below 2 GB and otherwise reports the status (suggesting
  `WINEDEBUG=err+module`); a hook call that does not finish is reported
  apart from "no imports found".
- With MFC, through the installed launcher: the hooks go in and the
  application runs its whole start-up against the shim (`\\.\WINDRVR`
  twice, DO_LICENSE, WINDRIVER_VERSION, CARD_LOCK of 378h, 3 bytes, port
  writes to 37Ah and 77Ah, KP_OPEN LTKP1 with timeout 20000). The shim
  finds no adapter (under Wine there is no USB2LPT.SYS; the Linux burner
  is the planned path) and asks Retry / Ignore; after Ignore the
  application reports its programmer not found and offers Demo Mode. The
  GUI looks right (owner).
- Wine's own `wineusb` enumerates the adapter while it is attached to
  Linux (fixme lines about interface 1's alternate settings and an
  unhandled ID query); harmless here.

Two traps when starting Wine programs from PowerShell through `wsl`:
- `wsl -- cmd ...` runs the command through bash after PowerShell has
  removed the quotes, so backslashes in an argument are eaten:
  `USB2LT48_LOG='Z:\tmp\u48.log'` became `Z:tmpu48.log`, a path relative
  to the current folder on Z:, and the log landed in the application's
  folder as `tmpu48.log`. Use forward slashes (`Z:/mnt/c/...`), which
  Wine accepts.
- `/tmp` in this Ubuntu is a tmpfs, and WSL shuts the distribution down a
  few seconds after the last command ends: files there are gone by the
  next command. Write logs under `/mnt/c/...` (`build\` is git-ignored).
- When WSL stops the Linux VM (an idle minute with no command running),
  the USB/IP attachment goes with it: the adapter is back on Windows
  ("Shared", not "Attached") and libusb finds nothing. `usbipd attach
  --wsl --busid 1-3` again; the extension survives (no power loss).
  Long runs keep the VM up; start the next one within the minute, or
  attach again.

**The LT48 stress test through the burner** (2026-12-06, `u48burnerd`, then called `u48usbd`, first
cut, `server/README.md`; protocol drafts 0.2, 0.3 and 0.4; since 0.4
results carry only the fields the transfer wrote, as the core marks them
in `U48Transfer.written`): `test_shim_stress --burner 48480`
sends each transfer as MessagePack-RPC over TCP on 127.0.0.1 to the burner,
which runs the shim's core and session over the libusb transport. Claim,
then enter with LT48_RESET (flags 003Bh), as KP_OPEN.

- 60 s (draft 0.2): 4.2 million strobes, no failures, 3,819 of 3,819 planted failing
  vectors reported exactly. Per strobe as in-process (echo38 10.61 against
  10.62 us, echo23 277 against 275 us): the local RPC adds next to nothing
  to the usbip round trip.
- 600 s (draft 0.3, seed 1796494111): 38.4 million strobes, every byte checked, no
  failures; 34,871 of 34,871 planted failing vectors reported exactly.
  Per strobe echo38 11.42, vectors 13.95, ver2E/35 54.5, echo23 306 us,
  7..11 % slower than the in-process 600 s run; a Windows build ran on the
  PC at the same time, so not a figure for the RPC.
- Draft 0.4 (seed 1796495489), 60 s: 3.85 million strobes, no failures;
  3,472 of 3,472 planted failing vectors reported exactly. Per strobe
  echo38 11.38, vectors 13.78, echo23 305 us. `test_shim` checks the
  core's written marks against the reference model (216,632 transfers,
  0 failures; a mark left out on purpose was found).
- `test_server_protocol` (loopback only, Driver Board off), 30 checks,
  all pass: a request before hello, a different major (answered, then
  closed), bytes that are not MessagePack (closed), a request of 3
  elements, an unknown method, requests before claim, claim while this
  test holds the adapter itself (IN_USE: libusb's claim of interface 0
  answers BUSY), a second claim, the adapter unopenable by others while
  claimed and free again after release, enter with loopback and
  reset_lt48 together, reset_lt48 in loopback, TT 2A (the client's own),
  an undefined TT (1000h), out_data of the wrong length, a loopback TT 2C,
  abort, status.
- The MessagePack codec (`tools/common/u48_msgpack.c`, ours):
  `test_msgpack` 78 checks pass (integer boundaries and the spec's byte
  encodings, str/bin at every size step, nesting, every prefix of a
  message incomplete, invalid and unusual input).

**The shim's remote back end** (2026-12-06, `shim/README.md`, "Two back
ends"): the DLL reaches the burner through `server/u48_client.c` built
with Winsock. Burner in WSL with the adapter (USB/IP), not verbose:

| Client | Bare RPC call (abort of nothing, 1000..2000 calls) | LT48 stress, 60 s, per strobe echo38 / vectors / echo23 | |
|---|---|---|---|
| native Linux client (`test_shim_stress --burner`) | 82 us | 11.4 / 13.8 / 305 us | no failures |
| the DLL from Windows, through WSL's localhost relay | 292 us | 14.4 / 17.5 / 439 us | no failures, 2,739 of 2,739 planted failing vectors |
| the DLL under Wine (Wine's Winsock on the same host) | 658 us | 14.6 / 17.9 / 450 us | no failures, 2,619 of 2,619 |
| for comparison: the DLL over local USB on Windows (2026-12-01) | | 6.05 / 7.57 / - | |

- `test_shim_hw` passes through the burner from Windows and under Wine:
  the LT48 reset at the first KP_OPEN (~0.95 s), none on reopening, the
  nReset write as `reset_lt48` (~0.6 s), a real timeout and its resume.
  Under Wine the DLL picked the burner by itself (no `USB2LT48_BURNER`).
  The local USB path on Windows passes unchanged.
- **10 min under Wine** (2026-12-06, seed 34195): 31.2 million strobes
  through the DLL and the burner, every byte checked, no failures;
  28,240 of 28,240 planted failing vectors reported exactly. Per strobe
  echo38 13.73, vectors 16.81, ver2E/35 71.3, echo23 413 us.
- Wine's Winsock costs about 0.6 ms per call more than a native client;
  through the DLL that adds about 3 us per strobe to echo38.
- **The burner and an unplugged adapter** (2026-12-06, `server/README.md`):
  unplugs simulated by `usbipd detach` (the device vanishes from Linux;
  the FX2 keeps its power, so the extension stays) and `usbipd attach`
  about 20 s later. During `test_shim_stress --burner`: the OUT-only
  write failed with LIBUSB_ERROR_NO_DEVICE, the transfer returned its
  timeout with `adapter_lost`, every transfer while detached was answered
  NO_ADAPTER at once (the stress tool does not retry, so it counted them
  as failures), 1.1 s after attach the burner had it back at the same
  instance ID (`usb-1-1`; stock compared with the EEPROM, extension still
  there), entered the mode again, and the rest of the run had no new
  failures. With an idle client: `adapter_gone` 0.2 s after the detach,
  `adapter_back` 1.1 s after the attach, then status connected and a NOP
  that re-entered the mode and returned 1.
- **Real unplugs, DataMan-48 under Wine** (owner, same day): unplugged
  and plugged in while idle: no box, the burner loaded the extension
  again (power lost) and the next operation worked. Unplugged during a
  verify: the box came, but Retry never pressed itself and every click
  brought it back. Cause: the box's watcher asks for `status` every
  250 ms, and the burner checked the adapter only after 500 ms without
  a request, so it never looked; the adapter was found only after Ignore,
  by the next transfer. Fixed: the burner checks every 500 ms whether or
  not requests keep coming. Test with a client polling `status` every
  250 ms: `connected` true 5 ms after the burner had the adapter back.
  Owner again, unplugged during a verify: the "was disconnected" box;
  plugged in 4.4 s later, the burner loaded the extension again and Retry
  pressed itself (0.1 s after), then the "recovered" box; the verify
  ended cleanly in the application, and a second verify was flawless.
- In that run the write failed with LIBUSB_ERROR_IO (not NO_DEVICE; the
  RAM read that followed said it had gone), and the search right after
  the loss found the dying device still listed: its RAM read as zeros,
  so it was refused as an unknown firmware (a loud but harmless log),
  and found properly 4 s later. First fixed with a 0.5 s wait after the
  loss; then, on the owner's design, a debounce: after a loss the burner
  looks every 0.1 s, a device still listed with the lost one's USB
  address does not count (it is still being removed), and the adapter is
  opened only after 0.5 s listed without a gap. The old address is
  forgotten as soon as nothing is listed at that place, or after 2 s:
  Linux numbers devices 1..127 per bus and wraps, so a replugged adapter
  could get its old address again after many plug-ins; while forgotten
  it no longer matters.
  Detached during stress (auto-attach brought it back): listed again
  1.9 s after the loss, back 0.8 s after that (0.5 s settling, 0.3 s
  EEPROM compare and extension check), mode entered again, no failures
  after it. With a client polling `status` every 250 ms: `adapter_gone`,
  `adapter_back`, `connected` true at once, NOP returned 1.
- **A bump that is not an unplug hung the burner** (owner, DataMan-48
  under Wine, bumping the cable during a verify): after one real loss
  and reconnection, a later bump gave an IN-only read error (libusb
  transfer status 1, LIBUSB_TRANSFER_ERROR) while the adapter stayed
  connected (the RAM read that tests for a lost adapter worked, the same
  USB device). The read was posted again, but the pipe stayed halted on
  this side and no read completed: the FX2's EP6 filled (EP6CS 28h, two
  replies), the 8051 waited for room and took no more requests (EP2 full,
  one 4-byte packet), so every OUT-only write ran into its 120 s timeout,
  the burner stayed inside one request and the application hung. Read
  over the control pipe: EP2CS 10h, EP6CS 28h. A process that only read
  (after the adapter had re-enumerated) got the three waiting replies
  (sequence numbers 6Bh..6Dh) and the FX2 took the waiting request: the
  adapter was fine. Fix: after a failed read or write (not a timeout)
  with the adapter still there, the transport clears the pipe's halt
  (CLEAR_FEATURE(ENDPOINT_HALT): the stock firmware clears the
  endpoint's STALL and data toggle) before posting the reads again,
  also when the idle check finds a failed read. Through usbipd the clear
  made the adapter re-enumerate, which the reconnection handles. A little
  later the adapter stopped answering even control requests (an EEPROM
  read failed at 0423h, then RAM reads timed out) until it was unplugged:
  cause not known. After the power cycle: self-test, damage test, 60 s
  LT48 stress and a detach during stress pass.
- **The fix tried with an injected stall** (2026-12-06): the owner's
  bumps all dropped the adapter off the bus (the unplug path), so the
  case was made on purpose: during LT48 stress through the burner, EP6CS
  (E6A5h) was written 01h over the control pipe (STALL; a RAM register,
  gone at power-off). The next read failed with transfer status 4
  (LIBUSB_TRANSFER_STALL), the session resynchronised, the transport
  cleared the IN pipe's halt (5.1 s after the failure, most of it the
  posted reads' cancel waits); through usbipd the clear returned
  LIBUSB_ERROR_OTHER and the adapter re-enumerated, so it went the
  reconnection way: listed again 0.4 s later, back after the 0.5 s
  settling, mode entered again, no failures for the rest of the run.
  Afterwards the adapter answered as usual (EP6CS 04h: empty, no stall;
  extension still loaded). On a native Linux host the clear should
  succeed without a re-enumeration: not tried.
- **The stock firmware's I2C loops have no time limit** (read in the
  USB2LPT sources): the byte routines wait for I2CS DONE and leave only
  on BERR, and the addressing waits for a STOP to finish. The EEPROM
  request is answered inside the control request, so an I2C transfer
  that never finishes (a slave holding SDA low after losing step with
  the master) hangs the 8051, and every control request after it times
  out: what was seen after the halt test above (an EEPROM read failing
  at 0423h, then RAM reads timing out). Not proven; what upset the bus is
  not known. Its CLEAR_FEATURE(ENDPOINT_HALT) handling is right (EPxCS
  from the endpoint number, STALL cleared, toggle reset through TOGCTL).
  So the burner now reads the EEPROM once per adapter place and keeps
  the image (`server/README.md`): second and third claims and a
  reconnection compared with the kept image ("EEPROM not read"). The
  path that reads it again when the RAM differs from the kept image is
  not tried. The Windows shim still reads it at every connection.
- **The same stall on Windows** (2026-12-06, LT48 stress through the
  DLL over local USB, EP6CS written 01h from a second handle 20 s in):
  no recovery. The next read gave "no reply", every re-entry of the mode
  failed, then every send hit the 120 s write timeout: about 4 min per
  transfer, no Retry / Ignore box (the adapter still answered RAM reads).
  The run ended after 14.5 min, 29,015 transfers, 11 failed; EP6CS 29h
  afterwards (STALL, two replies waiting). USB2LPT.SYS has no request
  that resets a pipe or sends CLEAR_FEATURE (only AbortPipe). Writing
  00h to EP6CS from the host, as the firmware's CLEAR_FEATURE does,
  cleared the bit (28h) but a posted read still timed out with both
  replies left in EP6: the host side's pipe stays halted, so no fix from
  the FX2 side alone. Only a re-enumeration (replug) recovers it.
  Why the sends time out (read in the USB2LPT sources): the main loop
  takes an EP2 packet only while EP6 is not full (EP2468STAT EP2E and
  EP6F), so with both EP6 buffers waiting it takes none, EP2 fills and
  the host's OUT transfers are NAKed. The main loop itself keeps running:
  it polls the setup-data flag and answers control requests (A2h, A3h)
  in `HandleSUD`, and it calls the 0036h hook every pass.
- **Recovery by reconnecting** (2026-12-06, extension 0.28, owner's
  design): the host can set DISCON (USBCS bit 3) with an A3h write, but
  cannot clear it again (the adapter is off the bus), and the stock
  firmware touches DISCON only in its start-up code. So the main-loop
  hook watches DISCON: when set, it holds the main loop for 100 ms
  (Timer 0, the Driver Board still checked; while off the bus the FX2
  raises a USB suspend request, and a configured stock firmware would put
  the 8051 to sleep on it with nothing left to clear DISCON), resets the
  stock USB state as `usb_speed.a51` does (configuration 0, high-speed
  flag clear, USBIRQ cleared) and clears DISCON. The shim sets it when a
  bulk transfer fails, or a reply waits in EP6 and does not come, with
  the adapter still answering XRAM reads. With a STALL injected into EP6
  during the LT48 stress test (Windows, local USB, 60 s): "receiving
  failed" at 20.060 s, the adapter gone at once, back and checked 0.78 s
  later (EEPROM compared, extension still loaded), the failed transfer
  returned code 2, the session entered the mode again, and the rest of the
  run was clean (5,673 planted failing vectors reported exactly; 1
  failure, the transfer hit). EP6CS 04h afterwards. Nothing left in the
  endpoints caused trouble (drained on reconnecting). Not covered: a
  pipe already halted when a process opens the adapter (the extension
  load's leave request still hangs then, as seen on 2026-12-06 with the
  adapter left jammed from an earlier run).
- **What waits in the endpoints survives the reconnect** (2026-12-06,
  extension 0.28, Windows, high speed; scratchpad tool, not in the repo):
  loopback mode entered with RECOVERY_RESYNC (SequenceNumber 0), then
  AssertionCheckIgnoreBits packets numbered 1, 2, ..., one per USB
  packet, with no read posted. The host took 3 packets; the 4th write did
  not complete (aborted). Before DISCON: EP6CS 28h (the replies to 0 and
  1 waiting), EP2CS 10h (request 2 waiting). DISCON set: the adapter was
  gone at the next control request, back and open 359 ms later. Right
  after the reconnect, before any bulk read: EP6CS 28h and EP2CS 10h,
  unchanged. The reads then got `00 00`, `00 01`, `00 02` in order (the
  FX2 ran request 2 once EP6 had room), and nothing more; both endpoints
  empty afterwards. As the USB2LPT sources say: the stock firmware
  resets the endpoint buffers only at start-up, and on a USB reset only
  the configuration and the data toggles. So after a reconnect for a
  halted pipe, a session could carry on: replies complete and in order,
  their SequenceNumbers checked as usual. The shim does not do this yet
  (it drains and fails the transfer).
- **A handle held across a reconnect leaves the adapter unusable**
  (2026-12-06, extension 0.28, Windows 10, high speed; scratchpad tool):
  DISCON set from an open handle, the handle closed as soon as the
  adapter had left: back and usable after 375..484 ms (5 of 5). The
  handle kept open 5 s instead (the adapter is back on the bus by then):
  never usable again (first try). Windows shows the functions as working
  (status OK, problem code 0, a new arrival time, USB2LPT.SYS in the
  stack), but the USB2LPT device interface of MI_00 stays **disabled**,
  so the adapter cannot be found or opened; only an unplug helps. Seen
  first in a soak test of the quiet recovery: the shim held its handle
  while its "recovered" box waited for OK, and the next disconnect came
  meanwhile. So a handle on a gone adapter must be closed before the
  adapter comes back: after a real unplug that is the time until the
  replug. How short a hold still works: not measured. The shim now shows
  its "recovered" box from a thread of its own and carries on.
- **Soak test of the quiet recovery** (2026-12-06, extension 0.28, 1.8 m,
  local USB): `test_shim_stress` 600 s through the DLL while a second
  program set DISCON every 5..15 s (random) and pressed OK on the
  "recovered" box. 51 disconnects, all recovered quietly (box after 833
  ms on average, at most 1016 ms; no Retry / Ignore box, no failed
  connect). The stress test saw 91 failures (not matched to the
  disconnects one by one): the kind expected from a cut transfer, and
  from the transfers after it that found the LT48
  in the middle of the cut command (wrong data with result 1 among them)
  until its resynchronisation, as decided (the shim does not resynchronise
  the LT48, the application recovers; the box says to verify). 59,407 of
  59,425 planted failing vectors reported exactly.
- **The same soak through the burner** (2026-12-06, `u48burnerd` in WSL2,
  the DLL on Windows with USB2LT48_BURNER=127.0.0.1:48480; DISCON set by
  a libusb control request to the device, no interface claimed, so it
  works while the burner holds the adapter): 39 disconnects in 600 s,
  all recovered without a click. Through the burner the shim asks at
  once (no quiet search): the Retry / Ignore box opened each time and
  pressed itself when the burner reported the adapter back, then the
  "recovered" box; from DISCON to that box 3.7 s on average, at most
  6.0 s (local USB 0.8 s), most of it usbipd attaching the adapter to
  WSL again plus the burner's 500 ms settle. Under WSL this needs
  `usbipd attach --wsl --busid 1-3 --auto-attach`: without it the
  re-enumerated adapter stays with Windows and the burner never sees it
  again (WSL only; bare metal or a VM with the device passed through
  gets it back as Linux does). 70 failures in the stress test (1.8 per
  disconnect, as local USB), 18,314 of 18,320 planted failing vectors
  reported exactly. An earlier try stopped at the 7th disconnect: AVG
  ("IDP.Generic", a behaviour detection) suspended `test_shim_stress.exe`
  as its "recovered" box opened; a false positive, excepted by the
  owner.
- **Carrying on with the transfer after a dropout** (2026-12-06, shim
  spec 5.8 "Dropouts"; same soak, extension 0.28, 1.8 m). Local USB: 30
  disconnects in 600 s, all 30 transfers carried on (29 had a failed
  send whose packet had not reached the FX2 and was sent again, 1 a
  failed receive), back 640..703 ms after DISCON, no duplicate reply, no
  SEQUENCE_ERROR, no box; the stress test had **no failures** and
  reported 61,855 of 61,855 planted failing vectors exactly (before:
  91 failures in 51 disconnects). Through the burner (`--resume-wait
  10000`, usbipd `--auto-attach`): 29 disconnects, every one carried on
  by the burner's log (28 resent, nothing lost, every reply's
  SequenceNumbers matched), adapter back after 1.8..6.5 s; but the
  stress test saw **10 failures** with result 1, in 8 bursts, each in the
  first transfers after a disconnect: the version string without its
  first character ("abTool-48 ..."), echo38 wrong from pair 0, ArrayTest
  replies whose CheckBitsActual is the vector count (the LT48 one byte
  out of step); 19,942 of 19,945 planted vectors exact. Since the
  protocol between the PC and the FX2 checked out, the LT48 took a byte
  more or less than the FX2 sent. Found: a USB suspend during usbipd's
  handover makes the LT48 take one byte the FX2 never sent ("The phantom
  strobe of a USB suspend", below). Linux never suspended the device
  (power/control "on", runtime_suspended_time 0); the suspend comes on
  the Windows side of the handover. Locally Windows keeps USB2LPT.SYS,
  and nothing was lost.
- Measuring trap: `u48burnerd -v` logs two lines per request; with the
  log on `/mnt/c` under WSL every call took 2.4 ms (and `status` 1.3 ms),
  hiding the real figures. Time the burner without `-v`.
- **DataMan-48 under Wine through the burner** (owner ran it; "worked
  beautifully"): the shim chose the burner by itself; first KP_OPEN with
  the LT48 reset (claim 0.28 s, enter 0.61 s), KP_CLOSE, a second KP_OPEN
  without reset, as on Windows. 443 transfers in 47 s (mostly TT 34, 36,
  25, 1D, 37, 3D), all returning 1 except two TT 25 that found the LT48
  still busy right after a TT 25 with parameter 99 (code 2, first wait),
  each retried at once by the application with success: its own retry, as
  on Windows. It ended without KP_CLOSE; the DLL closed the session at
  process exit and the burner released the adapter.

## Firmware microcode (EP2 OUT → EP6 IN)

| Byte 1 | Byte 2 | Effect | Reply |
|---|---|---|---|
| 00–07 | value | OUT base+0…+7 (+5…+7 same as +4, EPP data) | – |
| 08–0F | value | OUT +400h…+407h (0C–0E direction "backdoors", **0F feature register**) | – |
| 10–1F | – | IN from the same registers | 1 byte |
| 20 | n | busy-wait, n+1 loop passes of **~1.33 µs measured** (source says 1 µs or 4 µs) | – |
| ≥ 21 | ? | user hook `usr2f` at 002Fh (stock: discard rest of packet) | ? |

Built-in commands take **~5.4 µs each** plus ~26 µs per packet on the FX2
(measured, see OVERLAPPED below); there is no conditional or polling command.

## Hooks and free memory

| Address | Stub | Called |
|---|---|---|
| 002Fh `usr2f` | `SETB C; RET` | opcode ≥ 21h (bulk and HID paths) |
| 0031h `usr31` | `SETB C; RET` | unknown EP0 request |
| 0036h `usr36` | `RET` | every main-loop pass |
| 0039h–0FFFh | free | user code (main firmware starts at 1000h) |
| 1DDDh–3FFFh | free | after the main firmware (code to 1DDCh, its EP0 reply buffer 1DDDh–1DE4h); the extension's code is at 2800h from v0.15 |

Code and XDATA share the FX2's RAM, so A3h writes can load code at runtime.

### The stock firmware against the boot EEPROM (2026-11-29)

The boot EEPROM holds the stock firmware as a Cypress C2 image (header
`C2 C0 16 B3 06 00 00 01`: VID 16C0h, PID 06B3h, DID 0000h, configuration
01h; records 0000h-0007h, 002Fh-0036h, 1000h-1DDCh in 1,023-byte pieces,
3,565 bytes; last record writes CPUCS). `IOCTL_VLPT_EepromRead` with only a
WORD address (wIndex 0) reads it: the firmware picks the boot EEPROM and its
address length itself (`EReqInitBoot`). Reading 4 KB takes about 140 ms,
comparing it with RAM (`IOCTL_VLPT_XramRead`) 16 ms.

The stock firmware rewrites parts of itself (its source calls it
self-modifying), so RAM differs from the image in known places: the LCALL
targets at `PatchW` (11CBh-11CCh) and `PatchR` (11EAh-11EBh), set before
every long EP0 transfer, and on revision-2 boards seven LED bit addresses
set at start-up (`PatchCode`). 002Eh (`Scratch`, EEPROM transfers) and the
EP0 reply buffer 1DDDh-1DE4h are variables outside the image. On the
development adapter (revision 3 or later) with extension v0.15 loaded, an
unmasked comparison differed in exactly these bytes: the hooks 002Fh-0030h
and 0036h, and 11CBh-11CCh, 11EAh-11EBh. The shim and the loader compare
with those skipped (shim spec section 2, step 6).

## Cautions

- **Feature register (opcode 0Fh, port +407h) is written to the boot EEPROM**
  at FFFBh on every change (blocks the main loop ~5 ms). Set once, never in
  the hot path. Bit 6 `DirectIo` disables all inversions.
- Pin mapping depends on board revision (detected via the IOA.6/IOA.7
  bridge). Rev.3+: data = Port B, status = IOD.7–3, STB/AF/SEL = GPIF
  CTL0–2 (`GpifIdleCtl`), INIT = IOA.2. Check against the hardware
  description.

## Measurements (2026-11-23, usb2lpt_probe, development adapter)

Firmware: XRAM fingerprint matches `USB2LPT2.A51` exactly (date 2011-09-22,
`LJMP 1901h`, all three hooks still stock). 0008h–002Dh hold random RAM
contents, as expected (not loaded at boot).

Feature register = **05h: OCData + OCControl set** (open-collector emulation
on data and control lines, stored in EEPROM). DirectIo off. Port D direction
07h (PD0–PD2 driven as simulated grounds).

| Test (300 runs) | min | median | p99 | max |
|---|---|---|---|---|
| 1 IN, round trip | 52 µs | 100 µs | 250 µs | 330 µs |
| 60 IN in one packet | 382 µs | 460 µs | 617 µs | 835 µs |
| 30 × wait(0), OUT only | 53 µs | 186 µs | 234 µs | 270 µs |
| 4 × wait(250) + 1 IN | 1122 µs | 1454 µs | 1574 µs | 1600 µs |

Derived:
- USB round trip through USB2LPT.SYS: **~100 µs median, ~250 µs at p99.**
- Stock microcode: **~6.1 µs per IN command** on the FX2 (first estimate;
  the later two-series fit separates it into ~26 µs per packet + ~5.4 µs
  per command).
- Opcode 20h: **~1.33 µs per count** (consistent with a 16-cycle loop at
  12 MIPS, not the 12 cycles the source comment assumes). Use a hardware
  timer, not instruction counting, for timing in the extension.
- OUT-only packets are paced by firmware processing time (EP2 is NAKed
  while both buffers are busy), not by USB.

## OVERLAPPED I/O (2026-11-23, `usb2lpt_probe --overlapped`)

- OutIn with OVERLAPPED returns ERROR_IO_PENDING and completes later: works.
- 8 requests in flight, 37 rounds (296 requests): every reply paired with its
  request (length and contents checked).
- Time per 1-byte status read by requests in flight: 1 → 117 µs, 2 → 56 µs,
  4 → 38 µs, 8 → 28 µs. Pipelining small packets is worth ~4×.
- Packets of 60 status reads: 1 → 479 µs, 2/4/8 → 351 µs per packet. Large
  packets are FX2-bound from depth 2 (double-buffered EP2).
- Fit of both: **~26 µs fixed per packet + ~5.4 µs per stock opcode** on the
  FX2. Pack packets full; 2–4 in flight is enough.
- No cancel routine: CancelIoEx has no effect (tested). A request whose reply
  never comes is finished by IOCTL_VLPT_AbortPipe(1) with error 995; the pipe
  works normally afterwards (tested).
- Driver bugs in AbortPipe: pipe index not range-checked (pass only 0 or 1),
  and it requires an OUTPUT buffer of >= 4 bytes although it only reads the
  input buffer (error 87 without one).
- A missing reply shifts all later replies by one request (the next reply goes
  to the oldest pending IN). Recovery: abort the IN pipe, then resync.
- If the stuck request can't be aborted, closing the handle hangs until the
  adapter is unplugged (seen once, before the output-buffer workaround).
- XRAM 0008h–002Dh changed slightly after a power cycle (random RAM, as
  expected): the extension's check byte is needed.

## Decoupled reads (2026-11-23, test E)

- OutIn works OUT-only (pure write) and IN-only (pure read).
- Pool of 4 IN-only reads with 512-byte buffers: 200 replies of 1–512 bytes,
  each read completed alone with the exact length (short packet ends it; a
  full 512-byte packet fills it). No waiting for more data.
- AbortPipe(IN) at shutdown finished all 4 posted reads.
- Design adopted: OUT-only requests, posted read pool, match by sequence
  number. Read buffer = exactly one max packet. Full-speed caveat: avoid
  replies of exactly 64 bytes (or send a ZLP) if the buffer stays 512.

## USB speed, and opening an adapter twice (2026-12-04)

- The adapter runs at high speed here (USBCS = 82h). Before this date the
  shim posted 512-byte reads at full speed too, which a reply of exactly 64
  bytes would not have completed; it now posts reads of one packet.
- USB2LPT.SYS ignores the share mode: a second CreateFile with share mode 0
  succeeds while the first handle is open. The shim and the tools keep each
  other out themselves (shim spec section 2, "One program per adapter").
  Tried: a loopback stress run and a DLL session were not disturbed while
  other tools and a second DLL instance were refused.
- A program killed with reads posted stays in the process list until another
  program aborts them, or the adapter is unplugged. GetExitCodeProcess
  already gives its exit code then, while a process still in its
  DLL_PROCESS_DETACH gives STILL_ACTIVE. The next program therefore takes the
  adapter over. Tried: DLL programs killed idle and during LT48 transfers,
  then a tool or the DLL started; the killed process was gone afterwards.
- 8 hours of this (2026-12-04), extension v0.27, changing between high and
  full speed: 140 programs killed during LT48 transfers, each adapter taken
  over by the next program and each killed process gone; 29 second programs
  refused; LT48 stress 4 h 40 min at high speed and 2 h 20 min at full speed,
  every byte checked, no failures. One timing check of `test_shim_hw` failed:
  KP_OPEN after KP_CLOSE took 704 ms, against 281..323 ms in 70 runs
  afterwards. No timeout in the shim is that short. Probably the virus scanner
  (not proven): AVG had updated itself 3 hours earlier, during the run, and
  was waiting for a restart of the PC.

**Full speed on the real adapter** (2026-12-04). `tools/usb2lt48_speed`
makes the FX2 connect again at full speed: disconnect (USBCS.3), CT1
(E6FBh) bit 1 set, so it does not chirp for high speed, connect. The stock
firmware's HighSpeed flag (bit 18h) must be cleared too: a USB reset does
not clear it, and it picks the descriptors. EP2 OUT and EP6 IN stay the
same, with 64-byte packets.

- Extension self-test passes, with a reply of exactly 64 bytes.
- Loopback stress: 60 s of mixed packets (70,915) and 10 s of full ones
  without faults; injected lost packets all recovered.
- Throughput, loopback: 51 KB/s out and 38 KB/s in with mixed packets
  (high speed the same day, 10 s: 68 and 52), 73 KB/s each way with full
  packets.
- With the real LT48 through the DLL: `test_shim_hw` passes, and
  `test_shim_stress` ran 10 minutes: 65 million strobes, every byte checked,
  no failures, all 59,200 planted failing vectors reported exactly.
- Time per strobe, full speed against high speed (60 s run the same day):
  Echo Many 8.02 / 6.00 us, test vectors 9.23 / 7.20 us; the short calls
  were not slower (echo23 63 / 83 us).
- Switching back to high speed works the same way, without unplugging.

## Stress test in loopback (2026-11-25, `usb2lt48_stress`, extension v0.3)

- Mixed packets (random operations plus edge sizes 4, 5, 63, 64, 65,
  255..258, 511, 512 bytes each way), depth 4, 60 s: 28527 packets,
  6.5 MB out and 4.9 MB in, every reply byte correct; no lost, repeated or
  reordered packets, no timeouts.
- Full packets (512 bytes out, 512 back, 504 strobes): 256 packets/s,
  131 KB/s each way, the same at depth 1, 2, 4 and 8. The limit is the
  FX2: ~3.9 ms per packet, ~7.7 us per strobe in the v0.3 loopback loop
  (not optimised; the pin loop will be written separately with cycle
  counts). Mixed packets: ~110 KB/s out.
- Fault injection (every 100th packet with PacketLength 0): each one
  answered BAD_PACKING; the packets in flight behind it (a = 0, expected a
  now 1) were discarded without replies, as the "a" bit rule says; recovery
  (AbortPipe(IN), drain, RECOVERY_RESYNC) worked every time, ~0.2 s each.
- Reply latency at depth 4 (submit to completion, so including the queue):
  mostly 2-50 ms with mixed packets, max ~41 ms.
- Long run (mixed packets, depth 4, seed 1458102092, 12948 s = 3.6 h):
  6,153,395 packets (475/s), 1.41 GB out and 1.06 GB in at a steady
  109/82 KB/s; every reply correct, no lost or unexpected replies, no
  error codes, timeouts, failed calls or recoveries. Reply latency mostly
  5-50 ms; 30 replies took 50 ms or more, the longest 108 ms (the stress
  test's read timeout is 2 s).

## Simulated Busy and BUSY_TIMEOUT (2026-11-25, extension v0.4)

- Loader self-test on the adapter, timed by the PC: BusyDurationTimeout
  25000 with a Busy that never clears ended in BUSY_TIMEOUT after 100 ms
  (25000 × 4 µs); a second wait timed out at "over" (StrobeCount 0) after
  another 100 ms; LoopbackBusyDuration 60000 µs with 5 strobes took 300 ms.
  Clearing the Busy and sending the remaining strobes resumed correctly.
- Stress tool, no faults in any run:
  - plain loopback, 10 s: 350 packets/s (v0.3: 475). Full packets: 186/s,
    95 KB/s each way, ~10.6 µs per strobe (v0.3: 7.7), because every read
    opportunity now goes through the Busy wait;
  - `--busy 20` (64..128 µs per strobe after rounding to 64 µs steps),
    20 s: 574 packets, all correct, latency up to 0.37 s at depth 4;
  - `--inject-timeouts 50`, 20 s: 58 injected BUSY_TIMEOUTs (Busy never
    clears, 1 ms timeout), each detected after >= 1 ms and recovered;
    174 packets in flight behind them discarded, as the "a" bit rule says;
  - `--busy 100 --inject-timeouts 20 --inject-faults 37`, 30 s: 36
    injected faults of both kinds recovered, all other replies correct.

## First contact with the LT48 (2026-11-25, extension v0.5)

Driver Board straight on the LT48 (no cable), ZIF socket empty, LT48
firmware 2.20. Packets sent by hand with `tools/usb2lt48_send`.

- Pin mode without power (loader self-test), power-up with detection
  (PD0 follows nStrobe, PD2 high: SUCCESS, 2 ms) and leaving (power down,
  pins handed back to the stock firmware) all work. With the board
  powered for several seconds, the monitoring never tripped falsely.
- **BackMux polarity: pin 17 high selects BackData bits 3..0, low selects
  bits 7..4.** Found with Echo Single Byte (4Ch): with the opposite
  assumption 12h came back as 21h. The parallel interface spec's line
  "Bit 3 if BackMux = 0, Bit 7 if BackMux = 1" matches the PC register
  bit, which is inverted to pin 17 (its section 4 table), not the pin.
- Reply framing, as seen with 4Ch and 4Dh: the reply register keeps its old
  value through the opcode and Di strobes; Do is readable after the strobe
  of the Do position (a padding byte), and equals Di.
- Set LEDs (40h, 07h): all three LEDs on, as seen on the LT48.
- Firmware Version String (51h, AAh, 55h, then padding): length 21h, then
  "LabTool-48 Firmware Version 2.20" and a zero byte.
- Echo Many Bytes (4Dh) with 127 pairs (254 strobes, all byte values
  spread over the range): every byte returned exactly. One operation took
  5 ms round trip, about 19 us per strobe (v0.5 loop not optimised; the
  emulator predicts 20 us).

## First run of the application through the shim (2026-11-25)

DataMan-48 (the owner's copy; the LabTool-48 installer was not at hand)
started with `usb2lt48_run.exe` and `USB2LT48_LOG`, extension v0.5, ZIF
socket empty. It found the programmer and showed the LT48 firmware ID.

- **IOCTL_55 (card lock) must return a non-zero hCard.** With hCard left
  at 0 the application tried the lock three times and gave up before
  KP_OPEN. The 177-DWORD buffer has the layout of Jungo's public
  WD_CARD_REGISTER (WD_CARD with 20 items of 7 DWORDs, then
  fCheckLockOnly, hCard, dwOptions, cName[32], cDescription[100]), and
  Jungo's WD_CardRegister example treats hCard == 0 as a failed lock
  (now in driver spec 3.3). The shim now
  returns 1, 2, ... at DWORD 142; IOCTL_2A passes it back.
- Order seen: DO_LICENSE (on a second handle, closed again), version,
  card lock (one item: I/O 378h, 3 bytes, exclusive), two port reads,
  KP_OPEN LTKP1 (timeout 20000), TT 2F twice, KP_CLOSE, card unlock; then
  lock and KP_OPEN again, TT 2F and the real transfers (fixed TTs 1D/25,
  2E, 36, 37). The shim left and re-entered USB2LT48_MODE cleanly in
  between.
- Every transfer returned 1. RequestSize comes back as 0xFFFF, as in the
  driver spec's loops.

## LT48 stress test and the command interpreter (2026-11-26, extension v0.7)

`test_shim_stress` (shim/test): random rounds through the DLL, every byte
checked: Echo Many with TT 38 (status images) and as TT 2D test vectors
(random CheckBitsIgnore, one planted failing vector in every other round),
the version string with TT 2E and TT 35, Echo Single with TT 23.

- 14 minutes: 398,000 rounds, 65 million strobes, no failures; every
  planted failing vector reported at exactly its position (CheckFailed,
  RequestSize, BufferPtr, the errant byte). About 11.7 us per strobe on
  the big transfers, through the DLL and USB.
- Then the USB cable was bumped: the adapter left the bus and every
  transfer failed at once with code 2 (no hang). After the reconnection
  the extension was still in RAM (a USB reset, no power loss), but stale
  replies were queued in the FX2. The loader's leave retry made it worse:
  each retry read one stale reply and added a request of its own, so the
  self-test then got every reply one or two late. Fixed: the loader drains
  the queue (`usb2lpt_drain`, an IN-only read until none comes within
  100 ms) after opening and before each try.
- 4 hours (seed 368348671, 2026-11-26): 6.72 million rounds, 1.106 billion
  strobes, no failures; 1,004,650 planted failing vectors, all reported
  exactly. Throughput stayed flat over the whole run (about 76,000 strobes
  per second in every 10 s interval):

  | Round   | Rounds    | Strobes     | us/strobe |
  |---------|-----------|-------------|-----------|
  | echo38  | 2,015,919 | 526,006,864 | 11.99     |
  | vectors | 2,015,983 | 526,231,232 | 12.00     |
  | ver2E   |   671,226 |  24,835,399 | 26.88     |
  | ver35   |   671,771 |  24,855,527 | 26.86     |
  | echo23  | 1,342,758 |   4,028,274 | 107.58    |

  The short rounds are dominated by USB round trips, not by the strobes.

The LT48's command interpreter (from the owner, and probed). The Busy rule
and T_sreset are now in the parallel interface spec (sections 5.1, 7).

- Busy clears when the LT48 takes the byte, before the command runs. A
  long command (a Delay, a reset) therefore shows as a long Busy on the
  next byte, as seen with the Delay command (4F).
- Each strobe is either a read (the MCU takes the PC's byte) or a write
  (the MCU puts out a reply byte), never both; both clear Busy. The FPGA
  loop is different: it reads and writes on one strobe.
- A byte with nCommand high after a command has finished goes to the FPGA
  (parallel interface spec, section 6), which answered FEh (bit 0 = 0:
  the pin matches; bits 1..7 undefined). Seen 963 times when a test sent
  one strobe too many after the version string, with D0h on the data
  lines: an FPGA write to socket pin 52, which does not exist. Probed again
  with 50h: that one was an FPGA write to socket pin 20, driver enabled,
  low, with the ZIF socket empty and no supply rails set; the soft reset
  below reloaded the FPGA.
- 50h alone as a command byte (nCommand low): taken (the reply register
  kept the previous byte), no long Busy on the next byte, the next Echo
  correct: without AA 55 the soft reset does not act.
- 50 AA 55: the three bytes are taken at once; the next byte (a NOP)
  waited 239 ms for Busy, then an Echo was correct and a further NOP took
  no time. The owner's analysis expected about 2 s (FIXME: why only
  239 ms; power-on reset may do more).
- Padding: D0h, as the vendor's application and for the reasons in the
  parallel interface spec, 5.1 (harmless as an opcode and as FPGA data).
  00h is not safe: as FPGA data it drives socket pin 0 low.

## Pin timing sweep with the LT48's own test handlers (2026-11-26, v0.7)

`tools/timing_sweep.py`, `shim/test/test_timing.c`, handlers in
`firmware/lt48_test/lt48_timing.a51` (LABTOOL_OP_71 receive check, 72
send check; results in LT48 internal RAM 70h..7Eh). Test plan 7.2,
"margin test".

**LABTOOL_OP_39 and 3A take Count + 1 bytes** (firmware 2.20). The
parallel spec's symbol table calls their Nl,Nm a "Count", but a count of
1 wrote two bytes (4100h and 4101h both 5Ah) and read two bytes, with the
LT48 in step afterwards. So Nm:Nl is the number of bytes minus one, like
Nn of the other opcodes. The owner: the LT48 uses counts minus one
everywhere. Now stated for all counts in the parallel spec, section 8.

Found the hard way: the first handler load sent Count = 340 for 340
bytes, so the LT48 took the next command's opcode (3Ah) as data and fell
out of step. The bytes after that were taken as commands, by the byte
stream most likely 2A (Pulse VHH2, P1 55h, Tu 0), 55 (current limit DAC,
Vc 0) and 41 (Start/Stop Oscillator), then FPGA writes; the read-back
was all FFh. ZIF socket empty, no supply rails set. Recovered with
LABTOOL_OP_49 AA 55 (Panic), then a soft reset (50 AA 55); version string
and echo correct afterwards. The test program now reads the code back
before anything runs it, and puts RET at both entries if it differs.
Lesson: an untried command with a length field is tried first with a
data-mode byte after it, so that a wrong length goes to the FPGA.

Method:

- A firmware variant per step, one delay changed by `/DEFINE:SET_...`
  (exact FX2 cycles, `DELAY_CYCLES`). Only the burst runs on the variant:
  the opcode 71h or 72h (command mode, from the idle data FFh, so its bits
  only fall), then data mode only. Loading the handlers, clearing and
  reading the results run on the default firmware: a lost strobe inside
  an ordinary command would make the bytes after it opcodes.
- Strobe width: receive check, TT 2C (the wait loop), patterns 00/FF
  (all data bits rise together), 55/AA, a count. The LT48 counts strobes
  and compares every byte.
- T_back, T_mux: send check, TT 2E (the read loop), replies 0F/F0, 5A/A5,
  3C/C3: the nibbles differ and both change on every byte.
- Controls on the default firmware (`test_timing controls`): a damaged
  byte is reported at its index; announced-but-missing strobes end in the
  handler's timeout with the exact count, for both checks. All pass.

Results, Driver Board plugged straight into the LT48 (label "direct"):

| Delay | Shipped | Swept | Failures | Lowest pass | At the FX2 pins then |
|---|---|---|---|---|---|
| STROBE_LOW_CYCLES | 8 | 0..8 | 0 | 0 | strobe low 2 cycles (167 ns) |
| BACK_DATA_CYCLES | 11 | 0..11 | 0 | 0 | Busy seen low to nibble 6 cycles (0.5 us) |
| BACK_MUX_CYCLES | 8 | 0..8 | 0 | 0 | BackMux to nibble 6 cycles (0.5 us) |

3 patterns x 20,000 strobes per step, 1.92 million strobes. Then all three
at 0 together: 20 rounds x 6 patterns x 20,000 = 2.4 million strobes, no
failures. So with no cable the instructions around each pin change are
enough; the delay loops add nothing needed. Not yet known: what a cable
needs (rerun with `--label`), and the margin at the LT48 end (CRO).

**10 m cable** (Driver Board to LT48; label "10m"). Here the test fails,
and the failures name one window: nStrobe released to the first Busy
sample. It had no delay of its own (at least 13 cycles of work, 25 in the
wait loop), so `SEND_EXTRA_CYCLES` was added (shipped 0, the shipped code
unchanged); it applies before each loop's first Busy sample and on
entering `wait_on_pins`.

- First contact (NOP and echoes of 52h/D0h only) on a slow base, every
  delay 120 cycles: 500 of 500 right. Shipped delays: 500 of 500. All
  three delays 0: 16 of 500 wrong (D0h read as D2h).
- A first sweep held the other delays at the slow base and passed
  everywhere: a 10 us send window lets the LT48 answer before the FX2
  looks, so short nibble delays never show. The sweep now keeps the
  others at their shipped values (`--others`); `--base` is only for the
  command-mode phases.
- Send delay at 0..2 extra cycles (others shipped or 0) fails: the LT48
  counts 15..20 fewer strobes than the FX2 sent (the FX2 saw the old "not
  busy" before the slow rising edge reached the LT48, and strobed again),
  and after the slip about half the reads are wrong. With long nibble
  delays but no send delay: exactly one wrong read per USB operation (20
  per 5,000 strobes), at the wait after an operation's last strobe, which
  comes sooner after the release than the waits in the loop.
- From 3 extra cycles (wait loop: 28 cycles, 2.3 us from the release to
  the first sample) every pattern passes, whatever the other delays.
- With the send delay at 4: strobe_low, back_data and back_mux each pass
  from 0. All three at 0 with send 4 together: 10 rounds x 6 patterns x
  20,000 = 1.2 million strobes, no failures.

So on 10 m only the send window needs time, about 3 cycles more than the
code gives; how much margin to add over that is open (CRO, other cables).

## Unplugging and bumping the cable (2026-11-27, extension v0.8)

The LT48 stress test through the shim with reconnection
(`shim/README.md`, "When the adapter disappears"), three faults by hand:

| Fault | Seen as | Recovery | Extension |
|---|---|---|---|
| Bump (out and straight back in) | a read failed with Win32 error 31 | found quietly after 391 ms, no box | still loaded (no power loss) |
| Unplug, a few seconds | read failed, error 31 | box; Retry pressed by itself on plugging in | lost: loaded again |
| Unplug, a few seconds | write failed, error 31 | box; Retry pressed by itself on plugging in | lost: loaded again |

- The failing call reports ERROR_GEN_FAILURE (31), not
  ERROR_DEVICE_REMOVED (1617) as the driver source suggests for later
  calls: the request was already in flight when the adapter went. The XRAM
  probe after the failure is what tells a gone adapter from other errors.
- Exactly one transfer failed per fault (result 2); the 137,849 transfers
  of the run otherwise all succeeded, and the version string and echoes
  were right again straight after each fault.
- No button was pressed: the box closed itself when the adapter was
  plugged in again (the watcher thread).
- Started without the adapter: the box asked at KP_OPEN and closed itself
  when the adapter was plugged in; the extension was loaded and the run
  went on normally.
- Unplugged, then Ignore: every later transfer failed at once (result 2),
  no more boxes, until the program closed. Each failed transfer still
  went through the session (two tries at entering the mode, five log
  lines, errors counted several times; 900,000 log lines). Since then a
  transfer fails before the session while the adapter is absent.
- Unplugged, Ignore, plugged back in (after that change): the plug
  contacts bounced (gone with error 31, back after 312 ms, gone again
  with error 433, ERROR_NO_SUCH_DEVICE), then the box, Ignore. 851,620
  transfers failed at once, one log line each (the stress test does not
  pause when transfers fail). Plugged back in: found quietly, extension
  loaded, mode entered, the run went on to Ctrl+C.
- **The LT48 can be left out of step.** The transfer cut by the unplug was
  the data of an Echo Many (TT 38 after TT 20 "4D"), so the LT48 was still
  waiting for Echo Many bytes. After reconnecting, the next bytes went to
  that command: the version-string length came back 55h instead of 21h
  and an echo of FEh came back 4Ch. The stress test's own resynchronising
  put it right within a round; an application would not. Decided
  (owner): a USB fault is made to look like a pulled parallel cable (a
  timeout at the first unconfirmed wait; since 2026-12-07 only an
  unrecoverable one, shim spec 5.8 "Errors": a dropout that leaves the
  FX2's state intact carries on) and recovery is left to the
  application, which has its own mitigations for that. Resynchronising in
  the shim was considered and dropped: the application's soft opcodes make
  the length of a cut command unknowable. A fault during programming most
  likely spoils the device anyway, which the application's verify has to
  catch.
- With the OK box for a quiet recovery: unplugged and straight back in,
  the adapter was back after 1,703 ms (extension lost and loaded again,
  so the FX2 had lost power), the box with the data warning appeared, one
  transfer failed, and the run went on to the end.
- A bump can keep the FX2 powered (extension in RAM, stale replies
  drained); a real unplug loses the extension.

### Unplugging while idle: the watcher thread (2026-11-29, extension v0.18)

The shim's watcher thread looks at the adapter twice a second while no
IOCTL runs (`shim/README.md`, "When the adapter disappears"). Scratch
harness through the DLL, NOPs (TT 1D) with message boxes for the owner,
`USB2LT48_LOG` on:

- **Unplugged and plugged back in between two NOPs:** the posted reads
  failed with Win32 error 995 (ERROR_OPERATION_ABORTED; an XRAM read
  confirmed the adapter had gone), the handle was closed quietly; once it
  was back the watcher connected again (EEPROM check, extension 0.18
  loaded again: the FX2 had lost power), and the next NOP entered the
  mode first (flags 001B: no LT48 reset) and took 16 ms. No box.
- **Still unplugged when a NOP came:** the quiet search found it after
  1,562 ms (plugged in within 2 s): no box, the NOP ran. Left out longer:
  the Retry / Ignore box "The USB2LPT adapter is disconnected." (nothing
  about a failed operation), Retry pressed by itself on plugging in, the
  NOP ran (9.6 s in all) and succeeded, and no OK box followed.

## The scope over USB (2026-11-27, OWON VDS6104A)

For the pin timing measurements (test plan 7.3). No command manual was
found (searched: OWON's PC-scope and handheld manuals, other makers'
SCPI lists); everything here was found by trying.

- USB ID 5345:1235, a USBTMC device (class FE/03/01). Works with NI-VISA
  and pyvisa: resource `USB0::0x5345::0x1235::<serial>::INSTR`. `*IDN?`
  gives `OWON VDS6104A <serial> V2.0.2.011`. OWON's own PC program talks
  to it too.
- OWON's command dialect, not the common `:CHANnel1:` / `:TIMebase:`
  forms. Unknown commands get no answer at all (a read then times out),
  not an error.
- Answered (values as the scope was set): `:HORIzontal:SCALe?` 200us,
  `:HORIzontal:OFFSet?` 0.00, `:CH1:SCALe?` 50.0mV, `:CH1:OFFSet?`
  2.000000e+00 (divisions), `:CH1:COUPling?` DC, `:CH1:PROBe?` 10.0,
  `:ACQuire:MODE?` SAMPle, `:ACQuire:DEPMEM?` 10K, `:TRIGger:STATus?`
  AUTO, `:TRIGger:TYPE?` SINGle, `:TRIGger:SINGle:EDGe:SOURce?` CH1,
  `:TRIGger:SINGle:EDGe:SLOPe?` RISE, `:TRIGger:SINGle:EDGe:LEVel?`
  0.000000e+00, `:TRIGger:SINGle:SWEep?` AUTO.
- No answer: `:WAVeform:FORMat?`, `:ACQuire:SRATe?`, `:MEASure...`,
  `:DATa:WAVe:SCReen...`.
- Setting works with the same names without `?`; read every value back.
  Values must be written in the scope's own table form: `1.0ms` took,
  `2ms` and a `1ms` sent right after other settings did not.
- **The volts per division (`:CHn:SCALe`) count at the scope's input,
  before the probe**: with a 10x probe (`:CHn:PROBe?` 10.0), `100mV` is
  1 V per division at the tip. Offsets (`:CHn:OFFSet`) are in divisions.
  The trigger level (`:TRIGger:SINGle:EDGe:LEVel`) seems to be in volts at
  the tip (1.5 triggered on a 0..3.5 V edge around 1.4 V).
- Only one program at a time: with OWON's PC program open as well, reads
  failed (VI_ERROR_INP_PROT_VIOL) and the scope then answered nothing,
  not even `*IDN?`, until its USB cable was unplugged. The scope has no
  screen of its own.
- **Waveform readout:**
  1. `:WAVeform:BEGin CH1` (needed first; without it the preamble query
     gets no answer);
  2. `:WAVeform:PREamble?`: `#9000001024` and 1,024 bytes of binary
     header, not decoded yet;
  3. `:WAVeform:RANGe 0,100`: the samples to read (start, count);
  4. `:WAVeform:FETCh?`: `#9` + nine digits of length, then 2 bytes per
     sample (100 samples gave 200 bytes);
  5. `:WAVeform:END`.
- Scaling: each sample is a little-endian 16-bit value whose high byte
  is a signed 8-bit ADC reading, 25 counts per division, 0 at the centre
  of the screen (so with offset -3 divisions, 0 V reads -75). Checked
  against a 0 V and a powered 3.3 V line: they read about -72 and +15,
  so 3.5 V; good to a few percent, not more (no reference source).
- With 10K memory and 1 ms per division one sample is 2 us (20 ms in
  all, twice the screen width): found from the extension's Driver Board
  check, which pulls PD0 low every 1,024 us, 512 samples apart. The
  trigger point is sample 5000.
- The 1,024-byte preamble is binary; the memory depth (10000) is at
  offset 34. The rest is not decoded.
- **`:HORIzontal:SCALe` ignores some spellings without an error**
  (2026-11-29): `1ms` and `2ms` were ignored, `1.0ms` and `500us` taken
  (`20us`, `20ms`, `200ms`, `500ms` had worked before). Always read the
  scale back. From about 100 ms/div the scope rolls (`:TRIGger:STATus?`
  SCAN): the first samples of a read are then seconds old, so a "live"
  reading after a change shows the past.

### Driver Board power-up and power-down (2026-11-27, test plan 7.3 C)

Probes on the Driver Board's FX2 connector pins (solder side): CH1
pin 22 GluePwr (PD1), CH2 pin 21 PD0. LT48 connected and powered, no
cable, extension v0.8. Mode entered with DRIVER_POWER (`31 03 03 00`)
and left (`31 02 00 00`), each a single-shot capture at 2 us per sample.

- **Power-up:** GluePwr leaves 0 V about 50 us before the trigger, is at
  1.3 V at the trigger, 2.9 V after 100 us, 3.3 V after 140 us, and
  settled (about 3.45 V, the FX2's high level) from about 300 us. The
  starting slope (about 25 mV/us into 1.3 uF) means about 30 mA from
  PD1, far more than the 4 mA the hardware description's estimate
  assumes (1.1 ms). The 2 ms wait has a margin of about 7 times.
- Before power-up PD0 rises and pulses for about 200 us: the detection
  checks (PD0 follows nStrobe through the 100K resistor).
- **Power-down:** GluePwr falls from 3.5 V to 0.8 V in about 60 us and
  to 0 V within about 120 us. The 2 ms before detection may run again has
  a large margin as well.
- PD0's own edges are fast (a few us): that was the "90 % in 5 us" seen
  in OWON's program, not GluePwr.
- Glitches on the LT48 inputs while GluePwr ramps: none (next item).

**No glitches on nReset or nStrobe (2026-11-29, extension v0.17).** CH1
GluePwr (FX2 connector pin 22), CH2 the base of the LT48's reset
transistor (inside the LT48; it goes low whenever the LT48 starts a
reset), CH3 nReset (pin 14), CH4 nStrobe (pin 1), all at the LT48 end
of the 1.8 m cable; LT48 powered, ZIF socket empty. Mode entered with
DRIVER_POWER (`31 nn 0B 00`: detection checks, then power-up) and left
(`31 nn 08 00`: power-down, then the pins back to the stock firmware).

- Single captures triggered on GluePwr, rising and falling, over 1 ms
  (100 ns per sample) and 10 ms (1 us per sample): nReset, nStrobe and the
  base moved only by noise (about 0.15 V), on both edges.
- Hardware trigger on nStrobe falling below 4.0 V, then on nReset, each
  over 10 enter/leave cycles: it never fired. The same trigger fired at
  once on a real strobe (the NOP of an LT48_RESET, about 3.1 us low), so it
  works at that level and catches pulses narrower than a sample.
- So switching the Driver Board on and off neither resets the LT48 nor
  strobes it. This matters since a KP_OPEN after KP_CLOSE in the same
  process powers the board down and up without an LT48 reset. Not covered:
  a dip narrower than a sample that stays above 4.0 V, far above the
  74HC14's input thresholds; on nReset the 5.4 us debounce would also
  filter out very short glitches.

**Driver Board check (monitoring), PD0's return.** One probe, CH1 on
pin 21 of the FX2 connector (PD0), board powered, trigger PD0 falling,
2 us per division (4 ns per sample: 10K samples over twice the screen
width, as at 1 ms).

- PD0 is driven low for about 280 ns (70 samples; the firmware's 3
  cycles, 250 ns, plus the edges), then released.
- It comes back through the 100K resistor from nStrobe as an RC curve,
  measured from the release: 1.5 V after 1.5 us, 2.0 V (the FX2's input
  high level) after 2.0 us, 2.5 V after 2.6 us, 3.0 V after 4.1 us;
  about 3.6 V settled (the scope reads a few percent high). A fit gives a
  time constant of 2.2 us (2.0..2.5 along the curve), so about 22 pF on
  PD0 (the 10x probe adds only a few pF: negligible here). In the hardware
  description, section 5.
- The firmware reads PD0 10 us after the release
  (`MONITOR_SETTLE_LOOPS`): 5 times the time to the input high level.
  From version 0.25: 3.2 us, 150 % of the 2.0 us (the margin rule).
- While driven low PD0 read about -0.3 V (and -1.1 V for one sample at
  the edge): most likely the probe's ground lead, not the pin.
- The scope stops after a single-shot capture; `:RUN` starts it again
  (`:TRIGger:STATus?` then TRIG or AUTO instead of STOP). Until then a
  readout gives the old capture.

### nStrobe and Busy at the LT48 connector (2026-11-27, test plan 7.3 A1)

Probes on the Driver Board's LT48 connector (component side): CH1 pin 1
nStrobe, CH2 pin 11 Busy. No cable (the board plugged into the LT48, as
for C), extension v0.8 as bundled in the shim (shipped delays:
STROBE_LOW_CYCLES 8, SEND_EXTRA_CYCLES 0). Traffic from an 8 s
`test_shim_stress` (no failures); single shot on nStrobe falling at
1.5 V, 2 us per division (4 ns per sample). Five strobes in the capture,
all alike. Both signals swing to 5 V (the LT48's pull-ups and Busy
driver).

- **nStrobe falls fast** (one sample) with a short undershoot, then reads
  about -0.4 V while low: the probe's ground lead, as with PD0.
- **nStrobe rises slowly** (open collector, pull-up only), from the
  start of the rise: 0.8 V after 50 ns, 1.5 V after 90 ns, 2.0 V after
  120 ns, 3.0 V after 205 ns, 4.0 V after 350 ns, 4.5 V after 480 ns,
  5.0 V after 740..790 ns. That fits T_rise (830 ns to pin high) in the
  parallel spec, 5.1.
- **Strobe low:** 0.93 us at 1.5 V (the firmware's 0.83 us plus the
  rise). T_strobe is 500 ns: about 1.9 times the minimum.
- **Busy rises 160 ns after nStrobe crosses 1.5 V** on the rising edge
  (all five strobes the same), i.e. about 250 ns after nStrobe starts to
  rise. The LT48 acts on the rising edge, as the spec says. Busy's own
  edges are fast (one or two samples) and clean.
- The firmware samples Busy no earlier than 1.03 us after the release
  (T_rise + T_send): about 0.8 us later than Busy is actually high at
  0 m. Room to shorten, but the 10 m cable needed SEND_EXTRA_CYCLES 3
  in the timing sweep, so not without cable measurements.
- **Busy high 1.65..2.15 us** (in steps of about 170 ns) during the
  stress test's echoes and vectors: much shorter than the 4.5 us that
  `measure_turnaround.py` assumes.
- **Busy low to the next nStrobe falling: 3.8..4.1 us**, or 8.6..8.9 us
  on alternate strobes; strobe to strobe 6.84 us and 11.83 us
  alternately (5.9 us and 10.9 us from one release to the next fall).
  With Busy this short, most likely the FX2's per-strobe work after the
  release sets the pace, not the turnaround: the FX2 is still working
  when Busy falls (loopback, with no pins, needs 7.7 us per strobe). Which round types the two periods belong to is not known
  from this capture.

### nStrobe and D0 at the LT48 connector (2026-11-27, test plan 7.3 A2)

As A1, CH2 on pin 2 (D0). Three strobes and three D0 changes in the
capture (stress test again without failures).

- **D0 changes 2.7..2.8 us after nStrobe rises** (at 1.5 V; twice) and
  is then stable until well past the next rising edge: hold about 9
  times T_hold (300 ns). Busy rises 160 ns after nStrobe (A1), so the
  LT48's register, clocked by Busy (parallel spec 5.1), sees the same
  margin less 160 ns.
- **Setup before the rising edge: 2.4, 3.2 and 8.1 us** (D0 at 1.5 V to
  nStrobe at 1.5 V). T_setup is 100 ns. Once D0 rose 0.44 us *before*
  nStrobe fell: the data are set before the strobe, as the firmware
  intends.
- **D0 rises faster than nStrobe:** 1.5 V after 56 ns, 2.0 V after
  80 ns, 3.5 V (CMOS high for the 74HC374) after 190 ns, 4.5 V after
  320 ns, 5.0 V after 430 ns (nStrobe: 3.0 V after 205 ns, 5.0 V after
  about 770 ns). D0 falls in one or two samples with a 0.5 V undershoot.
- D0 settles at about 5.7 V high, nStrobe at about 5.15 V (Busy 5.6 V):
  readings of one probe each, not compared on the same channel.
  Possibly the load of the 100K to PD0 on nStrobe; not investigated.
- One strobe in this capture was low for 1.93 us instead of 0.93 us.
  Not a read strobe: those are low for about 2.9 us (35 cycles: 17 to
  the first sample, 14 to the second, the read and the release; seen at
  10 m, below). Which path made it is not known.
- The 2.7 us hold is the firmware's `next_out_byte` after the release:
  the next byte goes out only then (`wait_next`, `read_next`).

### Busy and BackData 2 at the LT48 connector (2026-11-27, test plan 7.3 B1)

As A1, CH1 on pin 11 (Busy), CH2 on pin 13 (BackData 2: bit 1 with
BackMux high, bit 5 with BackMux low). A first capture triggered on Busy
falling caught 9 strobes with BackData 2 high throughout; the second
was triggered on BackData 2 falling (2.5 V) and caught three read
strobes. Shipped delays: BACK_DATA_CYCLES 11 (Busy seen low to the first
sample, 1.08 us), BACK_MUX_CYCLES 8 (BackMux low to the second sample,
1.08 us).

- **New data appeared before Busy fell:** once, BackData 2 rose 0.1 us
  (at 1.5 V) before Busy fell. The LT48 loads its back register and then
  clears Busy (parallel spec 5.1: "coincident"). T_back (500 ns maximum
  after Busy low) holds with room to spare here; the firmware waits more
  than 1.08 us.
- **BackData 2 also changes while Busy is low**, in pairs 1.55..1.6 us
  apart, the second change 0.3 us before Busy rises: BackMux going low
  and high again around the reads (bit 5, then bit 1). The mux is
  independent of everything else in the LT48: any BackMux change can
  change BackData, at any time (owner).
  The firmware's BackMux-low time is about 1.1 us; the extra 0.45 us
  would be BackMux's slow open-collector rise plus the LT48's mux delay.
  B2 (BackMux and BackData 1) will show it directly.
- Busy low to the first of these changes: 3.3, 5.5 and 5.6 us (the
  per-strobe work, the poll, then T_back).
- **BackData is driven both ways** (the LT48's outputs): rise to 3.5 V in
  about 30 ns, 4.5 V after about 100 ns, then slowly to 5.6 V; fall in
  about 50 ns. No ringing to speak of.

### BackMux and BackData 1 at the LT48 connector (2026-11-27, test plan 7.3 B2)

Solder side of the LT48 connector: CH1 pin 17 (BackMux), CH2 pin 15
(BackData 1: bit 0 with BackMux high, bit 4 with BackMux low). Trigger
BackMux falling at 1.5 V; one read strobe in the capture, bits 0 and 4
different, so BackData 1 moved with both BackMux edges.

- **T_mux at 0 m: about 25 ns** (BackMux at 1.5 V to BackData 1 at
  1.5 V), on both edges. The spec's maximum is 100 ns.
- **BackMux falls in one sample**, with an undershoot to about -0.6 V.
  It **rises like nStrobe** (open collector): 1.5 V after 90 ns, 2.0 V
  after 120 ns, 3.0 V after 200 ns, 5.0 V after about 690 ns.
- BackMux was driven low for 1.49 us (18 cycles: 14 from BackMux low to
  the second sample, `measure_delays.py`, then the read and the release).
  At the pin it is low for 1.59 us at 1.5 V, which matches the B1 pairs.
- The second sample is taken 14 cycles (1.17 us) after BackMux goes low;
  BackData 1 was valid about 25 ns after BackMux crossed 1.5 V, i.e.
  about 50 ns after the FX2 drove it. BACK_MUX_CYCLES assumes T_fall
  400 ns + T_mux 100 ns: at 0 m both are much shorter.
- BackData 1 rises to about 4.1 V in 40 ns, dips to 3.6 V and is at
  4.4 V after about 150 ns (rising with BackMux low), and undershoots to about -0.5 V on falling.
  While low it reads about -0.3 V, BackMux about -0.4 V: the probe
  ground leads, as on the component side.

### nStrobe at both ends of a 10 m cable (2026-11-27, test plan 7.3 D)

USB2LPT adapter straight into the Driver Board; 10 m cable from the
board's LT48 connector to the LT48. CH1 pin 1 of the board's LT48
connector (the cable's driven end), CH2 pin 1 at the LT48 (a probe hat
on the pin). Extension built with SEND_EXTRA_CYCLES 4 (the sweep's
shipped 0 fails at 10 m); stress test without failures. The capture
caught four read strobes, 9.5 us apart, nStrobe driven low for 2.95 us
each.

**Probe ground (both 10 m captures):** the probes' ground clips were on
the cable's backshell, which reaches the board's ground only through the
LT48 and back along the cable's signal grounds. The slow edges and the
timings (rise times, Busy 2.0 us after the release) are unaffected; the
dips, ringing, overshoot and undershoot may be partly ground bounce on
that long return. To be repeated with a ground at the probe point.

- **Falling edge:** fast at both ends; the LT48 end follows 70 ns later
  (at 1.5 V), with ringing at about 100 ns per period (the cable's round
  trip) and an undershoot to about -2 V at the LT48 end.
- **Rising edge: slow, the cable charged through the pull-up only.**
  Both ends rise together (the LT48 end slightly ahead: the pull-up is
  there). From the release, at the LT48 end: 1.5 V after 0.6 us,
  2.0 V after 0.85 us, 2.5 V after 1.2 us, 3.0 V after 1.55..1.65 us,
  3.5 V after 2.1 us, 4.0 V after 2.6..2.8 us; time constant about
  1.7 us. At 0 m (A1): 3.0 V after 205 ns. Roughly 8 times slower.
- With the LT48's Schmitt input switching somewhere between 2.5 and 3 V
  (T.B.C.), the LT48 takes the byte 1.2..1.6 us after the FX2 releases
  nStrobe, and Busy follows (160 ns at 0 m). The firmware's first Busy
  sample comes 25 cycles (2.08 us) after the release at
  SEND_EXTRA_CYCLES 0: the sweep's failures at 0..2 and pass at 3
  (2.33 us) fit a Busy that reaches the FX2 a little over 2.2 us after
  the release. Busy at both ends is the next capture.
- **Dips on the high nStrobe** at both ends, about 3.6 us after the
  release (0.7 V deep) and about 5.5 us after it (to 3.3 V at the
  board end, 3.8 V at the LT48): crosstalk in the cable from other lines
  switching, most likely Busy falling and the next byte going out. Still
  well above the Schmitt input's low threshold, but only one capture.

### nStrobe and Busy at the board end of the 10 m cable (2026-11-27, test plan 7.3 D)

As above, both probes on the board's LT48 connector (component side):
CH1 pin 1 nStrobe, CH2 pin 11 Busy. Three strobes (one low for 1.96 us,
two for 0.97 us), stress test without failures.

**Probe ground (both 10 m captures):** the probes' ground clips were on
the cable's backshell, which reaches the board's ground only through the
LT48 and back along the cable's signal grounds. The slow edges and the
timings (rise times, Busy 2.0 us after the release) are unaffected; the
dips, ringing, overshoot and undershoot may be partly ground bounce on
that long return. To be repeated with a ground at the probe point.

- **Busy reaches the board 1.93..2.03 us after the FX2 releases
  nStrobe** (Busy at 1.5 V). nStrobe at the board end is then at about
  3.2 V (3.0 V after 1.65..1.76 us). At 0 m the same is about 250 ns.
- The firmware's first Busy sample: 2.08 us after the release with the
  shipped SEND_EXTRA_CYCLES 0, then +83 ns per cycle. Busy reaches the
  FX2 later still (the board's input path, not measured), which fits
  the sweep: fails at 0..2 (up to 2.25 us), passes from 3 (2.33 us).
  The margin at 3 is a few hundred ns at most, with this cable and this
  LT48. SEND_EXTRA_CYCLES 4 (2.42 us) was used here.
- Busy is fast at the board end (0.4 V to 4.1 V in about 25 ns) and
  rings up to about 6 V, settling at 5.6..6.0 V.
- **nStrobe dips when the next byte goes out**, 2.95 us after the
  release (D0 changed 2.7..2.8 us after it at 0 m, A2): from about
  3.45 V down to **2.0 V** and 2.4 V (two strobes; the third, with
  fewer lines switching, 3.4 V), back within about 200 ns. nStrobe is
  still on its slow rise then, so the crosstalk from the data lines
  lands on a weakly held line. The LT48's 74HC14 input switches low
  again somewhere below its upper threshold by its hysteresis (about
  1 V, parallel spec 5.1): a dip to 2.0 V is close to that. Not seen at
  the LT48 end yet (that capture caught read strobes, whose dips were
  smaller). A false second strobe would put the LT48 out of step. Not
  seen in any run so far (sweep, this stress test). T.B.C.: the dip at
  the LT48 end with D0 switching, and the 74HC14's lower threshold.

### Crosstalk in the 10 m cable, ground at the probe point (2026-11-27, test plan 7.3 D)

Repeat of the board-end captures with both ground clips on the FX2
USB connector's shell (soldered to the adapter's ground; the adapter
plugs straight into the board): CH1 pin 1 nStrobe, CH2 pin 2 D0 on the
board's LT48 connector. Low levels now read about -0.1..-0.2 V (-0.4 V
with the backshell). SEND_EXTRA_CYCLES 4, stress tests without
failures. Two captures: one triggered on nStrobe (four read strobes;
D0 stayed low, the D0h padding has bit 0 clear, and nStrobe's rise was
clean, without dips), one on D0 rising.

- **A driven falling edge on one line pulls its undriven, pulled-up
  neighbour down.** When D0 fell (driven by the 74LVC07A, fast), nStrobe,
  already settled high at 4.9 V, dropped to **2.5 V**, stayed about
  3.2 V for about 130 ns (the cable's round trip) and recovered within
  about 200 ns. When nStrobe fell, D0 (then rising through its pull-up,
  at 2.7 V) dropped to 0.8 V and stayed about 1.4 V for the same
  130 ns. Rising edges (pull-up only, slow) couple only a few tenths of
  a volt.
- So the dips on nStrobe in the backshell captures were real, not
  ground bounce: about 1.5..2.4 V each time data lines fall, deeper
  with more lines falling together.
- **The danger:** the next byte goes out 2.7..2.95 us after the release,
  while nStrobe is still on its slow rise (about 3.4 V). A 2.4 V dip
  from there would take it to about 1 V, below the 74HC14's lower
  threshold, and the LT48 would see a second strobe. Seen at the board
  end only (the LT48 end has no ground point to clip to); far-end
  crosstalk at the LT48 may differ. No run has failed so far.
- D0 rising through the cable: 1.5 V after 0.6 us, 3.0 V after 1.9 us,
  3.5 V after 2.5 us, 4.0 V after 3.2 us. The LT48 clocks the data
  with Busy, about 1.7 us after the next release at 10 m, so the data
  have well over 3.5 us to rise: about 1 us of margin to 3.5 V.

### Extension v0.9 on the 10 m cable: no more dips (2026-11-27)

v0.9 puts each byte out while nStrobe is held low
(`docs/notes/extension-notes.md`). Same setup as the crosstalk captures
(10 m, board end, USB-shell ground, SEND_EXTRA_CYCLES 4):

- Triggered on D0 falling: D0 fell with nStrobe at 0.0..0.1 V.
- Eight releases over two captures: after reaching 3.0 V nStrobe never
  dropped by more than 0.32 V (v0.8: up to 2.4 V).
- Stress test 60 s through the DLL: 4.5 million strobes, every byte
  checked, no failures.
- At 0 m with the shipped delays (bundled v0.9, no SEND_EXTRA):
  `test_shim_hw` all pass (Echo Many 500 strobes in 5.0 ms, as with
  v0.8); stress test 60 s, 4.4 million strobes, no failures.

### Extension v0.10 (head start for rising data bits), 0 m (2026-11-27)

Bundled v0.10, shipped delays, board plugged into the LT48:
`test_shim_hw` all pass; stress test 60 s, 4.6 million strobes, no
failures. Not yet measured on a cable.

### 1.8 m cable (2026-11-27, extension v0.10)

Standard printer cable, 1.8 m, from the Driver Board's LT48 connector
to the LT48.

- Shipped v0.10: `test_shim_hw` all pass; stress test 60 s, 4.7 million
  strobes, no failures.
- **Timing sweep** (label "1.8m", `build/timing/sweep_1.8m.txt`;
  correction 2026-12-01: the steps ran the shim's bundled build, not the
  variants, so this proved only the shipped delays; redone in "Setup and
  hold at 1.8 m"): every
  delay passes at its shortest (strobe low 8 cycles, Busy low to the
  first nibble 12, BackMux to the second nibble 6, at the FX2 pins),
  3 patterns x 20,000 strobes per step; SEND_EXTRA_CYCLES 0 passes all
  six patterns. All three at the shortest together: 10 rounds x
  6 patterns x 20,000 = 1.2 million strobes, no failures.
- **Scope, board end** (CH1 nStrobe, CH2 D0, USB-shell ground; two
  captures with the stress test): nStrobe rises from the release to
  1.5 V in 140 ns, 2.0 V in 210 ns, 3.0 V in 400 ns, 3.5 V in 530 ns,
  4.0 V in 690..730 ns (0 m: 3.0 V in 205 ns; 10 m: 1.6 us). D0 the
  same (3.5 V in 540..550 ns). Released while nStrobe was high: the
  v0.10 head start.
- After each release nStrobe stays clean once past 3 V (largest drop
  0.6 V, 12 releases). Twice, about 8 us after a release, nStrobe and
  D0 rang together by about 1 V around 5 V (down to 4.6 V): the same on
  both probes, so ground or common-mode noise from another line
  switching; far above any threshold.
- So at 1.8 m the cable costs nothing measurable: the shortest delays
  pass, as at 0 m.

### Extension v0.11: T_back and BackMux trimmed (2026-11-27)

`BACK_DATA_CYCLES` 11 -> 6, `BACK_MUX_CYCLES` 8 -> 3: about 1.5..2 times
the spec (T_back 500 ns; T_fall + T_mux 500 ns), against measured
needs of 0 (data out before Busy falls, B1) and about 50 ns (B2).

| At the FX2 pins (emulator) | v0.10 | v0.11 |
|---|---|---|
| Busy seen low to the first nibble, read loop | 17 cycles, 1.42 us | 12 cycles, 1.0 us |
| the same, due ArrayTest | 15 cycles, 1.25 us | 10 cycles, 0.83 us |
| BackMux low to the second nibble | 14 cycles, 1.17 us | 9 cycles, 0.75 us |
| ArrayRead period (LT48 busy 1.9 us) | 9.14 us | 8.31 us |
| ArrayTest period 1 | 11.83 us | 11.00 us |

On the LT48 over the 1.8 m cable: `test_shim_hw` all pass (Echo Many
500 strobes 4.8 ms, was 5.0); stress test 120 s, 9.9 million strobes,
no failures (through the DLL echo38 10.80 us per strobe, was 11.84;
vectors 11.18, was 11.77); `test_timing check` 6 of 6 patterns pass.
Both delays passed at 0 at 0 m (v0.7) and at 1.8 m (v0.10).

### 12-hour LT48 stress test, extension v0.11 (2026-11-27/28)

`test_shim_stress --seconds 43200` overnight over the 1.8 m cable, the
extension bundled in the DLL, the ZIF socket empty. Seed 31853251.

| Round | Rounds | Failures | Strobes | us per strobe |
|---|---|---|---|---|
| echo38 | 6,438,382 | 0 | 1,679,359,262 | 11.04 |
| vectors | 6,442,532 | 1 | 1,681,034,136 | 11.53 |
| ver2E | 2,144,867 | 0 | 79,360,116 | 24.73 |
| ver35 | 2,148,472 | 0 | 79,493,464 | 24.71 |
| echo23 | 4,290,345 | 0 | 12,871,035 | 104.10 |

3.53 billion strobes, every byte checked; all 3,210,694 planted failing
vectors reported exactly. The one failure was a USB cable bump by the
owner at about 09:06 (37,120 s into the run; the Retry / Ignore box
came up): a vectors round returned 2 (timeout at the first wait) with 0
bytes sent, as a USB fault is meant to look (shim README, "When the
adapter disappears"). The shim reconnected and the rest of the run was
clean, at the same rate. No failure from the firmware or the pins.

### nStrobe and nCommand at the board end (2026-11-28, test plan 7.3 A3, extension v0.11)

Driver Board's LT48 connector, 1.8 m cable to the LT48, ZIF socket
empty: CH1 pin 1 nStrobe (component side), CH2 pin 16 nCommand (a clip
from the solder side), grounds at the FX2 USB connector shell. Traffic:
Set LEDs and Echo repeated through `test_shim_fpga --steps` (opcode with
nCommand low, parameter with nCommand high; 70,842 commands, no errors).
Six single captures, triggered on nCommand at 1.5 V, rising and falling
alternately; 4 ns per sample. Edges at the LT48's thresholds, with
hysteresis: nStrobe 3.0 V rising / 2.0 V falling, nCommand valid high
from 3.5 V, low below 1.0 V. Both channels read about -0.4 V while low
(the probe ground, as before), so the numbers are given as read and with
0.4 V added.

| | measured | limit |
|---|---|---|
| nCommand rising (3.5 V) to nStrobe rising (3.0 V): setup | 148..172 ns (184..200 ns with +0.4 V) | T_setup 100 ns |
| nCommand falling (1.0 V) to nStrobe rising: setup | 1.83..1.84 us | T_setup 100 ns |
| nStrobe rising to the next nCommand change: hold | 5.2 us or more | T_hold 300 ns (with the latch) |
| nStrobe low, 2.0 V falling to 3.0 V rising | 1.33..2.34 us | T_strobe 500 ns |
| nCommand rise 0.5 -> 4.6 V | 1.31..1.36 us | |
| nStrobe rise 0.5 -> 4.6 V | 1.29..1.37 us | |

- **nCommand changes while nStrobe is held low** (v0.9), about 590 ns
  after nStrobe falls. It falls in one sample, and rises through the
  pull-up exactly like nStrobe. It is released only 3..4 FX2 cycles
  before nStrobe (STROBE_LOW_WAIT 2 cycles plus the jumps), and from the
  same release a line is at 3.5 V about 130 ns after nStrobe is at
  3.0 V (1.8 m entry above). That leaves 50..100 ns over T_setup on the
  strobe where nCommand goes high: the opcode -> parameter strobe.
- So **strobe low cannot be trimmed as it is**: STROBE_LOW_CYCLES 6 or
  less (STROBE_LOW_WAIT 0) would take about 170 ns off this setup and
  put it below T_setup. A head start for nCommand going high, like the
  data bits' (v0.10), would remove the limit: released right after the
  previous strobe, it is held at the LT48 by the Driver Board's latch
  until Busy falls, which is still T_chold (0 ns) after Busy falling,
  and starts rising about 1 us before the release.
- Falling nCommand is fast and set up long before the release; hold is
  set by the next command, far above T_hold.

### Extension v0.12: head start for nCommand going high (2026-11-28)

Within an operation nCommand only goes from low (the first strobe, a
command byte) to high (the rest), so the later strobes' level now goes
out after each release, with the data bits' head start, and no longer
while nStrobe is low. The Driver Board's latch keeps it from the LT48
until Busy falls. The strobe-low path is 4 cycles shorter (DATA_OUT 2
cycles; STROBE_LOW_WAIT takes the rest, so the pulse is unchanged); the
first Busy sample comes 3 cycles later (43 instead of 40 cycles after the
release in the FinalWait loop, emulator), about 0.25 us per strobe until
strobe low is trimmed. The emulator now treats nCommand as the latch
needs: no change within T_hold of a release, no falling edge while
nStrobe is released, the early rise once per operation.

- Emulator tests all pass. On the LT48 over the 1.8 m cable:
  `test_shim_hw` all pass (Echo Many 500 strobes 4.6 ms); stress test
  120 s, 9.7 million strobes, no failures, all 8,936 planted failing
  vectors reported (through the DLL echo38 11.13 us per strobe, vectors
  11.53; v0.11's 120 s run 10.80 and 11.18).
- **A3 again** (as above, 4 captures, probes held by hand): nCommand
  rising (3.5 V) to nStrobe rising (3.0 V) **1.11..1.40 us** (was
  148..172 ns; T_setup 100 ns); nCommand is already rising when nStrobe
  falls. nCommand falling to nStrobe rising 2.18 us; hold 3.9 us or
  more. The limit on trimming strobe low is gone.

### Extension v0.13: strobe low trimmed (2026-11-28)

`STROBE_LOW_CYCLES` 8 -> 6: nStrobe low for 8 cycles (0.67 us) at the
FX2 pins, was 10 (0.83 us); T_strobe is 500 ns. The timing sweep passed
2 cycles at 0 m (v0.7) and the shortest at 1.8 m (v0.10). The first Busy
sample has no padding left to trim (SEND_EXTRA_CYCLES 0; the work after
the release sets it).

| | v0.11 | v0.12 | v0.13 |
|---|---|---|---|
| FinalWait period, emulator (LT48 busy 3 us) | 5.33 us | 5.58 us | 5.42 us |
| echo38 per strobe through the DLL, 120 s stress | 10.80 us | 11.13 us | 11.06 us |
| vectors per strobe, the same | 11.18 us | 11.53 us | 11.33 us |

- Emulator tests all pass. On the LT48 over the 1.8 m cable:
  `test_shim_hw` all pass; `test_timing check` 6 of 6 patterns
  (20,000 strobes each); stress test 120 s, 9.9 million strobes, no
  failures, all 8,964 planted failing vectors reported.
- **A1 again** (board end, 1.8 m cable, CH1 pin 1 nStrobe, CH2 pin 11
  Busy, probes held by hand; TT 2C traffic, the wait loop; 4 captures,
  20 strobes): nStrobe low **0.87..0.88 us at 1.5 V** (1.76 x T_strobe),
  1.14..1.16 us from 2.0 V falling to 3.0 V rising. Busy rises
  340..352 ns after nStrobe crosses 1.5 V rising (0 m, v0.8: 160 ns;
  the cable's slower rise).

### 0.3 m and 1.2 m cables, extension v0.13 (2026-11-28, test plan 7.2)

Correction 2026-12-01: the timing sweeps below (also 2.1 m and 3 m) ran
the shim's bundled build at every step, not the variants ("Setup and
hold at 1.8 m"); only the stress tests stand.

Standard printer cables between the Driver Board's LT48 connector and
the LT48, ZIF socket empty. No scope (the cables lie between 0 m and
1.8 m, which both passed at the shortest delays, and their edges are far
too slow for reflections at these lengths).

| | 0.3 m | 1.2 m |
|---|---|---|
| `test_shim_hw`, `test_timing check` | all pass, 6 of 6 | all pass, 6 of 6 |
| timing sweep, every delay from 0 to shipped | all pass at 0 (`build/timing/sweep_0.3m.txt`) | all pass at 0 (`sweep_1.2m.txt`) |
| stress 600 s: strobes | 47.5 million, no failures | 48.3 million, no failures |
| planted failing vectors reported | 43,113 of 43,113 | 43,567 of 43,567 |
| echo38 / vectors per strobe through the DLL | 11.44 / 11.80 us | 11.31 / 11.65 us |

The sweep's shortest variants: strobe low 4 cycles (333 ns at the FX2),
Busy low to the first nibble 8, BackMux to the second nibble 6, first
Busy sample at the shipped 25..43 cycles. The per-strobe times differ
between runs by a few percent independently of cable length (1.8 m
120 s: 11.06 / 11.33 us): host and USB scheduling, not the pins.

**2.1 m** (the 1.8 m and 0.3 m cables joined, just over the 2 m limit),
extension v0.13: `test_shim_hw` and `test_timing check` all pass; every
delay passes at 0 in the sweep (`sweep_2.1m.txt`); stress 600 s, 47.2
million strobes, no failures, 42,564 of 42,564 planted failing vectors
reported (echo38 / vectors 11.49 / 11.88 us).

**3 m** (the 1.8 m and 1.2 m cables joined), extension v0.14: the same,
all pass: `test_shim_hw`, `test_timing check` 6 of 6, every delay at 0 in
the sweep (`sweep_3m.txt`), stress 600 s, 48.2 million strobes, no
failures, 43,508 of 43,508 planted failing vectors reported (echo38 /
vectors 11.31 / 11.66 us).

### 10 m cable: does not work (2026-11-28, extensions v0.13 / v0.14)

The 10 m cable alone between the Driver Board and the LT48 (adapter
straight into the board), ZIF socket empty.

- **Shipped delays fail at once.** `test_shim_hw`: the version string
  read as "!abTool-48 ..." (21h for 4Ch), and a NOP sent during a 100 ms
  LT48 delay returned code 1 after 0.2 ms instead of timing out (code 6):
  the FX2 took a Busy sample as "not busy" before the LT48 had seen the
  strobe's slow rising edge, so it strobed again into a busy LT48. After
  that the LT48 was out of step (the version string failed on every build
  back to v0.9 until it was power-cycled). Timing sweep, send window at
  0 extra cycles: the send check got 2,610 of 20,000 replies wrong (first
  at byte 17,390), then the LT48 was out of step. v0.7 needed 3 extra
  cycles here (above).
- **Stress test on the release-candidate build** (shipped v0.14, 60 s,
  `test_shim_stress`, the LT48 in step at the start): the very first
  round failed (a version string read as "!abTool-48 ..."), and the run
  went on failing, resynchronising itself by echo after each failure:

  | Round | Rounds | Failures | Share |
  |---|---|---|---|
  | echo38 | 8,937 | 79 | 0.9 % |
  | vectors | 8,914 | 61 | 0.7 % |
  | ver2E | 3,013 | 786 | 26 % |
  | ver35 | 3,037 | 687 | 23 % |
  | echo23 | 5,949 | 61 | 1.0 % |

  1,674 failures in 29,850 rounds (4.8 million strobes); planted failing
  vectors reported 4,363 of 4,394. The version rounds' first byte comes
  back as 21h instead of 4Ch in every failure line that shows the
  string; echoes return wrong bytes (result 1). So at 10 m the release-candidate
  timing fails within the first transfers, against 3 m where nothing
  failed in 48 million strobes, with every delay still passing at its
  shortest: the length where it stops working lies between 3 m and
  10 m.
- **Generous delays are not enough either** (correction 2026-12-01: these
  runs, like every timing-sweep step from 2026-11-27 12:06 on, ran the
  shim's bundled build, not the variant; see "Setup and hold at 1.8 m").
  On the safe firmware (every
  delay 120 cycles, 10 us, about 15x the shipped values): 2 of 40
  sessions failed their first version read (`test_timing prepare`); the
  ~680-byte handler write and read-back in the same sessions never
  failed, and the LT48 stayed in step (the next command worked). A run of
  the sweep also stopped with the LT48 out of step before its first
  variant. Neither board power-up per session (10 sessions) nor reloading
  the extension (10 reloads) caused it alone. Cause not pinned down
  (candidates: crosstalk in the long cable, as found before v0.9).
- So **10 m does not work**, not even slowed down: the cable is limited to
  2 m (hardware description 5.2), and 2.1 m and 3 m still have every
  delay's full margin.

The sweep's 120-cycle base no longer assembled on v0.13 (the read loop's
`sjmp pins_failed` out of range with long delays): **v0.14** makes the
loops' four error exits `ajmp` (same size and cycles, error path only;
pin timing unchanged, emulator tests pass).

### 12-hour LT48 stress test, extension v0.14 (2026-11-28/29)

`test_shim_stress --seconds 43200` overnight over the 1.8 m cable, the
extension bundled in the DLL, the ZIF socket empty. Seed 97766093,
17:06 to 05:06.

| Round | Rounds | Failures | Strobes | us per strobe |
|---|---|---|---|---|
| echo38 | 6,289,016 | 0 | 1,641,033,652 | 11.37 |
| vectors | 6,292,507 | 0 | 1,641,817,232 | 11.72 |
| ver2E | 2,095,346 | 0 | 77,527,839 | 25.30 |
| ver35 | 2,099,681 | 0 | 77,688,197 | 25.29 |
| echo23 | 4,190,328 | 0 | 12,570,984 | 107.35 |

3.45 billion strobes, every byte checked, no failures; all 3,134,907
planted failing vectors reported exactly. The extension ran with every
pin delay at its trimmed value (v0.13) and the head starts for data and
nCommand (v0.10, v0.12). Per strobe it was 2-3% slower than the v0.11
run (echo38 11.37 against 11.04 us), in line with v0.12's later first
Busy sample.

## Hard reset of the LT48 (2026-11-29, extension v0.16)

ChangeOperatingMode bit 5 (LT48_RESET, shim spec 4.4.1): nReset pulses, a
wait, then a NOP whose Busy time shows whether the LT48's MCU restarted.
Each request writes its result to XRAM 3F00h (attempts, ReturnCode, Busy
time per attempt in 64 us steps). Measured with a scratch tool and
experiment builds (`/DEFINE:SET_RESET_PULSES`, `SET_RESET_PULSE_LOOPS`,
`SET_RESET_SETTLE`, `SET_RESET_ATTEMPTS`, `SET_RESET_MAX`), 1.8 m cable,
ZIF socket empty.

- **The NOP right after the pulses is lost.** With the NOP 10 us after the
  last pulse, Busy cleared at once on every attempt, for 4, 64, 1,000 and
  10,000 pulses of 10 us and 1,000 of 64 us: it looked as if the MCU never
  reset. Waiting before the NOP (owner's suggestion) changed that:

  | Wait after the pulses | Confirmed at attempt | Busy after the NOP | Pulses to Busy low |
  |---|---|---|---|
  | 0.01..16 ms | none, or 2..3 | 0 | - |
  | 25 ms, 33 ms | 2 | 277 / 260 ms | about 327 ms |
  | 41 ms | 1 | 285 ms | about 326 ms |
  | 49 ms | 1 | 277 ms | about 326 ms |
  | 66 ms | 1 | 261 ms | about 326 ms |
  | 98 ms | 1 | 227 ms | about 326 ms |
  | 164 ms | 1 | 161 ms | about 325 ms |

  So a strobe in the first 33..41 ms after the pulses is lost (Busy never
  rises), and Busy clears about 326 ms after the pulses whatever the wait.
  Pulses sent while the LT48 is still in reset do not restart it (with
  short waits, the later attempts still ended at 326..327 ms after the
  first pulses). Shipped in v0.16: 4 pulses, 66 ms wait, window 150..450
  ms; v0.17 sends one pulse ("The reset circuit on the scope", below).
- **Scope** (CH1 the CPLD's DONE input inside the LT48, which the MCU's
  bootstrap pulses while it loads the FPGA; CH2 Busy at the LT48
  connector; times from the pulses): NOP and Busy rising at 66 ms, DONE low
  from 87 to 117 ms, Busy low at 326 ms. The scope's time axis at 50 ms/div
  came out 2x short against the FX2's timer and the PC's request time
  (329 ms); the times here use the FX2's.
- **Soak:** 30 and then 300 resets in a row, every one confirmed at the
  first attempt, Busy 4,066..4,188 steps (260..268 ms); `test_shim_hw`
  passed afterwards.
- **Resets during the bootstrap:** builds with 2 attempts and a short Busy
  limit put the second pulses at 75, 87, 97, 112, 147, 247 and 317 ms after
  the first (before, during and after DONE low). The LT48 came up every
  time (`test_shim_hw` passed after each).
- **One hang, cause unknown.** Once, between two runs, the LT48 stopped
  answering: every reset attempt timed out with Busy high (450 ms), DONE
  stayed low (stuck in the bootstrap), and nReset did not get it out. It
  came up again later. Repeating the steps before it (experiment builds,
  loading with the self-test, resets) did not reproduce it. Owner: most
  likely the DONE probe inside the LT48 touched something it should not
  have; not an LT48 or reset behaviour. Watch for it in future runs.

### The reset circuit on the scope (2026-11-29)

Four channels inside the LT48 (owner's probes): CH1 the output of the
discrete Schmitt trigger on the reset capacitor, CH2 the base of the
transistor that resets the capacitor, CH3 the nReset pin, CH4 DONE. The
LT48_RESET of v0.16 (4 pulses), then experiment builds with one pulse of
10 us (`/DEFINE:SET_RESET_PULSES:1`) and one of 100 us (the low phase
looped 10 times). Every reset was confirmed at the first attempt, Busy
287..289 ms after the NOP. Times from the first falling edge of nReset:

| | 4 pulses (10.7 us low, 20.9 us apart) | 1 pulse of 10.7 us | 1 pulse of 105.8 us |
|---|---|---|---|
| Base goes low (CH2) | +5.4 us | +5.4 us | +5.4 us |
| Schmitt output falls (CH1) | +73.3 us | +73.4 us | +73.4 us |
| Base back high (CH2) | +78.8 us | +78.8 us | +78.7 us (nReset still low) |
| Schmitt output back high (CH1) | - | +47.3 ms | +47.4 ms |
| DONE seen low (CH4) | - | +117 ms | - (shorter than a sample) |

(The 4-pulse slow capture, triggered on CH1, gave the Schmitt output low
for 47.0 ms and DONE at +115 ms from its fall.)

- **A falling edge starts the reset; its length does not matter.** About
  5.4 us after the edge (the debounce, T_rstmin) the transistor turns on;
  it turns off by itself about 5 us after the Schmitt output falls, 79 us
  after the edge, even while nReset is still low. Holding nReset low does
  nothing more (owner: the input is edge-sensitive).
- With 4 pulses, the 2nd..4th falling edges (21, 42, 63 us) come while the
  first one's cycle is running and change nothing: the train (73.5 us)
  only happens to be about as long as the discharge. One pulse is enough.
- The capacitor takes 47 ms to come back over the Schmitt trigger's upper
  threshold, matching the 33..41 ms in which a strobe is lost.
- Scope (OWON VDS6104A, 10K points): the 10,000 samples span 20 divisions,
  i.e. 40 ns per sample at 20 us/div and 40 us at 20 ms/div; checked with
  the 10 us pulses and with DONE against the FX2's timer. This is the "2x
  short" time axis above.
- **v0.17 ships one pulse** (10 us low, 10 us high): 30 resets in a row,
  all confirmed at the first attempt, Busy 289.0..289.5 ms; loader
  self-test and `test_shim_hw` passed. Busy was 287..289 ms on this day
  with 4 pulses too, against 260..268 ms in the earlier soaks; why is not
  known (the LT48 had been switched off and on in between).

### The reset capacitor's level (2026-11-29, extension v0.17)

CH4 moved from DONE to the reset capacitor (the node the transistor
drives; the MCU's RST pin is on it, parallel spec 9.2). One nReset pulse
(v0.17) and, as an experiment, eight (`/DEFINE:SET_RESET_PULSES:8`:
falling edges also at 84, 105, 126 and 147 us, after the transistor has
turned off). Both resets confirmed at the first attempt, Busy 287.5 ms.
The two captures agree within 0.03 V. Times from the falling edge:

| Time | Capacitor node | |
|---|---|---|
| before | 0.52 V | idle |
| +5.4 us .. +8 us | step to 0.94 V | transistor on |
| +8 .. +73 us | nearly linear ramp, ~40 mV/us easing to ~28 mV/us | |
| +73.3 us | 3.22 V | the CPLD's Schmitt trigger switches (CH1) |
| +78.3 us | 3.37 V, the peak | transistor off (CH2) |
| after | drops ~0.2 V at once, then 3.12 V and decaying slowly | |

- **Later edges add nothing.** With eight pulses the base switched at the
  same samples as with one (on +5.4 us, off +78.6 us); the edges after the
  turn-off did not turn the transistor on again, and the peak was the same.
- **The margin for the MCU is the last ~0.15 V.** After the CPLD's Schmitt
  trigger switches, the node rises only to 3.37 V before the transistor
  turns off, and settles at about 3.1 V. The steps at turn-on (0.4 V) and
  turn-off (0.2 V) look like the current through a small series
  resistance; the ramp like a nearly constant current of roughly 0.3..0.4 A
  into the 10 uF.
- **Against the MCU (IS80C32, parallel spec 9.1):** 80C51-family
  datasheets give the RST input high level (VIH1) as at least 0.7 Vcc,
  about 3.5..3.6 V at the 5.1 V logic levels seen here (Atmel 80C32E,
  an IC80C32 clone with a Schmitt RST input, 0.7 Vcc / 0.3 Vcc; an Analog
  Devices note: 3.5 V). The ISSI 80C52 datasheet (read by the owner,
  2026-11-30): RST high 0.7 Vcc .. Vcc + 0.5 V, low at most 0.2 Vcc, down
  to ground; very cautious limits that guarantee nothing between about
  1.0 V and 3.5 V. The
  peak is below that guarantee: the MCU resets on this LT48 because its
  actual threshold is lower. The node reaches the same level on every
  attempt (it is set by the CPLD's threshold, not by where the discharge
  starts), so an LT48 whose MCU does not reset is likely to fail on every
  attempt, unit by unit rather than attempt by attempt.
- A hung MCU that was not reset never fetches the NOP: Busy stays high, and
  the attempt fails at the 450 ms limit. Three such attempts take about
  1.55 s before LT48_RESET_FAILED.
- **Design kept (owner):** one 10 us pulse, ~66 ms before the NOP, give up
  after 450 ms, 3 attempts. Nothing in the LT48's reset circuit can be
  changed from outside; the NOP Busy check is what detects a miss.

### The reset blackout and component tolerance (2026-11-30)

How long strobes are lost after an nReset edge: until the CPLD's Schmitt
trigger on the reset capacitor is back at rest (owner). Measured on this
LT48: the trigger's output low for 47 ms ("The reset circuit on the
scope"), strobes lost up to 33..41 ms ("Hard reset of the LT48"). It is an
RC time: the node decays from about 3.1 V through the 10K (10 uF to VCC,
parallel spec 9.2; about 91 ms measured at power-on) to the trigger's
threshold, about 1.9 V by that fit. Other LT48s will differ: a 10 uF
electrolytic of +-20% and a resistor of +-5% alone allow about +26%, and a
threshold a few hundred mV lower adds more (0.3 V lower: about +16 ms).
A blackout of 60..80 ms on another unit is plausible.

**Why the 66 ms wait still covers it.** A pulse while the LT48 is still in
reset does not restart the reset ("Hard reset of the LT48"). So when the
first NOP is lost, the second attempt's pulse changes nothing, and its NOP
(about 133 ms after the first pulse) is taken in the same boot, which ends
about 326 ms after the first pulse: Busy about 193 ms, inside 150..450 ms,
confirmed. A blackout of up to about 133 ms (2.8 times the measured one)
is covered; such a unit just takes one more attempt. The emulator tests
this ("the peripherals stay in reset longer than the wait", 80 ms).

**Which comes out of reset first, the MCU or the CPLD?** Both watch the
same decaying node. The CPLD's Schmitt trigger lets go at about 1.9 V on
this LT48; the MCU's RST threshold can lie anywhere between about 1.0 V
and 3.5 V (ISSI datasheet, above). If it is higher than the trigger's,
the MCU starts its bootstrap while the CPLD, which decodes the addresses
of the peripherals, is still in reset, and early writes to peripherals
could be lost, depending on the unit (owner's concern). Not measured. A
soft reset (LABTOOL_OP_50) after the hard reset would run the bootstrap
again with the CPLD certainly out of reset (parallel spec 5.3). It does
not reset the CPLD, only the MCU's bootstrap, but that is what repeats the
writes. Owner (from the firmware's behaviour): the soft reset runs the
same bootstrap as a hard reset, with no separate path; the bootstrap sets
up every peripheral it is seen to use, though whether it initializes all
of their state is not certain. Decided (owner, 2026-11-30): LT48_RESET
follows every confirmed hard reset with a soft reset and a NOP whose Busy
must last 150..450 ms (extension v0.19, shim spec 4.4.1 step 5).
On the LT48 (1.8 m cable, ZIF socket empty): 230 resets in a row, every
one confirmed at the first attempt; Busy after the hard reset's NOP
260.4..260.6 ms, after the soft reset's NOP 239.0 ms every time (T_sreset,
as measured before); the request 566..572 ms (was about 330 ms). Loader
self-test and `test_shim_hw` pass: first KP_OPEN 848 ms, the
application's nReset 593 ms.

**100 ms was tried and rejected.** With 102 ms (25 units) the first
attempt covers up to 102 ms, but a lost first NOP puts the second at about
205 ms: Busy only about 120 ms, below 150 ms, so attempts 2 and 3 fail and
the request ends with LT48_RESET_FAILED. That emulator test failed, and
the wait stays at 66 ms (owner). Not covered either way: a blackout that
ends in the ~1 ms between the first NOP and the second pulse, where the
second pulse starts a new reset (attempt 3 remains).

### LT48 power-on and the power-good hold (2026-11-29, extension v0.18)

v0.18 keeps an LT48 that was switched on again "unpowered" (LT48_UNPOWERED)
until PD2 has been high at every monitor check for 521 checks (at least
500 ms; shim spec 4.4.1): a strobe in its first ~40 ms would be lost
without Busy rising, which the FX2 would take as accepted. Emulator: the
checks come about 1.1 ms apart; a low reading starts the hold again.

On the LT48: a scratch loop sent a NOP (command byte 00h, FinalWait) every
20 ms in USB2LT48_MODE with DRIVER_POWER while the owner switched the LT48
off for about 3 s and on again. Scope (peak detect, 400 us per sample):
CH1 the LT48's 5 V, CH2 the reset capacitor (the MCU's RST node), CH3
DONE, CH4 nStrobe. Times from the 5 V crossing 2.5 V:

| Signal | |
|---|---|
| 5 V | up to 5.1 V in about 7 ms |
| RST node | rises with the supply to 4.56 V, then an RC decay: 1.92 V at +86 ms, 1.24 V at +138 ms (time constant about 91 ms) |
| DONE | first low at +137 ms |
| nStrobe | high with the 5 V (the LT48's pull-up, seen on PD2); first NOP strobe at +545 ms, then one every ~33 ms (the loop's pace) |

- **The hold works:** nothing was strobed for 545 ms after PD2 could see
  the LT48 (521 checks at about 1.05 ms), and the NOPs then kept the
  loop's pace, so none met a booting LT48. (The loop's own log of
  ReturnCodes was lost to an output filter.)
- **The power-on boot is the nReset boot** (owner's expectation): DONE at
  +137 ms against 87..117 ms after an nReset edge. The difference fits the
  RST node starting from the full rail (4.56 V) rather than the 3.37 V
  peak of an nReset: 100 ms x ln(4.56 / 3.12), about 38 ms later. Ready
  therefore roughly 390 ms after power-on (Busy was not probed); the hold
  leaves about 150 ms.
- One sample about 200 ms before the 5 V rise showed +7 V / -2 V on all
  four channels at once (the capacitor channel too): most likely the
  power switch's bounce picked up by the probes, not a signal.
- Before this run, the adapter dropped off USB 9.9 s into a first NOP loop
  while probes were being moved (Win32 error 433, then 1617); replugged,
  extension loaded again, self-test passed.

## The LT48 debugging tool: routing polarity and VCCP (2026-11-29)

`tools/lt48_debug` through the DLL; scope CH1 (10x, 2 V/div) on socket
pin 40, ZIF socket empty. (A first run read seconds-old data from a
rolling 200 ms/div display, see "The scope over USB"; these are from a
checked 1 ms/div.) Pin 40 reads 0.31 V with nothing on it: that is the
trace's offset, taken off below.

- **P1's Pin_State: 1 = connect, 0 = disconnect.** From the safe state
  (LABTOOL_OP_49) with VCCP at code 100 (5.00 V), LABTOOL_OP_1C with 4Fh
  (pin 40, state 1) put 5.05 V on pin 40; 4Eh (state 0) left it at 0 V,
  and after 4Fh, 4Eh took it off again. One routing command per attempt,
  from the safe state, so only one supply could be on the pin.
- **Vn 0 = VCCP** for LABTOOL_OP_10 (the code above set VCCP).
- **VCCP on pin 40** (`connect vccp 40`, then `dac vccp`):

  | Code (nominal) | Pin 40 |
  |---|---|
  | 40 (2.00 V) | 2.02 V |
  | 100 (5.00 V) | 5.05 V |
  | 160 (8.00 V) | 8.09 V |
  | 200 (10.00 V) | 10.11 V |
  | 240 (12.00 V) | 10.60 V: limited |

  Right after LABTOOL_OP_49, before any `dac vccp`, it gave 1.05 V. The
  scope is good to a few percent only: a calibration needs a meter.
- The pull-up DAC (0..15) did not move pin 40 with nothing routed to it.
- **VHH2 on pin 40** (`connect vhh2 40`, then `dac vhh2`; CH1 at 5 V/div,
  so one ADC count is 0.2 V, plus the scope's few percent):

  | Code (nominal) | Pin 40 | Below nominal |
  |---|---|---|
  | 20 (2 V) | 0.7 V | 1.3 V |
  | 50 (5 V) | 3.3 V | 1.7 V |
  | 100 (10 V) | 7.9 V | 2.1 V |
  | 150 (15 V) | 12.8 V | 2.2 V |
  | 200 (20 V) | 17.7 V | 2.3 V |
  | 250 (25 V) | 21.3 V | 3.7 V: limited |

  So the level at a pin is about 2.2 V below the DAC's nominal value
  (VCCP, through its relay, showed no such drop).
- The next two bullets are explained by section 8's swapped pin lists
  (2026-12-04, "VHH1A reaches a socket pin"): each command was sent for a pin
  it does not serve.
- **VHH1B on pin 40: nothing.** From the safe state, with Vn 1 and Vn 2
  both at code 100, LABTOOL_OP_21 with 4Fh left pin 40 at 0 V, and the
  copies of the VHH shift registers in internal RAM (28h..2Fh) stayed all
  00 after it. Not understood yet.
- **VHH1A on pin 39** (CH1 moved; VHH2 at code 100 gave 8.2 V there, so
  the probe was on it): from the safe state, LABTOOL_OP_20 with 4Dh, with
  Vn 2 or Vn 1 at code 100, left pin 39 at 0 V and RAM 28h..2Fh at 00; so
  did writing the VHH1A shift register directly (LABTOOL_OP_44 FF FF FF
  FF, Vn 2 at 5 V). After LABTOOL_OP_56 with 0Fh, 01h (over-current DAC
  15, "and enable"), LABTOOL_OP_20 4Dh set bit 0 of RAM 2Ch (listed as
  VHH1B[31:24] in spec 9.3), but pin 39 stayed at 0 V with Vn 1 and Vn 2
  at 5 V; LABTOOL_OP_49 cleared it. Not understood yet. Corrected 2026-12-04:
  LABTOOL_OP_56 itself sets that bit (its enable byte 01h; 00h clears it), not
  the routing command. A routing command for a pin it serves changes the
  other bytes.

The scope's accuracy: 8-bit samples, 25 counts per division (0.08 V at
2 V/div, 0.2 V at 5 V/div), a 0.3 V offset at 0 V on CH1 (taken off
above), and a gain checked only against a 3.3 V line ("The scope over
USB"): good to a few percent, not a calibration.

### The four rail DACs at the regulator test points (2026-12-02)

The owner's four probes (10x) on the test points beside the four
programming-voltage regulators inside the LT48 (each has a trimpot).
Seen from the back of the unit: CH1 rightmost, CH2 right of centre, CH3
left of centre, CH4 leftmost. Nothing routed to a pin, ZIF socket empty. Each
DAC (LABTOOL_OP_10, through `lt48_debug`) was stepped 0..255, one code
every ~0.6 s, and its test point read as the mean of 4,000 samples.

- **Which test point is which** (one DAC at a time to code 100; the
  silkscreen read by the owner afterwards):

  | DAC (LABTOOL_OP_10) | Spec section 8 | CH | Test point | Silkscreen |
  |---|---|---|---|---|
  | Vn 0 | VCCP | 2 | TP5 | "VCCP" |
  | Vn 1 | VHH1A | 1 | TP4 | "VHH1A(EVEN)" |
  | Vn 2 | VHH1B | 4 | TP7 | "VHH1B(ODD)" |
  | Vn 3 | VHH2 | 3 | TP6 | "VHH2" |

  Settled on 2026-12-04: the board's names are right. VHH1A (Vn 1, U45)
  feeds the even socket pins and VHH1B (Vn 2, U48) the odd ones, counted from
  pin 1 (VHH1A measured on pin 42, below). Section 8 had the DAC numbers 1 and 2
  swapped, and 9.4 the names at E800; both are corrected, and the table above
  gives the corrected names.
- **Every rail settles within one reading** (< 0.2 s), up and down, with
  no load.
- **Results** (scope windows of 0.5 V/div for VCCP and 1 V/div for VHH,
  the offset moved in steps; each window change read the same code in both
  windows, which agreed to 50 mV; above 24.9 V read again at 2 V/div):

  | DAC | CH | Code 0 | Flat up to code | Slope (nominal) | Steps (DNL) | Top |
  |---|---|---|---|---|---|---|
  | Vn 0 VCCP (TP5) | 2 | 1.09 V | ~22 | 50.6 mV (50) | -0.1..+0.2 LSB | 10.67 V from code 212 |
  | Vn 1 (TP4) | 1 | 1.26 V | ~13 | 101.5 mV (100) | -0.13..+0.22 LSB | 26.0 V at 255 |
  | Vn 2 (TP7) | 4 | 1.35 V | ~13 | 101.7 mV (100) | -0.14..+0.17 LSB | 26.0 V at 255 |
  | Vn 3 VHH2 (TP6) | 3 | 1.12 V | ~11 | 100.0 mV (100) | -0.16..+0.19 LSB | 25.6 V at 255 |

  Monotonic everywhere; the line through the linear part passes within
  0.1 V of 0 V at code 0, so the floor at low codes is the regulators'
  minimum output (about 1.1..1.35 V), not the DAC. The largest steps are
  at the binary carries (codes 64, 128, 192: +0.2 LSB). The slope errors
  (+1.3..+1.7 %) are within the scope's accuracy (about 1 %; different
  scales and offsets read the same voltage up to ~1 % apart): not proof
  that the trimpots are off. A meter is needed for that.
- **No interaction**: while one DAC was swept, the other three test
  points stayed within 30 mV of their floor (read every 8 codes).
- **Noise**: 15..30 mV RMS on every rail at every code, the same at code
  0, so mostly the scope's own; no ripple growing with the voltage.
- **Compared with the pins** (section above): VCCP's limit (10.67 V here,
  10.60 V on pin 40) is the rail's own. VHH2 reaches 25.1 V at code 250
  here but only 21.3 V on pin 40, and is ~2.2 V lower there across the
  range: the drop and the limit are in the path to the pin. The VHH1
  regulators follow their DACs; VHH1A/VHH1B did not reach a pin because the
  routing commands were sent for the wrong pins (next section). Whether anything (the FPGA, for example)
  loads a rail once it is routed was not tested here.

One VHH1 overlap reading (code 40, right after the scope's offset change)
came out 1.3 V high with three times the usual spread: the scope had not
settled. Codes 30..50 read again in one window gave clean steps of
92..115 mV.

### VHH1A reaches a socket pin (2026-12-04)

Scope CH1 (10x probe) on socket pin 42, the top board removed (so no bias
resistors on the pins), socket empty, `lt48_debug`.

- **Writing the shift register directly works:** LABTOOL_OP_44 with
  00 08 00 00 (bit 19) puts VHH1A on pin 42. No other of bits 0..23 does;
  bits 24..31 were kept 0. LABTOOL_OP_45 with 00 FF FF FF does not. So
  LABTOOL_OP_44 writes the VHH1A register (U45) and VHH1A feeds pin 42, an
  even pin.
- **The routing command is LABTOOL_OP_20**, not OP_21: it puts 4.01 V on pin 42
  (VHH1A at 5 V) and sets bit 19 in the RAM copy (29h = 08h); state 0 clears
  both. OP_21 for pin 42 does nothing. So VHH1A, OP_20, serves the even pins
  and VHH1B, OP_21, the odd ones. Section 8 had their pin lists swapped
  (corrected; OP_28..OP_31 by analogy, not tried).
- **OP_44 and OP_45** do not update the copies in RAM 28h..2Fh, and their first
  byte switches the mechanical relays, not VHH1 (owner). Keep it 0: the FF FF FF FF
  written in earlier tests switched on every relay of that register as well
  as its VHH1 outputs, with several supplies on one pin. The highest byte of
  VHH1B also holds the flag set by OP_56's second byte (seen as 2Ch = 01h);
  that it enables the current limit is only presumed (owner).
- **Drop from the rail to the pin: about 1.1 V**, constant from 8 V up:

  | Code (nominal) | Pin 42 | Below the rail (101.5 mV per code) |
  |---|---|---|
  | 20 (2 V) | 1.68 V | 0.35 V |
  | 50 (5 V) | 4.02 V | 1.05 V |
  | 80 (8 V) | 6.99 V | 1.13 V |
  | 100 (10 V) | 9.00 V | 1.15 V |
  | 140 (14 V) | 13.04 V | 1.17 V |

  The rail is worked out from the earlier sweep at TP4, not measured at the
  same time; the only load was the probe.
- **Switching VHH1A off gives a pulse above 22 V** on the pin (clipped), above
  8 V for 1.2 ms, on every switch-off, the same at 2, 5 and 10 V. The decay fits
  the probe's 10 MOhm and some tens of pF, so there is little charge behind it
  (inferred). Not measured with the top board's resistors or a device
  connected.

On pin 40, before the probe was moved, no supply showed up: VCCP's routing is
on the removed top board (owner), and VHH1 was sent with the wrong command. Not
explained: FF FF FF FF written directly with OP_44 and OP_45 showed nothing
there either.

## The FPGA path and socket pin 0 (2026-11-28, extension v0.11)

Scope CH1 (10X probe, ground at the FX2 USB connector shell) on socket
pin 0, the ZIF socket otherwise empty, the 1.8 m cable. FPGA bytes (nCommand
high) were sent one at a time with `test_shim_fpga --steps` (TT 2D, one
vector of one byte, reply byte from CheckBitsActual); the pin was read
0.5 s after each byte. The bytes are P2 of the parallel interface spec
(pin << 2 | state; states 0..3 named Output_Low, Output_High,
Input_Expecting_Low, Input_Expecting_High).

**Pin number.** Bytes for pin 1 (04, 05, 06) never moved pin 0 (except as
the strobe that carries out pin 0's pending change, below).

**A change to low lags one strobe.** State 1 takes effect at its own
strobe; a change from high to low (states 0, 2 and 3) takes effect only
at the next FPGA strobe, whichever pin that strobe is for (01, 00, 05:
pin 0 stays high after the 00 and drops at the 05). Sending a byte twice
always leaves the pin in its final state. Rule found over 58 steps, no
exception.

**Any strobe carries out the pending low, and command bytes are not pin
data.** With pin 0 high (state 1) and then a pending low (00, 02 or 03),
a single command-mode strobe drops it: one NOP (opcode 00, no DAC write,
no delay), an Echo Single Byte (4C 5A, echoed correctly), LABTOOL_OP_40 04
(LEDs) and LABTOOL_OP_0F F (pull-up DAC unchanged) each took the pin from
about 5.16 V to 0.15 V. Command bytes are not taken as pin writes:
LABTOOL_OP_40 with parameter 01 (the pattern of pin 0 state 1) left a low
pin 0 low, and with 00 (pin 0 state 0) left a high pin 0 high. So what
holds the pending low is released by something every strobe does, in both
modes. (Owner: the firmware's data pump does two bus operations per FPGA
byte, a read of the received byte that also writes it to the FPGA, and a
write that passes the FPGA's reply to the back-data register; which of them
clears Busy is not known. Both finish within one strobe, so they alone do
not explain a state held until the next strobe.)

**States and the pull-up DAC** (LABTOOL_OP_0F, all 16 values; each byte
sent twice):

| State | Vp=F | Vp=8 |
|---|---|---|
| 0 | 0.14 V | 0.13 V |
| 1 | 5.16 V | 3.59 V |
| 2 | 0.13 V | 0.14 V |
| 3 | 0.13 V | 0.14 V |

Only state 1 lets the pin go high, and the pull-up rail sets the level:
the FPGA does not drive it to 5 V. States 2 and 3 hold the pin low as
state 0 does, even against the pull-up at full scale, so with the
default logic-map they do not behave as inputs. Before the first sweep
state 1 gave 5.18 V, i.e. the rail was at its power-up value (matching
Vp E or F); the sweep was ended at Vp F again.

Pin 0 in state 1 against Vp:

| Vp | 0..4 | 5 | 6 | 7 | 8 | 9 | A | B | C | D | E | F |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| V | 0.14 | 2.60 | 2.95 | 3.27 | 3.60 | 3.92 | 4.26 | 4.57 | 4.85 | 5.12 | 5.16 | 5.16 |

About 0.32 V per step from 5 to D; at 4 and below the pin drops to
0.14 V instead of following the trend (not explained).

**Reply bit 0.** State 1 always replies 1, state 0 always 0 (also while
the pin is still high from the lag). States 2 and 3 reply the same for the
same pin level, whatever the expected level in bit 0: 0 with the pin low;
right after state 1, while the pin was still high from the lag, 1 at
5.17 V (Vp F) but 0 at 3.59 V (Vp 8). So in these measurements bit 0
of the reply did not act as a pass/fail compare with the expected level;
it looks like a read of the pin with a threshold between 3.6 and 5.2 V
(two points only).

**Busy and the reply on FPGA strobes.** CH1 on the LT48 connector pin 11
(Busy), CH2 on pin 15 (BackData 1, reply bit 0 with BackMux high; a clip
from the solder side), grounds at the FX2 USB connector shell. Traffic:
`--steps` line `W 256`, TT 2C with bytes 01 00 01 00 ... for pin 0, so
reply bit 0 flips on every strobe and no reads move BackMux. Trigger
Busy falling at 1.5 V, 4 ns per sample, five strobes:

| Busy high | BackData 1 changed |
|---|---|
| 4836 ns | 96 ns before Busy fell |
| 4668 ns | 96 ns before |
| 5084 ns | 96 ns before |
| 4916 ns | 96 ns before |
| 4752 ns | 100 ns before |

The reply is on the line about 0.1 us before Busy falls, as on command
strobes (B1): Busy is cleared after the data pump's second operation
(the reply to the back-data register), as the owner assumed. BackData 1
changed once per strobe and not again after Busy fell. The firmware
samples 0.83..1.0 us after it sees Busy low, so FPGA replies have that
whole wait as margin. Busy high 4.67..5.08 us per FPGA byte (spec T_fpga
4.5 us); in the wait loop the strobes came every 7.0 us.

**All 48 pins, by reply bit only** (no scope, pull-up DAC at F, ZIF socket
empty). All pins set low (state 3, twice), then for each pin p: state 1
(release), state 3 to each of the other 47 pins, state 3 to p twice.
Every pin: the other 47 read 0 (releasing p never raised another pin),
p read 1 with the low still pending, then 0. 48 of 48 pins, 2,400 FPGA
strobes, no unexpected reply. So every pin number selects only its own
pin, and every pin can be released to the pull-up, pulled low and read.
(The state 1 reply itself is always 1 and proves nothing; the read with
state 3 shows the pin was high.) Not tested: an input driven from
outside (needs a jumper or a device in the socket).

Consequence: the FPGA stress test (`shim/test/test_shim_fpga.c`) was
written for the spec's model (reply = level xor bias) and is not run; its
probe and rounds have to follow the behaviour above. 00h as FPGA data
does drive pin 0 low, at the next FPGA strobe.

## The adapter's LEDs in the pin mode (2026-11-30, extension v0.20)

Owner's probes on the junctions between each LED and its resistor (the
LEDs go to 5 V), CH1 the green LED (Led2, PA5: high speed), CH2 the yellow
one (Led, PA4: USB activity); levels read by script, 10 ms windows.

| State | Yellow node |
|---|---|
| LED on (driven low) | 3.00..3.12 V (5 V minus the LED) |
| Off, driven high by the stock firmware | 3.52..3.60 V |
| Off, pin an input (fixed v0.20, during traffic) | 3.44..3.52 V |

- The two "off" levels are close: at almost no current the LED still
  holds about 1.5 V, so an input does not float to 5 V. Only the
  difference tells them apart.
- First v0.20: in the pin mode without power or strobes, yellow stayed at
  3.52..3.60 V (off, driven high) and never came on; leaving the mode
  brought it back. The extension had cleared the PA4 latch once, then its
  own `orl IOA, #0Fh` (idle levels, on entering) read PA4 (input, off,
  high) and wrote that 1 back into the latch; when the stock firmware
  switched the LED on, PA4 drove high. So **read-modify-write instructions
  on the FX2's IOx read the pins, also for inputs, and write those levels
  into the latches**, unlike the 8051. Nothing else in the extension
  depended on an input's latch.
- Fixed: `show_leds` clears the PA4/PA5 latches right before it sets their
  output enables, on every main-loop pass. Then yellow is on (3.04 V) in the
  idle pin mode and goes off as an input (3.44..3.52 V) during
  `test_shim_hw`, which passes. During a 12 s `test_shim_stress` run it
  blinks (3.0 V on, off up to 3.56 V; the resolution, 0.04 V, cannot tell
  that last step from driven high, the emulator's pin model can: no LED
  pin drives high). Stress run clean, all 914 planted failures reported.

## Echo Many on the scope: strobe, Busy and the return path (2026-12-01, extension v0.20)

Pictures for the documentation. The LT48 through the shim: Echo Many
Bytes (4D AA 55 FF) with 256 pairs (Di, padding D0h), Di alternating F0h
and 0Fh, sent with TT 2D as vectors of two bytes (CheckBitsIgnore FFh, so
the extension reads both nibbles after every padding strobe and nothing
fails; the last reply, 0Fh, was checked each time: over 8 million pairs,
no failures). Owner's probes on the Driver Board, held by hand; 1.8 m
cable; grounds at the FX2 USB connector shell; ZIF socket empty. 2 us per
division, 4 ns per sample; times at 1.5 V.

![nStrobe rising to Busy rising](../images/scope-echo-nstrobe-busy.svg)

- **Busy rises 359 ns after nStrobe rises through 1.5 V** (200 ns after
  2.5 V). nStrobe rises slowly (open collector and the LT48's pull-up,
  about 1 us to 5 V); Busy is driven and sharp.
- nStrobe low 867 ns (v0.13: 0.88 us at the board end). Busy high
  1.98 us per byte in Echo Many.

![Busy falling, BackMux and BackData](../images/scope-echo-busy-backmux-backdata.svg)

- **BackData changes 96 ns before Busy falls**, here from the command
  interpreter; the parallel spec (section 6) gives about 0.1 us for FPGA
  bytes.
- BackMux falling to BackData changing: 20 ns. BackMux rising: BackData
  changes 20 ns after BackMux passes 1.5 V; BackMux itself takes 380 ns
  from 1.5 V to 3.5 V (pull-up only), so the LT48's threshold, not the
  full swing, sets that delay.
- Pin 15 (BackData 1) reads bit 0 with BackMux high and bit 4 with it
  low, at the bit's own level: 1 then 0 for 0Fh, 0 then 1 for F0h.
- The extension needs 3.8 us from Busy falling to the next nStrobe
  falling when it only waits. When it reads: 5.3 us from Busy falling to
  BackMux falling, BackMux low 1.2 us, then 1.3 us to the next strobe
  (7.9 us from Busy falling). The emulator's turnaround at 4.5 us Busy is
  about 2.7 us: with Busy only 2 us long, the per-strobe work after the
  release (v0.7) is no longer hidden. Not investigated further.
- Scope: at 500 ns/div the 10K points still came at 4 ns per sample
  (all four channels on), so taking them as 20 divisions gave a time
  axis 4x too short (nStrobe low read 283 ns). The sample interval per
  channel set is measured below ("The scope's sample interval").

All four in one shot (owner's four probes held together; live after 79 s):
one padding strobe, the reply, the extension's read of both nibbles and
the next strobe. The edge-to-edge delays match the shots above within
30 ns; Busy falling to BackMux falling took 5.37 us here (5.26 above).

![One strobe to the next](../images/scope-echo-combined.svg)

### FPGA bytes with a read on every byte (2026-12-01, extension v0.20)

Is the FPGA data pump slow when every byte is read back? FPGA bytes D0h
(pin 52, harmless) in default mode after a NOP, 256 per transfer, through
the DLL, no failures in any mode. Per strobe, USB time between transfers
included (5 s each):

| Transfer | us per strobe |
|---|---|
| TT 2C: wait only | 8.99 |
| TT 2E: receive, a full byte read every strobe | 11.90 |
| TT 2D, vectors of 1, CheckBitsIgnore FFh: test every byte | 13.55 |

On the pins, TT 2D (owner's probes on the Driver Board, 1.8 m cable, 4 ns
per sample, 1.5 V): **12.66 us strobe to strobe**: nStrobe low 0.88 us,
nStrobe rising to Busy rising 0.34 us, Busy high 4.76 us (the LT48's
FPGA), **Busy falling to the next nStrobe falling 5.02 us**. The first
strobe of a transfer was held low 2.46 us. Without reads the same bytes
came every 7.0 us ("The FPGA path and socket pin 0").

The emulator (`measure_turnaround.py`, Busy 4.8 us) agrees:

| Loop | Turnaround | Period |
|---|---|---|
| FinalWait (wait only) | 1.52 us | 7.25 us |
| ArrayRead, one or both nibbles | 2.85 us | 8.58 us |
| ArrayTest, period 1 (both nibbles) | 5.35 us | 11.08 us |
| ArrayTest, period 8 | 1.69 us (1.19..5.35) | 7.42 us |

So with a test on every byte the extension took about 60% of the time.
A cycle trace showed why: the work after the release (6.75 us) ran past
Busy (about 5.1 us), mostly the strobe count (a call, then a 16-bit
compare with the period); and the test put the byte together before
deciding. **Extension v0.21** counts with one increment per strobe and
tests each nibble as read (`docs/notes/extension-notes.md`, "The
ArrayTest loop"): emulator 11.08 -> 9.67 us per tested byte. Through the
DLL, 5 s each: TT 2D test every byte 13.55 -> 11.30 us per strobe (TT 2C
8.52, TT 2E 11.23 in the same run, about 0.5 us faster than before
without a change: the spread between runs). `test_shim_stress` 120 s: no
failures, 9,549 planted failing vectors reported exactly, its "vectors"
rounds 9.92 us per strobe (11.3..11.5 before). The read loop's 2.85 us
also has room (T_back and T_mux need about 0.6 us).

### The scope's sample interval (2026-12-01, test plan 7.4)

The VDS6104A reports no sample rate over SCPI (`:ACQuire:SRATe?` and
similar answer nothing) and its waveform preamble has no field that
changes with the timebase or the channels. Its own measurements answer
(`:MEASure:SOURce CH1`, `:MEASure:NWIDth?`) but jumped between 1.0 and
1.6 us for the same pulse and gave 1E+36-like values at 200 and 100
ns/div: no use as a reference. So the interval was taken from the record
itself: the same nStrobe pulse (Echo Many, 1.8 m cable, CH1 on the Driver
Board's pin 1, owner's probe) counted in samples at 1.5 V, one shot per
timebase, per set of channels switched on (CH2..CH4 without probes):

| Channels on | 2 us/div | 1 us/div | 500 ns/div | 200 ns/div | 100 ns/div | Shortest interval |
|---|---|---|---|---|---|---|
| CH1 | 218 | 434 | 859 | 861 | 857 | **1 ns** (1 GS/s), from 500 ns/div |
| CH1 + CH2 | 216 | 437 | 435 | 431 | 433 | **2 ns** (500 MS/s), from 1 us/div |
| CH1 + CH3 | 215 | 215 | 216 | 215 | (548) | **4 ns** (250 MS/s) at every timebase |
| CH1..CH4 | (615) | 215 | 215 | (612) | (550) | **4 ns** |

- The pulse is 860..872 ns wide at every setting once the interval is
  taken as tb/500 down to the shortest one, and that shortest one below.
  Counts in brackets are another pulse: the longer first strobe of a
  transfer (about 2.2..2.5 us at 4 ns).
- So the 10K points span 20 divisions (tb/500 per sample) only while that
  is no shorter than the channel set allows; at faster timebases the
  record keeps its interval and covers more than 20 divisions, the
  trigger still at sample 5000.
- **Two channels of the same pair (CH1 + CH2) get 500 MS/s; one from
  each pair (CH1 + CH3) only 250 MS/s**, as do all four. CH3 + CH4 alone
  not tried. Use CH1 alone (1 ns) or CH1 + CH2 (2 ns) for timing captures,
  and switch the others off.

### Timing characterisation at 1.8 m (2026-12-01, test plan 7.4)

Extension v0.21, shipped delays (strobe low 8 cycles). 1.8 m cable; the
owner's probes on the Driver Board's LT48 connector (7.4: the reference
at every cable length). Only the channels used switched on: two at 2 ns
per sample, one at 1 ns ("The scope's sample interval"). Traffic: Echo
Many with F0h/0Fh (command interpreter bytes). 3..4 single shots per
capture, edges interpolated between samples. Times at 1.5 V unless
stated; 10-90 % between the measured low and high levels.

**Edges**

| Line | Driven by | Falling | Rising |
|---|---|---|---|
| nStrobe (pin 1) | FX2, open collector | 3.3..4.8 ns | 1.02..1.16 us (1.0 to 3.5 V: 445..450 ns) |
| D0 (pin 2) | FX2, open collector | fast (driven) | 1.06..1.09 us (1.0 to 3.5 V: 505..520 ns) |
| nCommand (pin 16, after the latch) | FX2, open collector | 3.0..3.3 ns | 0.67..0.82 us (1.0 to 3.5 V: 480..490 ns) |
| BackMux (pin 17) | FX2, open collector | 3.7..4.1 ns | 0.84..1.0 us (1.0 to 3.5 V: 411..495 ns) |
| Busy (pin 11) | LT48 | 12..15 ns | 10.4..11.7 ns |
| BackData 1, 2 (pins 15, 13) | LT48 | 10.8..13 ns | about 10 ns to 3.5 V, then a slow tail |

**Relations**

| What | Measured | Parallel spec |
|---|---|---|
| nStrobe low, 1.5 V to 1.5 V (8 cycles at the FX2) | 871 ns (a transfer's first strobe: about 2.2 us) | T_strobe 500 ns |
| nStrobe rising to Busy rising | 351 ns from nStrobe at 1.5 V; 190..196 ns from 2.5 V; 90..98 ns from 3.0 V | T_send 200 ns |
| Busy high per command byte (Echo Many) | 1.49..2.08 us | |
| BackData change before Busy falls | 93.6..94.5 ns (BackData 2; BackData 1: 96 ns) | T_back 500 ns |
| BackMux falling to BackData | 41..44 ns | T_mux 100 ns |
| BackMux rising to BackData | BackData changes 0..4 ns after BackMux passes 1.5 V | T_mux 100 ns |
| D0 falling after nStrobe falls | 167 ns (`mov IOB,R3`, 2 cycles) | |
| D0 falling before nStrobe rises | 691..706 ns | T_setup 100 ns |
| D0 rising (head start) | released about 3.0 us after the previous nStrobe rose; 3.5 V about 0.5 us later | |

- Busy follows nStrobe within about 0.1 us of nStrobe reaching 3 V: the
  LT48's 74HC14 switches on the way up between 2.5 and 3 V, and most of
  the 351 ns is nStrobe's own rise through the pull-up.
- With the falling direction's 42 ns as the LT48's delay, BackMux
  rising is seen at only about 1.1..1.3 V, about 0.1 us after the FX2
  releases it: the slow rise matters only up to that level.
- A high D0 dips to 3.2..3.8 V for about 20 ns when nStrobe falls, then
  overshoots to about 6 V and rings about 4.2..4.4 V until the byte goes
  out; early in the strobe, long before Busy latches the data.
- Setup and hold: "Shortest strobe, setup and hold at 1.8 m" below.
  Still to do for 7.4: the narrowest strobe the LT48 takes, then all of
  it at 0 m. The firmware's speed (turnaround, periods) is test plan 7.5,
  before and after the byte-loop work.

### Shortest strobe, setup and hold at 1.8 m (2026-12-01, test plan 7.4)

Same set-up as above (1.8 m, Driver Board's LT48 connector, owner's
probes for the scope part). Times relative to the FX2 releasing nStrobe,
at its pins, unless stated.

**The sweep tool had not been testing its variants.** Since the shim
manages the extension (2026-11-27 12:06) its DLL puts its own bundled
build back whenever a different one is loaded, and `tools/timing_sweep.py`
loaded each variant only with the loader: every sweep step from then on
ran the shipped build. Affected: the 1.8 m sweep of 2026-11-27, the 0.3,
1.2, 2.1, 3 m and the 10 m sweeps of 2026-11-28 (corrections added above
and in `docs/notes/cable-length.md`). The sweep now gives the DLL the
variant (`USB2LT48_EXTENSION`). And since v0.19 the shim resets the LT48
when a process first opens it, which wiped the LT48 test handlers
between the sweep's phases: `test_timing` now opens without that reset
(`U48_OPTION_NO_LT48_RESET`).

**Every delay at its shortest together** (strobe low 4 cycles, Busy seen
low to the first nibble 8, BackMux to the second nibble 6): 5 rounds x
6 patterns x 10,000 = 300,000 strobes, no failures.

**Shortest strobe on the scope** (variant `strobe_low=0`, 4 cycles,
333 ns at the FX2; Echo Many through the DLL, 270,080 pairs, no
failures): nStrobe low 497..520 ns at 1.5 V at the Driver Board; Busy
rises 352..355 ns after nStrobe passes 1.5 V, as with 8 cycles; nStrobe
falling to Busy rising 856..872 ns (8 cycles: about 1,220 ns).

**Setup and hold** (wait-loop variants `setup`, `late`, `hold`: the
data changes N + 2 cycles before or after the release, head start off,
command bytes untouched; the LT48's receive check counts every byte;
2,000..10,000 strobes per pattern):

| Data change, relative to the FX2's release | Result |
|---|---|
| 2..30 cycles before (167 ns .. 2.5 us; strobe 32 cycles) | pass |
| 2 cycles after (167 ns), new byte | some bytes wrong (bits going high too late) |
| 14 cycles after (1.17 us) and later, new byte | every byte wrong: the old byte was taken |
| 2, 4, 6 cycles after (167, 333, 500 ns), old byte changed | fail |
| 7 cycles after (583 ns) and later, old byte changed | pass (7 cycles tried later, 10,000 strobes per pattern) |

- So the LT48 takes the byte **between 500 and 583 ns after the FX2
  releases nStrobe**, where Busy rises (about 550 ns at 1.8 m). The data
  may change up to the release (rising bits included); it must stay
  **at least 7 cycles (583 ns) after it** (T_hold guessed 300 ns): nStrobe's
  slow rise delays the latch.
- Resolution: one FX2 cycle (83 ns); the variants cannot change the data
  less than 2 cycles from the release.
- The shipped loops change data only while nStrobe is low (falling
  bits) or about 3 us after the release (the head start for rising
  bits), well outside that window.

**Narrowest strobe** (variant `narrow`: the byte out before the strobe,
then `clr` and `setb` back to back, nStrobe low 2 cycles, 167 ns at the
FX2; the first strobe of an operation as shipped): the LT48's receive
check, 5 rounds x 3 patterns x 10,000 strobes on it (300,000 with the
send patterns), no failures; FPGA bytes D0h with TT 2C, 840,704 strobes,
no failures. On the scope (nStrobe and Busy, 2 ns per sample, 4 shots):
nStrobe fully low for about 170 ns (with ringing in its first 20 ns),
then the usual rise through the pull-up, 1.5 V about 340 ns after it
fell; Busy rises 344..346 ns after that, as with the longer strobes. So
the narrowest pulse the FX2 can make is taken; the LT48's own minimum is
below it and cannot be found from the FX2 (T_strobe, guessed 500 ns, is
not a limit at 1.8 m).

### Timing characterisation at 0 m, and per metre of cable (2026-12-01, test plan 7.4)

The same captures and sweeps as at 1.8 m (above), with the Driver Board
plugged straight into the LT48: the Driver Board's LT48 connector is the
LT48's own. Extension v0.21, owner's probes, 1..2 ns per sample.

| | 0 m | 1.8 m | Per metre (straight line) |
|---|---|---|---|
| nStrobe rising, 10-90 % | 483..489 ns | 1.02..1.16 us | +0.33 us |
| D0 rising, 10-90 % | 434..450 ns | 1.06..1.09 us | +0.35 us |
| nCommand rising, 10-90 % | 426..458 ns | 0.67..0.82 us | +0.17 us |
| BackMux rising, 10-90 % | 431..465 ns | 0.84..1.0 us | +0.25 us |
| nStrobe, D0, BackMux falling, 10-90 % | 7.4..7.9 ns | 3.3..4.8 ns | |
| nCommand falling, 10-90 % | 14 ns | 3 ns | |
| Busy edges | 16..17 ns | 10..15 ns | |
| nStrobe low at 1.5 V (8 cycles at the FX2) | 752 ns | 871 ns | +66 ns |
| nStrobe 1.5 V rising to Busy rising | 171 ns | 351 ns | +100 ns |
| the same from 2.5 V / 3.0 V | 97..99 / 50..57 ns | 190..196 / 90..98 ns | |
| BackData change before Busy falls | 99 ns (one shot) | 93.6..96 ns | none |
| BackMux falling to BackData (1.5 V) | 15..20 ns | 41..44 ns | +14 ns (there and back) |
| BackMux rising: BackData after BackMux passes 1.5 V | 1..4 ns rising, 41..49 ns falling | 0..4 ns | |
| A high D0 when nStrobe falls dips to | 4.56 V | 3.2 V | |
| Every delay at its shortest together | 300,000 strobes, pass | 300,000, pass | |
| Narrowest strobe (2 cycles, 167 ns at the FX2) | 300,000 strobes, pass (no scope shot) | 300,000, pass | |
| Data change before the release (setup variant, 167 ns .. 2.5 us) | pass | pass | |
| Old byte changed after the release (hold variant) | fails at 167 ns, passes from 250 ns | fails to 500 ns (6 cycles), passes from 583 ns (7 cycles) | |
| New byte after the release (late variant) | fails from 167 ns | partly at 167 ns, all from 1.17 us | |
| **The LT48 takes the byte, after the FX2 releases nStrobe** | **167..250 ns** | **500..583 ns** | **about +0.19 us** |

- The cable's capacitance on the pulled-up lines sets almost all of it:
  rising edges take about 0.3 us more per metre, so nStrobe reaches the
  LT48's Schmitt threshold, and Busy rises (latching the byte), later.
  The LT48's own reactions are the same at both lengths (about 0.1 us
  from nStrobe at 2.5 V to Busy; the reply about 0.1 us before Busy
  falls). Busy is driven and is not slowed by the cable.
- Falling edges are driven and fast at both lengths; at 0 m the driver
  sees the LT48's inputs (about 180 pF each, parallel spec section 3)
  directly and they fall a little more slowly.
- The dip on a high data line when nStrobe falls is crosstalk in the
  cable: 3.2 V at 1.8 m, 4.56 V without it.
- The straight-line figures are from two lengths only; 3 m and 10 m were
  not measured on the scope. For the latch point: about 0.21 us +
  0.19 us per metre, so about 0.8 us at 3 m.

### Extension v0.22: the reset waits T_blackout with the margin (2026-12-01)

The margin rule (150 % of the measured average, owner: "consistency is
always good") applied to the wait between the nReset pulse and the NOP of
LT48_RESET: T_blackout 47 ms (the Schmitt trigger at rest) x 1.5 = 71 ms,
in the FX2's units of 4.1 ms rounded up: `RESET_SETTLE_UNITS` 18, 74 ms
(was 16, 66 ms). A first NOP lost to a longer blackout is still retried:
the second attempt's NOP comes at about 148 ms, inside the same boot,
leaving Busy about 178 ms (150..450 ms window); 100 ms would be too long
for that ("The reset blackout and component tolerance"). At most 3 x
(74 ms + 2 x 450 ms) = 2.92 s, inside the shim's 3 s.

- Emulator: all checks pass (`test_extension.py` now takes the wait from
  the build's symbols); the 80 ms blackout case still loses the first NOP
  and is confirmed at the second attempt (Busy 2,754 steps, 176 ms).
- On the LT48 (1.8 m): loader self-test, `test_shim_hw` (KP_OPEN with
  the reset 867 ms; the reset through IOCTL_02 596 ms), 30 resets in a
  row all confirmed at the first attempt: Busy after the NOP 251.8..252.1
  ms (about 8 ms less than with 66 ms: the same boot, the NOP later), soft
  reset 239.0 ms, about 566 ms per reset.

### Extension v0.23: the byte loops per kind of read (2026-12-01, test plan 7.5)

The owner's design (`docs/notes/extension-notes.md`, "The byte loops per
kind of read"): nCommand fixed after the first strobe, one loop per kind
of read, bits 3..0 with the Busy sample, inline fetch and store, pin
timing from the 150 % table. The emulator's LT48 model now checks the
margined 2 m limits from the FX2's pin changes (strobe and setup 0.25 us,
hold and first Busy sample 0.917 us, Busy rising 0.59 us after the
release, BackData valid when Busy falls); v0.22 passed it unchanged.

- Emulator: all 622 checks pass (new: ArrayRead with bits 3..0 only,
  7..4 only, none; OverlappedWait's over byte; a 278-byte packet whose
  OutBytes are taken across 256). Periods: the table in the extension
  notes.
- On the LT48 (1.8 m): loader self-test and damage test, `test_shim_hw`
  (Echo Many 500 strobes in 2.3 ms), `test_timing check` (6 runs), a
  120 s `test_shim_stress`: no failures, 14,394 planted failing vectors
  reported exactly; echo38 6.05 us per strobe (v0.21 10.99), vectors 7.57
  (9.92), 15.7 million strobes (10.6 million).
- FPGA bytes D0h through the DLL, 256 per call (`fpga_pump`): TT 2C 8.54
  us per strobe (v0.21 8.52, on another day), 2E 9.81 (11.23), 2D 10.43
  (11.30). In one session v0.23 against v0.22: 2C 8.65 against 9.69
  (below: the pins).

**The FPGA wait loop on the pins, v0.22 against v0.23** (same session,
1.8 m, owner's probes on nStrobe and Busy at the Driver Board; `fpga_pump
2c`: FPGA bytes D0h, 256 per call; the DLL given each build with
USB2LT48_EXTENSION). Medians at 1.5 V:

| | v0.22 | v0.23 |
|---|---|---|
| Strobe to strobe | 7.25 us | **6.50 us** (emulator: 7.25 -> 6.50) |
| Busy high (the LT48's FPGA) | 5.04 us | 4.97 us |
| Busy falling to the next nStrobe falling | 0.74 us | 0.57 us |
| nStrobe low | 0.87 us | 0.62 us |
| nStrobe 1.5 V rising to Busy rising | 0.35 us | 0.34 us |
| 254 strobes | 1,771 us | 1,646 us |
| No strobes between two calls | about 670 us | 480..522 us |
| Through the DLL in the same session | 9.69 us per strobe | 8.65 us per strobe |

- Each call of 256 bytes came as 254 strobes, a 72 us pause and 2
  strobes: two operations, since one carries at most 254 OutBytes
  (PacketLength is one byte and also counts StrobeCount). Whether the
  pause is a USB packet boundary or the FX2's work between two operations
  is not known yet; it costs about 3 %.
- Per call about 0.5 ms passes with no strobes: the USB round trip and
  the PC side. That is about 22 % of the time through the DLL with 256
  bytes per call; only more bytes per call or more calls in flight would
  win it back. The LT48's own Busy is now about 76 % of a strobe.
- The "no change" through the DLL above compared runs on different days.

### Extension v0.24: ArrayTest at short Busy times (2026-12-01)

ArrayTest with AssertionCheckPeriod 1 in its own loop without counting,
the count's "due" in C for other periods, a shorter test
(`docs/notes/extension-notes.md`). Emulator: all 623 checks pass (new: the
counter after a period-1 operation), which v0.23 also passes; test every
byte 6.43 -> 5.44 us per strobe at Busy 2.0 us, 8.17 -> 7.92 at 4.8 us.
On the LT48 (1.8 m): self-test, `test_shim_hw`, timing check, 60 s stress
clean (6,839 planted failing vectors reported exactly); FPGA bytes with a
test on every byte through the DLL 10.43 -> 10.20 us per strobe.

### Extension v0.25: less work between operations (2026-12-01)

Each call of 256 bytes is two operations (one carries at most 254
OutBytes), and the scope showed 72..74 us without strobes between them
in every call. The emulator reproduces it (69.6 us from the first
operation's last release to the second's first strobe) and shows it is
the extension's own work at every operation boundary, not USB: the
"last" wait (mostly the final Busy), finishing the reply, parsing and
checking the next operation (about 22 us), the Driver Board check (13.4
us, due after any operation longer than a millisecond), the reply
header, the "over" wait and the first strobe's set-up.

Version 0.25 trims what changes nothing the extension does: the Driver
Board check waits 3.2 us for PD0 (150 % of the measured 2.0 us, was 10
us), an "over" wait on the pins with Busy already low skips
read_opportunity, the reply header is written inline, the nCommand levels
are worked out in fewer steps, and data transfers are dispatched first.
Emulator: 69.6 -> 56.1 us between the two operations; all 623 checks
pass. On the LT48: self-test, `test_shim_hw`, timing check, 60 s stress
clean (6,900 planted failures reported). Through the DLL it hardly shows:
a call with one short operation (echo23) costs about 260 us, nearly all
of it the USB round trip and the PC side; the per-operation work matters
only when several operations share a USB packet. The parsing and checks
(about 22 us) were left as they are.

### Overnight run on extension v0.25 (2026-12-01/02)

8 hours over the 1.8 m cable, through the DLL, ZIF socket empty: 9 rounds
of `test_shim_stress` (50 min each, the last shorter) and, between them,
`fpga_pump` 2c, 2d and 2e (3 min each).

- `test_shim_stress`: 3.33 billion strobes, every byte checked, no
  failures; all 3,026,076 planted failing vectors reported exactly. By
  round type: echo38 (the low-nibble read loop) 1.59 billion strobes,
  vectors (the ArrayTest loop) 1.59 billion, ver2E/ver35 (both nibbles)
  150 million, echo23 12 million.
- `fpga_pump` (FPGA bytes: the send loop, test every byte, receive): 24
  runs, 448 million strobes, no failures.
- The `test_timing check` between rounds did not run: the script started
  it from `build\`, where it does not find `build\lt48_timing.hex` (a
  fault of the script, not a result).

## The FPGA over the LT48's own bus (2026-12-05)

The first device-engine experiment (`docs/notes/broader-platform-support.md`,
"The device engine"): can a soft opcode on the LT48 reach the XC3030A at
F000h and act like FPGA bytes from the PC? The FPGA had the default
logic-map, and the ZIF socket was empty. Test handlers are in
`firmware/lt48_test/lt48_fpga_bus.a51`:
- LABTOOL_OP_73 (sequence): for each byte, write F000h, then read F000h.
- LABTOOL_OP_74 (toggle): writes three bytes in turn, Rounds times.

Parameters go in and replies come out through internal RAM 50h..77h
(OP_53 / OP_52). The tool is `shim/test/test_fpga_bus.c` and the emulator
test is `firmware/test/test_lt48_fpga_bus.py`. Run them from the repository
root after `tools\build_firmware.cmd` and `tools\build_shim.cmd`:

```
build\test_fpga_bus.exe compare
build\test_fpga_bus.exe seq 00 D0 04 D0
build\test_fpga_bus.exe toggle 01 00 D0 3000 20
```

- **Compare: same replies on both paths.**
  - Setup: pull-up level F (OP_0F), then the same 32 bytes sent two ways:
    as FPGA bytes through the port (TT 2D, every reply read) and through
    OP_73 at F000h.
  - The bytes: pin numbers 0 and 1 (socket pins 1 and 2) in states 0..3,
    with D0h padding between them.
  - Result: all 32 replies are identical in every bit.
  - D0h and the low states reply FEh; state 1 replies FFh.
  - States 2 and 3 reply FFh while the pin is still high and FEh once it
    is low.
- **Scope: socket pin 1 (pin number 0) during `toggle 01 00 D0 3000 3000`.**
  - Setup: CH1 10x, probe held by hand, ground on the FX2 USB connector
    shell, 2 us/div, 4 ns samples, 4 shots, 46 edges.
  - High 1.50 us: from the 01h write to the 00h write.
  - Low 4.00 us: from the 00h write, through the D0h write, to the next
    01h write.
  - Period 5.50 us, exact to the sample. That is 11 machine cycles of
    0.5 us, so the MCU runs 12 clocks per cycle at 24 MHz, as the handler's
    cycle counts assumed.
  - **On this path a state 0 write pulls the pin low at that write**, and
    a state 1 write releases it at that write. No strobe is involved. D0h
    leaves the pin as it is.
  - Edges are short: falls about 8 ns (two samples, so limited by the
    sample rate), rises 12..260 ns (mean 49 ns).
  - Levels -0.5..5.6 V, including ringing on the hand-held probe.
- Speed: one OP_74 call of 3000 rounds (16.5 ms of writes) takes 17.76 ms
  through the DLL. 3000 calls ran with no failure (9 million rounds).
- **States 2 and 3 on the scope (same day; probe clipped into the
  socket): they hold the pin low, as section 6 of the parallel spec says,
  but they pull it low slowly.**
  - Setup: as above, 800 calls per pattern, 3 shots each.
  - Patterns tried:
    - 01 02 D0 and 01 03 D0;
    - 02 02 02, 03 03 03, 02 D0 D0, 03 D0 D0, D0 D0 02, D0 D0 03;
    - 02 03 D0, 02 D0 03, 03 D0 02.
  - **Without a 01 the pin stays low**, 0.08..0.28 V (mean 0.19 V), with
    no edges. That includes every change between states 2 and 3.
  - **01 then 02 or 03** (rounds of 5.5 us):
    - The rise at the 01 write is sharp (12 ns), to about 5.3 V.
    - The pin stays high until the 02 or 03 write, 1.5 us later.
    - Then it falls slowly, in an exponential-looking curve: 2.5 V about
      1.1 us later, still about 0.6 V when the next 01 comes 4 us later.
    - Crossings of 2.5 V: high 2.65 us, low 2.86 us.
    - By contrast, a 00 after the 01 pulls the pin low in about 8 ns.
  - So state 0 drives the pin low hard, and states 2 and 3 pull it low
    weakly.
  - **The weak pull is on the LT48, not the probe.** The test read the
    replies with OP_73:
    - Bytes: `seq 00 D0 01 02 02 02 02 02 02 02 01 03 03 03 03 03`. Each
      reply reads the pin 1 us after its byte, and the bytes are 5 us
      apart (10 machine cycles; first written here as 3.5 us, corrected
      after the scope measured it).
    - Probe in the socket and probe out gave the same row, three times
      each: 01 FFh; the first 02 or 03 after it FFh; every later one FEh.
    - So the pin is below the reply's threshold within 6 us of the 02 or
      03 even with nothing attached.
    - A probe of 10 MOhm could not pull that fast anyway: that needs about
      35 uA (15 pF, 2.5 V in 1.1 us).
    - The pull is the input bias with the pull-up enable off (see "The
      pull-up DAC and the pull-up enable" below). Whether the probe's
      capacitance slows the fall was not measured: the reply only resolves
      5 us.
  - The reply still reads the pin, so after a 01, a state 2 or 3 reply
    depends on how long ago the 01 was. This fits the compare replies
    above: FFh while still high, FEh once low.
  - **Measurement fault, corrected here:** a first run seemed to show
    02 03 D0 toggling. Its three shots were identical and the scope said
    READY: the single sweep never triggered, and the scope returned the
    previous pattern's waveform. Run again, 02 03 D0 stays low. A shot
    counts only with status STOP.
- **Only bit 0 of the reply carries information.**
  - Bits 1..7 were 1 in every reply, on both paths.
  - Owner: the default image does not drive them; the 1s are the bus's
    idle level.
  - States 2 and 3 replied alike (the pin's level in bit 0), so the
    default image has no compare with an expected level.
  - Assertion testing therefore needs either a compare in 8051 code (one
    bus read per pin) or a different FPGA image.
- **Socket pins 1 and 2 bridged** (owner, wire in the ZIF socket; every
  socket pin has a protection network, so a short between two socket pins
  is not expected to harm the FPGA). OP_73, LT48 reset before each run,
  each run twice with the same replies:
  - Pin 1 drives, pin 2 reads: `00 06 07 01 06 07 00 06 07` replies
    `FE FE FE FF FF FF FE FE FE`.
  - Pin 2 drives, pin 1 reads: `04 02 03 05 02 03 04 02 03` replies
    `FE FE FE FF FF FF FE FE FE`.
  - **States 2 and 3 reply the level of a driven pin, alike: no compare**,
    also when the pin is driven from outside.
  - Both driving, against each other: `01 04 01 05 01 00 05 04` replies
    `FF FE FF FF FF FE FF FE`.
    - In `01 04 01` both pins are on one node, pin 1 in state 1 and pin 2
      in state 0. Pin 2's reply says low (FE), and pin 1's later reply
      says high (FF), with nothing changed in between.
    - So for states 0 and 1 the reply is the state written, not the pin's
      level: state 0 always FEh, state 1 always FFh, as section 6 of the
      parallel spec says. Only states 2 and 3 read the pin.
  - **Pin 3 added to the bridge as a reader (state 2, byte 0Ah).**
    - It follows pin 1 or pin 2 when either drives alone.
    - Both low: FE. Both high: FF.
    - **One pin in state 1 and the other in state 0: the node reads high
      (FF).** The same with either pin high, in either order of writing,
      and on four reads in a row (about 14 us).
  - **The node on the scope during the fight** (CH1 clipped to the bridge
    wire, ground on the FX2 USB connector shell, pull-up level F):
    - Setup: pin 3 set to state 2 first, then `toggle --no-reset` with two
      patterns, 01 04 00 and 05 01 00. 800 calls each.
    - Levels:
      - Both low: about 0.1 V.
      - Both high: about 4.8..5.0 V.
      - One high, one low: about 2.5 V (2.36..2.60 V) in both patterns,
        whichever pin is high.
    - So **neither pin wins**: the node sits about halfway, as if both
      sides drove it through similar resistances (the protection
      networks?). Not measured: the currents.
    - **Pin 3 read 2.5 V as high**, so the reply's threshold is below
      about 2.4 V.
    - The earlier estimate, "between 3.6 and 5.2 V" (section "The FPGA path
      and socket pin 0"), came from a pin read right after state 1. A pin
      in state 2 or 3 falls within microseconds, so that read most
      likely saw the pin already lower than the static 3.59 V. The new
      figure replaces it; the exact threshold is still not known.
    - One shot was dropped: the first shot of 05 01 00 matched the
      previous pattern's levels, so it was the previous pattern's
      waveform.
    - The tool leaves the pins in their last state when it exits. The
      fight runs therefore stood for a few seconds each, until the next
      run's LT48 reset; afterwards `seq 00 04 0A` read the node low (FE).
- In the reference run one round was 1 us (2 machine cycles) longer: low
  5.0 us instead of 4.0 us. The cause is not known; an MCU interrupt during
  the loop is one possibility.
- **All 64 FPGA addresses behave the same** (`test_fpga_bus addrscan`, run
  twice, ZIF socket empty).
  - OP_73 now takes an offset in internal RAM 56h, masked to A5..A0, so it
    stays inside F000h..F03Fh.
  - At every offset, 19 bytes for pins 0 and 1 (all four states, with
    reads after each change) gave exactly the replies of F000h.
  - A write at each offset, read back at F000h, reached pin 0 both ways
    (01 then high, 00 then low).
  - So the default image ignores A5..A0, as the owner expected and the
    parallel spec's memory map says. F800h onwards (relay drivers) was
    not touched.
- **Pin numbers are not fully decoded** (`test_fpga_bus illegal`, ZIF
  socket empty, pull-up level F, run twice with the same result).
  - Method: all 48 pins set high (state 1) or low (state 0); one byte with
    pin number 48..63 (C0h..FFh); then every pin read with state 2.
  - Controls: a legal byte was seen on its own pin only (00h among high,
    01h among low, BCh among high).
  - **Pin number N in 48..63 acts as pin number N - 16** (socket pin N - 15),
    in every state, and on that one pin only. C0h..C3h act on socket pin
    33, and so on up to FCh..FFh on socket pin 48. Bit 4 of the pin number
    is ignored when bit 5 is set.
  - All 64 bytes in a row pulled socket pins 33..48 low, and touched
    nothing else.
  - **The vendor's padding byte D0h (pin number 52, state 0) pulls socket
    pin 37 low** when it reaches the FPGA with the default logic-map. The
    parallel spec (sections 5.1 and 6) says that, as a pin number, it is
    out of range and affects no pin; with the default logic-map that is
    not so.
    Earlier tests used D0h with the socket empty, so they are not
    affected.
  - Not seen by this method: a low pin turning into an input (it reads low
    either way). Not tried: the vendor's own logic-maps.
- **The pull-up DAC and the pull-up enable** (OP_0F and OP_11, F838h bits
  3..0 and 7; `test_fpga_bus pullup DAC EN BYTE`; CH1 10x in socket pin 1,
  ZIF socket otherwise empty).
  - Method: every DAC level 0..F, enable 0 and F, pin 1 in states 0, 1 and
    2. Static levels on the scope, AUTO sweep, two reads 0.5 s apart after
    a 1 s settle. The decisive rows were run up and down.
  - A first, faster sweep (0.4 s settle) gave some readings one step late
    (the scope still showed the previous setting). Only the slow runs are
    used below.

  | DAC | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | A | B | C | D | E | F |
  |---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
  | State 1, enable F (V) | 1.08 | 1.38 | 1.73 | 2.05 | 2.37 | 2.71 | 3.04 | 3.38 | 3.72 | 4.02 | 4.38 | 4.68 | 4.96 | 5.23 | 5.31 | 5.29 |
  | State 1, enable 0 (V) | 1.05 | 1.37 | 1.72 | 2.06 | 2.36 | 2.67 | 3.02 | 3.36 | 3.69 | 4.00 | 4.35 | 4.67 | 4.96 | 5.24 | 5.26 | 5.28 |
  | State 2, enable F (V) | 0.91 | 1.23 | 1.60 | 1.94 | 2.26 | 2.56 | 2.91 | 3.25 | 3.60 | 3.92 | 4.25 | 4.60 | 4.90 | 5.21 | 5.29 | 5.28 |

  - **State 1 puts the pin at the DAC level, whatever the enable.** The
    level is about 1.06 V at DAC 0, then about 0.32 V per step, and it
    stops rising at about 5.25 V from D upwards. Up and down gave the same
    values to within 0.03 V.
  - **The enable sets the bias of an input pin (state 2):**
    - Enable F: the pin goes to about the DAC level, 0.1..0.15 V below
      state 1's.
    - Enable 0: about 0.15 V at every DAC level. This is the weak
      pull-down seen earlier, so the earlier tests ran with the enable at
      0.
    - So OP_11 0 is "pull down" and F is "pull up to the DAC level". This
      fits the 10K biasing resistor to the "pullup/down DAC rail" in the
      parallel spec's FPGA pin notes.
  - **State 0:** about 0.15 V at every DAC level and both enable settings.
  - The earlier finding "at Vp 4 and below the pin stayed at about 0.14 V"
    (section "The FPGA path and socket pin 0") was not reproduced: DAC
    0..4 give 1.06..2.37 V. Levels 5..D agree with the earlier table to
    within 0.1 V.
  - Not measured: how much current the DAC level can source in state 1.
    (The edges with the enable on are in "Rise and fall of an input
    pin's bias" below.)
  - **Owner's hypothesis, not checked:** the LV board differs from this
    one mainly in the pull-up DAC. The circuit is arranged so that a logic
    high from the FPGA is limited to the DAC level, which these
    measurements show for this board (state 1 = DAC level, down to about
    1.06 V at Vp 0).
- **Rise and fall of an input pin's bias** (CH1 socket pin 1, CH2 socket
  pin 8 as the trigger; both 10x, ground on the FX2 USB connector shell;
  10 us/div, 20 ns per sample; 4 STOP shots per case, all alike).
  - One OP_73 call: `1D 02 02 ... 00 1C` (pin 8 high as the trigger, then
    pin 1 an input for 65 us), or `1D 01 02 ...` for the fall.
  - Pin 1 changed exactly 5 us after pin 8, one OP_73 byte (10 machine
    cycles) later.
  - Times below are from the 02 write; 10..90 % of the step:

  | Case | Step | 50 % | 63 % | 90 % | 10..90 % |
  |---|---|---|---|---|---|
  | Rise, enable on, Vp F | 0.07 -> 5.43 V | 1.1 us | 1.6 us | 4.2 us | 4.0 us |
  | Rise, enable on, Vp 8 | 0.08 -> 3.63 V | 0.65 us | 0.87 us | 1.4 us | 1.3 us |
  | Fall, enable off, from state 1 at Vp F | 5.51 -> 0.04 V | 1.0 us | 1.5 us | 4.3 us | 4.2 us |

  - Not a single RC: at Vp 8 the rise is about twice as fast as at Vp F,
    and at Vp F the last 10 % is slow, approaching about 5.4 V. The cause
    is not known; the source of the DAC level may be weaker near the top.
  - The probe adds about 12..15 pF; with nothing attached the edges are
    presumably a little faster (not measured).
  - For the device engine: after turning a pin into an input with the
    pull-up on, wait about 5 us at Vp F before reading it as high
    (1.5 us at Vp 8). Pulled down, wait about 5 us before reading low.
    These waits are needed only for a pin nothing drives.
- Not tried yet: other pins.

## The phantom strobe of a USB suspend (2026-12-06, extension v0.28)

The burner soak's failures (above, "Carrying on with the transfer after a
dropout") came from a strobe at the LT48 that the FX2 never made.

- **The byte.** An LT48 test program (`firmware/lt48_test/
  lt48_ncommand_watch.a51`, sent with LABTOOL_OP_3D) waits for the next
  strobe and records it. With one usbipd handover (attach to WSL, one
  DISCON there, detach) between loading it and the next packet, it took a
  byte **every time** (5 of 5, then 6 of 6 on the scope): the last byte
  that had been on the bus (22h, the program's own `ret`), before the real
  next command arrived. nCommand was high at that strobe in some runs
  and low in others. An Echo Many split across a handover showed the same:
  one byte more at the LT48. Without a handover, or with a local DISCON
  on Windows, none. No LT48 reset (its LED copy in internal RAM 1Fh
  kept its value), and the extension's SequenceNumbers matched, so no
  packet ran twice.
- **On the scope** (trigger: Busy rising at the LT48; `phantom_scope.py`
  in the session's scratchpad). At 100 us/div (200 ns per sample): nStrobe
  and nReset at the LT48 end low in the same single sample, then the slow
  pull-up rise; PD1 (the board's supply) unchanged at 3.5 V; Busy high
  for about 6 us while the test program read the byte. Nothing else in
  the 2 ms record.
- **At 500 ns/div with four channels** (4 ns per sample, "The scope's
  sample interval"; the record covers 40 us): nStrobe and nReset at the
  FX2 side (DB25 pins 1 and 14) leave their driven 3.6 V together, rise to
  about 4.8 V for 0.52 us, fall to about 2.0 V and sit there for about
  1.6 us. Then nStrobe at the LT48 end goes low, with ringing on every
  line, and 168 ns later the FX2 side snaps back to its driven level; the
  LT48 end rises on its pull-up. Released to driven again: 2.14 us.
- **The mechanism** (owner: the pull-up transistor). PA7 driving low
  switches a transistor that pulls every FX2 connector pin but PD0..PD2
  to 5V through 4.7K; with PA6 and PA7 inputs the 4.7K resistors only
  join the pins at a common node (hardware description, section 4,
  footnote 5). The stock firmware's Feature byte (read opcode 1Fh) is
  05h: bit 7 clear, so PA7 drives low and the transistor is on, also in
  the pin mode (extension up to 0.28). On a suspend request the stock
  `HandleUsbSleep` sets OEA, OEB and OED to 0, sleeps, and pops OED, OEB,
  OEA on wake. In the capture: OEA = 0 releases PA0/PA1 while the
  transistor still conducts (4.8 V); 0.52 us later it has turned off
  and the pins float at the common node (about 2 V, near the 74LVC07A's
  threshold); `pop OEB` drives the data lines again (22h, mostly low),
  which pulls the common node and the floating pins below the threshold:
  the Driver Board pulls nStrobe and nReset low; `pop OEA` two cycles
  (168 ns) later drives them high again. A 168 ns low is a strobe to the
  LT48, and nReset that short resets nothing. The 2.14 us include the
  wake through an interrupt.
- **Fix, extension v0.29** (owner's choice): in the pin mode the main-loop
  hook, which runs before the stock firmware reads USBIRQ, switches a
  powered Driver Board off when the FX2 requests a suspend or when no SOF
  has come for 2.5 ms, and on again with the detection checks at the
  first SOF afterwards (or the first data transfer). With the board off
  its open-collector outputs are off and the LT48 sees its own pull-ups.
  Also: the pull-up transistor is off in the pin mode (PA6, PA7 inputs),
  as every line is driven there; leaving restores the stock latch levels
  of PA6/PA7 with one plain write (a read-modify-write of IOA while they
  are inputs copies their pin levels into their latches). Shim spec 4.4.1,
  "USB suspend".

- **Fix tried, and a path left** (2026-12-07). With v0.29 the watcher
  across one usbipd handover still took a byte in about 1 handover of 6
  (7Fh, the byte last on the bus). The trace build (`SET_SUSPEND_TRACE`,
  counters at XRAM 3F20h) counted the same two switch-offs on the
  suspend request and two power-ups in clean and failing runs, and never
  a switch-off on the SOF gap.
- **On the scope** (owner's probes clipped: CH1 nStrobe at the FX2 side,
  CH2 nStrobe at the LT48 end; ground at the FX2 USB connector shell;
  5 us/div, CH1 + CH2: 10 ns per sample; single trigger on CH2 falling
  through 1.4 V, armed after the watcher was loaded, so only a strobe
  that no packet made can fire it). 6 handovers: the trigger fired in
  exactly the two that took a byte. Both shots alike: the FX2 side
  leaves its driven 3.48 V and drifts down to about 1.7 V within 0.2 us
  (no rise to 4.8 V any more: the pull-up transistor is off), the LT48
  end goes low about 0.2 us later and stays low about 0.5 us, and the
  FX2 side is driven again 2.15 us after it was released: the stock
  `HandleUsbSleep`, with the Driver Board still powered. So a suspend
  got past the hook.
- **Why.** USBCS read 82h in the pin mode: NOSYNSOF (bit 2) clear, so the
  FX2 makes up a SOF for every one missed, and USBFRAMEL kept counting
  while the bus was idle: the 2.5 ms gap could never show. That left
  SUSP alone, and SUSP can be set between the hook's read of USBIRQ and
  the stock firmware's read later in the same pass.
- **Fix** (in v0.29 before release): `suspend_watch` sets USBCS.NOSYNSOF
  in the pin mode (on every pass: a USB reset might clear it),
  `release_pins` clears it (the stock firmware writes USBCS only at
  start-up and leaves it clear). The emulator now makes up SOFs unless
  NOSYNSOF is set. On the adapter, same capture: 8 handovers, no
  trigger, the watcher took only its end byte every time, and every
  switch-off now came from the SOF gap (7 per handover: the gap also
  sees the pauses of usbipd's attach), none from SUSP.
- **The burner soak again** (same setup as above: LT48 stress from
  Windows through the burner under WSL, DISCON every 5..15 s, 10 min):
  28 disconnects, 26 carried on, no byte out of step (v0.28: 10). The
  2 failures were transfers ended with result 2 (the timeout of an
  unrecoverable disconnect, shim spec 5.8): an OUT write failed with
  LIBUSB_ERROR_IO, clearing the halt failed 5 s later, the transport
  then took the adapter as gone and resynchronised instead of carrying
  on (Linux transport; not the extension). The DLL showed Retry / Ignore
  for those two, pressed by itself about 1.2 s later.
- **Why the burner gave up** (same day). DISCON keeps the adapter off the
  bus for 100 ms; the write failed as it left, but the one-byte control
  read that checks whether it has gone still succeeded, so the transport
  took the OUT pipe for halted. Clearing the halt then failed after 5 s
  (the device had gone by then), and `usb_resume` returned at once
  instead of waiting for the adapter as after any other loss. Fixed: it
  now waits (`tools/linux/u48_usb_linux.c`). Soak again: 27 of 27 carried
  on, no failures (the race did not come up). Forced with a test-only
  switch (trace build, `U48_TEST_HALT_RACE=1`: every failed write taken
  for a halt): 8 of 8 went through the failed halt clear and carried on,
  no failures in 3 min of stress. Such a transfer still pauses about 5 s
  (the kernel's timeout for the halt clear).
- **The 3.3 V rail.** With the pull-up transistor off, nStrobe driven high
  at the FX2 side reads 3.44..3.52 V (10x probe), against about 3.6 V with it
  on (above).

## The 3.3 V rail and current fed into it (2026-12-07): keep an eye on it

- **The rail is 3.53 V, set by the regulator alone.** The regulator is a
  1117 adjustable ("1117SADJ", "1352MX"), so its resistors set the level.
  Owner's DMM at its output: 3.53 V with the Driver Board and LT48
  connected (stock firmware, pull-up transistor on), and 3.53 V with the
  Driver Board unplugged, the pin mode entered without board power
  (transistor off) and both LEDs on (a test build that forced them on). On the
  scope, nStrobe driven high at the FX2 side reads 3.53 V in the pin mode
  with the board on or off and the LT48 on or off: the scope agrees with
  the DMM. In the stock firmware the same pin reads 3.61 V: the pull-up's
  current lifts the pin above the rail through the output driver, while
  the rail stays where it is. Inside the FX2's 3.0..3.6 V; a builder's
  matter, not ours.
- **Current fed into pins driving high still reaches the rail.** While the
  FX2 runs it draws more than that current, so the rail does not move; in
  USB suspend it draws far less, so nothing may be fed in then (owner).
- **In USB suspend nothing is fed in:** the Driver Board is off (v0.29)
  and the stock sleep makes every port pin an input and tri-states the
  CTL outputs; with PA6/PA7 inputs the pull-up transistor is off too.
- **In the pin mode while running, one path is left.** Busy and BackData
  are driven by the LT48 (HC outputs, 5 V) straight to FX2 inputs, which
  sit on the adapter's 4.7K common node with the other connector pins.
  When some of them are high they lift the node above the rail, and
  current flows through 4.7K into every FX2 pin driving high. Estimated,
  not measured: a few hundred uA in all (about 30 uA per pin with four
  LT48 lines high and Busy low). Also when the board is unpowered and
  the LT48 is on.
- **The GPIF CTL pins are not 5 V tolerant when tri-stated** (CY7C68013A
  datasheet, as the owner read it): the port pins are type I/O/Z, and as
  inputs take up to 5.25 V ("DC input voltage to any input pin"); CTL0..5
  are type O/Z, and "DC voltage applied to outputs in high Z state" is at
  most VCC + 0.5 V (about 4.0 V here). In the pin mode PA0/1/3 drive the
  CTL0..2 nets, so they stay at or below the rail. In USB suspend the
  stock sleep tri-states them and makes PA0/1/3 inputs, so the nets float
  at the 4.7K common node, which only the LT48's Busy and BackData drive
  then: about 1.7..2.0 V in the phantom captures (above), but near 5 V if
  Busy and every BackData line were high, and then the CTL pins would
  clamp into the rail of the sleeping FX2 (a few tenths of a mA, through
  4.7K). The firmware cannot prevent it without patching the stock
  `HandleUsbSleep`. CLKOUT and IFCLK also sit on the nCommand net
  (tri-stated: CPUCS.CLKOE and IFCONFIG.IFCLKOE are 0). Owner, from the
  datasheet: CLKOUT is O/Z (so the same limit, and the same case in
  suspend), IFCLK is I/O/Z (5 V tolerant as an input), on the
  CY7C68013A and CY7C68014A; on the CY7C68015A and CY7C68016A these pins
  are shared with PE1/PE0, with their own rules.
- **Decided (owner): keep an eye on it.** A small risk; not worth a more
  complicated Driver Board (which would also draw more from PD1, and put
  people off building it).

### Worked out: the current into the rail in USB suspend (2026-12-08)

Calculated, not measured. In suspend the pull-up transistor is off, so
the 4.7K common node is driven only by the LT48's Busy and the four
BackData lines (HC outputs, each through its own 4.7K), and it feeds the
four O/Z pins (CTL0..2 and CLKOUT, each through its own 4.7K). Those
pins clamp at the rail plus a diode drop (0.6 V; nearer 0.45 V at these
currents). The current goes through the clamp diodes into the 3.3 V
rail, not into an output driver. LT48 high level taken as its supply,
5.00 or 5.25 V (an upper bound).

**Busy and all four BackData lines high** (the worst case): 4.7K / 5 =
940 ohm in, 4.7K / 4 = 1175 ohm out, 2115 ohm in all.

| LT48 high | Rail | Pins at | Into the rail | Per pin | Node |
|---|---|---|---|---|---|
| 5.00 V | 3.60 V | 4.20 V | 378 uA | 95 uA | 4.64 V |
| 5.25 V | 3.60 V | 4.20 V | 496 uA | 124 uA | 4.53 V |
| 5.00 V | 3.53 V | 4.13 V | 411 uA | 103 uA | 4.61 V |
| 5.25 V | 3.53 V | 4.13 V | 530 uA | 132 uA | 4.50 V |

**Busy low, four BackData lines high**: Busy's 4.7K pulls the node down;
without clamping it sits at 0.8 x the BackData level (4.00 / 4.20 V).
With clamping at V_c, the node is 4 (V_H + V_c) / 9.

| LT48 high | Rail | Clamp drop | Node | Into the rail | Per pin |
|---|---|---|---|---|---|
| 5.00 V | 3.53 V | 0.6 V | 4.00 V | 0 | 0 |
| 5.25 V | 3.53 V | 0.6 V | 4.17 V | 33 uA | 8 uA |
| 5.00 V | 3.53 V | 0.45 V | 3.99 V | 9 uA | 2 uA |
| 5.25 V | 3.53 V | 0.45 V | 4.10 V | 104 uA | 26 uA |

Busy then sinks 0.85..0.9 mA, easy for an HC output. Fewer BackData
lines high give less in both cases.

- **Per pin** at most about 0.13 mA: small against CMOS latch-up
  ratings (whether Cypress gives an injected-current figure is not
  checked). The pins sit about 0.1 V above the datasheet's VCC + 0.5 V.
- **Does the rail rise?** The 1117 only sources, so the rail rises only
  if the injected current exceeds everything the rail draws in suspend.
  The FX2 (CY7C68013, USB-connected suspend) draws 500 uA typical
  (datasheet, owner): about equal to the Busy-high worst case, and a
  typical figure is not a minimum. If the FX2 were the only load, the
  rail would settle where the two are equal (LT48 at 5.25 V, 0.6 V
  clamp): 3.59 V at 500 uA, 3.80 V at 400 uA, 4.02 V at 300 uA. With
  Busy low (at most about 0.1 mA) the rail does not rise.
- **This adapter** has an adjustable 1117 at 3.53 V, so a feedback
  divider must be fitted (without one it would put out about 1.25 V);
  its current, 1.25 V / R1 (OUT to ADJ), is a steady load. R1 below
  about 2.5 kOhm alone outweighs the worst case. **Found (owner,
  2026-12-08): R1 = 200 ohm, R2 = 360 ohm** (ADJ to ground; one marking
  read either 200 or 1K, but only 200 / 360 gives the measured rail:
  1.25 V x (1 + 360/200) = 3.50 V, 3.52 V with the ADJ current; the
  others give 1.7..4.7 V). The divider draws 6.25 mA, about 12 times the
  worst case: **on this adapter the rail stays at 3.53 V in suspend.**
  Side finding: this alone is well over USB's 2.5 mA suspend limit, and
  hosts have not minded.
- **The official schematic** has fixed-output regulators only (two
  variants as load options, no divider). A fixed 1117's internal
  divider current is not in its datasheet and can be tens of uA, so on
  such a build the FX2 may be the only load: the rail could reach
  3.6..4.0 V in the Busy-high case, only in USB suspend with the LT48
  powered. Options, not decided: measure the rail in that state on a
  fixed-regulator adapter; a bleeder from 3.3 V to ground (2.2K, 1.6 mA),
  a change to the adapter, not the Driver Board. USB's 2.5 mA suspend
  limit is probably not met by any build anyway: a 1117's own quiescent
  current is several mA (T.B.C. against its datasheet), and this
  adapter's divider alone draws 6.25 mA.

## LabTool-48 on native Linux (2026-12-07)

The first run on Linux without WSL: Ubuntu 26.04.1 installed on the
owner's PC (`systemd-detect-virt` none), Wine 10.0, the adapter on local
USB. Set up by following `docs/linux.md` as a home user would; the notes
of that run were kept outside the repository.

- **LabTool-48 (`LT48WDR.exe`, from the AEC/OEM 4.67 package
  `wadv467.exe`) read a chip and verified it** through its launcher, the
  shim (1.0.204, `4322177`) and `u48burnerd` 0.1: the first run of the
  LabTool-48 software through the shim, and the first chip read through
  the burner. The burner's log: EEPROM check passed, extension 0.29
  loaded in 13 ms; the application's first open entered the mode with the
  LT48 reset (flags 3Bh), its second open in the same process without it
  (1Bh), with the EEPROM image kept and the extension already loaded;
  every result 0. No timings were measured: this run gives no figures for
  native Linux against WSL.
- **The chip.** An old PC BIOS chip marked SST PH29EE010, selected as
  SST 29EE010. The read is a correct Award BIOS image (LHA header "-lh5-"
  at 0, the x86 reset jump at 1FFF0h, readable Award strings), and the
  verify matched it. LabTool-48 also reported an ID mismatch (the ID read
  gave the array's first two bytes, 25h D9h); the owner pressed Ignore.
  Owner: a matter of the chip and the application, not of Linux, and
  most likely outside this project.
- **`lt48_extract` under Wine**: the XP build unpacked both installers
  (`wadv467.exe`, `Dataman48SoftwareWindows.exe`; both three InstallShield
  3 archives, the application in Group1, 35 files), every file to its
  listed size.
- **`usb2lt48_setup` 1.0 under Wine** installed LabTool-48 into the Wine
  folder, with an applications-menu entry and a desktop icon. Its driver
  check warned that the USB2LPT driver was missing (Linux needs none) and
  its texts spoke of Windows; setup now detects Wine and words them for
  Linux (`tools/usb2lt48_setup/README.md`). "Start it now?" started the
  1.0 DLL, which cannot reach the burner: the application did not find
  the programmer until the DLL was replaced.
- **The applications-menu entry did nothing.** Wine wrote it with
  `WINEPREFIX="/home/<user>/.wine/dosdevices/e:/home/<user>/.wine"`: the
  Wine folder through drive `E:`, which Wine maps to `/` on a PC with more
  disks mounted (the cause found later: Linux running from a removable
  drive, "Linux walkthrough 2"), and whose link in `dosdevices` exists
  only while Wine has that drive. Without it Wine took the path for a new Wine folder and
  crashed before any window. Fixed by the plain `WINEPREFIX` in the
  `Exec=` line, and taking effect only after logging out and in (GNOME
  Shell kept its old copy). `docs/linux.md`, "If something goes wrong".
- **Wine's own USB driver** (`wineusb`) lists the USB devices, the adapter
  included (`fixme:wineusb:add_usb_device` lines). No clash with the
  burner was seen; keep it in mind if the burner ever finds the adapter
  busy.
- **Dialogs at 96 DPI**: on a 3072x1728 panel (about 270 DPI, GNOME on
  Wayland with XWayland native scaling) Wine's dialogs were tiny until
  its `LogPixels` was raised to 192.
- **`winetricks` on Ubuntu 26.04** stops with "wineserver not found":
  Ubuntu keeps it at `/usr/lib/x86_64-linux-gnu/wine/wineserver`, off the
  PATH; `WINESERVER` set to it fixes that.
- **The burner as a systemd user service** (`server/lt48d.service`):
  a burner started in a terminal ends at logout. As a service it ran with
  the same command line, had the plugdev group (it opened the adapter),
  logged to the journal, stopped cleanly on SIGTERM, and LabTool-48
  worked through it. Its start at the next login was not tried.
- **A second copy of the application hangs** with no window or message:
  its hello sits unanswered in the burner's listen queue (one client at a
  time) and the shim waits for the answer with no time limit. Owner: to
  be solved with the burner serving several LT48s (`server/README.md`).

## The burner renamed: the LT48 server, `lt48d` (2026-12-08)

Owner's decision: "burner" now means the physical device (as do
programmer, LabTool-48, DataMan-48 and the other model names). The
program next to the adapter is the LT48 server, daemon `lt48d`, systemd
unit `lt48d.service`, in `server/`; its protocol is the LT48 Server RPC
Protocol; the shim's setting is `USB2LT48_SERVER` (launcher and stress
test `--server`). Entries above this one keep the old names (`u48burnerd`,
"the burner", `USB2LT48_BURNER`, `--burner`) as they were at the time;
file paths in them point to the new places.

## The application's port setting, `LptNum.dat` (2026-12-08)

Seen by the owner in LabTool-48 4.67 (`wadv467.exe`); not yet checked
against what the application sends to the driver. The port dialog has
five radio buttons, "Auto select", LPT1, LPT2, LPT3 and "IO port", and
an edit box for the port base address right after them. The application
keeps the setting in a 10-byte file, `LptNum.dat`, written only when it
closes (change a setting, close the application, then read the file).
Little-endian fields:

| Bytes | Field | Seen |
|---|---|---|
| 1-2 | the software version | 01D3h = 467 in every file |
| 3-4 | the last port button: 0 LPT1, 1 LPT2, 2 LPT3, 3 IO port | 0, 2, 3 |
| 5-6 | 1 while "Auto select" is the chosen button, else 0 | 1 (as installed), 0 |
| 7-10 | the edit box's base address | 378h in every file (the default, never changed) |

The files seen:

| Setting | Bytes |
|---|---|
| Auto select (as installed) | `D3 01 00 00 01 00 78 03 00 00` |
| LPT3, edit box 378 | `D3 01 02 00 00 00 78 03 00 00` |
| IO port, edit box 378 | `D3 01 03 00 00 00 78 03 00 00` |

With "Auto select" chosen the last port button stays in bytes 3-4 (LPT1
as installed). The edit box's address is saved with every button; most
likely it is used only with "IO port". Open, for a run with the shim's
log (`USB2LT48_LOG`; it shows the plugin name `LTKP1`..`LTKP3` and the
open data's base address at KP_OPEN):

- which plugin and base address the application sends for each button,
  for "IO port" in particular, and whether LPT3 sends 3BCh or the edit
  box's 378h;
- under "Auto select", which ports it tries and in what order.

Why it matters: a map from the application's port choice to an adapter
(LPT buttons by number, "IO port" by the typed address) would let a
user pick between several adapters from the application's own dialog.
An idea, not decided: `lpt-port-map.md`.

## The LT48 server's port: 14848 (2026-12-08)

Owner's decision. The working value 48480 was unassigned at IANA but
inside Linux's default range for the local ports of outgoing
connections (`/proc/sys/net/ipv4/ip_local_port_range`: 32768..60999):
a local connection over 127.0.0.1 holding 48480 at the moment `lt48d`
or `lt48d.socket` binds would make the bind fail. 14848 is below that
range and below Windows' and macOS' (49152..65535), and unassigned at
IANA (free block 14501..14935). Entries above this one keep 48480 as it
was at the time. Under WSL: `lt48d` on its default port,
`test_server_protocol` (its default) all pass, 20 s of LT48 stress clean.

## First device programmed through the shim (2026-12-08)

The owner programmed and verified a whole chip: Windows 10, DataMan-48
(4.67) through the DLL on local USB, an SST PH29EE010 (128 KB flash)
selected as SST 29EE010. The data was 131,072 bytes of pseudo-random
noise (Python `random.Random(20261208)`, one `getrandbits(8)` per byte;
16-bit byte sum CA46h, SHA-256 a1a2f1b7...ad5860), so a lost, doubled or
shifted byte anywhere would have failed the verify. Program and verify
together took under about 10 s (not timed). The application warned of
an ID mismatch, as on the reads of this chip before: the chip's and the
application's matter, not this project's (owner). The chip held an Award
BIOS image before (read earlier, also through the shim).

Not tried yet: other device kinds (EPROMs with their programming
voltages, MCUs). Programming on Linux: next entry.

## Linux walkthrough 2: programming under Wine (2026-12-08)

The owner's second run through `docs/linux.md` on the same bare-metal
Ubuntu 26.04.1 PC (Wine 10.0), this time with the release candidate's
own files: `usb2lt48_setup.exe` and `usb2lt48_tools.zip`, all 1.0.215
(`3b076c5`), extension 0.29, `lt48d` 0.2 built from the same commit,
started by `lt48d.socket`. The notes of the run were kept outside the
repository; `docs/linux.md` was reordered from them.

- **LabTool-48 read, programmed and verified the SST 29EE010** through
  the LT48 server: the chip got its original Award BIOS image back (it
  held the random data of the Windows run, previous entry), and
  LabTool-48's verify passed. The first programming under Linux.
- **The hex file is needed on Linux.** Before `usb2lt48.hex` was
  unpacked from the tools zip into `~/usb2lt48-run/`, every connection
  failed with "claim failed: Cannot open .../usb2lt48.hex"; the shim's
  hello did reach the LT48 server each time. The DLL's bundled extension
  is used only on Windows. Ideas, not decided: a bundled copy in
  `lt48d`, or the shim handing its copy to the LT48 server.
- **Setup's DLL needs no replacing**: the one in the 1.0.215 setup (not
  the XP build of the tools zip; same version) reached the LT48 server.
- **Wine wrote `dosdevices/e:` into both shortcuts again**
  (`WINEPREFIX="/home/<user>/.wine/dosdevices/e:/home/<user>/.wine"`, in
  the menu entry and the desktop icon), on the first install of this run:
  the entries are written by Wine's `winemenubuilder` when setup makes
  its `.lnk` shortcuts, not by setup. No `e:` link existed afterwards.
  The plain path fixed the desktop icon at once; the menu entry not
  checked after a new login. Why: Wine passes its folder to programs as
  a DOS path, `WINECONFIGDIR=\??\Z:\home\<user>\.wine`, through the
  first drive letter that reaches it (seen under WSL: with a `dosdevices/e:`
  link to `/` added, WINECONFIGDIR and WINEHOMEDIR both went through
  `E:`), and `winemenubuilder` converts that back through
  `dosdevices/e:`. It writes the entries only after the program that saved
  the `.lnk` has ended (`-w`): setup could not fix them itself while
  running. **Setup now repairs them** (`--fix-wine-entries`, run from the
  installed copy after setup ends; `tools/usb2lt48_setup/README.md`):
  the Wine folder is the part of the bad path before `/dosdevices/`.
  Tried under WSL with Wine 10.0 and the added `e:` link: the test program
  and a quiet LabTool-48 install both left `WINEPREFIX` plain; without the
  link nothing was changed. Not tried on the native-Linux PC or with
  GNOME's menu.
- **Why Wine had a second letter for `/`** (owner, 2026-12-08; to be
  checked against the owner's notes from the Linux PC, mislaid): that PC
  boots Linux from a removable drive. Wine gives mounted removable
  drives letters of their own, so the root filesystem got `E:` besides
  `Z:`. That also fits the rest: the letter exists only while Wine runs
  (none was left afterwards), so a menu entry naming the folder through
  it fails before Wine could make it; and under WSL, where `/` is not on
  a removable drive, it appeared only with a link added by hand. Not yet
  seen directly: the `e:` link while Wine runs (`ls -l
  ~/.wine/dosdevices/`), and the root device listed as removable
  (`lsblk -o NAME,RM,MOUNTPOINT`). A PC booting from an internal disk
  should not be affected; the repair does not depend on the cause.
  (Checked in walkthrough 3: a USB disk, not flagged removable; `/` got
  `F:` there.)
- **Uninstall leaves Wine's menu entry** behind (`LabTool-48.desktop`,
  and `~/.config/menus/applications-merged/wine-Programs-USB2LT48-LabTool-48.menu`):
  Wine does not remove them with the `.lnk` (seen in the same test).
  Fixed the same day, see "Uninstall removes Wine's menu entry" below.
  The uninstall message shows the folder through `dosdevices/e:` when the
  installed copy was started through that letter (cosmetic).
- **Wine's DPI before setup.** At 96 DPI everything is tiny on the
  3072x1728 panel; 200 suited the owner (GNOME's 125 % gives 120, too
  small: Wine is not scaled with GNOME under XWayland native scaling).
  `xdpyinfo` under XWayland reports a made-up 96 DPI; `xrandr` gives the
  panel's real 290 mm. Owner's decision: the docs tell users to set it
  with `winecfg` (Graphics, Screen resolution) before setup and do not
  pick a value for them; `wine reg add ... LogPixels` only for scripted
  installs. A setting that seemed not to take was a Wine program or
  `wineserver` still running; `sudo wine` made a separate `/root/.wine`.
  `wineboot --init` now runs first, so Wine's own slow first start (with
  an unreadable progress window) is not taken for setup.
- **An old `u48burnerd.service`** (the LT48 server's name until
  2026-12-08) left enabled restarted every ~2 s for ever, its program
  gone. Removed; `docs/linux.md` has an upgrade note.
- **Two copies**: the second got IN_USE from the claim
  (`libusb_claim_interface` gave LIBUSB_ERROR_BUSY) and the shim's Abort
  ended it. **Once, closing the first copy then hung** (14:06): 21 s
  after the second copy's failed claim, the first copy's connection had
  7 "IN-only read failed (libusb transfer status 1)", 5 failed clears of
  the IN pipe's halt (LIBUSB_ERROR_OTHER), 3 "carrying on", 2
  resynchronisations, then entering the mode gave -1; then nothing for 2
  minutes, the application waiting in a wineserver read with no dialog
  found. A replug made the LT48 server log the adapter lost and back; the
  application stayed hung until `wineserver -k`, after which the
  connection released the adapter and closed. **Not reproduced**: the
  same steps again with `lt48d -v` run by hand were clean (first copy
  closed with TT 36/37 results 1, left the mode). Differences: systemd
  without `-v` against by hand with `-v`; the adapter had read, programmed
  and verified in an earlier session; other timings. Open: the cause of
  the IN pipe errors, and why the application waited 2 minutes when the
  resume wait is 3 s. If it happens again: leave it hung, keep the
  journal and processes before ending anything.
- **SIGHUP** killed `lt48d` at once (default action), e.g. when its
  terminal closed: it now stops cleanly as on SIGTERM (tried under WSL).
  It opens no log file, so there is nothing to reopen.
- **Logs**: the shim's log and captures are only appended to; a capture
  must not be cut while the application runs (its section header is at
  the start). The docs now say to set them for a report only.
- **Idea (owner's notes, not decided):** `lt48d` started by socket
  activation could exit after some minutes with no connection; the
  socket starts it again, the extension stays in the adapter and the
  EEPROM image in `$XDG_RUNTIME_DIR/lt48d/`.
- The adapter's other interfaces show up on Linux as a printer (`usblp`,
  `udev-configure-printer` fails on every plug) and HID: noise, nothing
  seen to clash.

## Uninstall removes Wine's menu entry (2026-12-08)

Under WSL, Wine 10.0, a fresh Wine folder per run (on disk: two fresh
Wine folders filled WSL's 1.9 GB `/tmp` tmpfs).

- **What `winemenubuilder` writes** for a menu shortcut
  `Programs\USB2LT48\<Name>.lnk` and a desktop shortcut:
  `~/.local/share/applications/wine/Programs/USB2LT48/<Name>.desktop`,
  `~/.config/menus/applications-merged/wine-Programs-USB2LT48-<Name>.menu`,
  `~/.local/share/desktop-directories/wine-Programs-USB2LT48.directory`
  (and the shared `wine-Programs.directory`, `wine-wine.directory`),
  `~/Desktop/<Name>.desktop`, and for LabTool-48 its icons
  (`~/.local/share/icons/hicolor/{16x16,32x32}/apps/17F3_LT48WDR.0.png`).
- **Wine records only the menu entry and the `.menu` file**, under
  `HKCU\Software\Wine\MenuFiles`: value name the file as an NT path
  through the drive letter it used (`\\?\Z:\...`, or `\\?\E:\...` with an
  `e:` link to `/`), data the `.lnk`. The desktop icon, `.directory`
  files and icons are not recorded.
- **`winemenubuilder -r`** (Wine's cleanup of entries whose `.lnk` is
  gone) removed both recorded files when run by hand. Run by setup's
  uninstall and waited for, the records were gone but the files were
  still there when the check ran, and later gone (not looked into).
  Setup does not use it.
- **Setup's uninstall now** deletes the recorded files of its own `.lnk`
  files and their records, the menu entry also by its place (in case the
  recorded letter is gone), a desktop icon that is Wine's entry, and the
  `USB2LT48` menu folder and its `.directory` file once empty
  (`tools/usb2lt48_setup/README.md`, "Uninstall"). Tried with and
  without an `e:` link: `test_wine_entries` (menu and desktop shortcut,
  repair, removal) passes, and a quiet LabTool-48 install and uninstall
  leaves only the shared `.directory` files and the icons. Not tried on
  the native-Linux PC, nor with setup's own desktop shortcut (`--quiet`
  makes none).

## Linux walkthrough 3 (2026-12-08)

The owner's third run through `docs/linux.md` on the bare-metal Ubuntu
26.04.1 PC, Wine 10.0, with the release candidate 1.0.217 (`4dc8e54`),
extension 0.29, `lt48d` 0.2 started by `lt48d.socket`. Installed from
the DataMan-48 installer this time (the owner picked it; not a setup
matter). Notes of the run kept outside the repository. Earlier traces on
the PC were cleaned up first; Wine's packages were already partly there.

- **DataMan-48 read, programmed and verified the SST 29EE010** through
  the LT48 server (131,072 bytes from `/dev/urandom`; program and the
  application's two verify passes about 20 s). The port setting "Auto
  Search" found the programmer.
- **Why Wine had another letter for `/`** (walkthrough 2's question):
  `/` is the second partition of a USB disk (`lsblk`: TRAN usb, HOTPLUG
  1, but RM 0). Wine treats the whole disk as removable: `d::` the disk,
  `e:` its first partition (the EFI partition, `/boot/efi`), `f:` the
  second, `/`. So the letter for `/` depends on the partitions before it;
  here `F:`, not `E:`. The `::` device links date from `wineboot`, the
  `e:`/`f:` links from a later Wine start, and **they stay** after
  `wineserver -k` with no Wine process left (walkthrough 2 found none
  afterwards: not explained).
- **The repair worked with `F:`**: setup's `--fix-wine-entries` left
  both entries with the plain `WINEPREFIX`. The desktop icon started
  DataMan-48 at once (after GNOME's Allow Launching).
- **The menu entry failed until a new login**, though its file on disk
  was repaired: GNOME Shell (scope `app-gnome-wine-Programs-USB2LT48-
  DataMan-48`) ran the `Exec=` it had read before the repair. Touching or
  re-creating a file in `applications` did not make it read again. The
  first such start was worse than doing nothing: Wine took
  `F:\home\<user>\.wine` for a new Wine folder and crashed ("failed to
  update", shell32 unimplemented, "explorer process failed to start").
  Later starts failed with `chdir to .../dosdevices/f:/... : No such file
  or directory`: the `f:` link was gone (around that crash; `e:` was made
  again at the same time) and came back with the next normal Wine start.
  What removed it is not known (open). After logging out and in, the
  menu entry started DataMan-48. `docs/linux.md` now tells the user to
  log out and in before using the menu entry.
- **Two copies, then closing the first** (walkthrough 2's hang): the
  second copy got "in use", Abort ended it; the first went on (a verify
  passed) and closed cleanly. Not reproduced.
- **Uninstall** (`wine uninstaller`): the menu entry, the desktop icon
  and `wine-Programs-USB2LT48.directory` went at once (Wine's open
  Add/Remove window showed the entry until reopened: Wine's, cosmetic).
  **Left behind: `~/.config/menus/applications-merged/wine-Programs-
  USB2LT48-DataMan-48.menu`.** Why not known: setup deletes it through
  Wine's `MenuFiles` record, which names it through the drive letter
  Wine used (here `F:`); a missing record or the letter gone at that
  moment would both leave it. Setup now also deletes it by its place if
  it is Wine's and names this entry (`test_wine_entries --no-records`
  under WSL with an `f:` link: passes). Not yet tried on the PC. If it
  is left again, `wine reg query 'HKCU\Software\Wine\MenuFiles'` before
  uninstalling shows the record.
- **Add/Remove Programs showed no publisher or version**: setup now
  writes `Publisher` ("USB2LT48"), `DisplayVersion` (its own version, as
  in its VERSIONINFO), `VersionMajor` and `VersionMinor` (read back on
  Windows 10).
- **Docs**: `wineboot`'s progress window is unreadably small and it
  prints a dozen `err:` lines on a first start (now said to be normal);
  `winecfg` too opens tiny (owner: a sensible default from the start
  would be better; below); the udev rule needed root to write (now a `sudo
  tee` line); the second drive letter may be any letter.
- **A readable starting DPI for Wine** (owner, 2026-12-08). The user
  still chooses the size with `winecfg`, as walkthrough 2 decided; the
  starting size only makes `winecfg` usable for that. Wine keeps the size
  in `HKCU\Control Panel\Desktop`, `LogPixels` (what `winecfg` writes);
  a fresh Wine folder has none there, only `wineboot`'s 96 under
  `HKLM\System\CurrentControlSet\Hardware Profiles\Current\Software\Fonts`.
  Under WSL: a value set while another Wine program ran did not reach a
  program started then (96); after `wineserver -k` it did (a program
  that is not DPI-aware came up scaled 2x, HORZRES 960 on a 1920 screen).
  So setup cannot fix its own size, and the size must be set before it
  runs. Wine's physical screen size is made up (508 mm for 1920 pixels,
  exactly 96 DPI, where XWayland reports 0 mm), so only the resolution
  can decide. `docs/linux.md` step 2 now has a snippet after `wineboot`:
  `xrandr`'s current height, 1600 or more 192, 1200 or more 144, else
  96, written only if the value is missing; then `winecfg` to choose.
  Tried under WSL with the real
  1920x1080 (96) and stand-in `xrandr` output for 3072x1728 (192, took
  effect), 2560x1440 (144), no `xrandr` (96), and a second run (left
  alone). Not yet on the Linux PC.

## lt48d without systemd (2026-12-08)

Owner: some users avoid systemd, so `lt48d` gains the usual daemon
options (`--daemon`, `--pidfile`, `--syslog`, `--user`, `--image-dir`;
`server/README.md`) and an example SysV init script,
`server/lt48d.init` (LSB header; start, stop, restart, status; runs
`lt48d` system-wide as `LT48D_USER` from `/etc/default/lt48d`, PID file
and EEPROM images in `/run/lt48d`, owned by that user). The server binds
before it goes into the background, so a port in use still fails at the
terminal. Tried under WSL as an ordinary user (no sudo there, no
adapter attached): daemon detached (own session, working folder `/`,
stdin on `/dev/null`), the PID file right and removed on SIGTERM, log
lines in the journal through syslog (one connection opened and closed),
a second server failing with exit code 1 and no PID file, `--user` to
another user without root refused; the init script with its run folder
moved to `/tmp` and the same user: start, start again, status, restart,
stop, stop again, with the LSB exit codes, under `sh` and `dash`. Not
yet: as root with `--user`, on a SysV system, with the adapter.

**Any service manager** (owner, same day: no scripts for every system,
but a daemon a script could be written for). Three more options:
`--inetd` (the listening socket on stdin, as inetd and xinetd pass it to
a `wait` service; stdin, stdout and stderr then to `/dev/null`, log to
syslog), `--idle-exit SECONDS` (exits cleanly once no connection has been
served that long; the listener polls with a time limit only while it
serves none) and `--ready-fd N` (a newline once listening: s6's
notification fd, dinit's `pipefd`). `server/README.md`, "Service
managers", says what `lt48d` does by default and how systemd, SysV,
OpenRC, runit, s6, dinit and inetd map onto it. Tried under WSL without
the adapter: readiness newline; no exit while a connection is open, exit
2.03 s after it closed with `--idle-exit 2`, code 0; a Python stand-in
for inetd holding the socket: served a connection, exited when idle, and
a connection queued while it was gone was taken by the next start;
`systemd-socket-activate` with `--idle-exit 2`: served, exited, code 0;
errors for `--inetd` without a socket (1) and with `--daemon` (2). The
earlier daemon and init-script checks pass unchanged. Not yet: a real
inetd, OpenRC, runit, s6 or dinit. Decided (owner): `lt48d.service`
stays always-on, without `--idle-exit`; the option is there for users
who want it.

## The Busy round trip, measured by the FX2 (2026-12-12)

A test of the idea in `docs/notes/lt48xp-scoping.md`, "Measuring the
timing without a scope", on the LT48: a `SET_BUSY_PROBE:N` build of the
extension samples Busy once after every strobe of its send loop, N FX2
cycles after the release of nStrobe (end of the `setb` to the start of the
sampling `mov`), and counts the samples that saw Busy high
(`tools/busy_probe.py`, `tools/usb2lt48_busy_probe`, emulator test
`firmware/test/test_busy_probe.py`). The load is FPGA bytes FFh (pin 63,
state 3: an input), which the LT48 finishes by itself. Cable: the 1.8 m
cable (owner). Extension 0.29 otherwise as shipped. Repeated with 100,000
samples per step from 3 to 8 cycles: the same edge.

| N (cycles) | after the release | Busy high |
|---|---|---|
| 0..5 | 0..417 ns | 0 % (20,000 samples each) |
| 6..54 | 500 ns .. 4.5 us | 100 % |
| 62 | 5.17 us | 25.3 % (5,000 samples) |
| 70 | 5.83 us | 0.9 % |
| 78..110 | 6.5..9.2 us | 0 % |

- **Busy rises between 5 and 6 cycles (417..500 ns) after the release, in
  every sample**: no jitter at one-cycle resolution. The rise is the
  hardware's (nStrobe through the pull-up and cable to the LT48's
  threshold, the latch, Busy back), so it is fixed for a given cable;
  finer than one cycle the sweep cannot say (+/- 1 cycle for where in the
  `mov` the FX2 samples).
- **Busy clears 4.6..5.6 us after the release** (10..90 %, 50 % at about
  4.95 us): spread over about 1 us, as expected of the LT48's MCU, which
  finishes an FPGA byte in software.
- Against the scope at 1.8 m (above, "Timing characterisation at 0 m,
  and per metre of cable"): Busy rose about 550 ns after the release, and
  the hold variants put the LT48 taking the byte at 500..583 ns. The
  probe sees Busy high at 500 ns already, about one cycle earlier: within
  the +/- 1 cycle of where the FX2 samples inside its instruction (and of
  when the `setb`'s pin change starts), so the two methods agree to about
  one cycle.

**At 0 m** (Driver Board plugged straight into the LT48, same day; 100,000
samples per step from 0 to 12 cycles, 5,000 from 30 to 110):

| N (cycles) | after the release | Busy high |
|---|---|---|
| 0..1 | 0..83 ns | 0 % |
| 2 | 167 ns | 34.3 % |
| 3..54 | 250 ns .. 4.5 us | 100 % |
| 62 | 5.17 us | 25.0 % |
| 70..110 | 5.8..9.2 us | 0 % |

- **Busy rises 167..250 ns after the release** (50 % at about 187 ns,
  interpolated), against 417..500 ns at 1.8 m: the cable adds about 0.25
  us, about 0.15 us per metre. The scope (above) put the LT48 taking the
  byte at 167..250 ns at 0 m and 500..583 ns at 1.8 m: the same brackets
  as the probe at 0 m, one cycle apart at 1.8 m.
- At 0 m the edge fell near a sample time, so one step (2 cycles) saw
  Busy high in some samples and not others: the edge moves by less than
  one cycle from strobe to strobe. Why (noise at the threshold, or the
  LT48 timing Busy from its own clock) is not known.
- **Busy clears at the same times as at 1.8 m** (10..90 % 4.59..5.57 us,
  50 % 4.94 us), although the LT48 sees the strobe about 0.25 us earlier.
  Not explained; the LT48's MCU may settle into step with the FX2's
  strobe loop rather than with each edge.
- So one cycle of resolution is enough to tell cables apart, and the
  method needs nothing but the FX2: the same build could measure a 48XP's
  lines.

## LABTOOL_OP_3E counts words (2026-12-12)

EEPROM Read's Nn is the number of 16-bit words minus one: 2 x (Nn + 1)
bytes come back. Measured on the LT48 (top board, word 30h): after
`3E 40 30 Nn`, k strobes of NOPs, then an echo. With Nn 0 the echo is
right from k = 2 on, with Nn 1 from k = 4 on. Word 30h holds 64 39, word
31h 00 00.

Found the hard way: the first version of the guard for the 48XP's
software (`shim/u48_guard.c`) took Nn as bytes, and its hardware test
read 2 bytes of 4. The next command's first two bytes were taken as the
missing reads and its last two, 30 01, as LABTOOL_OP_30 with P1 = 01, a
VHH1A pulse, which then took its time from the next two strobes. That was
straight after an LT48 reset, with no DAC set. Later reads, the EEPROM and
the version string are as before. `lt48_debug eeprom` had the same fault
(marked TENTATIVE there) and is fixed. Whether EEPROM Write (3Fh) counts
words too is not tried.

**What the EEPROMs hold** (owner, 2026-12-12): the application shows a
usage counter, and switching relays counts up relay cycle counters, so
the EEPROMs are written in normal use. That fits the 48XP software's
start: it reads words 30h and 31h of the top board and then writes the
same two. A backup of both
EEPROMs of the owner's LT48 is in `third_party/` (not in the repository);
expect the counters to differ from it after normal use.

**Relay cycle counters, bottom board** (layout from the owner,
2026-12-12): one DWORD per mechanical relay, two words each, least
significant byte first as read. The pin is the command's pin index + 1;
the pins are those the parallel spec lists for LABTOOL_OP_1C (VCCP) and
LABTOOL_OP_1D (GND).

| Word | Relay | Socket pin | Owner's LT48 |
|---|---|---|---|
| 20h | OP_1C (18h), VCCP | 25 | 342 |
| 22h | OP_1C (21h), VCCP | 34 | 435 |
| 24h | OP_1C (23h), VCCP | 36 | 269 |
| 26h | OP_1C (25h), VCCP | 38 | 414 |
| 28h | OP_1C (27h), VCCP | 40 | 547 |
| 2Ah | OP_1C (2Bh), VCCP | 44 | 279 |
| 2Ch | OP_1C (2Dh), VCCP | 46 | 637 |
| 2Eh | OP_1D (0Eh), GND | 15 | 246 |
| 30h | OP_1D (17h), GND | 24 | 42419 |
| 32h | OP_1D (21h), GND | 34 | 246 |

**The LT48's firmware counts the relay cycles itself** (owner), with no
part played by the PC: OP_1C and OP_1D from any program count, our
`lt48_debug` included. The words at 30h on the top board are different:
the 48XP's software was seen asking for that write itself (3Fh).

**Checking the table** (2026-12-12). Confirmed so far: **30h is GND pin
24**. The 48XP's software connected that relay once (1D 2F, the only relay
command of its fifteenth run) and 30h went from 42419 to 42420, no other
counter moving, also not at the 49h (safe state) that followed. And **28h is
VCCP pin 40**: one connect (1C 4F, our own test) took it from 552 to 553. The
other rows are TENTATIVE until seen the same way. Disconnects behave otherwise.
Measured with disconnects (state 0), relays not connected, ZIF socket
empty, the EEPROM read before and after each:

| Command | Counter that went up by one |
|---|---|
| 1Dh, GND, pin 24 (three times) | 28h |
| 1Dh, GND, pin 15 | 28h |
| 1Dh, GND, pin 34 | 28h |
| 1Ch, VCCP, pins 25, 34, 36, 38, 40, 44, 46 | none |

- So any GND disconnect adds to 28h, which the table has for VCCP pin 40
  (explained in "Two faults in the LT48's firmware", below). Disconnects cannot give the map; connects can, one
  relay at a time.
- A USB capture of a 1D 2E through the guard shows no 1Ch sent; the LT48
  then kept Busy high for about 20 ms at the next strobe.
- These tests took 28h from 547 to 552.
- The owner's application was open when the series was first tried; those
  attempts were denied the adapter. By its log it had closed (22:18:11)
  before the series in the table ran (after 22:18:26), and it sent no
  relay command. To be repeated once before anything is built on it.

Top board, words 30h and 31h: 14692, presumably the usage counter (to
be compared with what the application shows).

**Which EEPROM is on which board: confirmed** (2027-01-01). Both were read
with the top board removed and again with it back in (`lt48_debug eeprom`,
each read twice, nothing written):

| Es | Without the top board | With it |
|---|---|---|
| 40h, top | all 128 bytes FFh | its usual contents |
| 80h, bottom | its usual contents | the same |

So the parallel spec's assignment (40h top, 80h bottom) is right, and a read
of an EEPROM that is not there returns FFh. The LT48 answered with its
version string without the top board too.

**Since the first reading of 2026-12-12** only three counters had changed:

| Board, word | 2026-12-12 | 2027-01-01 |
|---|---|---|
| top, 30h | 14692 | 14696 |
| bottom, 28h | 547 | 580 |
| bottom, 30h | 42419 | 42434 |

Going up by only 4, word 30h of the top board may count sessions; still to
be compared with the application's usage counter.

**The last two words, 3Eh and 3Fh** (bytes in the order read). Their
meaning is not known:

| Board | 3Eh | 3Fh |
|---|---|---|
| top | 63 06 | 09 00 |
| bottom | 63 06 | 11 02 |

- They have not changed between the readings, so they are not counters.
- Read as BCD, last byte first, they look like year, month and a four-digit
  number: 00 09 0663 and 02 11 0663. Against a date and serial number: the
  number on the unit's label is another one, and is found in neither EEPROM
  (BCD or binary, either byte order); and the two boards have the same 0663
  with dates two years apart. They may as well be codes for the boards.
- The boards carry no production marks, only the silkscreen, which is the
  same on all of them (owner). What is left to find out more: these words
  from another LT48, or the date codes of the chips (a board can't be older
  than its newest chip).

## Two faults in the LT48's firmware (2027-01-01)

(All known faults: [`lt48-firmware-errata.md`](lt48-firmware-errata.md).)

Both found by the owner in firmware 2.20, from their own analysis. What was
compared with them here are measurements already made; nothing new was run
on the LT48.

**1. Disconnecting a ground relay counts at a leftover address.**
LABTOOL_OP_1D with state 0 (disconnect) calls the routine that adds one to
a relay cycle counter without giving it a counter: it uses what is in
internal RAM 0Ch (R4 of register bank 1). A relay connect puts its
counter's word address there, and by the owner's reading nothing else in
the firmware uses it. LABTOOL_OP_1C does not have the fault.

- **Agrees with the measurements.** In the seventeenth run of the 48XP's
  software (`lt48xp-scoping.md`) GND 24 was connected, then VCCP 40, then
  GND 24 disconnected: 30h went up by one and 28h, the last relay
  connected, by two. In the series above, disconnects of GND 15, 24 and 34,
  none of them connected, all added to 28h; VCCP disconnects added nothing.
  That 28h was left from an earlier VCCP 40 connect is assumed.
- So the extra count goes to the last relay connected, GND or VCCP: the
  counters of both kinds are unreliable.
- The bootstrap sets internal RAM 10h..2Fh but never 0Ch (owner). So after
  power-on a disconnect before any connect counts at an undefined address,
  with no other code involved, and a reset does not put it right.
- Code of ours or the vendor's that changes 0Ch has the same effect. Our
  soft opcodes don't touch it.
- LABTOOL_OP_49 (safe state) moved no counter when that was checked:
  better than 1Dh for letting go of a ground.

**2. P1 is not range checked.** LABTOOL_OP_1E, 20, 21, 28, 29, 30 and 31
look P1 up in a table that ends at pin 48, without a check. With P1 from
60h up (pin 49 and above) they change a bit somewhere in internal RAM.

- It may hit 0Ch (then fault 1 counts elsewhere), the copies of the supply
  and relay registers at 20h..2Fh, or the stack. If a later command builds
  its output from a changed copy, it may switch something nobody asked for.
- LABTOOL_OP_22, 2A and 32 (VHH2) don't check P1 either. They use no table but
  write to peripheral registers: past pin 48 they may change the virtual
  ground routing or the LEDs (owner).
- A pin of the wrong parity (an odd pin for VHH1A, an even one for VHH1B)
  is safe: the write goes to address 0, which is R0, and the lookup itself
  overwrites that at once (owner). So the accidental 30 01 of 2026-12-12
  (above) did nothing to the RAM.
- No program was seen sending such a P1. A lost or extra byte could: the
  padding byte D0h, taken as P1, is pin 105.
- The guard for the 48XP's software let 1Eh through with any P1; since
  2027-01-01 it refuses P1 above 5Fh for 1Ch, 1Dh and 1Eh. `lt48_debug`
  only takes pins 1..48 that the supply reaches.

**The stray values in the bottom board's EEPROM** (backup of 2026-12-12).
Outside the counter table most words are FFFFh, but these DWORDs are not.
From blank, FFFFFFFFh, the first count gives 0:

| Words | Value | Counts from blank |
|---|---|---|
| 0Dh/0Eh, 10h/11h, 13h/14h, 38h/39h, 3Ch/3Dh | 0 | 1 each |
| 1Ch/1Dh | 5 | 6 |
| 18h/19h | 34 | 35 |

- Fault 1 explains such values; two of them start at odd addresses, where
  no relay's counter is. Which values were in 0Ch, and why 18h so often,
  is not known.
- Whether fault 2 had a part cannot be told: 10h, 38h and 3Ch are one bit
  from a counter's address, the other four at least two, about what chance
  gives (16 of the 44 words outside the table are one bit away).
- Word 34h is 0000h with 35h FFFFh: one count at 34h would have cleared
  both. Not explained.

**Fault 1 confirmed on the LT48** (2027-01-01, ZIF socket empty,
`lt48_debug`): 0Ch set to 38h with LABTOOL_OP_53, then 1D 2E (pin 24, not
connected). Word 38h went from 0 to 1, no other word of the bottom board
changed, and the LT48 stayed in step.

- **Before the test 0Ch held D8h**, which is no counter's address. Its low 6
  bits, all an EEPROM of 64 words needs, are 18h: the stray word with 35
  counts.
- **Only the low 6 bits count:** with 0Ch set to D8h, a raw 1D 2E took word
  18h from 34 to 35, and nothing else in the bottom board's EEPROM changed.
  So every value in 0Ch hits some word of it.
- **Where D8h came from is not known.** The self-tests, which leave 2Ch there,
  were run in the morning; the LT48 was then unplugged until the afternoon
  (owner), and D8h was the first reading after that. But it does not look like
  a power-on value: after 15 minutes off 0Ch came up as 6Eh and after a night
  as 6Ah (next section), and D8h differs from 6Ah in four bits. So something
  more likely wrote it. Left open (owner).
- After a longer time off, a ground disconnect before any relay connect
  counts at 2Ah or 2Eh on this LT48, the counters of VCCP pin 44 and GND pin
  15. That does not explain the 35 counts on 18h.
- **When the stray words were counted:** 18h (34) and 1Ch (5) were the same in
  every reading from the first, 2026-12-12 20:04, until the test above. All
  their counts are older than that.
- Since the reading earlier the same day every VCCP counter had gone up by
  13 and every GND counter by 14, before this test: the owner had been
  running the application's self-test (next section).

## The LT48's internal RAM after power-on (2027-01-01)

Six power cycles by the owner. After each, all 256 bytes were read
(LABTOOL_OP_52) and a marker was written: 0Ch = 38h, and A5 5A C3 3C 96 69 0F
F0 at F0h. The off times were not recorded; the first five power-ups were
about 15 s apart, the last one 39 s.

| Power-up | 0Ch (was 38h) | Bits lost (1 to 0), 50h..EFh | Bits gained | Ones left there |
|---|---|---|---|---|
| 1 | 28h | 17 | 0 | 167 |
| 2 | 28h | 12 | 0 | 155 |
| 3 | 28h | 0 | 0 | 155 |
| 4 | 28h | 9 | 0 | 146 |
| 5 | 28h | 0 | 0 | 146 |
| 6 | 00h | 43 | 0 | 103 |

- **The RAM keeps part of its contents through a short power-off.** What it
  loses goes to 0. 38h became 28h five times, one bit lost, and 00h after the
  longest gap. The marker at F0h was nearly all gone every time, so cells
  differ.
- Some cells come up as 1 by themselves: bit 7 of F1h, written 0, read 1
  after the sixth.
- So 0Ch after power-on is the old value with bits missing, or 0 after a
  longer time off (seen once). A disconnect would then count at a wrong
  counter, as 28h here, or at word 0. Word 0 of the bottom board is still
  blank, so that has not happened on this LT48.
- **After 15 minutes off** (same day, 18:44; 0Ch was 38h before): 0Ch came up
  as **6Eh**, low 6 bits 2Eh, the counter of GND pin 15. Bits were gained this
  time (38h to 6Eh gains three), and 50h..EFh had 238 ones. The contents were
  gone: 80h..AFh had held FEh or FFh, and only 79 of its 384 bits were still 1.
- **After a night off** (2027-01-02, first reading, no reset): 0Ch came up as
  **6Ah**, low 6 bits 2Ah, the counter of VCCP pin 44; 247 ones in 50h..EFh.
- **The RAM comes up nearly the same each time.** Between the 15 minutes and
  the night 39 of the 1280 bits in 50h..EFh differ (3 %), and one bit of 0Ch.
  Of the 103 ones left after the sixth short cycle, 97 were ones after the 15
  minutes too.

## LABTOOL_OP_56's flag and the over-current flip-flop (2027-01-01)

The question (owner): does the flag set by LABTOOL_OP_56's second byte (bit
24 of the VHH1B shift register) simulate an over-current? Measured with
`lt48_debug`, ZIF socket empty, no supply routed to a pin. The flip-flop at
E000h was armed with 01h, 00h, 06h before each try; bit 0 = tripped (the
other bits read 1).

- **The flag alone never trips it:** set and cleared at thresholds 0 and 15,
  with LABTOOL_OP_56 and directly with LABTOOL_OP_45 (01 00 00 00), and 20
  times in a row at threshold 0. Also not with all four rails standing at
  code 100.
- **Threshold 0 and a rail step do trip it.** Raising VCCP, VHH1A or VHH1B
  from code 0 is enough, with nothing connected and the other two at 0:
  every time, for VCCP and VHH1B from code 30 up (the limits are below). So an over-current can be simulated:
  `ilimit 0 0`, `poke 0xE000 1`, `poke 0xE000 0`, `poke 0xE000 6`,
  `dac vccp 100`, then `peek 0xE000 1` gives FFh. It may take some
  milliseconds to show.
- **Thresholds 1 to 5, and 15, never tripped** with the same step to code 100.
- **The flag made no difference** to any of this: same thresholds, same steps.
- **Once tripped it stays so,** whatever LABTOOL_OP_56 sets and with the rail
  back at 0, until it is armed again.
- **Not every step trips it, and a bigger one is not better** (owner's
  question: VCCP has half the step size of the other rails). Threshold 0,
  each tried 2 to 4 times with the same result (read after 50 ms; VCCP to
  210..255 and the VHH1A cases also after about 1 s):

  | Step | The other rails | Trips |
  |---|---|---|
  | VCCP 0 to 30..200 | 0 | yes |
  | VCCP 0 to 210..255 | 0 | no |
  | VCCP 0 to 60..200 | only VHH2 at 100 | yes |
  | VCCP 0 to 60..200 | VHH1A or VHH1B at 100 | no |
  | VCCP 0 to 100 | VHH1A at 30 | no |
  | VCCP 0 to 30..255 | all VHH at 100 | no |
  | VHH1A 0 to 100 | VCCP at 100 | no |
  | VHH1A 0 to 255 | 0 | yes |
  | VHH2 0 to 50..255 | 0 | no |

  So it takes the first of VCCP, VHH1A and VHH1B to leave 0. That fits
  something these three share, but not VHH2, and not simply the charge of the
  rail itself. VCCP from 210 up is about where the rail stops rising
  (10.67 V). Neither is explained.
- Not tried: the flag with a supply routed to a pin and a real load. What the
  flag does is still not known.

## The shim sets RAM 0Ch after a reset (2027-01-01)

The work-around of erratum 1 in the session code, tried on the LT48: with
D8h put in 0Ch beforehand, it read 38h after a reset through nReset and
after a first open with a reset; without a reset D8h stayed. The bottom
board's EEPROM did not change. `test_shim_hw` passes, and so do 45 s of
`test_shim_stress`; 0Ch was still 38h afterwards. Through the LT48 server
only the build was checked.

## D400h is not D000h on a 2.20 unit (2027-01-01)

From firmware 3.10 on, the first thing the bootstrap does after a reset is
write 3, 5, 0 to D400h, an address 2.20 does not use; the firmware never
touches it again (owner). The owner's guess: it tells the CPLD that the
bootstrap has started. The question was whether D400h acts as the serial
clock select at D000h on an earlier unit.

Test on the owner's LT48 (firmware 2.20, socket empty): a program at 4800h,
called with LABTOOL_OP_3B, wrote one value to D000h and then one to the
address under test, shifted 00 08 00 00 out of the serial port, strobed
VHH1A's shift register (E800h) and read all 48 pins through the FPGA
(pull-ups off). With its clock enabled, that puts VHH1A (code 50, about 4 V)
on pin 42.

| D000h first | Then | Pins high |
|---|---|---|
| 0 | D000h = 1 | 42 |
| 1 | D000h = 0 | none |
| 0 | D400h = 1 (twice) | none |
| 1 | D400h = 0 (twice) | 42 |

- **Writes to D400h do not reach D000h's bit 0**, neither to set nor to
  clear it. Bits 1 and 2 were not tried.
- The LT48 stayed in step (version string) after every run. Whether D400h
  does something else on this unit is not known; nothing was seen.
- Not tried: a later firmware in this unit.
- **The firmware does not use D400h as a version check** (owner): it reads
  nothing back and does not branch on anything.

**Can a side effect of it tell the hardware apart?** (owner's question). What
this board (firmware 2.20) does, for comparison with another: a program at
4800h wrote 3, 5, 0 to D400h and sampled what the MCU can read, before and
right after each write (P3 three times, 1 us apart).

| Read | Before | After 3, 5, 0 |
|---|---|---|
| P3 (P3.4 is a line from the CPLD, purpose unknown) | FFh | FFh |
| P1 | FFh | FFh |
| E000h (over-current) | FEh | FEh |
| CC00h (modules) | FFh | FFh |
| D400h itself (also DC00h) | | FFh |

- **No side effect was seen on this board.** About 0.5 ms later P3 reads DBh,
  Busy and nCommand low: the PC's next command byte. A control without the
  writes gives the same.
- The over-current trip (threshold 0, VCCP 0 to 100) works the same with
  D400h left at 0, 3 or 5.
- So the same readings on a later board would show a difference, if there is
  one that the MCU can read. This board's are the reference.

## What the application's self-test does (2027-01-01)

A capture of one run (`usb2lt48_run --capture`, LabTool-48 software, ZIF
socket empty): 12,866 transfers, no errors, ended normally. A virus checker
held the program for 10.2 s in the middle of step 2, between two transfers
with no supply on; the LT48 was not disturbed.

A "sweep" below: one pin is addressed, then the other 47 are read as inputs
(FPGA bytes, state 2). The step passes if that pin alone differs.

| Step | Sent | Checks |
|---|---|---|
| 1 | LEDs orange, red, green (40h), 100 x 1 ms each | by eye |
| 2 | each pin low with the pull-ups on, then high with them off; 96 sweeps | the pin drivers; shorts between pins |
| 3 | VCCP 5.0 V; each of its 7 relays on (1Ch), 20 ms, sweep, off | the VCCP relays |
| 4 | VHH1A 6.3 V to each even pin (20h), VHH1B 6.3 V to each odd pin (21h), VHH2 7.0 V to all 48 (22h); a sweep each | the VHH routing |
| 5 | pull-ups on; each of the 3 GND relays on (1Dh), sweep, off | the GND relays |
| 6 | virtual ground (1Eh) to pins 3, 9..36, 41 and 45; a sweep each | the virtual grounds, these 31 pins only |
| 7 | all 7 VCCP relays on together, VCCP 1.35 V, the 7 pins read, then off | VCCP's level |
| 8 | VHH1A, then VHH1B, at 2.0, 2.1 and 2.2 V; VHH2 at 2.8 V; each pin read | the VHH levels |

- After each of steps 3 to 6, and after each supply of step 4, 54h and a read
  of the status lines check for over-current: 87h every time.
- All 233 sweeps were right. In step 8 the pins read 0 at 2.0 V; at 2.1 V 21
  of 24 (VHH1A) and 15 of 24 (VHH1B) read 1, and the rest at 2.2 V. Only pins
  still at 0 are tried at the next voltage. So it looks for the voltage at
  which an input switches.
- It does not use LABTOOL_OP_49, and measures no voltage above 2.8 V beyond
  "the pin reads 1": a wrong programming voltage would not be noticed.
- When the program ends it reads the top board's words 30h and 31h and writes
  them back, here unchanged (14696).

**The relay counters go up by 2 in each run**, seen before and after: the
VCCP relays are connected twice (steps 3 and 7). The GND relays are
connected once (step 5), and the disconnect straight after it counts again on
the same relay (fault 1 above), so the fault does not show. 0Ch held 2Ch
afterwards, VCCP pin 46, the last relay connected.

The 13 (VCCP) and 14 (GND) counts were added on 2027-01-01 between 08:07 and
17:34. They fit six whole runs and
one that stopped between steps 5 and 7. Not checked.

Between 2026-12-12 23:09 and 2027-01-01 08:05 only two counters moved: GND
pin 24 by 8 and VCCP pin 40 by 16. That is what 8 supply cycles of a chip
give with fault 1: each GND disconnect counts on the VCCP relay, connected
last.

## Linux walkthrough 5: the 1.1 release candidate (2026-12-13)

The owner followed `docs/linux.md` from the start on the bare-metal
Ubuntu 26.04.1 PC (GNOME 50.1 on Wayland, Wine 10.0), with the release
candidate 1.1.223 (`7b76291`, branch `release-1.1`), extension 0.29,
and `lt48d` built from main at `b35a7ea` (server/, tools/linux/ and
tools/common/ unchanged since `7b76291`). Wine folder, units, udev rule
and menu entries removed first; notes of the run kept outside the
repository. There was no walkthrough 4: a build was made for it, but it
was never run (owner).

- **DataMan-48 installed, read, verified, programmed and verified** the
  SST 29EE010 (PH29EE010) through `lt48d`, socket-activated: the chip
  still held walkthrough 3's data (verify passed), then 131,072 new bytes
  from `/dev/urandom`, programmed and verified. No errors, failures or
  timeouts in `lt48d`'s journal. A reopen in the same process entered
  the mode without an LT48 reset, as it should.
- **Step 2's DPI snippet on a real high-DPI screen** (3072x1728): set 192,
  `winecfg` readable at once; a second run left it alone. Run once with
  `WINESERVER` unset: the two `-w` waits failed and it went on, still
  setting 192. `wineboot` had written 96 under `Software\Wine\Fonts`
  only, which the snippet's check rightly ignores.
- **Wine's drive letters** this time: `d:` `/boot/efi`, `e:` `/`, `z:`
  `/` (walkthrough 3 had `f:` for `/`). Setup's menu-entry repair worked
  with `E:`. The menu entry tried before logging out failed as in
  walkthrough 3 (GNOME's copy from before the repair; the docs warn, but
  the owner tried the menu first); the desktop icon worked at once, and
  the menu after a new login.
- **`winetricks -q mfc42`** prints three warnings twice each ("Unknown
  file arch", 64-bit WINEPREFIX, "WoW64 type could not be detected"), no
  "done" line, and needs the network (it downloads the VC6
  redistributable); `mfc42.dll` lands in `syswow64`.
- **Every Wine window opens behind the terminal** (setup's dialogs,
  DataMan-48's, its progress dialog): the application as a whole drops
  below the focused window when a new one appears; the stacking within
  it is right. Likely mutter's focus-stealing prevention under XWayland
  (a guess). Alt+Tab or Super shows them. Open: Wine's Wayland driver or
  a virtual desktop as workarounds.
- **Uninstall** (`wine uninstaller --remove`): everything setup
  installed went, **the `.menu` file in `applications-merged` too**
  (walkthrough 3 left it; the fix by place now tried on the PC), and no
  USB2LT48 or DataMan key is left in Wine's registry. Left, by design as
  files not in the manifest: the five files DataMan-48 writes in its own
  folder (`*.dat`, `Dataman.swp`), so the folder stays; and Wine's two
  icons for the application. Idea (owner): setup could know an
  application's own settings files, or offer to remove the folder.
- Doc changes suggested by the run: set `WINESERVER` in the current
  shell and `~/.bashrc` in one line; stop the DPI snippet when
  `WINESERVER` is empty; a "Before you start" list (release files and
  installers on the PC before the adapter takes the USB port, network);
  step 4 when `~/usb2lt48` already exists (`git pull`); windows opening
  behind the terminal; winetricks' expected warnings and a check that
  mfc42 is there; the log-out-before-the-menu warning harder to miss.
