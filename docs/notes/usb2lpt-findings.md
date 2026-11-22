# USB2LPT: findings from the sources

Read from `USB2LPT2.A51` (firmware, 2011-09-22) and `Usb2lpt.c` / `Usb2lpt.h`
(driver, 2004–2015). Not yet confirmed on hardware unless noted.

## Driver interface (user mode)

| IOCTL | Code | Input buffer | Output buffer |
|---|---|---|---|
| `IOCTL_VLPT_UserCfg` | 0x00222008 | config to set (leave empty to only read!) | `TUserCfg` (6 bytes) |
| `IOCTL_VLPT_OutIn` | 0x00222010 | bulk OUT bytes (microcode) | bulk IN bytes (replies) |
| `IOCTL_VLPT_GetLastError` | 0x0022205C | – | `DWORD` last USBD status |
| `IOCTL_VLPT_XramRead` | 0x0022228E | `WORD` address | data (vendor request A3h, IN) |
| `IOCTL_VLPT_XramWrite` | 0x0022228D | `WORD` address | data (vendor request A3h, OUT) |
| `IOCTL_VLPT_EepromRead/Write` | 0x0022228A / 0x00222289 | `WORD` address (+ `WORD` wIndex) | data (A2h) |

- Device: `\\.\LPTn` (symlink `\DosDevices\LPTn` → `\Device\ParallelN-1`).
- `OutIn` passes the bytes through untouched, so extension opcodes reach the
  firmware. It flushes the driver's write cache first.
- Port trapping (debug registers / `READ_PORT_UCHAR` hook) is x86-only and
  fragile; not used by this project.

## Rules for calling OutIn

1. **One call = at most one bulk packet** (64 bytes full speed, 512 high
   speed). The firmware answers each OUT packet with its own IN packet. The
   driver accepts short IN transfers, so a reply from a second packet is
   left over and returned by the *next* call, putting all later replies out
   of step. Also, METHOD_BUFFERED shares one kernel buffer, and OUT and IN
   are started at the same time.
2. **Ask for exactly as many IN bytes as the packet produces.** IN length
   > 0 with no reply means the IN read never completes.
3. **Don't split an extension opcode and its arguments across packets.**

## Firmware microcode (EP2 OUT → EP6 IN)

| Byte 1 | Byte 2 | Effect | Reply |
|---|---|---|---|
| 00–07 | value | OUT base+0…+7 (+5…+7 same as +4, EPP data) | – |
| 08–0F | value | OUT +400h…+407h (0C–0E direction "backdoors", **0F feature register**) | – |
| 10–1F | – | IN from the same registers | 1 byte |
| 20 | n | busy-wait (routine: n+1 µs; table comment: n×4 µs; **to measure**) | – |
| ≥ 21 | ? | user hook `usr2f` at 002Fh (stock: discard rest of packet) | ? |

Built-in commands run in roughly 1–3 µs each on the FX2; there is no
conditional or polling command.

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
