# Parallel cable length: decision note

Status: decided (owner, 2026-11-27): at most 2 m of parallel cable,
in the hardware description, section 5.2.

## The question

How long may the parallel cable between the Driver Board and the LT48
be, and should the firmware's delays cover long cables?

## What a long cable does (measured)

From the scope captures of 2026-11-27 (`usb2lpt-findings.md`, test plan
7.3), at 0 m and with a 10 m cable:

| Signal | 0 m | 10 m | What it costs |
|---|---|---|---|
| nStrobe rising (pull-up only) | 3.0 V after 0.2 us | 3.0 V after 1.6 us | Busy comes back later: the first Busy sample must wait about 4 cycles longer (`SEND_EXTRA_CYCLES`). Free at 10 m, where the LT48 is still busy then anyway |
| Busy back at the board | 0.25 us after the release | 2.0 us | (the same) |
| A data line rising (pull-up only) | 3.5 V after 0.19 us | 3.5 V after 2.5 us | Since v0.9 it starts at the strobe; without a head start strobe low would have to grow by about 1 us for 10 m, on every strobe |
| A data line falling (driven) | fast | fast, ringing about 130 ns | Pulls pulled-up neighbours down by up to 2.4 V at 10 m. Solved for nStrobe by v0.9 (bytes go out while nStrobe is held low) |
| BackMux, BackData | 25 ns mux delay | about 70 ns more, ringing | Negligible: the read delays are far longer |
| nReset | - | same crosstalk risk | The LT48 debounces it (T_rstmin 5.3 us) |
| Ground | - | return current through the cable's grounds | Not measured; cable dependent |

The cheap fix for rising data lines: release the bits that go high
right after Busy has latched the old byte, so they rise during the whole
LT48 cycle, and drive only the falling bits while nStrobe is held low
(only falling edges couple strongly). Extension v0.10.

## For long cables

- Flexibility in placing the PC and the programmer.
- Designing for 2..3 m leaves margin on short cables as well: cheap
  cables, other LT48 units, temperature.
- Most of the means exist: `SEND_EXTRA_CYCLES`, v0.9, the head start.

## Against

- Each supported length needs the timing sweep, the scope checks and a
  stress test, with real cables and ideally more than one LT48.
- Fixed delays sized for the longest cable slow every user down; delays
  set at run time need a new configuration value in the protocol spec
  and the shim must learn the length (a setting, or the FX2 timing the
  release to Busy high itself).
- What cannot be measured in one setup: unshielded or non-twisted
  cables, interference, ground offsets between the two ends.
- Little need: the Driver Board plugs straight into the LT48 and the
  adapter straight into the board. Distance is better bridged by the
  USB cable (5 m, more with hubs or active extensions), which is digital
  and does not care.

## Proposal

1. Design point: Driver Board on the LT48, no parallel cable; distance
   through USB. Shipped delays tuned for that, with margin.
2. Supported: up to about 2 m of standard printer cable. The 1.8 m
   cable passed the timing sweep with every delay at its shortest, a
   1.2 million-strobe soak with all of them shortest together, and a
   60 s stress test with the shipped build (findings, "1.8 m cable").
   The hardware description says so (section 5.2).
3. 10 m: not supported. Possible with a build with `SET_SEND_EXTRA`
   (findings); not promised.
4. Extension v0.10: the head start for rising data bits (owner: yes).
   Done; clean at 0 m, not yet measured on a cable.
