# USB2LPT Release 1.7 Hardware Description, Specification 1.1
USB2LT48 project - Sean Gallagher 2026

## 1. Introduction

The **LabTool-48** (LT48) is a production grade chip programmer produced by *Advanced Equipment Corporation (AEC) Taiwan*. It has been sold under various brands and model numbers.
The LT48 interfaces to and is controlled by a personal computer running (obsolete versions of) the Microsoft Windows operating system.

The USB2LPT project is an open-source USB adapter exposing a parallel port interface for PC's running windows. Unlike most such adapters, the USB2LPT adapter contains a general purpose microcontroller that can be reprogrammed to run non-standard protocols. 

The USB2LT48 project uses the USB2LPT hardware adapter as it's interface. This file is a textual description of the adapter and a specifically developed Open Collector driver board to make the electrical connection with the LabTool-48.

## 2. References.

[1] "The LabTool-48 to PC Parallel Interface Specification 1.0" describes the parallel interface on the **Labtool-48**.\
[2] "USB2LPT Release 1.7 schematic" [https://heha.fwh.is/usb/USB2LPT/ul-17.gif](https://heha.fwh.is/usb/USB2LPT/ul-17.gif) 

Details of the USB2LPT project can be found here :

[ USB2LPT API Documentation ](https://heha.fwh.is/usb/USB2LPT/api.en.htm)\
[ USB2LPT home page ](https://heha.fwh.is/usb/USB2LPT/index.en.htm?i=1)\
[ USB2LPT software and source ](https://heha.fwh.is/usb/USB2LPT/usb2lpt.zip) Firmware source is in file "USB2LPT2.A51" \
[ USB2LPT 1.7 Schematic ](https://heha.fwh.is/usb/USB2LPT/ul-17.gif) \
or here ...\
[ USB2LPT API Documentation mirror on github ](https://mike-shevchenko.github.io/usb2lpt/api.en.htm)\
[ USB2LPT homepage mirror github ](https://mike-shevchenko.github.io/usb2lpt/index.en.htm)\
[ USB2LPT 1.7 Schematic mirror on github](https://mike-shevchenko.github.io/usb2lpt/ul-17.gif)\
[ USB2LPT 1.7 Firmware mirror on github](https://mike-shevchenko.github.io/usb2lpt/usb2lpt/src/firmware/USB2LPT2.IIC)

## 3. Summary

 - The Adapter is USB powered.
 - It is based on the Cypress EZY-USB CY7C68013A-56LFXC Microcontroller
 - PORT A - PA[7:4] - handles miscellaneous GPIOs.
 - PORT A - PA[3:0] - handles "CONTROL_PORT" signals.
 - PORT B - PB[7:0] - handles "DATA_PORT" signals.
 - PORT D - PD[7:3] - handles "STATUS_PORT" signals. 
 - PORT D - PD[2:0] - are exposed on the DB25 connector and, in USB2LT48 project are used to manage the separate driver board.
 - GPIF INPUTS are connected to select "STATUS_PORT" signals, but are unused
 - GPIF OUTPUTS are connected to select "CONTROL_PORT" signals, but are unused
 - Other ports are not exposed on package pins of the MCU in the 56 pin package variant.

 ## 4. Pin and Port Allocations

Pin numbers are given for the QFN-56 package in the **"QFN"** column.\
Pin numbers are given for the SSOP-56 package in the **"SSOP**" column.\
**"Name"** column is the MCU Pin name given by Cypress and will generally agree with MCS-51 family documentation from Intel.\
The **"DB25"** column is the parallel port pin that the MCU port connects to. Numbers in brackets indicate real connections to the parallel port but the MCU function is disabled on that pin.\
The **"OC"** column indicates if the parallel port pin has an Open Collector driver on the Driver Board. These drivers are transparent to the software but MCU pin PD1 must be high for the driver to be enabled.\
The **"Allocated function"** column has the signal label from [1].

| SSOP |  QFN | Name | DB25 | OC |Allocated function
|-----:|-----:|:-----|-----:|:--:|:------------------
|  40  |  33  | PA0  |   1  |  Y | nStrobe (Net not 5V tolerant - See footnote (3))
|  41  |  34  | PA1  |  14  |  Y | nReset (Net not 5V tolerant - See footnote (3))
|  42  |  35  | PA2  |  16  |  Y | nCommand (Net not 5V tolerant - See footnote (4)) 
|  43  |  36  | PA3  |  17  |  Y | nSelectIn (Net not 5V tolerant - See footnote (3))
|  44  |  37  | PA4  |   -  |  - | [LED-Green. ON when PA4 outputs LOW. OFF when PA4 set as input. See footnotes (1),(2) ]
|  45  |  38  | PA5  |   -  |  - | [LED-Blue.  ON when PA5 outputs LOW. OFF when PA5 set as input. See footnotes (1),(2) ]
|  46  |  39  | PA6  |   -  |  - | [Hardware Version Detection, link to PA7 on boards newer than "rev2" ]
|  47  |  40  | PA7  |   -  |  - | [Pullup Voltage Control. See footnote (5) ]
|  25  |  18  | PB0  |   2  |  Y | Data 1
|  26  |  19  | PB1  |   3  |  Y | Data 2
|  27  |  20  | PB2  |   4  |  Y | Data 3
|  28  |  21  | PB3  |   5  |  Y | Data 4
|  29  |  22  | PB4  |   6  |  Y | Data 5
|  30  |  23  | PB5  |   7  |  Y | Data 6
|  31  |  24  | PB6  |   8  |  Y | Data 7
|  32  |  25  | PB7  |   9  |  Y | Data 8
|  52  |  45  | PD0  |  21  |  - | [Driver Board Detect, 100K Resistor to nStrobe on Driver Board] 
|  53  |  46  | PD1  |  22  |  - | [Driver Board Power]
|  54  |  47  | PD2  |  23  |  - | [Driver Board LT48 power detect. Resitive divider from nStrobe on LT48 side of driver board]
|  55  |  48  | PD3  |  15  |  N | BackData 1
|  56  |  49  | PD4  |  13  |  N | BackData 2
|   1  |  50  | PD5  |  12  |  N | BackData 3
|   2  |  51  | PD6  |  10  |  N | BackData 4
|   3  |  52  | PD7  |  11  |  N | Busy
|   8  |   1  | RDY0 | (11) |  - | [GPIF - unused (Busy)]
|   9  |   2  | RDY1 | (10) |  - | [GPIF - unused (BackData 4)]
|  36  |  29  | CTL0 | ( 1) |  - | [GPIF - not used in USB2LT48_MODE (nStrobe), Not 5V tolerant - See footnote (3) ]
|  37  |  30  | CTL1 | (14) |  - | [GPIF - not used in USB2LT48_MODE (nReset), Not 5V tolerant - See footnote (3) ]
|  38  |  31  | CTL2 | (17) |  - | [GPIF - not used in USB2LT48_MODE (nSelectIn), Not 5V tolerant - See footnote (3) ]
|  20  |  13  |IFCLK | (16) |  - | [GPIF - unused (nCommand),  (Net not 5V tolerant - See footnote (4)) ]
|   5  |  54  |CLKOUT| (16) |  - | [GPIF - unused (nCommand),  (Not 5V tolerant - See footnote (4)) ]
|  22  |  15  | SCL  |   -  |  - | [SCL I2C EEPROM clock]
|  23  |  16  | SDA  |   -  |  - | [SDA I2C EEPROM data]
|  11  |  4   |XTALOUT|  -  |  - | [24 MHz Crystal, 22pF loading capacitor]
|  12  |  5   |XTALIN|   -  |  - | [24 MHz Crystal, 22pF loading capacitor]
|  15  |  8   |DPLUS |   -  |  - | [USB Data Plus to the PC]
|  16  |  9   |DMINUS|   -  |  - | [USB Data Minus to the PC]

(1) WARNING - Never output LEDs high. The LEDs are supplied from 5V. If a logic high (3.3 volts from the MCU) is used to turn an LED off, there is still 1.7V across the LED. This extremely close to a typical red / orange / green LED conduction threshold. Under these conditions some LEDs may glow when "off". _Inputs_ on the FX2's ports are 5 volt tolerant (port pins are type I/O/Z in the CY7C68013A datasheet; "DC input voltage to any input pin": 5.25V), unless their net also carries an output-only pin: the GPIF CTL pins and CLKOUT are not 5 volt tolerant, and neither are the nets of PA0..PA3 (footnotes (3) and (4)). PA4 and PA5 are on no such net. If the PA4/PA5 port is set as an input to turn the LED off, any leakage current through the LED will pull the FX2 pin to 5V, reducing the LED voltage to below conduction threshold and the LED will reliably turn off.

**CAUTION** An FX2 pin driving high connects it to the FX2's 3.3V supply. Any current flowing into the pin from a higher voltage, such as the LED's 5V supply, then flows into the 3.3V rail. The rail's regulator can only supply current, not sink it, so the injected current lifts the 3.3V rail. The FX2's operating range for VCC is 3.0V to 3.6V (CY7C68013A datasheet, "Operating Range"). This is not the absolute maximum rating, but the rail must not leave it. If the rail rises too far it can damage the FX2. A pin set as an input does not do this: it is 5 volt tolerant and conducts no current into the rail. The same effect from the LT48's pull-up resistors is the reason for the Driver Board (section 5).

(2) The LED colours stated above are as specified on the USB2LPT schematic [2]. All USB2LPT boards on the market today are clones of the original and actual LED colours seem random. 

(3) **DECIDED:** in USB2LT48_MODE, nStrobe, nReset and nSelectIn (BackMux) are driven from **PA0, PA1 and PA3**, not from the GPIF CTL0..2 outputs used by the stock USB2LPT firmware. CTLx and PAx are wired to the same DB25 pins, so they must never drive at the same time: the ChangeOperatingMode command (Shim DLL to USB Protocol Specification, section 4.4.1) disables CTL0..2 before enabling PA0/1/3 as outputs, and puts everything back the way the factory firmware expects when leaving USB2LT48_MODE. CTL0..CTL2 are output-only pins (type O/Z in the CY7C68013A datasheet). Tri-stated they are **not** 5 volt tolerant: "DC voltage applied to outputs in high Z state" is at most VCC + 0.5V, about 4.0V on a 3.53V rail, where a port pin set as an input takes up to 5.25V. A net is only as tolerant as its least tolerant pin, so PA0, PA1 and PA3, which share DB25 pins 1, 14 and 17 with CTL0..CTL2, are not 5 volt tolerant either. In USB2LT48_MODE PA0, PA1 and PA3 drive their nets, which then never go above the rail. While the FX2 sleeps in a USB suspend, the stock firmware makes every port pin an input and tri-states CTL0..CTL2, so these nets float at the common node of footnote (5). The nCommand net has the same limit through CLKOUT: see footnote (4).

(4) CLKOUT is an output-only pin (type O/Z in the CY7C68013A datasheet). Tri-stated it is **not** 5 volt tolerant: "DC voltage applied to outputs in high Z state" is at most VCC + 0.5V, about 4.0V on a 3.53V rail, where a port pin set as an input takes up to 5.25V. On this adapter CLKOUT stays tri-stated (CPUCS.CLKOE = 0). IFCLK and PA2 share DB25 pin 16 with it; IFCLK is type I/O/Z and PA2 a port pin, each 5 volt tolerant as an input on its own, but the net is only as tolerant as its least tolerant pin, so the whole nCommand net is limited to VCC + 0.5V. In USB2LT48_MODE PA2 drives the net; while the FX2 sleeps in a USB suspend it floats at the common node of footnote (5). (Pin types of the CY7C68013A and CY7C68014A; on the CY7C68015A and CY7C68016A CLKOUT and IFCLK are shared with PE1 and PE0 and other rules apply.)

(5) PA7 controls a transistor that pulls up the pins on the FX2 side connector. Every pin there except the simulated ground pins (PD0..PD2) has a 4.7K resistor to a common node. When PA7 drives low, the transistor connects that node to 5V and pulls all these pins towards 5V. When PA6 and PA7 are inputs, the transistor is off and the common node is not driven: it sits at about the average voltage of all the pins on it, so a pin set as an input is pulled towards the levels of the others through its 4.7K. With the Driver Board powered, an undriven control or data pin can therefore drift through the 74LVC07A's input threshold and reach the LT48 as a level change (findings, "The phantom strobe of a USB suspend"). **DECIDED:** in USB2LT48_MODE the transistor is off (PA6 and PA7 inputs; Shim DLL to USB Protocol Specification, section 4.4.1). Every line is driven there, and with the transistor on each pin driving high would feed current from 5V into the 3.3V rail (see the CAUTION under footnote (1)): about 0.36mA per pin through 4.7K.

(6) **Series resistors differ between adapters.** The adapter used for this project has a 100 Ohm current limiting resistor in series with each regular signal pin of the DB25 connector, but the simulated ground pins 21 to 23 (PD0..PD2) go straight to the FX2. The original USB2LPT design does not have these resistors, so adapters without them are probably in use. There, only the FX2's own output driver limits the current out of a signal pin. All measurements in this document were made on the adapter with the resistors. Adapters without them have not been tried.

(7) **Pin 25 has a solder bridge** on the adapter used for this project: it connects DB25 pin 25 either to GND or to the common node of footnote (5), the 5V switched by PA7. Other adapters may not have it. **CAUTION** Pin 25 is a ground connection on regular parallel devices (including the LT48). With the bridge set to the common node, such a device shorts that node to ground, and the transistor shorts 5V to ground when PA7 switches it on. USB2LT48 does not use this option: in USB2LT48_MODE the transistor is off. The current the transistor can supply is T.B.D.

Pin allocations have been made such that **PA** has the same bit layout as the traditional PC printer card CONTROL register, but there are no logic inversions from the register to the pin. **PD** has the same bit layout as the traditional PC printer card STATUS register, but there are no logic inversions from the pin to the register bit.

## 5. The Driver Board

The Driver Board has two LVC07A Hex Open Collector driver ICs and one LVC02A Quad NOR logic gate to implement a latch on the nCommand signal as described in [1], section "5.2 External nCommand latch". These ICs draw extremely little power and are powered directly from the PD1 logic driver output.

**Why open-collector drivers.** The LT48 pulls its inputs up to 5V with its own resistors, 1000 Ohms on each of the twelve lines the PC drives (eight data lines, nStrobe, nReset, nCommand and BackMux; [1] section 3). The Driver Board stands between them and the FX2 for three reasons:

1. **No current into the FX2's supply.** Connected directly to the FX2, every line that the FX2 drives high conducts current from those pull-ups into the FX2's 3.3V supply rail, and the rail rises (footnote (1) in section 4). This was observed on the USB2LPT connected directly to the LT48, before the Driver Board was built.
2. **No current into an LT48 that is switched off.** A line driven high into an unpowered LT48 would feed current through its input protection diodes into its 5V rail, which [1] (section 3) warns can damage it.
3. **The FX2's ports kept within their current rating.** A line held low sinks the pull-up's current: 5mA per line at 0V. The CY7C68013A datasheet gives a maximum output current of 10mA per I/O port and 50mA for all five I/O ports together (100- and 128-pin packages); with five ports, a port is a group of eight pins (A to E). Held low directly by the FX2, the eight data lines on port B would sink up to 40mA and the four control lines on port A up to 20mA, 60mA in all: two data lines low would already reach the limit of their port.

The open-collector outputs of the Driver Board only ever pull a line low or release it: the LT48's pull-ups never reach the FX2's supply, nothing drives an unpowered LT48, and the low-level current flows through the LVC07A drivers instead of the FX2's pins.

**CAUTION** DB25 pins 21, 22 and 23 are normally ground connections for regular parallel devices (including the LT48). As such, if any regular parallel device is connected to the DB25 connector without the Driver Board present, these pins will be short-circuited to ground. Setting pin PD1 to logic high while it is short circuited to ground will cause excessing currents to flow and could damage the MCU. In light of this some checks are required before setting PD1 logic high to power the driver board.

Pin 21 of the Driver Board connects to Pin 1 of the Driver Board through a 100K resistor. (Both pins are on the FX2 side connector.) The effective parasitic capacitance on PD0 is about 22pF, measured with the Driver Board powered, nStrobe high and a 10x scope probe on PD0: after being pulled low and released, PD0 reached 2.0V (the FX2's input high level) 2.0us later. With an RC rise towards 3.3V, 2.0us = 100K x C x ln(3.3V / (3.3V - 2.0V)), so C = 2.0us / (100K x 0.93) = 22pF. A fit to the whole curve gives the same (time constant 2.2us). The 10x probe adds only a few pF, which is negligible here. The resistor limits the current if both FX2 pins are driven as outputs at the same time. This happens with the stock USB2LPT firmware, which drives PD0 low as a simulated ground pin from power-up while nStrobe idles high: the current is then about 33 uA, which is harmless. If the Driver Board is connected, toggling the nStrobe pin will produce a toggling signal on PD0. If this signal is observed, It can be assumed that the Driver Board is present. The nStrobe pin will usually idle high, so PD0 should also be high almost all of the time.

Pin 23 of the Driver Board connects to Pin 1 of the LT48's DB25 connector via a resistive divider: 100K from Pin 1 of the LT48 connector to Pin 23, and 200K from Pin 23 to ground (the various ground pins). Pin 1 of the LT48 connector is the nStrobe input to the LT48 and it will be pulled to 5V when the LT48 is connected and powered. The divider reduces this to about 3.3V (5V x 200K / 300K), a safe level for the FX2. If the PD2 register bit is logic high when the Driver Board is connected, It can be assumed that a powered device is connected to the "other" DB25 connector on the Driver Board.

Therefore if Both PD0 and PD2 are logic inputs reading high, it is safe to make PD1 a logic high output to power the Driver Board. It can be seen from this arrangement that logic highs must be seen on pins either side of the power supply pin before the power supply pin is energized. This offers a high level of protection against accidentally driving into a short circuit.

### 5.1. Power-up and settling time

The Driver Board supply (GluePwr, DB25 pin 22) is fed directly from the FX2 pin PD1. It carries one 100nF decoupling capacitor per IC (C1, C2, C3) plus a 1uF bulk capacitor (C4): 1.3uF in total. When PD1 is switched high, this capacitance is charged through the FX2 output driver, which is current-limited. At the FX2's specified 4mA output current, charging 1.3uF to 3.3V takes about 1.1ms (1.3uF x 3.3V / 4mA). The real driver sources more current and is faster, but software should assume the worst case. Measured (LT48 connected and powered, no cable): GluePwr is settled at about 3.45V some 300us after PD1 is switched high, and falls to 0V within about 120us after it is switched low.

Power-up sequence:

1. Run the detection checks above with PD0, PD1 and PD2 as inputs.
2. Put every signal going to the Driver Board in its idle state BEFORE applying power: nStrobe, nReset, nCommand, BackMux and Data 1-8 all logic high. With high inputs, the open-collector outputs stay off, so nothing reaches the LT48 while the supply is ramping.
3. Make PD1 a logic high output.
4. Wait at least 2ms for the supply to settle (about 7 times the measured settling time).
5. Optionally verify the buffers work: pulse nStrobe low. PD2 should follow it low while the strobe is applied, since the divider is on the LT48 side of the buffer. (This produces a real strobe at the LT48, so it should only be done when a strobe is acceptable, e.g. with a NOP opcode on the data bus in Command Mode.)

Switching the Driver Board on or off does not disturb the LT48: on a CRO, nStrobe and nReset at the LT48 stayed above 4.0V through both edges of GluePwr (10 on/off cycles each, with a trigger at 4.0V), and the LT48 was neither strobed nor reset.

Power-down: set all signals to the Driver Board high, then drive PD1 low. The capacitors discharge through the FX2 pin. Allow the same 2ms before running the detection checks again. While unpowered, the LVC07A outputs are high-impedance, so the LT48 sees all its inputs pulled high by its own pull-up resistors, which is its idle state.

**CAUTION** Do not switch the Driver Board supply on and off in quick succession. There is no current-limiting resistor between PD1 and the board's capacitors: on a CRO, GluePwr rose at about 25mV/us at switch-on, which means roughly 30mA from PD1 into the 1.3uF for the first tens of microseconds, well above the FX2's specified 4mA output current. Discharging at power-down also goes through the FX2 pin. Each switching is brief, but the heat it puts into the FX2's die needs time to dissipate, so software must leave time between switchings and must not retry powering the board in a tight loop. The minimum interval is T.B.D.

**Monitoring while powered.** The Driver Board could be unplugged after power is applied, and another parallel device plugged in its place would short PD1 to ground. To catch this, the board is checked regularly while powered, using the 100K resistor between nStrobe and PD0, without strobing the LT48:

1. With nStrobe resting high, drive PD0 low for a moment, then make it an input again.
2. After a short fixed delay, read PD0. With the board present, the 100K resistor pulls PD0 back to the high nStrobe level: it reaches the FX2's input high level about 2us after the release (about 22pF on PD0, section 5). The firmware reads it 10us after the release. Pulling PD0 low costs only about 33uA through the resistor.
3. If PD0 still reads low, the board is gone: switch PD1 off at once.

If another parallel device has been plugged in, pins 21-23 are grounded and PD0 stays low, so the dangerous case is always caught. If nothing at all is connected, PD0 floats and normally stays low for much longer than the delay, as the FX2 port pins have no pull-ups. Should leakage ever pull it high in time, the test passes wrongly, but then PD1 is not connected to anything and no harm is done.

The same check reads PD2: if it is low, the LT48 has been switched off. This endangers nothing, so the board stays powered, but it lets the firmware report the condition at once instead of waiting for the LT48 to respond.

### 5.2. Timing through the Driver Board and cable

The LT48 timings in [1] (section 5, T_setup, T_strobe, T_send and so on) are specified at the connector pins: the LT48's own DB25 connector with no cable, and with a cable the Driver Board's LT48 connector, the PC's end of the cable. Between it and the FX2 pins is the Driver Board, and the cable between it and the LT48 changes the LT48's timings as seen there ([1] gives them at 0m and 1.8m). This section does not add timing figures for that path. It describes how the path shifts the LT48's timings as seen from the FX2, so the firmware can allow for it.

**Edges towards the LT48.** The Driver Board drives the LT48 inputs with open-collector outputs, and the LT48's own pull-up resistors pull them high. Falling edges are driven and fast. Rising edges are only as fast as the pull-ups can charge the line, the LT48 input network and the cable. [1] gives a typical rise latency, T_rise, of about 830ns with no cable. A cable adds capacitance roughly in proportion to its length, so rising edges get slower as the cable gets longer, while falling edges change little. Propagation delay along the cable is small by comparison (about 5ns per metre).

**Consequences for the firmware.** Each LT48 timing in [1] has to be met at the LT48 connector, so the FX2 must add the delay of the path in front of it:

- **Busy sampling delay.** After the FX2 releases nStrobe, the rising edge reaches the LT48's input threshold only after the rise latency. [1] allows Busy to be sampled T_send after that edge, at the connector. Busy then travels back to the FX2 through the cable and the Driver Board. So the FX2 must wait at least the rise latency plus T_send before its first Busy sample (about 1.1us with no cable), and longer with a cable. Sampling too early sees the previous cycle's "not busy": the FX2 then moves on and changes the data before the LT48 has latched it.
- **Strobe width and data setup.** A data line going high is released at the same time as, or before, nStrobe goes low, and must reach a valid high level at the LT48's data register before the strobe's rising edge latches it (see [1]). Slow rising edges eat into this margin, so the strobe width must grow with the cable's rise time.
- **Crosstalk.** A falling (driven) edge on one line couples into its pulled-up neighbours in the cable, and more so the longer the cable. On a 10m cable a falling data line pulled nStrobe, still rising after a release, down by up to 2.4V, close to a second strobe at the LT48. Data lines must therefore only be driven low while nStrobe is held low. Rising edges are slow and couple only weakly.
- **Return path.** Busy and BackData come back from the LT48's push-pull outputs, so their edges stay sharp, but they arrive a little later and may ring on a long cable. T_back and T_mux are measured at the LT48 connector and need a small allowance for the return path.

**Approach.** The firmware keeps these delays as values set when it is built, not scattered constants. They were chosen by measurement: rise times on a CRO at the LT48 connector and at the board end of the cable, and timing sweeps that shorten each delay step by step until errors appear (see `docs/notes/test-plan.md`, section 7.2, and `docs/notes/extension-notes.md`). With no cable and with the 1.8m cable, every delay passed at its shortest setting; cables of 0.3m, 1.2m, 2.1m and 3m passed stress tests with the delays the firmware uses. The delays the firmware uses are longer than the shortest settings: for example, nStrobe is low for about 0.88us at the board end of a 1.8m cable. The figures are in `docs/notes/usb2lpt-findings.md`, not specified here.

**Cable length.** The parallel cable between the Driver Board and the LT48 must not be longer than 2m. A 1.8m printer cable worked with every firmware delay at its shortest. Longer distances are bridged with the USB cable instead (see `docs/notes/cable-length.md`). A 10m cable does not work, even with every delay made much longer.

**Measured rise times.** nStrobe (open collector, the LT48's pull-up) at the LT48 connector with no cable reaches 3.0V about 205ns after it is released and 5.0V after about 770ns, which fits T_rise in [1]. At the board end of a 1.8m cable it reaches 3.0V after about 400ns and 4.0V after about 700ns. Falling edges take a few nanoseconds in both cases.

## Changes in 1.1 (2026-12-08)

Additions since 1.0 (2026-12-03):

- **5 V tolerance per net** in the pin table: the nets of PA0, PA1, PA2
  and PA3 are not 5 V tolerant, because CTL0..2, IFCLK and CLKOUT share
  their DB25 pins; footnote (4) explains CLKOUT (an output-only pin,
  limited to VCC + 0.5 V when tri-stated).
- **Footnote (5): PA7 switches a transistor** that pulls every pin on the
  FX2 side connector except PD0..PD2 towards 5 V through 4.7K; with PA6
  and PA7 inputs the transistor is off.
- **Footnote (6): series resistors** (added 2026-12-12). The adapter used
  for this project has 100 Ohm in series with each regular signal pin,
  the original design has not.
- **Footnote (7): the pin 25 solder bridge** (added 2026-12-12): GND or
  the switched 5 V, on the adapter used for this project.
