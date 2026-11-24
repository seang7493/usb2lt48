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

Code and XDATA share the FX2's RAM, so A3h writes can load code at runtime.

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
