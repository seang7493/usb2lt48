# Shim DLL

`usb2lt48.dll` replaces the LT48's old WinDriver kernel driver: it turns the
kernel plug-in calls of `LT48WDR.exe` (driver interface spec) into USB2LT48
packets (shim spec, section 4) sent through the stock `USB2LPT.SYS` to the
firmware extension. 32-bit x86, like `LT48WDR.exe`.

| File | Contents |
|---|---|
| `u48_protocol.h` | Protocol constants |
| `u48_core.c/.h` | One transfer type (TT) as USB2LT48 operations, and the results back into `LtTransfer_t`. Plain C |
| `u48_session.c/.h` | Packs operations into packets, keeps up to 3 in flight, sequence numbers, the a bit, settings already sent. Plain C, behind a transport |
| `u48_usb.c/.h` | The real transport: OUT-only writes, a pool of posted 512-byte reads, AbortPipe recovery (shim spec 2). Owns the adapter and the extension: loads it, finds the adapter again after a disconnect |
| `u48_notice.c/.h` | The Retry / Ignore box shown while the adapter is disconnected |
| `u48_driver_if.c/.h` | The driver interface: `\\.\WINDRVR` and its IOCTLs; exports `U48_CreateFileA/W`, `U48_DeviceIoControl`, `U48_CloseHandle` |
| `u48_hook.c` | `U48_InstallHooks`: patches the main program's import table (shim mode) |
| `usb2lt48.def` | Exports |
| `launcher/usb2lt48_run.c` | Starts `LT48WDR.exe` suspended, injects the DLL, installs the hooks |
| `test/test_shim.c` | Layer 1/2 tests: core and session against a reference model of the old plug-in |
| `test/test_shim_hw.c` | Layer 4 test: the real LT48 through the DLL in normal-DLL mode |
| `test/test_shim_stress.c` | LT48 stress test (test plan 7.2): random rounds of Echo Many (TT 38 and TT 2D test vectors with planted failures), the version string (TT 2E, TT 35) and Echo Single, every byte checked |

## Build and run

```
tools\build_shim.cmd                 build\usb2lt48.dll, usb2lt48_run.exe, test_shim.exe, test_shim_hw.exe
build\test_shim.exe [N] [SEED]       N random sequences of transfers, compared with the reference model
build\test_shim_hw.exe               against the real LT48 (extension loaded, ZIF socket empty)
build\test_shim_stress.exe [--seconds N] [--seed S]   LT48 stress test (ZIF socket empty)
build\usb2lt48_run.exe [LT48WDR.exe] start the application with the shim (no argument: LT48WDR.exe
                                     or DatamanWDR.exe beside the launcher, else LT48WDR.exe here)
tools\build_setup.cmd                 also a windowed launcher, embedded in usb2lt48_setup.exe
```

Set `USB2LT48_LOG` to a file name to log every IOCTL and transfer type
with its results, and what the shim does with the adapter and the extension.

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
mode entered again. It must be version 0.8 or later.

Before that, on every connect and again after EXTENSION_CORRUPT, the stock
firmware in RAM is compared with its copy in the boot EEPROM
(`u48_stock_read_eeprom` / `u48_stock_compare`, shim spec section 2, step
6; about 140 ms for the EEPROM, 16 ms for the comparison). If it differs,
the shim stops and asks for the adapter to be unplugged and plugged in
again.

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

1. The handle is closed and the adapter looked for for 2 s: a bumped
   cable is usually back within that time. Then a box with only OK says
   that the link was interrupted and recovered, and that data may have
   been corrupted (verify or program again): the user must learn that
   bumping the cable causes errors.
2. Otherwise a box asks: Retry or Ignore (it says the same about the
   data). It presses Retry by itself when the
   adapter is plugged in again. Retry reconnects: drains stale replies,
   loads the extension if it was lost, and the next transfer enters the
   mode again (CHECK_EXTENSION, Driver Board detection and power). If
   Retry was pressed by itself, the OK box of step 1 follows: the user may
   never have seen the Retry box. Only clicking past a box counts as
   having read it.
3. Ignore: transfers fail at once (as a first-wait timeout) and no more
   boxes come; the adapter is looked for quietly at most once a second and
   picked up when it is plugged in again.

To the application a USB fault looks like a pulled parallel cable: the
transfer that hit it ends with the timeout code of the first wait whose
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
  CheckBitsIgnore; a read at the end gives CheckBitsActual. Continuous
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
  stuck; any request that times out on the adapter releases it, e.g.
  `build\usb2lt48_send.exe "31 F0 08 00"` (its AbortPipe finishes every
  pending read), or unplug the adapter.
- On opening the adapter the DLL throws away replies still queued in the
  FX2 from a program that ended with packets in flight, and it retries
  entering the mode once after a lost or stale reply.
- FX2 errors other than BUSY_TIMEOUT and ASSERT_FAILED (NO_DRIVER_BOARD,
  LT48_UNPOWERED, BAD_*), a lost reply, or a reply that does not match are
  returned to the application as a timeout at the wait where the transfer
  stopped. After all of them except LT48_UNPOWERED the session re-enters
  the mode before the next transfer.
- Plug-in version (TT 2F): 158, "USB2LT48 shim V0.1 for USB2LT48" (the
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

## Known difference from the old driver

After a **timeout** in TT 2D/3F, CheckBitsActual is left unchanged. The old
driver's holds the read of the last vector that passed; the FX2 does not
return reads that pass. After success and after a failed test it is exact.

## Not done yet

- Windows XP build: made (`tools\build_xp.cmd`, output in `build\xp\`) and
  checked with `tools/check_xp.py`; it passes the tests on Windows 10, but
  has not been run on XP.
- Loading the extension from the DLL itself when it is missing.
- Tested with `LT48WDR.exe` itself. DataMan-48 runs through the shim: it
  finds the programmer and shows the LT48 firmware ID. Not yet tried:
  reading or programming a device.
