# Shim DLL

`usb2lt48.dll` replaces the LT48's old WinDriver kernel driver: it turns the
kernel plug-in calls of `LT48WDR.exe` (driver interface spec) into USB2LT48
packets (shim spec, section 4) sent through the stock `USB2LPT.SYS` to the
firmware extension. 32-bit x86, like `LT48WDR.exe`.

| File | Contents |
|---|---|
| `u48_protocol.h` | Protocol constants |
| `u48_core.c/.h` | One transfer type (TT) as USB2LT48 operations, and the results back into `LtTransfer_t`. Plain C |
| `u48_session.c/.h` | Packs operations into packets, keeps up to 3 in flight, sequence numbers, the opcode "a" bit, settings already sent. Plain C, behind a transport |
| `u48_usb.c/.h` | The real transport: OUT-only writes, a pool of posted reads of one USB packet, AbortPipe recovery (shim spec 2). Owns the adapter and the extension: chooses the adapter, loads the extension, finds the adapter again after a disconnect |
| `u48_notice.c/.h` | The message boxes: Retry / Ignore while the adapter is disconnected, Abort / Retry / Ignore when it is in use, notes and questions |
| `u48_driver_if.c/.h` | The driver interface: `\\.\WINDRVR` and its IOCTLs; exports `U48_CreateFileA/W`, `U48_DeviceIoControl`, `U48_CloseHandle`. Chooses the back end: the session over USB, or an LT48 server (below) |
| `../server/u48_client.c/.h` | The remote back end's client of the LT48 Server RPC Protocol (Winsock here, POSIX sockets on Linux) |
| `u48_capture.c/.h` | The capture file (`USB2LT48_CAPTURE`): pcapng with the driver interface records and the USB packets |
| `u48_hook.c` | `U48_InstallHooks`: patches the main program's import table (shim mode) |
| `usb2lt48.def` | Exports |
| `launcher/usb2lt48_run.c` | Starts `LT48WDR.exe` suspended, injects the DLL, installs the hooks |
| `test/test_shim.c` | Layer 1/2 tests: core and session against a reference model of the old plug-in |
| `test/test_adapters.c` | Which adapter the shim uses, with simulated adapters |
| `test/test_shim_hw.c` | Layer 4 test: the real LT48 through the DLL in normal-DLL mode |
| `test/test_shim_stress.c` | LT48 stress test (test plan 7.2): random rounds of Echo Many (TT 38 and TT 2D test vectors with planted failures), the version string (TT 2E, TT 35) and Echo Single, every byte checked |
| `test/test_shim_fpga.c` | FPGA bytes (nCommand high) on the real LT48; see its header for which parts can be used |
| `test/test_timing.c` | Pin timing check with test handlers on the LT48 (`tools/timing_sweep.py`) |

## Build and run

```
tools\build_shim.cmd                 build\usb2lt48.dll, usb2lt48_run.exe, lt48_debug.exe and the tests
build\test_shim.exe [N] [SEED]       N random sequences of transfers, compared with the reference model
build\test_adapters.exe              which adapter the shim uses (no hardware)
build\test_shim_hw.exe               against the real LT48 (ZIF socket empty)
build\test_shim_stress.exe [--seconds N] [--seed S]   LT48 stress test (ZIF socket empty)
build\usb2lt48_run.exe [LT48WDR.exe] start the application with the shim (no argument: LT48WDR.exe
                                     or DatamanWDR.exe beside the launcher, else LT48WDR.exe here);
                                     --log FILE, --capture FILE, --extension HEX, --force-firmware,
                                     --server HOST[:PORT] | local
tools\build_setup.cmd                 also a windowed launcher, embedded in usb2lt48_setup.exe
```

**Version.** The DLL, both launchers and the setup carry a VERSIONINFO
resource (Explorer, Properties, Details), and the log's first line gives
the same: `1.0.137 (ad6c9fd), extension 0.27`. `tools/make_version.py`
writes it at every build: the base version 1.0 (`BASE_VERSION` in the
script, changed by hand for a release), the number of git commits as the
third field, the commit (`-dirty` with uncommitted changes) and the bundled
extension's version. Nothing else to keep in step. The resource itself is
`tools/common/u48_versioninfo.rci`; each binary's `.rc` names its file and
description.

Set `USB2LT48_LOG` to a file name to log every IOCTL and transfer type
with its results, and what the shim does with the adapter and the extension.
Every line starts with the seconds since the program's process was created
(`[  0.874]`; the first line also gives the date and time), so a slow start
shows where it waits: the first line's time is what came before the DLL
(the program starting, or Wine's own start-up).

## Two back ends: USB here, or an LT48 server

The session runs either here, over this PC's USB (`u48_usb.c` and
USB2LPT.SYS), or in an LT48 server (`lt48d`, `server/README.md`) that the
DLL reaches over the LT48 Server RPC Protocol (TCP). `USB2LT48_SERVER`
chooses: `HOST`, `HOST:PORT` or `[IPV6]:PORT` for an LT48 server (port 14848 if
not given), `local` for USB; the launcher's `--server` sets it. Without
it the DLL uses the LT48 server at 127.0.0.1:14848 under Wine (which has no
USB2LPT.SYS; ntdll's `wine_get_version` tells) and USB otherwise.

With an LT48 server, KP_OPEN sends hello, claim and enter (with the LT48 reset
for the first session of the process, as over USB), every hardware TT is
a transfer, TT 0F/2B a transfer with ConfigTimeout, an nReset assertion
`reset_lt48`, KP_CLOSE `release`. The application's `LtTransfer_t` gets
only the fields the transfer wrote, so it ends up as in-process. A lost
link is a USB fault seen from here: that transfer times out at its first
wait and the next one connects again. While no LT48 server answers, the DLL
asks Abort / Retry / Ignore; while it has no adapter to claim, Retry /
Ignore; when its adapter is in use by another program (IN_USE), Abort /
Retry / Ignore. Abort ends the program (most often it was started
twice); nothing presses Retry by itself. After Ignore the session runs
without the adapter until the next KP_OPEN. The answer to `hello` must
come within 5 s (a server that accepts but does not answer is stuck or
not an LT48 server); other calls take as long as they take. The LT48 server
loads its own extension, so `USB2LT48_EXTENSION` does nothing then.

When the claimed adapter is unplugged at the LT48 server, the server connects
it again by itself once it is back (`server/README.md`). A transfer that
finds it missing (NO_ADAPTER, nothing done) asks Retry / Ignore, without
saying anything failed, and is sent again on Retry; a transfer during
which it went (`adapter_lost`) has returned its timeout and asks as over
USB, "was disconnected ... data may have been corrupted". Here Retry
presses itself: while the box is open its watcher thread asks the LT48 server
for `status` over the link this thread is not using, and presses Retry
when `connected` turns true. If the adapter came back without a click on
Retry, a box says the link was interrupted and recovered. After Ignore,
transfers fail at once without asking until one runs again.

`test_shim_hw.exe` and `test_shim_stress.exe` go through the DLL, so they
try an LT48 server too: `set USB2LT48_SERVER=127.0.0.1:14848` on Windows, or
just run them under Wine.

## Capture files

Set `USB2LT48_CAPTURE` to a file name for a capture in pcapng, Wireshark's
file format: everything the log has, and the bytes. Each run of a program
adds a section to the file. Meant for reports from systems we cannot test,
such as a later LabTool-48 model or another version of its software. It
holds, on one time line in microseconds:

- **The driver interface** (pcapng interface 0, `LINKTYPE_USER0`): every
  open and close of `\\.\WINDRVR`; every IOCTL with its input buffer before
  and after, and its output buffer; every transfer type with its whole
  `LtTransfer_t` before and after, and the application's buffer before and
  after over the transfer type's extent (what the core knows it can read
  or write: `u48_buffer_extent`, checked against the reference model in
  `test_shim`; none for the types that do not use it, cut at 64 KB); the
  lines of the text log;
  the program's path and size, and the Windows version.
- **The USB packets** (interface 1, USBPcap layout): every request to EP2
  and every reply from EP6.
- **Other devices**: a device name (`\\.\...`) other than `\\.\WINDRVR`
  goes to Windows unchanged, as always, but its open, IOCTLs and close are
  recorded (log and capture). A program that wants another driver (a later
  WinDriver, or a later model's own) shows what it asks for.

Transfer types the shim does not define are refused as before
(`TT_UNDEFINED_RESULT`), and an IOCTL it does not know is accepted with
nothing done, as before; both are recorded with their buffers (up to 64
bytes at `BufferPtr` for an undefined transfer type, which may never have
been set).

Pointers into the application (`BufferPtr`, IOCTL buffers, the plug-in's
name and path) are followed only if they are not NULL (nor in the lowest
64 KB) and `VirtualQuery` shows committed, readable memory without
`PAGE_GUARD`; touching a guard page would take the guard away from the
thread that owns it. A pointer that fails these checks records nothing
("NULL" or "not readable" in the log). The copy still runs under
`__try`, in case the memory changes meanwhile. The shim only sees
what the program sends through `CreateFileA/W`, `DeviceIoControl` and
`CloseHandle` from kernel32 (shim mode) or the `U48_` exports.

The record format is in `u48_capture.h`. To read a capture:

```
python tools\u48_capture_dump.py CAPTURE.pcapng [--usb] [--notes] [--all]
wireshark -X lua_script:tools\wireshark\usb2lt48.lua CAPTURE.pcapng
```

The Lua dissectors (`u48di` for the driver interface, `usb2lt48` for the
USB packets; filters such as `u48di.tt == 0x2c`, `u48di.kind == 6`,
`usb2lt48.rc != 0`) are tried with Wireshark 4.6.10 (`tshark -X
lua_script:...`). Reading captures needs no Npcap: Wireshark installed
without it opens files.

A capture grows quickly (about 1 KB per transfer with its packets, each
written and flushed at once): use it for a run that shows the problem, not
for long tests.

### The real driver, for comparison

On a PC that still has the original WinDriver driver and a parallel port
(Windows XP or older, with the LabTool-48 on the printer port), the same
DLL records what the real driver does:

```
usb2lt48_run --passthrough --capture real.pcapng [LT48WDR.exe]
```

`--passthrough` (`USB2LT48_PASSTHROUGH=1`) takes nothing over: the
program opens the real `\\.\WINDRVR` and every call goes to it unchanged.
The calls are recorded as the shim records its own: IOCTLs with their
buffers, every KP_CALL decoded as a transfer (TT_BEGIN / TT_END with
`LtTransfer_t` and the buffer over the TT's extent), KP_OPEN's plug-in
name and open data and the driver's version in the log. The USB2LPT
adapter is not used. `USB2LT48_PASSTHROUGH=\\.\NAME` decodes another
device name as the WinDriver device instead (a later WinDriver version);
its IOCTLs are recognised only if they have the same codes. Recording adds
a little time to every call (each record is flushed to disk at once).

The LabTool-48XP's software (not supported, but its calls can be
recorded) has a larger `LtTransfer_t`: `BufferPtr` is 64 bits and the
fields after it are 4 bytes further on. The DLL reads it that way once a
plug-in LTKPBn or LTKPEn is opened, knows the 48XP's new transfer types
46h to 4Ah, and records 54 bytes instead of 52, which is how the readers
tell the layouts apart. `USB2LT48_LAYOUT` = `48XP` or `LT48` sets it by
hand. The plug-in's version answer (TT 2Fh) goes into the log. Without
`--passthrough`, and so on a PC without the original driver, the shim
answers the 48XP's software itself but only records: no adapter is
opened, the plug-in version is 163, and every transfer ends as a timeout
with nothing written. `USB2LT48_ECR` = a hex byte sets what the port's
ECR (base + 402h) reads, `USB2LT48_STATUS` what its status register
(base + 1) reads (A0: ready, bits 7 and 5), else 0. That shows the plug-in it opens and its first
calls, until it gives up on the programmer. Test, no hardware:
`python shim\test\test_capture.py`. Tried with the 48XP's
software up to its demo mode on Windows 10 (`docs/notes/lt48xp-scoping.md`).

`USB2LT48_XP_ON_LT48=1` (an experiment, owner's idea): the 48XP's
software talks to a real LT48 on the USB adapter. Its transfers are
translated to the LT48's structure and sent only if every byte belongs
to a harmless command (`u48_guard.h`: NOP, echo, version string, EEPROM
read, LEDs, delays, resets, reads and writes of the data RAM
4800h..BFFFh, loading an FPGA image, pull-ups, gentle sense of the
socket pins, the grounds, the over-current check) or is an FPGA byte,
which moves socket pins: **keep the ZIF socket empty**. EEPROM write,
other memory, supply DAC, other routing and pin commands, anything that
runs code and the data after them are never sent: they end as timeouts,
with a `GUARD:` line in the log. `USB2LT48_XP_RUN` = fingerprints (16
hex digits each, FNV-1a, separated by commas; the log gives each memory
write's) allows running the programs with them; **what a running program
does is not guarded**. `USB2LT48_XP_SUPPLY` = a socket pin allows the
current limit and VCCP, at most 5.5 V, to that pin only: **a device
there is powered**; any refusal, failure or the end of the session then
switches everything off (LABTOOL_OP_49, or an LT48 reset). The port's
EPP registers (base + 3 and + 4) reach the LT48 the same way, and its
status register reads A0 (ready). `USB2LT48_VERSION_TEXT=text` with it
gives the software that text in place of the LT48's Firmware Version
String (the LT48 is asked all the same); `A|B|C` gives a text for each
port the software searches (378h, 3BCh, 278h). `test_guard.exe` tests
the guard, `test_guard.exe hw` on the LT48.

Then run the same steps in the application through the shim with
`--capture shim.pcapng`, and compare:

```
python tools\u48_capture_compare.py real.pcapng shim.pcapng [--ignore cba] [--max N]
```

It lines up the transfers by what the application asked for (TT, fields
and buffer bytes going in) and compares what came back: dwResult, the
fields after the call, how far `BufferPtr` moved and the buffer bytes
after (pointer values themselves are never compared). Transfers only one
side made are listed separately: a timeout on one side changes what the
application does next. `--ignore cba` leaves out CheckBitsActual (a shim
with extension 0.25 or older left it unchanged after a timeout). Tried so far: two shim
captures of `test_shim_hw` compare equal, a changed byte is found, and the
pass-through decoding was run with `\\.\NUL` standing in for the driver;
not yet on a PC with the real driver.

## The firmware extension

The shim manages the extension itself; the loader is only needed for
firmware work. The DLL carries a copy: `build_shim.cmd` turns
`build\usb2lt48.hex` into `build\shim\u48_bundled.h` (`tools\embed_hex.py`).
To use another build, set `USB2LT48_EXTENSION` to its HEX file, or start
the application with `usb2lt48_run --extension FILE`.

If the adapter's stock firmware is not the USB2LPT2 build of 2011-09-22,
the extension is not loaded. To try anyway, at your own risk, set
`USB2LT48_FORCE_FIRMWARE=1` or start with `usb2lt48_run --force-firmware`
(the loader takes `--force-firmware` too).

On opening, the extension is loaded (`tools/common/u48_ext.c`, shared with
the loader) unless the same one, same version block and stored CRC, is
already hooked in. Whether it is intact is checked every time the session
enters the mode (CHECK_EXTENSION); a damaged one is loaded again and the
mode entered again. It must be version 0.27 or later.

Before that, on every connect and again after EXTENSION_CORRUPT, the stock
firmware in RAM is compared with its copy in the boot EEPROM
(`u48_stock_read_eeprom` / `u48_stock_compare`, shim spec section 2, step
6; about 140 ms for the EEPROM, 16 ms for the comparison). If it differs,
the shim stops and asks for the adapter to be unplugged and plugged in
again.

## Several programs, several adapters

USB2LPT.SYS does not keep a second program off an adapter, so the shim and
the tools do (`usb2lpt_claim`; rules in shim spec section 2): one process
per adapter, until it ends. A second instance of the application takes the
next free adapter; with none free, the DLL asks Abort / Retry / Ignore
("in use by another program"; Abort ends this program, Ignore makes
KP_OPEN fail as before). Copies of the shim built before 2026-12-04 do not take part:
install them again.

The adapter is remembered for each program file, in
`HKCU\Software\USB2LT48\Adapters` (delete the value to forget it), as
Windows' device instance ID: tied to the adapter's serial number, or
without one to the USB port, not to the LT48 behind it.

`build\test_adapters.exe` tests the choice with simulated adapters. Not
tried: two real adapters, and a second copy of the application while the
first has the only adapter. The application has a test mode that it enters
when it finds no programmer.

## When the adapter disappears

USB2LPT.SYS fails every call on the old handle at once once the adapter
has gone (ERROR_DEVICE_REMOVED), and its posted reads with them.

**While no transfer runs**, a watcher thread looks at the adapter twice a
second (`u48_usb_idle`; it only tries the lock, so it never holds up a
transfer). If the posted reads have failed and an XRAM read confirms that
the adapter has gone, the handle is closed quietly. As soon as it is
plugged in again it is connected again (stock firmware checked, extension
loaded again), and the next transfer enters the mode again first. Nothing
was in flight, so nothing is shown and nothing fails. A transfer that
finds it still gone looks for it quietly for 2 s, then asks Retry /
Ignore with "The USB2LPT adapter is disconnected" (nothing failed yet),
and runs normally if it comes back. The thread holds a reference to the
DLL and ends after the session's reads are finished.

**During a transfer**, after a failed or timed-out call the shim probes
the adapter with an XRAM read; if it has gone:

1. The handle is closed (replies already received are kept) and the
   adapter looked for for 2 s: a bumped cable is usually back within that
   time. If it comes back with the extension still loaded, the FX2 has
   kept running, and **the transfer carries on** where it was (shim spec
   5.8, "Dropouts"; `u48_session.c`): the replies are read in order, a
   packet whose sending failed is sent again only if it never reached the
   FX2 (no reply, EP2 empty), and nothing is shown, because nothing was
   lost. If it cannot carry on (a fresh FX2, or replies missing), the
   transfer fails, and a box with only OK says
   that the link was interrupted and recovered, and that data may have
   been corrupted (verify or program again): the user must learn that
   bumping the cable causes errors. The box has a thread of its own and
   the shim carries on while it is open (one at a time): a handle held
   while the adapter goes and comes back would leave it unusable until it
   is unplugged (findings, "A handle held across a reconnect").
2. Otherwise a box asks: Retry or Ignore (it says the same about the
   data). It presses Retry by itself when the
   adapter is plugged in again. Retry reconnects; with the FX2 still
   running the transfer carries on as in step 1, else the shim drains
   stale replies, loads the extension if it was lost, and the next
   transfer enters the mode again (CHECK_EXTENSION, Driver Board detection
   and power). If the transfer failed and
   Retry was pressed by itself, the OK box of step 1 follows: the user may
   never have seen the Retry box. Only clicking past a box counts as
   having read it.
3. Ignore: transfers fail at once (as a first-wait timeout) and no more
   boxes come; the adapter is looked for quietly at most once a second and
   picked up when it is plugged in again.

**A halted pipe** (the adapter still there): after a failed bulk transfer
Windows halts its end of the pipe, and USB2LPT.SYS cannot reset it, so
every later read or write on it would hang (a send for its 120 s timeout,
over and over). So when a transfer fails, or a receive times out with a
reply waiting in the FX2 (EP6CS not empty) that does not come within
200 ms more, and the adapter still answers XRAM reads, the shim sets
DISCON in USBCS (`reconnect_halted` in `u48_usb.c`; shim spec 4.4.1,
"Reconnecting"). The adapter leaves the bus at once; extension 0.28 and
later connect it again 100 ms later, Windows builds the device again with
new pipes, and the shim carries on as in step 1 above. Only with its own
extension (0.28 on) hooked in, on the known stock firmware: without it
nothing would clear DISCON. Tried with a STALL injected into EP6 during
the LT48 stress test: back in 0.78 s, one failed transfer.

To the application an unrecoverable USB fault looks like a pulled
parallel cable (a recoverable dropout carries on, below; which is which:
shim spec 5.8, "Errors"): the transfer that hit it ends with the timeout code of the first wait whose
strobe is not confirmed (RequestSize, BufferPtr and ResumeData as for a
Busy that never cleared there), and while the adapter is away every
transfer times out at its first wait. Strobes in packets still in flight
may or may not have reached the LT48, as with a cable pulled mid-strobe.
The shim does not try to bring the LT48 back in step: the soft opcodes
the application loads make the length of a cut command unknowable. The
application has its own mitigations for a pulled cable; a fault during
programming most likely spoils the device anyway, and noticing that
(verify) is the application's job. Without an adapter at KP_OPEN the same box asks; Ignore
then fails the open as before. While the box is open, transfers called
from the application's window messages fail at once instead of running
inside the one that is waiting.

## How the transfer types map

Every TT becomes data transfer operations whose Receive Schedule makes the
same waits, strobes and reads in the same order as the old driver's
pseudo-code (`u48_core.c` has the table). Every wait of the old driver is a
read opportunity of some operation, so a BUSY_TIMEOUT reply says exactly
which wait timed out: the timeout code and what is left in RequestSize,
BufferPtr and ResumeData follow from the number of strobes produced.

- Fixed TTs: one operation (FinalSkip, FinalRead, or OverlappedSkip for the
  ones that read first).
- Send bytes (2C, 36): FinalWait. Receive bytes (2E, 37): ArrayRead.
  Receive overlapped (35): OverlappedWait. Send/receive nibbles (38):
  ArrayRead on the low nibble, returned as status images (shim spec 5.5).
- Test vectors (2D): ArrayTest with AssertionCheckPeriod = TestVecSize and
  CheckBitsIgnore; every ArrayTest reply carries the byte of its last test
  (extension 0.26), which gives CheckBitsActual. Continuous
  (34): ArrayTest with period 1, low nibble, only bit 0.
- Resumes (3E..45): the same, starting where the timeout left off: a read
  for the strobe that timed out, or AssertionCheckCounter set to the
  position in the vector.
- Configuration TTs (2A, 2B, 2F) are handled in the DLL.

## Decisions taken here (summarised in shim spec 5.8)

- Export prefix `U48_`; hook installer `U48_InstallHooks` (also usable as a
  thread start routine for the launcher).
- KP_OPEN finds the adapter, loads the extension if needed (see "The
  firmware extension") and enters USB2LT48_MODE with DRIVER_POWER. Every
  entry (on opening, and again after a fault) also sets CHECK_EXTENSION.
  Without an adapter a Retry / Ignore box asks; after Ignore, or if the
  extension cannot be loaded, the plug-in handle is 0 (with a message box
  saying why, except after Ignore). Without the
  Driver Board or a powered LT48 the handle is still given; a message box
  says so and every transfer tries to enter the mode again until it works.
- The last KP_CLOSE (or CloseHandle of the last handle) leaves the mode:
  the Driver Board is powered down and the pins go back to the stock
  firmware.
- The application may exit without KP_CLOSE or CloseHandle (DataMan-48
  does). The DLL then leaves the mode in DLL_PROCESS_DETACH and finishes
  its posted reads: USB2LPT.SYS cannot cancel them, and with reads still
  pending the process cannot end (the launcher would wait for ever). A
  process killed from Task Manager gets no DLL_PROCESS_DETACH and stays
  stuck until the next program opens the adapter (which finishes its reads)
  or the adapter is unplugged.
- On opening the adapter the DLL throws away replies still queued in the
  FX2 from a program that ended with packets in flight, and it retries
  entering the mode once after a lost or stale reply.
- FX2 errors other than BUSY_TIMEOUT and ASSERT_FAILED (NO_DRIVER_BOARD,
  LT48_UNPOWERED, BAD_*), a lost reply, or a reply that does not match are
  returned to the application as a timeout at the wait where the transfer
  stopped. After all of them except LT48_UNPOWERED the session re-enters
  the mode before the next transfer.
- Plug-in version (TT 2F): 158, "USB2LT48 shim V1.0 for USB2LT48" (the
  application shows the text before " for"; its window cut a longer text
  off after about 29 characters). Framework version (IOCTL 0F): 505.
- IOCTL_55 (card lock) returns a non-zero hCard (1, 2, ...) in the
  WD_CARD_REGISTER layout; the application gives up without one
  (`docs/notes/usb2lpt-findings.md`). Nothing is locked.
- IOCTL_02/03 (port I/O for the port mode and PC speaker beeps) are
  accepted and do nothing; reads return 0. Except: asserting nReset
  (control register bit 1 from 0 to 1, the pin's falling edge, as on the
  LT48 itself) resets the LT48 (shim spec 5.7).
- The first session of a process (the first KP_OPEN) also hard-resets
  the LT48 (LT48_RESET, a hard reset and then a soft reset, about 0.6 s;
  shim spec 5.7). Later sessions of
  the same process (KP_OPEN after the last KP_CLOSE, as DataMan-48 does)
  do not, so what the application loaded into the LT48 survives.
  A program written for the shim can call `U48_SetOptions
  (U48_OPTION_NO_LT48_RESET)` before its first KP_OPEN: then not even the
  first session resets the LT48 (`tools/lt48_debug` uses it, so each run
  builds on what the last one set). If the reset is not
  confirmed, a message box says so and the session goes on.
- After each of these resets the session writes 38h to the LT48's internal
  RAM 0Ch (`set_counter_address`, `u48_session.c`; also in the LT48
  server): a work-around for a fault in the LT48's firmware that counts
  relay cycles at a leftover EEPROM address
  ([errata](../docs/notes/lt48-firmware-errata.md), no. 1).

## CheckBitsActual

Every ArrayTest reply carries one byte: the byte of the last test the
operation made, or 00h if it made none (shim spec 4.2, extension 0.26). The
core works out from the strobes produced, TestVecSize and the starting
counter whether a test was made (`tested_in_op`), so 00h is never taken for
a real byte and CheckBitsIgnore FFh needs no special case. CheckBitsActual
then matches the old driver after success, a failed test and a timeout
alike (a timeout leaves the byte of the last vector that passed, or the
value passed in if none passed in this call). Until 0.26 it was left
unchanged after a timeout.

## Not tried yet

- Programming more kinds of device. DataMan-48 has read an EEPROM, and
  programmed and verified an SST 29EE010 flash chip with random data
  (Windows 10, 2026-12-08; findings, "First device programmed through the
  shim"). Not yet: EPROMs with their programming voltages, MCUs, and
  programming under Wine.
- Windows XP: the XP build (`tools\build_xp.cmd`, output in `build\xp\`) is
  checked with `tools/check_xp.py` and passes the tests on Windows 10, but has
  not been run on XP.
