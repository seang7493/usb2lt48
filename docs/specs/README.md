# Specifications

| Document | Version | Describes |
|---|---|---|
| [LabTool-48 to PC Device Driver Interface Specification](LabTool-48%20to%20PC%20Device%20Driver%20Interface%20Specification.md) | V1.0 | How `LT48WDR.exe` talks to the original WinDriver kernel driver: IOCTLs, structures, transfer types |
| [LabTool-48 to PC Parallel Interface Specification](LabTool-48%20to%20PC%20Parallel%20Interface%20Specification%20V1.0.md) | V1.2 | The LT48's parallel port: pins, handshake, timing, opcodes |
| [LabTool-48XP to PC Parallel Interface Specification](LabTool-48XP%20to%20PC%20Parallel%20Interface%20Specification%20(draft).md) | draft 0.1 | The 48XP's parallel port: pins, EPP-style transfers, reset; each statement marked with its source, no timing yet |
| [USB2LPT Release 1.7 Hardware Description](USB2LPT%20Release%201.7%20Hardware%20Description.md) | V1.1 | The USB2LPT adapter's pins and how they are used, and the driver board |
| [USB2LT48 Shim DLL to USB Protocol Specification](USB2LT48%20Shim%20DLL%20to%20USB%20Protocol%20Specification%20V1.0.md) | V1.1 | Finding the adapter, the USB2LT48 protocol between the shim DLL and the FX2 extension, and the shim DLL's architecture |
| [LT48 Server RPC Protocol Specification](LT48%20Server%20RPC%20Protocol%20Specification%20(draft).md) | draft 0.5 | The MessagePack-RPC protocol between clients (the shim, other programs) and the LT48 server next to the adapter: transfers, claim, mode, notifications |

Known faults in the LT48's own firmware are collected in
[`../notes/lt48-firmware-errata.md`](../notes/lt48-firmware-errata.md).

Reviews of these documents are in `../notes/spec-review.md` (round 1) and
`../notes/spec-review-2.md` (round 2).

Prefer Markdown (diffs well in git). Add the original Word/PDF next to it if
you have one.
