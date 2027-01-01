# lt48_debug - LT48 hardware debugging tool

> **Warning: this tool is experimental and for professional use only.
> Improper use could cause hardware damage to the LT48.** It prints this
> warning every time it starts.

Sets the LT48's programming-voltage DACs, the pull-up DAC, the over-current
limit, the supply routing (relays and virtual relays), the VHH shift
registers and memory directly. It is meant for troubleshooting the hardware
and for calibrating the programming voltage supplies: set a rail, route it
to a socket pin, measure, adjust.

It talks to the LT48 through the shim DLL (`usb2lt48.dll`, normal-DLL mode)
with the commands of the LabTool-48 parallel interface spec, section 8,
nothing else.

**Keep the ZIF socket empty** unless you know what the settings do to the
device in it.

## Build and run

```
tools\build_shim.cmd                   builds build\lt48_debug.exe with the DLL
build\lt48_debug.exe "dac vccp 5.00V" "connect vccp 40"
build\lt48_debug.exe                   interactive: lt48> prompt, "help", "quit"
build\lt48_debug.exe --reset ...       hard-reset the LT48 when connecting
```

`usb2lt48.dll` must be next to the exe. With commands on the command line
(one quoted argument each), they run in order and the tool exits; it stops
at the first error (exit code 1). Without commands it prompts.

**Nothing is undone on exit**, and the LT48 is not reset when the tool
connects (`U48_SetOptions(U48_OPTION_NO_LT48_RESET)`, shim spec 5.2): what
one run sets stays for the next run. `safe` (LABTOOL_OP_49) or `reset`
returns it to the safe state. Leaving the tool powers the Driver Board down;
the LT48 keeps its own state.

## Commands

Until 2026-12-04 `dac` had `vhh1a` and `vhh1b` the other way round, and
`connect` took only the pins the supply does not reach (the spec had the DAC
numbers and the pin lists swapped).

| Command | Does |
|---|---|
| `dac vccp\|vhh1a\|vhh1b\|vhh2 V` | rail DAC (OP_10): a code 0..255, or volts with a V suffix (`5.00V`); VCCP 50 mV, VHH 100 mV per code |
| `pullup V` | pull-up DAC (OP_0F): the level only, 0..15, or volts (333 mV per code) |
| `pullen 0\|15` | pull-up enable (OP_11): on or off only; independent of `pullup` |
| `ilimit CODE 0\|1` | over-current DAC 0..15, and a flag that sets or clears bit 24 of the VHH1B shift register (OP_56); what the flag does is not known |
| `connect SUPPLY PIN` | routes vccp, gnd, vgnd, vhh1a, vhh1b or vhh2 to a socket pin |
| `disconnect SUPPLY\|all PIN` | takes one, or every, supply off a pin |
| `shift vhh1a\|vhh1b B B B B` | writes a VHH shift register directly (OP_44, OP_45). **The first byte switches relays: keep it 0** |
| `peek ADDR [N]` / `poke ADDR B ...` | external memory (OP_43/3A, OP_42/39): the DAC and relay registers of spec 9.4 |
| `iram ADDR [N]` | internal RAM (OP_52); 28h..2Fh are listed as the last values written to the VHH shift registers, they follow `connect` but not `shift`; `ilimit`'s flag is bit 0 of 2Ch |
| `eeprom top\|bottom ADDR [N]` | reads N 16-bit words of a board EEPROM (OP_3E), two bytes each in the order they come |
| `sense` | gentle sense of the socket pins (OP_47, 12 bytes) |
| `leds [orange] [red] [green] \| off` | LEDs (OP_40) |
| `version` | the firmware version string (OP_51) |
| `safe` | back to the safe state (OP_49) |
| `reset` | hard reset through nReset |
| `raw OP [B ...] [read N]` | any command: the opcode, the bytes after it, and how many bytes it returns |
| `delay MS`, `pause` | wait; wait for Enter (to take a reading) |

Numbers are decimal or 0x hex; socket pins 1..48.

**Break before make.** Only one VCC, VHH or GND may be on a pin (spec,
section 8). `connect` first disconnects every other supply that can reach
the pin, waits 50 ms, and only then connects. It refuses a pin the supply
cannot reach:

| Supply | Command | Reaches pins |
|---|---|---|
| vccp | OP_1C (relay VCC) | 25, 34, 36, 38, 40, 44, 46 |
| gnd | OP_1D (relay GND) | 15, 24, 34 |
| vgnd | OP_1E (virtual GND) | all |
| vhh1a | OP_20 | even pins |
| vhh1b | OP_21 | odd pins |
| vhh2 | OP_22 | all |

`shift`, `poke` and `raw` write the hardware directly and bypass this.

**Ground relay disconnects count in the EEPROM.** A fault in the LT48's
firmware makes OP_1D add one to the EEPROM word whose address is in internal
RAM 0Ch when it disconnects
([errata](../../docs/notes/lt48-firmware-errata.md), no. 1). So before every
OP_1D disconnect (`disconnect gnd`, `disconnect all`, and the break before
make of `connect`) the tool writes 38h there with OP_53: the count then goes
to words 38h and 39h of the bottom board, which no relay uses. Not for
`raw 0x1D ...`. Tried on the LT48 (2027-01-01): only word 38h
went up. To switch everything off at the end, `safe` (OP_49) is better: it
turns off all relays and counts nothing.

## How commands are sent

The opcode goes as TT 1D (command mode), the bytes after it as TT 2C, and
the bytes a command returns are read by strobing the padding byte D0h: the
first with TT 26 (it comes back on the strobe after the last byte sent),
the others with TT 2E. A transfer that times out leaves the LT48 possibly
out of step; `reset` brings it back.

## TENTATIVE

Measured: P1's Pin_State 1 = connect, 0 = disconnect, and Vn 0 = VCCP
(findings, "The LT48 debugging tool"). Still to be confirmed:

- What `ilimit`'s flag does; presumably it controls the over-current
  detection.

## Tried

On the LT48, ZIF socket empty (2026-11-29): `version`, `leds`, `iram`,
`peek`, `sense`; VCCP at 5.00 V connected to pin 40 and disconnected; VHH2
at 5.0 V connected to pin 2 and disconnected (break before make sent the
other supplies' disconnects first); the LT48 stayed in step (`version`
afterwards). A second run starts without a reset (about 0.4 s).

With the scope on pin 40: `connect vccp 40` and `dac vccp` 2.00, 5.00,
8.00, 10.00 V gave 2.02, 5.05, 8.09, 10.11 V; 12.00 V gave only 10.60 V
(the rail is limited there); `disconnect vccp 40` took it off. These are
scope readings (no accurate meter is available): good to a few percent,
0.08 V per ADC count at 2 V/div.

VHH2 on pin 40: about 2.2 V below the DAC's nominal value from 10 to 20 V
(7.9 V at 10 V, 17.7 V at 20 V), 21.3 V at 25 V (limited). VHH1A and VHH1B
did not reach a pin then, because the tool sent each to the wrong pins.
VHH1A on pin 42 works (findings, "VHH1A reaches a socket pin"); switching it
off gives a short pulse above 22 V. The figures are from the scope: good to a few percent, 0.2 V per ADC
count at 5 V/div (findings, "The LT48 debugging tool").

At the regulator test points inside the LT48 (2026-12-02, nothing routed):
all four DACs swept 0..255, monotonic, 50.6 / 101.5 / 101.7 / 100.0 mV per
code for Vn 0..3 (within the scope's ~1 %), floor 1.1..1.35 V at low
codes, VCCP limited at 10.67 V, the VHH rails up to 25.6..26.0 V at code
255; no rail moved another (findings, "The four rail DACs at the
regulator test points"). So the VHH2 drop and limit on the pin are in the
routing.
