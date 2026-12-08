# Choosing the adapter through the application's port setting: proposal

Status: proposal (2026-12-08), not decided; nothing built. Needs the log
run under "Open questions" first.

## The idea

With several adapters (several LT48s, each on its own adapter), the user should be able to pick one from
the application's own port dialog: LPT1 is one adapter, LPT2 another.
Today every port the application asks for reaches the same adapter: the
one the process claimed first (shim spec section 2; remembered per
program in `HKCU\Software\USB2LT48\Adapters`).

## What the application tells the driver

From the driver interface spec:

- Section 3.3, IOCTL_55 (card lock): an ITEM_IO range at the port's
  base address, 3 addresses (378h..37Ah for LPT1).
- Section 3.4, IOCTL_1A (KP_OPEN): the plug-in name `LTKP1`, `LTKP2` or
  `LTKP3`, one per port, and `LTPortSpec_t.PortIoBaseAddress` (378h,
  3BCh or 278h in the spec) in the open data.
- Section 4.1.1, TT 0E/2A: the base address again.

The shim chooses its adapter at KP_OPEN (`u48_driver_if.c`), when the
plug-in name and the base address are known, and it already logs both
(`KP_OPEN LTKPn`, `open data: base ...`).

## What the application lets the user choose

From `LptNum.dat` (findings, "The application's port setting,
`LptNum.dat`", LabTool-48 4.67): five radio buttons, "Auto select",
LPT1, LPT2, LPT3 and "IO port", and a base address edit box that most
likely counts only with "IO port". The file keeps the last port button
and the edit box's address even while "Auto select" is chosen.

## Proposed rules

1. **No map, no change.** Without a map every port reaches the
   process's adapter, as today. The map is something a user with more
   than one adapter sets up.
2. **The LPT buttons map by number**, taken from the plug-in name
   (`LTKP1` = LPT1). The base address is not used for them: with LPT3
   chosen the edit box may still hold 378h.
3. **"IO port" maps by the address typed**, if the application sends it
   as the base address (open question 1). It would also reach a fourth
   or fifth adapter.
4. **A port the map does not name behaves like an empty parallel port**:
   no programmer answers there. Under "Auto select" the application then
   tries its next port and finds the mapped one (open question 2), so
   auto select keeps working with a map.
5. **A mapped adapter in use by another program** gets the usual Abort /
   Retry / Ignore box, as today.
6. **The process may change adapter.** Today a process stays with its
   adapter until it ends; with a map, a KP_OPEN for another port moves
   it to that port's adapter (the old one released first). Auto select
   needs this.

## Where the map lives

- **Windows, local adapters.** USB2LPT.SYS already gives each adapter
  an LPT name (Device Manager shows "h#s USB to LPT converter (LPT3)").
  Using that name needs no map of our own: LPT3 in the application is
  the adapter Windows calls LPT3. Where the shim reads the name from is
  T.B.D. (a `PortName` value under the device's parameters, as serial
  ports have, is a guess to check; taking it out of the friendly name
  would be fragile). An explicit map (registry, by device instance ID)
  would override it.
- **Linux, the LT48 server.** No LPT names, so a small file, for example
  `~/.config/lt48d/ports`, maps LPT1..LPT3 and IO addresses to adapter
  places (`usb-1-1`) or serial numbers. Then the process title shows the
  port too ("lt48d: LPT1 usb-1-1 for ...").
- **The protocol.** The LT48 server would resolve the port, so `claim`
  needs a way to ask for "LPT2" instead of an instance ID, for example a
  `port` key in its options. That is a change to the LT48 Server RPC
  Protocol: owner's decision. Without it the shim could resolve the map
  itself from `list_adapters`, but under Wine it cannot easily read a
  Linux-side file.

## Open questions (a run with `USB2LT48_LOG`)

1. What the application sends for each button: the plug-in name and the
   base address for LPT1..LPT3 and "IO port" (and for "IO port" with an
   address other than the three standard ones), and with LPT3 chosen
   whether the base is 3BCh or the edit box's 378h.
2. Under "Auto select": which ports it tries, in what order, how it
   decides a port has no programmer (a failed KP_OPEN, a hKernelPlugIn
   of 0, or a timeout on its first command), and whether it remembers
   the port it found.
3. Whether the application opens more than one port in one run apart
   from auto select (it would then move between adapters under rule 6).
4. Windows: where USB2LPT.SYS keeps its LPT name, and whether two
   adapters get different names.
