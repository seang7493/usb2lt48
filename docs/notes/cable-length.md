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

## Lengths tried (measured)

Standard printer cables between the Driver Board and the LT48, ZIF
socket empty; 2.1 m and 3 m were made by joining cables. Every length
up to 3 m worked, including 0.3 m and 1.2 m; only 10 m failed. Details
in the findings: the passes under "0.3 m and 1.2 m cables" (which also
covers 2.1 m and 3 m), the failure under "10 m cable: does not work".

| Cable | Build | Timing sweep | Stress test | Result |
|---|---|---|---|---|
| none (board on the LT48) | v0.7 | every delay passes at its shortest | 4 h, 1.1 billion strobes, clean | pass |
| 0.3 m | v0.13 | not proven (see below) | 600 s, 47.5 million strobes, clean | pass |
| 1.2 m | v0.13 | not proven (see below) | 600 s, 48.3 million strobes, clean | pass |
| 1.8 m | v0.14 | every delay at its shortest together: 300,000 strobes, clean (v0.21, 2026-12-01) | 12 h, 3.45 billion strobes, clean | pass |
| 2.1 m (1.8 + 0.3) | v0.13 | not proven (see below) | 600 s, 47.2 million strobes, clean | pass |
| 3 m (1.8 + 1.2) | v0.14 | not proven (see below) | 600 s, 48.2 million strobes, clean | pass |
| 10 m | v0.14 shipped | send window fails at once | 60 s: 1,674 failures in 29,850 rounds, from the first round | **fail** |

At 10 m the shipped build fails at once. The runs of 2026-11-28 meant
to try generous delays (every delay 120 cycles, about 15x the shipped
values; 2 of 40 sessions failed their first version read) ran the
shipped build as well (correction below), so whether longer delays help
is not known. Cause not pinned down (candidates: crosstalk in the long
cable).

**Correction (2026-12-01).** From 2026-11-27 12:06 the shim DLL put its
own bundled extension back whenever a different one was loaded, and
`tools/timing_sweep.py` loaded each variant with the loader only: every
sweep step from then on ran the shipped build. So the timing-sweep column
for 0.3, 1.2, 2.1 and 3 m, and the 1.8 m sweep of 2026-11-27, proved only
the shipped delays; whether every delay passes at its shortest there is
not known. The stress tests ran the shipped build anyway and stand, as
do the sweeps of 2026-11-26 (none and 10 m). The sweep now hands the
variant to the DLL (`USB2LT48_EXTENSION`); at 1.8 m every delay at its
shortest together passed again (findings, "Timing characterisation at
1.8 m"). The other lengths are to be repeated.

So the length where it stops working lies **between 3 m and 10 m**; it
was not narrowed down further. With the shipped delays every length up
to 3 m passed its stress test.

## What IEEE 1284 says

IEEE Std 1284-2000 (the owner's copy; not in the repository) puts the
2 m in its Level 1 electrical interface, the one for 5 V TTL drivers
that matches the ports and devices already installed, which is what the
FX2 port and the LT48 are:

- **8.3.2, Level 1 device:** a Level 1 device must have enough voltage
  and timing margin to work with at least 2 m of IEEE 1284 compliant
  cable, against a device that only just meets the Level 1 minimums.
- **8.3.2.2 h), receiver requirements:** the longest rise or fall time
  is the one to expect from a 2 m cable, 120 ns between 0.8 V and
  2.0 V. Item g) allows at most 50 pF of uncompensated circuit and
  stray capacitance at a receiver.
- **8.3.1, compliant cable:** 18 twisted pairs, double-shielded, at
  most 107 pF/m per pair, 58 ns end-to-end delay; such cables are
  labelled "IEEE Std 1284-2000 compliant".
- **8.3.3, Level 2 device:** longer cables are the business of Level 2,
  whose drivers are matched to the cable's impedance (reflected-wave
  switching). Neither the FX2 port nor the LT48 is Level 2.
- **Annex C, C.4.3.3, footnote 10:** the original PC parallel adapter's
  control-line drivers sank only 7 mA at 0.8 V, short of Centronics;
  the footnote holds that oversight largely responsible for the 2 m
  restriction often associated with the PC parallel port.

So the 2 m decided above is the standard's own Level 1 figure. Our
measured rising edges (about 1.05 us at 1.8 m, from open-drain drivers
against pull-ups, findings) are far slower than its 120 ns, so the
cables that passed here passed on the FX2's delays, not on 1284
margins; the standard says nothing about lengths beyond 2 m at Level 1.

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
   cable passed every delay at its shortest together (300,000 strobes,
   2026-12-01; the earlier sweep did not run its variants, see the
   correction above) and a 12 h stress test with the shipped build
   (findings, "1.8 m cable").
   The hardware description says so (section 5.2).
3. 10 m: not supported, and does not work: it fails with the shipped
   build at once (above); longer delays not yet tried for real.
4. Extension v0.10: the head start for rising data bits (owner: yes).
   Done; clean on every cable up to 3 m (above).
