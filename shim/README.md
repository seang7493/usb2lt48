# Shim DLL

Not written yet. It will be injected into `LT48WDR.exe` (very likely 32-bit)
and replace the calls to the original LT48 kernel driver
(`CreateFile` / `DeviceIoControl` as described in the LT48 Device Driver
Interface Spec) with USB2LPT microcode sent via `IOCTL_VLPT_OutIn` on
`\\.\LPTn`.

Rules for talking to USB2LPT.SYS: see `docs/notes/usb2lpt-findings.md`.
