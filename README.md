# USB2LT48

Run the **LabTool-48 (LT48)** IC programmer from its original Windows
software (`LT48WDR.exe`) on modern 64-bit Windows, without the original
kernel-mode parallel-port driver, using a **USB2LPT** adapter
(Cypress FX2LP, CY7C68013A) and a custom open-collector driver board.

> Status: early bring-up. Private until ready; planned for release into the
> public domain.

## How it works

```
LT48WDR.exe ──(driver calls)──▶ shim DLL ──IOCTL──▶ USB2LPT.SYS ──USB──▶ FX2 firmware
  (no source)                    (intercepts,         (stock driver)       (stock USB2LPT +
                                  batches)                                  LT48 extension) ──▶ driver board ──▶ LT48
```

- **Shim DLL** (`shim/`): injected into `LT48WDR.exe`. It catches the calls
  meant for the old LT48 driver and turns them into USB2LPT microcode packets,
  sent with `IOCTL_VLPT_OutIn`.
- **Firmware extension** (`firmware/`): an 8051 module (ASEM-51) that the
  shim uploads into the free user area (0039h–0FFFh) of the stock USB2LPT
  firmware with `IOCTL_VLPT_XramWrite`, then hooks into the opcode ≥ 21h
  entry at 002Fh. Handshake loops that depend on what the LT48 answers run on
  the FX2 rather than costing a USB round trip each. Nothing is flashed:
  unplug the adapter and it's back to stock.
- **Tools** (`tools/`): bring-up and test utilities.

## Repository layout

| Path | Contents |
|---|---|
| `docs/specs/` | Project specifications (interfaces, protocol, hardware) |
| `docs/notes/` | Findings from reading the USB2LPT sources, measurements |
| `firmware/` | FX2 extension module (8051 assembly, ASEM-51) |
| `shim/` | Shim DLL for `LT48WDR.exe` |
| `tools/usb2lpt_probe/` | Step 1 probe: driver check, XRAM fingerprint, registers, timing |
| `third_party/` | Local copies of third-party sources, **not committed** (see below) |

## Third-party material

The USB2LPT firmware, driver and their include files are by
haftmann#software and are not part of this repository. Keep local copies in
`third_party/` (ignored by git) and refer to them by name and version. The
proprietary LabTool-48 software and its original driver are likewise never
committed.

## License

To be decided before the repository goes public (intended: public domain
dedication, e.g. CC0-1.0 or the Unlicense). Third-party material keeps its
own terms.
