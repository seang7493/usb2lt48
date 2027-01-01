# The LabTool-48 to PC Parallel Interface Specification 1.2
USB2LT48 Project. Sean Gallagher. 2026-2027.

The **LabTool-48** (LT48) is a production grade chip programmer produced by *Advanced Equipment Corporation (AEC) Taiwan*. It has been sold under various brands and model names and numbers.
The LT48 interfaces to and is controlled by a personal computer running (long-obsolete versions of) the Microsoft Windows operating system.

The LT48/PC interface described in this document is the "parallel" interface. Some models of the LT48 also have a USB interface. The USB interface is outside the scope of this document. Some models operate the parallel port bidirectionally, with data from the LT48 to the PC on the data lines. That use of the parallel port is also outside the scope of this document: here the PC always drives the data lines, and the LT48's replies come back on the status lines.

This document has been produced by reverse engineering the LT48 system and is not in any way, an "offical" specification. This information is provided as-is, on a best-guess basis. No fitness for any purpose is implied and no legal liability is assumed.
The intention here is that this information might be used to interface existing LT48 devices to modern operating systems, thus enabling the continued use of these devices and protecting intellectual property residing on these systems.

## 1. Introduction

The LT48 is intended to interface to a PC using a "Centronics" parallel port. It's protocol, described in this document, is however, NOT compatible with the original parallel port protocol. Furthermore, it is NOT compatible with any of the operating modes described in IEEE Std 1284-2000 (IEEE1284). It bears superficial similarities with "Nibble Mode" defined in IEEE1284 but differs in some fundamental aspects.
  - Nibble Mode *clocks* nibbles from the parallel device to the PC, independent of the PC to parallel device data transfers. The LT48 *multiplexes* nibbles from the LT48 to the PC. Bytes from the LT48 to the PC are clocked using the same data stobe as is used to clock bytes from the PC to the LT48. As such, for each cycle of the data strobe, one byte is sent to the LT48 and one byte is received from the LT48. Often there is valid data flowing in one direction only and so, padding data is supplied for the other direction, which should be ignored by the receiver.
  - Pin mappings are different, particularly for the reverse data channel.
  - The LT48 does NOT implement the IEEE1284 7.4 Negotiation or Device Identification handshake and so, will never work in any Plug-And-Play fashion.
  - The LT48 has an "nCommand" signal that can select one of two possible logical targets inside the LT48 for the transfer. IEEE1284 Nibble Mode has no comparible facility.

## 2. Physical

The LT48 provides a parallel connector, mechanicaly compliant with IEEE1284-A **Plug** Specification. A standard/legacy PC parallel port uses a connector compliant with the IEEE1284-A **Receptical** Specification. The two connectors are linked with a "straight through" 25-way cable, with a Plug on one end and a Receptical on the other end. Pin 1 of the Plug connects to Pin 1 of the Receptical. Pin 2 to Pin 2, Pin 3 to Pin 3 etc.

| Pin | LT48        | SPP         | LT48 signal description                                                  |
| --: | :---------- | :---------- | :----------------------------------------------------------------------  |
|   1 | nStrobe     | nStrobe     | Data Stobe. Rising edge clocks a data byte in both directions.           |
|   2 | Data 1      | Data 1      | PC to LT48 data bit 0, Least Significant Bit.                            |
|   3 | Data 2      | Data 2      | PC to LT48 data bit 1.                                                   |
|   4 | Data 3      | Data 3      | PC to LT48 data bit 2.                                                   |
|   5 | Data 4      | Data 4      | PC to LT48 data bit 3.                                                   |
|   6 | Data 5      | Data 5      | PC to LT48 data bit 4.                                                   |
|   7 | Data 6      | Data 6      | PC to LT48 data bit 5.                                                   |
|   8 | Data 7      | Data 7      | PC to LT48 data bit 6.                                                   |
|   9 | Data 8      | Data 8      | PC to LT48 data bit 7, Most Significant Bit.                             |
|  10 | BackData 4  | nAck        | LT48 to PC data bit 3/7. Bit 3 if BackMux = 0, Bit 7 if BackMux = 1      |
|  11 | Busy        | Busy        | Active when the LT48 has not yet accepted the most recently clocked data |
|  12 | BackData 3  | PError      | LT48 to PC data bit 2/6. Bit 2 if BackMux = 0, Bit 6 if BackMux = 1      |
|  13 | BackData 2  | Select      | LT48 to PC data bit 1/5. Bit 1 if BackMux = 0, Bit 5 if BackMux = 1      |
|  14 | nReset      | nAutoFd     | Low-Going edge hard-resets the LT48                                      |
|  15 | BackData 1  | nFault      | LT48 to PC data bit 0/4. Bit 0 if BackMux = 0, Bit 4 if BackMux = 1      |
|  16 | nCommand    | nInit       | Data is routed to the Command_Interpreter/FPGA when this pin is Low/High |
|  17 | BackMux     | nSelectIn   | Selects which data nibble is returned on BackData [4:1]                  |
|  18 | Ground      | Ground      | Zero Volt logic reference level.                                         |
|  19 | Ground      | Ground      | All "Ground" signals are connected together inside the LT48.             |
|  20 | Ground      | Ground      |                                                                          |
|  21 | Ground      | Ground      |                                                                          |
|  22 | Ground      | Ground      |                                                                          | 
|  23 | Ground      | Ground      |                                                                          | 
|  24 | Ground      | Ground      |                                                                          | 
|  25 | Ground      | Ground      |                                                                          | 
| shield |  Ground  | Ground      |                                                                          | 

## 3. Electrical

The supply voltage to the parallel interface inside the LT48 is nominally 5 Volts. "High" level outputs from the LT48 on the connector will be nominally 5 Volts and any logic that connects to the LT48 must be tolerant of this voltage.

All input and output pins have a pullup resistor to 5V. The Busy pin has a 2000 Ohm pullup, all other pins have a 1000 Ohm pullup. All pins also have reverse biased CMOS ESD protection diodes to 5V. Care must be taken to limit any current into the LT48 pins when the LT48 is powered down to avoid damaging the CMOS ESD protection diodes. As such, inputs to the LT48 should be driven with open-collector drivers.

All inputs and outputs on the LT48 have 180pF RF bypass capacitors to ground. These will delay signal propagation and should be taken into account in timing calculations.

The LT48 uses the CMOS "HC" logic family gates for inputs and outputs. IEEE1284 specifies TTL signalling levels. A PC parallel port in strict compliance with IEEE1284 may not be compatible with the LT48 due to insufficient logic '1' output voltage. In practice, PC parallel ports typically output sufficiently high logic '1' levels to satisfy the LT48.

### INPUTS Data N, nStrobe, nReset, nCommand, BackMux

These pins are "HC" logic family inputs with 1000 Ohm pullup resistors and 180pF RF bypass capacitors. They are NOT tolerant of overvoltage. When the LT48 is powered off, applying any voltage to these pins could damage the LT48. The BackMux signal has discreet over/under voltage protection diodes.

### OUTPUTS BackData N

These pins are driven High/Low by a GAL18V10B-20LP programmable logic chip. They have 1000 Ohm pullup resistors, 33 Ohm current limiting resistors (discreet) over/under voltage protection diodes and 180pF RF bypass capacitors.

### OUTPUT Busy

This pin is driven High/Low by a HC14 gate and is additionally pulled high by a 2000 Ohm Resistor. It also has a 180pF RF bypass capacitor. It is not overvoltage tolerant.

## 4. PC Register Mapping (informative)

The LT48 was designed to work with off-the-shelf parallel port interface adapters. The mapping of PC connector pins to I/O register bits is defined by the adapter and not by the LT48. It is given here for reference only and is not strictly a part of the interface specification. Any re-implementation of the interface need not follow these conventions.

Reference [Wikipedia](https://en.wikipedia.org/wiki/Parallel_port)

| Pin | LT48        | SPP         | Centronics interface card register                  |
| --: | :---------- | :---------- | :-------------------------------------------------- |
|   2 | Data 1      | Data 1      | (Write) Card_Registers[0].Bit 0                     |
|   3 | Data 2      | Data 2      | (Write) Card_Registers[0].Bit 1                     |
|   4 | Data 3      | Data 3      | (Write) Card_Registers[0].Bit 2                     |
|   5 | Data 4      | Data 4      | (Write) Card_Registers[0].Bit 3                     |
|   6 | Data 5      | Data 5      | (Write) Card_Registers[0].Bit 4                     |
|   7 | Data 6      | Data 6      | (Write) Card_Registers[0].Bit 5                     |
|   8 | Data 7      | Data 7      | (Write) Card_Registers[0].Bit 6                     |
|   9 | Data 8      | Data 8      | (Write) Card_Registers[0].Bit 7                     |
|  15 | BackData 1  | nFault      | (Read)  Card_Registers[1].Bit 3                     |
|  13 | BackData 2  | Select      | (Read)  Card_Registers[1].Bit 4                     |
|  12 | BackData 3  | PError      | (Read)  Card_Registers[1].Bit 5                     |
|  10 | BackData 4  | nAck        | (Read)  Card_Registers[1].Bit 6                     |
|  11 | Busy        | Busy        | (Read)  Card_Registers[1].Bit 7 (inverted from pin) |
|   1 | nStrobe     | nStrobe     | (Write) Card_Registers[2].Bit 0 (inverted to pin)   |
|  14 | nReset      | nAutoFd     | (Write) Card_Registers[2].Bit 1 (inverted to pin)   |
|  16 | nCommand    | nInit       | (Write) Card_Registers[2].Bit 2                     |
|  17 | BackMux     | nSelectIn   | (Write) Card_Registers[2].Bit 3 (inverted to pin)   |

Note, the IEEE1284 standard defines several operating modes for a parallel interface. Only the "Compatibility Mode" is suitable for use with the LT48. The Vendor-supplied Windows application attempts to set the interface adapter to this mode but this code appears to be buggy. The PC should be configured to legacy "Compatibility Mode" by default to avoid problems.

## 5. Data Transfer and Signal Timing

### 5.1. To transfer a byte in both directions..

Before a byte may be sent or acknowledged, the **nStrobe** pin must be high - logic '1' and the **Busy** pin must be low - logic '0'. The high voltage (5 Volts) on the **nStrobe** pin indicates the LT48 has power. The low voltage on the **Busy** pin indicates the LT48 is ready for the next byte transfer. As the LT48 is highly programmable, it is impossible in general to say how long one should wait for the **Busy** pin to return low. Slow commands should document maximum wait times. The **nStrobe** pin must be driven with an Open-Collector driver for it to also function as a Power-ON signal from the LT48 (and the PC must not be driving the **nStrobe** pin low). Standard Centronics parallel ports leave the **nStrobe** pin resting high while the interface is idle and apply a short low pulse to perform a byte transfer. This convention should also be followed when interfacing with the LT48 to allow sensing of the LT48 supply voltage by the PC on the **nStrobe** pin. It should be noted that standard Centronics parallel ports cannot read the logic level on this pin, this would require special logic. 

The **Data N** and **nCommand** pins must be stable **T_setup** before a rising edge is applied to the **nStrobe** pin.\
The **Data N** pins must be held stable for **T_hold** after a rising edge is applied to **nStrobe** pin.\
The **nCommand** pin must be held stable for **T_chold** after the **Busy** pin is sampled low.\
The **Busy** signal for the previous transfer cycle will become invalid **T_persist** after a rising edge is applied to **nStrobe** pin.\
The **Busy** signal for the in-progress transfer will become valid and may be sampled **T_send** after a rising edge is applied to **nStrobe**. Note, **Busy** may already be low by the time **T_send** expires.

n.b. The value on the **Data N** pins is clocked into a register inside the LT48 by the rising edge of the **Busy** pin. The value on the **nCommand** pin is NOT clocked into a register and must be held stable for **T_chold** after **Busy** pin returns low. See section "External nCommand latch (optional)" for more information.

> **An Aside** 
> 
> The LT48 **nStrobe** connector pin is first received by a 74HC14 Schmitt-trigger inverter and forwarded into a CPLD. The CPLD produces nBusy, which goes to the MCU (P3.2) and, through a second 74HC14 inverter, becomes the **Busy** signal. **Busy** drives the connector pin and also clocks a 74HC374 octal register, which samples the **Data N** pins. 
>
> High logic inputs to the 74HC374 register need to reach a valid CMOS high level (about 3.5 V at 5 V supply) before the register is clocked. High-going transitions are slower than low-going transitions because there are no high-side drivers, only pullup resistors. The high-going transitions determine worst-case timings. The **nStrobe** input has a lower threshold voltage than the data lines. It uses a Schmitt trigger receiver with hysteresis (about 1 V at 5 V supply), so a slow or noisy rising edge does not cause double clocking. This means the data setup times, **T_setup**, are longer than one might expect because the strobe threshold is lower than the data threshold - the strobe gets there faster. After **nStrobe** passes the initial receiving Schmitt trigger, the signal-cascade timing becomes less dependent on external conditions.
>
> For the programmer - **Busy** is NOT high DURING the rising edge of **nStrobe**. The LT48 follows the "Busy-after-Strobe" pattern described in IEEE1284 C.6. **T_send** is less than the minimum latency of the LT48 firmware servicing the request and clearing the **Busy** signal, so the **Busy** pin SHOULD always be high **T_send** after the **nStrobe** rising edge. However it is NOT safe to assume the **Busy** pin WILL always be high **T_send** after the **nStrobe** rising edge. The width of the **Busy** pulse is determined by when the LT48 firmware clears the flag. Abnormal conditions could cause the **Busy** pin to be cleared infinitesimally soon after it is set and before the **T_send** delay has passed. During **T_blackout** after a hard reset or power-on (section 5.3) it is worse: the strobe is lost and **Busy** does not go high at all, so a PC that only watches for **Busy** low takes the byte as accepted. A PC must not strobe in that time.
>
> So... when sending data to the LT48, Setup the data and let it settle **T_setup**. Generate a strobe, then spin for a while to let the strobe be received and the Busy signal to come back. Only then start polling the Busy signal.   

After the **Busy** pin returns low and before another rising edge is applied to the **nStrobe** pin, return data may be read by the PC. Nibbles can be read in any order and there are no side-effects inside the LT48 associated with reading a nibble (or not). Reading does not depend on **nCommand**: the return data and **BackMux** work the same with **nCommand** high or low, so a PC need not change **nCommand** to read (the vendor's driver does, without need: device driver interface specification, transfer type 37). **BackData N** are valid when **Busy** returns low (**T_back** 0 ns): the CPLD loads the back data register and clears **Busy** in one operation, whatever supplies the data (the command interpreter, the FPGA, or code run by the interpreter). Measured, the new data is on the pins about 0.1 us before **Busy** falls. After a change to **BackMux**, **BackData N** becomes valid **T_mux** later. The return data is held in a byte-wide register that will be loaded by the LT48 firmware coincident with the **Busy** pin being cleared. Continued reading of the same nibble-pair will return the same data byte. For a new data byte to become available, a new **nStobe** rising edge must be applied and **Busy** must once again return low.

The LT48 has a best-case turn-around time from returning data to the PC and accepting new data. This turn-around time **T_turn** defines the maximum transfer rate when streaming data to or from the FPGA. The command interpreter will often be slower. **T_fpga** is the minimum period for the transfer of bytes to and from the FPGA. This sets the maximum theoretical transfer rate over the interface, assuming the LT48 never has to wait for the PC to provide data.

Both the PC to LT48 forward data bytes and the LT48 to PC back data bytes are clocked with the same data stobe, i.e. the **nStrobe** signal. This imples that a byte is ALWAYS sent in both directions for each rising edge of the strobe. These bytes are not necessarily meaningful. Meaningless bytes that are sent when no actual data is available or required are called "padding" bytes.

If the PC does not need to send data while receiving bytes from the LT48, it will need to send padding bytes. This situation will frequently occur when the LT48 is returning data from the command interpreter. The vendor application uses 0xD0. If a padding byte is taken as an opcode, it is **LABTOOL_OP_50** - soft reset, which only acts when followed by its AA,55 parameters, so a single stray padding byte does not reset the LT48; the byte after it is consumed as the first confirmation byte (section 7). If a padding byte reaches the FPGA with the default logic-map, it is pin number 52, state 0: pin numbers 48..63 act as pin numbers 32..47 (section 6), so 0xD0 pulls socket pin 37 low. Note, the **Data N** pins should be set high when the interface is idle to avoid unnecessary electrical current across the connector.

If the PC does not require the return data (or padding), it does not need to be read or acknowledged in any way. In many cases, faster throughput can be obtained by not reading returned data, or only reading one of the high or low nibbles.

| Name     |   Value | Measured, 0 m | Measured, 1.8 m | Description
|:---------|--------:|:--------------|:----------------|:------------------------
| T_strobe | 250 ns | 167 ns taken (3) | 167 ns taken (3) | Minimum strobe pulse width, nStrobe falling edge to nStrobe rising edge
| T_setup  | 250 ns | a change 167 ns before the release taken (4) | the same (4) | Minimum setup time, Data N and nCommand before the nStrobe rising edge (a change while nStrobe is low is allowed)
| T_hold   | 384 ns (0 m), 833 ns (1.8 m) | 250 ns: the byte is taken 167..250 ns after the release (4) | 583 ns: taken 500..583 ns after the release (4) | Minimum hold time, Data N after the nStrobe rising edge (the release)
| T_chold  |    0 ns | | | Minimum hold time, nCommand after Busy falling edge
| T_persist| 171 ns (0 m), 370 ns (1.8 m) | Busy rises 171 ns after nStrobe passes 1.5 V (50..57 ns after 3.0 V) | 351 ns (90..98 ns after 3.0 V) | Minimum reaction delay, nStrobe rising to (previous cycle) Busy invalid
| T_send   | 384 ns (0 m), 833 ns (1.8 m) | as T_persist | as T_persist | Minimum wait time after nStrobe rising edge before sampling Busy
| T_back   |    0 ns | BackData change 99 ns before Busy falls | 94..96 ns before | BackData N are valid when Busy falls (see above): no wait after Busy falling
| T_mux    | 26 ns (0 m), 64 ns (1.8 m) | 15..20 ns (BackMux falling); BackMux rising seen below 2 V | 41..44 ns; BackMux rising seen at about 1.1..1.3 V | Maximum propagation delay BackMux to BackData
| T_turn   | T.B.D.  | | | Maximum PC delay between Busy Low and the next nStrobe rising edge for maximum throughput
| T_fpga   | T.B.D.  | | Busy high 4.67..5.08 us per FPGA byte | Minimum FPGA data pump period, assumes PC response <= **T_turn**
| T_rise |         | nStrobe 483..489 ns, Data 434..450 ns, nCommand 426..458 ns, BackMux 431..465 ns | nStrobe 1.02..1.16 us, Data 1.06..1.09 us, nCommand 0.67..0.82 us, BackMux 0.84..1.0 us | (1) Rise time (10..90 %) of the lines the PC drives (pull-up only)
| T_fall |         | 7.4..7.9 ns (nCommand 14 ns) | 3.3..4.8 ns (nCommand 3 ns) | (1) Fall time (10..90 %) of the lines the PC drives
| T_rstmin |  5.3 us | | | Debounce time on nReset pin. Minimum pulse width.
| T_blackout| 71 ms | (does not depend on the cable) | strobes lost up to 33..41 ms after the nReset edge; the Schmitt trigger back at rest after 47 ms | (5) After the falling edge of **nReset**, and after power-on, a strobe is lost (**Busy** does not rise) until the CPLD's Schmitt trigger on the reset capacitor is back at rest
| T_boot   |  240 ms | | | (2) Nominal time for firmware bootstrap to run, the same as **T_sreset**. (firmware dependent)
| T_sreset |  240 ms | | | (2) Soft reset: **Busy** held high on the byte after **LABTOOL_OP_50**,AA,55 (section 7)

(1) Driven by NXP 74LVC07A open-collector drivers on the PC side; the rising edge is set by the LT48's pull-ups and the capacitance of the inputs and the cable. Busy and BackData are driven both ways by the LT48: about 10..17 ns rise and fall at both lengths. \
(2) Measured once, firmware version 2.20 (239 ms, after **LABTOOL_OP_50**). After a hard reset, **Busy** returned low about 326..355 ms after the nReset edge (section 5.3). \
(3) The shortest pulse the PC side could make (2 cycles of the FX2 at 48 MHz): taken without error; the LT48's own minimum is lower and not known. At 1.8 m it was low about 340 ns at 1.5 V at the connector. \
(4) Times from the PC releasing **nStrobe** (the start of its rising edge). The LT48 latches the data when **Busy** rises, so the window moves with the rise of **nStrobe**: about 0.19 us later per metre of cable (two lengths measured). \
(5) An RC time (the 10 uF and the 10K on the reset capacitor, section 9.2, and the trigger's threshold), so it differs from one LT48 to another with their tolerances (section 5.3). Measured on one LT48 after **nReset**. After power-on the capacitor starts from the full supply: on that LT48 it reached the trigger's level (about 1.9 V) about 86 ms after the 5 V rose; the loss of strobes after power-on was not measured.

Timings are specified at the connector pins: with a cable, at the PC's end of it. Any program should take into account, latencies between setting a register bit and that bit appearing on the pin.

The measured columns are from one LT48, firmware version 2.20, at the connector, times at 1.5 V unless stated (`docs/notes/usb2lpt-findings.md`, test plan 7.4). The values are the limits a PC must keep, set from these measurements with a margin of 50 %: 150 % of the measured average for a time the PC must wait or allow (T_hold and T_send from the release: **Busy** rose 256 ns (0 m) and 555 ns (1.8 m) after it; T_mux; T_blackout from the 47 ms), the measured average divided by 1.5 for a time the LT48 guarantees (T_persist), and 150 % of the shortest value tried where the LT48's own limit could not be reached (T_strobe, T_setup: 167 ns). Other cable lengths: by a straight line through the two lengths, about +0.25 us per metre for T_hold and T_send (2 m: 882 ns). T_turn and T_fpga stay T.B.D. **T_rstmin**, **T_boot** and **T_sreset** agree with the measurements (section 5.3).

### 5.2. External nCommand latch (optional)

The requirement to hold the **nCommand** signal stable until **T_chold** after the **Busy** signal returns low, complicates the software design and adds necessary steps to the critical turn-around time. i.e. reading return data and sending another byte after the **Busy** signal clears. The data for the next transfer may be applied very shortly (**T_hold**) after the strobe. This can be pre-loaded for the next transfer while the **Busy** signal is still high, simplifying the turn-around after **Busy** returns low.

An external latch can be used on the **nCommand** signal, gated by the **Busy** signal, such that the **nCommand** signal out of the latch and seen by the LT48 is latched and CANNOT change while the **Busy** signal is high. This arrangement allows the **nCommand** signal out of the PC, into the latch, to be pre-loaded for the next transfer in the same way as the **Data N** signals, simplifing the software and reducing the critical-path, turn-around operations required.

With the external latch in place, the **T_chold** requirement may be ignored and the **T_hold** requirement applied to **nCommand** instead.

### 5.3. Hard Reset with the nReset interface signal

By applying a low voltage to the **nReset** pin for at least **T_rstmin**, the LT48 may be hard-reset, forcing re-initialition of all internal state. This simple approach however is not a reliable way to reset the LT48 due to how this function was implemented.

When the **nReset** is applied, a capacitor internal to the LT48 starts charging with a time constant of 100ms nominal. There are two schmitt-trigger circuits watching this capacitor, one resets the MCU and the other resets the peripheral ICs. They nominally have the same threshold voltage but variances will be inevitable. **T_rstmin** after the peripheral reset is applied, the capacitor stops charging, even if the MCU reset schmitt-trigger has not reached it's threshold. It seems possible therefore that the peripherals may be reset while the MCU is not, in a fairly unpredictable manner.

One strategy to check for MCU reset is to measure the delay in processing command bytes while the firmware bootstrap runs. E.g. send a **LABTOOL_OP_00** to the LT48 immediately after reset. The **Busy** signal should remain high for approximately **T_boot** after the reset and then return low. As an extra precaution, the **LABTOOL_OP_50** soft reset command could be sent after the command interpreter is running again.

Measured on one LT48, firmware version 2.20, ZIF socket empty (`docs/notes/usb2lpt-findings.md`, "Hard reset of the LT48"), times from the nReset pulses:

- A strobe in the first 33..41 ms is lost (**T_blackout**, section 5.1): **Busy** does not rise. The PC must wait longer than that before sending the **LABTOOL_OP_00**. The loss lasts until the CPLD's Schmitt trigger on the reset capacitor is back at rest (47 ms measured, below). That is an RC time, set by the 10 uF, the 10K (section 9.2) and the trigger's threshold, so it differs from one LT48 to another with their tolerances.
- A **LABTOOL_OP_00** sent later keeps **Busy** high until about 326 ms after the pulses (355 ms on a later day, with the same LT48). **Busy** then returns low and the command interpreter runs.
- Every reset with 4 pulses (about 10 us low, 10 us high) and **LABTOOL_OP_00** sent 66 ms after them kept **Busy** high for 260..268 ms (330 resets, in two runs). The bootstrap ran each time it was watched: the FPGA's DONE line, low from about 87 to 117 ms.
- More nReset pulses while the LT48 is still in reset, or while it boots (at 75..317 ms), did not stop it from coming up.
- The reset is started by the falling edge of **nReset**; holding it low longer does nothing more. On the scope inside the LT48: about 5.4 us after the edge the transistor that resets the capacitor turns on, the Schmitt trigger watching the capacitor switches at about 73 us, and the transistor turns off again about 79 us after the edge, whether **nReset** is still low or not (pulses of 10 us and 100 us). The Schmitt trigger switches back about 47 ms after the edge.
- A single pulse of 10 us or 100 us reset it as four pulses did (confirmed at the first attempt; one reset of each, then 30 in a row with one 10 us pulse).
- The capacitor node (the MCU's RST pin, section 9.2) rises from about 0.5 V to 3.22 V when the CPLD's Schmitt trigger switches and peaks at 3.37 V when the transistor turns off, then holds about 3.1 V. Further falling edges after the transistor has turned off do not turn it on again. The ISSI 80C52 datasheet gives the RST input high level as 0.7 Vcc to Vcc + 0.5 V and the low level as at most 0.2 Vcc, i.e. a reset is guaranteed above about 3.5 V and a run below about 1.0 V; in between the datasheet promises nothing. The peak is below 3.5 V, so whether the MCU resets depends on the individual MCU's actual threshold. The level reached is the same on every attempt, so a unit whose MCU does not reset is likely to fail on every attempt. An MCU that was hung and not reset leaves **Busy** high after the **LABTOOL_OP_00**.
- After power-on the capacitor node starts at the full supply (4.56 V) and decays with a time constant of about 90 ms; DONE went low about 137 ms after the 5 V rose, and a **LABTOOL_OP_00** sent 545 ms after it was taken at once (one power-on).

The MCU and the CPLD watch the same capacitor node with different thresholds: the CPLD's Schmitt trigger and the MCU's RST input (anywhere from about 1.0 V to 3.5 V, ISSI datasheet). Which of them comes out of reset first can differ between units. If the MCU starts first, the bootstrap's first writes to peripherals go nowhere, because the CPLD decodes their addresses. A **LABTOOL_OP_50** soft reset after the hard reset runs the same bootstrap again (there is no separate path for a soft reset) with the CPLD certainly running. It does not reset the CPLD.

It is noteworthy that the vendor-supplied application did not seem to use this function.

## 6. FPGA data streaming

When **nCommand** is logic '1', data written to and read from the LT48 internally writes to and reads from a Xilinx XC3030A FPGA. This FPGA in turn, interfaces to the externally exposed programming socket. The FPGA configuration is loaded by the LT48 firmware during the boot sequence. It may be re-loaded by the PC with any arbitrary configuration logic-map. The logic-map is held in volatile memory and is lost whenever the LT48 powers down. The default logic-map is held in the LT48 firmware image, along with the microcontroller command interpreter code.

With the default logic-map, each byte written to the FPGA is **P2** (section 8): the upper 6 bits are the socket pin number less one (0..47), the lower 2 bits a state. Measured on one LT48, firmware version 2.20, ZIF socket empty unless stated (`docs/notes/usb2lpt-findings.md`, "The FPGA path and socket pin 0" and "The FPGA over the LT48's own bus"):

- Each pin number selects only its own pin (all 48 tried).
- Pin numbers 48..63 (bytes C0h..FFh) are not rejected: each acts as pin number N - 16, in every state, on that pin only (bit 4 of the pin number is ignored when bit 5 is set). All 64 such bytes were tried, among 48 pins held high and among 48 pins held low.
- **State 1** puts the pin at the pull-up DAC level (**LABTOOL_OP_0F**, **Vp**): about 1.06 V at Vp 0, about 0.32 V more per step, and about 5.25 V from Vp D upwards (the level stops rising). The pull-up enable (**LABTOOL_OP_11**) does not change it. The rising edge is fast (about 12 ns at Vp F).
- **State 0** drives the pin low (about 0.14 V), at every Vp level and either pull-up enable setting.
- **States 2 and 3** make the pin an input, biased weakly by **LABTOOL_OP_11**. With the pull-ups off (0), a pin that nothing drives goes low (about 0.15 V), but slowly: after state 1, about 1.1 us from 5.3 V to 2.5 V. With the pull-ups on (F), it goes to about the Vp level (0.1..0.15 V below that of state 1). A pin driven from outside follows the driver. The two states behave the same.
- A change to state 1 takes effect on its own strobe. A change from high to low takes effect only on the *next* strobe, of either kind: an FPGA byte for any pin, or a command byte. Command bytes are never taken as pin data. Sending a byte twice always leaves the pin in its final state.
- **The reply:** bit 0 reads the pin back; it is not a compare with an expected level. State 1 always replies 1 and state 0 always 0. States 2 and 3 reply the pin's actual level, also of a pin driven from outside; the threshold is below about 2.4 V (a pin held at about 2.5 V read as 1). Bits 1..7 of the reply are not driven by the default logic-map: they read 1, the bus's idle level.
- The reply is on the **BackData** pins about 0.1 us before **Busy** falls. **Busy** was high for 4.67..5.08 us per FPGA byte.
- Two socket pins bridged, one in state 0 and the other in state 1: neither wins; the pins sit at about 2.5 V (Vp F). Each pin's reply still gives its own state (0 or 1), not the level.
- Written by the MCU to F000h (section 9.4), the same bytes give the same replies as through the port, and a change takes effect at the write itself, low as well as high.

A byte of 00h as FPGA data therefore pulls socket pin 1 (pin number field 0) low, one strobe later. The vendor's padding byte, D0h (section 5.1), is pin number 52, state 0: it pulls socket pin 37 low.

TENTATIVE: the default logic-map is probably used only for sensing the socket pins (e.g. detecting that a device has been inserted), not for work on a device. The vendor's application loads its own logic-map (**LABTOOL_OP_38**) as soon as a device type is selected, before a device is inserted, and reads devices through that.

## 7. Command Transfers

When **nCommand** is logic '0', data written to the LT48 is interpreted by a command interpreter running on the LT48 microcontroller. The first byte written is a seven bit opcode. The MSB (Most Significant Bit) of the byte written is ignored, it is usually written as zero by the manufacturer's application code and opcodes are specified as 8 bits with the upper bit zero. The specific opcode dictates the number of command / padding bytes following and their interpretation. See the command reference section for details of specific commands. Once an opcode is sent, no further commands or FPGA transfers can occur until the command is complete. It is therefore essential that the PC send and receive the correct number of bytes for a given command to maintain synchronization with the LT48. 

For each strobe, the command interpreter either takes the byte written by the PC or writes a byte back to the PC, never both on one strobe. Either action clears the **Busy** signal, so **Busy** returns low before the command is executed. A slow command (a delay, the soft reset) therefore shows as **Busy** held high on the strobe of the *next* byte, not on the strobe of its own last byte. FPGA transfers (section 6) are different: the FPGA takes the byte and returns one on the same strobe.

The **nCommand** pin is ignored when the command decoder is interpreting opcode parameters or returning opcode data. The opcode could presumably use this as a ninth data bit, but no built-in opcodes work this way. The possibility exists to program soft-opcodes that could behave differently, so it is not known if the **nCommand** signal is _never_ used by the command interpreter code.

Confirmation bytes (**AA**, **55** in the command reference) are read one at a time. Each byte read is consumed. If a confirmation byte does not have its expected value, the command ends at once and control returns to the main loop, ready for another opcode or FPGA byte; the rest of the command, including any further confirmation byte, is not read. E.g. **LABTOOL_OP_50**,D0 takes two bytes and does nothing, and **LABTOOL_OP_50**,AA,D0 takes three.

## 8. Command Reference

**WARNING** It would seem to be possible to simultaniously connect multiple supply voltages to some pins with a dangerous sequence of operations, resulting in a short circuit between supply rails. There are no internal checks to prevent this and it is not clear if **hardware damage** is possible. Only ever set ONE VCC, VHH or GND for a given pin.

**WARNING** **P1 is not range checked.** With a pin number above 48 (P1 from 60h up), **LABTOOL_OP_1E**, **20**, **21**, **28**, **29**, **30** and **31** change a bit somewhere in the LT48's internal RAM, which also holds the copies of the supply and relay registers and the stack (section 9.3). **LABTOOL_OP_22**, **2A** and **32** write to a peripheral register past those of VHH2 instead, which may change the virtual ground routing or the LEDs and pull-ups (section 9.4). Never send such a P1. A pin of the wrong parity for VHH1A or VHH1B is harmless.

**WARNING** **Disconnecting with LABTOOL_OP_1D writes to the EEPROM.** The LT48 counts the cycles of its mechanical relays in the bottom board's EEPROM when they are connected. **LABTOOL_OP_1D** with state 0 also adds one, to the 32-bit value at whatever word address is in internal RAM 0x0C: normally the counter of the last relay connected, by **LABTOOL_OP_1C** or **LABTOOL_OP_1D**. The bootstrap does not initialize 0x0C, so after power-on, before the first connect, the address is undefined. Code run on the LT48 should leave internal RAM 0x0C unchanged. **LABTOOL_OP_49** turns off all relays, and everything else, without changing the counters.

Symbols used for parameter bytes in the command definitions below.

**Counts sent to the LT48 are the number of items minus one**, in one byte (**Nn**) or two (**Nl,Nm**): a count of 0 means one item, so a command with a count always has at least one item. Sending the number of items instead makes the LT48 take one byte too many, and every byte after that is interpreted out of step. Counts returned by the LT48 (**No**) are the actual number of items.

```plaintext
Vn - DAC Number [0-3]->(VCCP,VHH1A,VHH1B,VHH2)
Vv - DAC Value for Voltage Rail DAC [0-255] (50mV steps for VCCP, 100mV steps for VHH)
Vp - DAC Value for Pullup DAC [0-F] 333mV steps (measured: about 1.06 V at 0, 0.32 V per step, about 5.25 V from D). For LABTOOL_OP_11 (Pullup Enable) only [0|F]: 0 off, F on (section 6).
Vc - DAC Value for Over-Current threshold LABTOOL_OP_55:[0-a] or LABTOOL_OP_56:[0-f] (low nibble only) Quanta??
Tl,Tm - Timer LSB,MSB [10ths of a millisecond] (unless stated otherwise)
Tu,Tx - Timer [microseconds] (Tx is 256 microsecond extension)
Ld - LED bitmask. 01h = Orange(D47), 02h = Red(D42), 04h = Green(D32)
P1 - ( Pin_Number[1-48]-1 ) << 1 + ( Pin_State[0-1] ) << 0   (state 1 -> connect, 0 -> disconnect; measured with LABTOOL_OP_1C)
P2 - ( Pin_Number[1-48]-1 ) << 2 + ( Pin_State[0-3] ) << 0   (state [0-3] -> (Output_Low,Output_High,Input_Expecting_Low,Input_Expecting_High); measured with the default logic-map: only state 1 lets the pin go high, section 6)
AA - Literal 0AAh, The first confirmation byte
55 - Literal 055h, The second confirmation byte
Di - Input Data to Opcode. Opcode specific semantics
Do - Output Data from Opcode. Opcode specific semantics (The data sent from PC to LT48 is ignored)
Nn - Count-1. Number of items following / length / whatever, minus one
No - Output Count. Number of items following / length / whatever (not minus one)
Nl,Nm - Count-1 LSB/MSB. Number of items following, minus one
Xl,Xm - XMem Address LSB,MSB
Xi - Internal Memory Indirect Address
?? - Soft Opcodes can define whatever parameters they like
Es - EEPROM select (080h->Bottom Board, 040h->Top Board)
Ea - EEPROM Word Address [0-3F]

LABTOOL_OP_xx - "xx" is the hexadecimal encoding of the opcode
  
LABTOOL_OP_00|                  - NOP, no operation
LABTOOL_OP_0F|Vp                - Pullup DAC: sets the level only (0xF838 bit[3:0]): the high level of a pin in state 1,
                                  and the bias level of input pins while the pullups are on (section 6)
LABTOOL_OP_10|Vn,Vv             - VHHx DAC Immediate
LABTOOL_OP_11|Vp                - Pullup Enable: switches the pullups on or off only (0xF838 bit[7]).
                                  Independent of LABTOOL_OP_0F: setting the level does not switch them on.
                                  Off (0): input pins are pulled down; on (F): pulled up to the Vp level.
                                  A pin in state 1 is at the Vp level either way (section 6).
LABTOOL_OP_12|Vn,Vv,Vv,Vv,Tu,Tx - VHHx DAC Ramp (initial,final,step,)
LABTOOL_OP_13|Vn,Vv,Vv          - VHHx DAC Ramp fast settling (initial,final)
LABTOOL_OP_14|Vn,Nn,Tu,Di,Di,...- VHHx DAC Play Waveform. (Nn <- count(Di)-1)
LABTOOL_OP_18|P2                - Pulse Logic Level on Pin {all pins} for 5.5 us
LABTOOL_OP_19|P2,Tu             - Pulse Logic Level on Pin {all pins} for N us
LABTOOL_OP_1A|P2,Tl,Tm          - Pulse Logic Level on Pin {all pins} for N/10 ms
LABTOOL_OP_1C|P1                - Route VCCP "Relay VCC" to Pins {25,34,36,38,40,44,46}
LABTOOL_OP_1D|P1                - Route GND "Relay GND" to Pins {15,24,34}(buggy - disconnect adds to a leftover EEPROM address)
LABTOOL_OP_1E|P1                - Route GND "Virtual GND" to Pin {all pins}
LABTOOL_OP_20|P1                - Route VHH1A to Pin {2,4,6,...}
LABTOOL_OP_21|P1                - Route VHH1B to Pin {1,3,5,...}
LABTOOL_OP_22|P1                - Route VHH2 to Pin {all pins}
LABTOOL_OP_28|P1,Tu             - Pulse VHH1A on Pin {2,4,6,...} for N us
LABTOOL_OP_29|P1,Tu             - Pulse VHH1B on Pin {1,3,5,...} for N us
LABTOOL_OP_2A|P1,Tu             - Pulse VHH2  on Pin {all pins} for N us
LABTOOL_OP_30|P1,Tl,Tm          - Pulse VHH1A on Pin {2,4,6,...} for N/10 ms
LABTOOL_OP_31|P1,Tl,Tm          - Pulse VHH1B on Pin {1,3,5,...} for N/10 ms
LABTOOL_OP_32|P1,Tl,Tm          - Pulse VHH2  on Pin {all pins} for N/10 ms
LABTOOL_OP_38|AA,55,Di,...      - XC3030 Configure Arbitrary logic-map (0ADAh bytes)
LABTOOL_OP_39|AA,55,Xl,Xm,Nl,Nm,Di,...  - XMem Write Array
LABTOOL_OP_3A|AA,55,Xl,Xm,Nl,Nm,Do,...  - XMem Read Array
LABTOOL_OP_3B|AA,55,Xl,Xm       - Call Address (identical to LABTOOL_OP_3C)
LABTOOL_OP_3C|AA,55,Xl,Xm       - Call Address (identical to LABTOOL_OP_3B)
LABTOOL_OP_3D|AA,55,Nn,Di,...   - Execute these Intel MCS-51 program bytes at XMem/CMem[04800h]
LABTOOL_OP_3E|Es,Ea,Nn,Do,Do,...- EEPROM Read (Nn counts 16-bit words: 2 x (Nn + 1) bytes are returned; measured)
LABTOOL_OP_3F|AA,55,Es,Ea,Nn,Di,Di,...  - EEPROM Write
LABTOOL_OP_40|Ld                - Set LEDs
LABTOOL_OP_41|Tl,Tm,Di          - Start/Stop Oscillator on Pins 2b,2c,2d.(buggy - flawed ISR)(Timer value is half-microseconds).
LABTOOL_OP_42|Xl,Xm,Di          - XMem Write Single Byte
LABTOOL_OP_43|Xl,Xm,Do          - XMem Read Single Byte
LABTOOL_OP_44|Di,Di,Di,Di       - Write Direct To VHH1A Shift register. The first Di switches relays, not VHH1. Does not update the copies in internal RAM
LABTOOL_OP_45|Di,Di,Di,Di       - Write Direct To VHH1B Shift register. The first Di switches relays, not VHH1. Does not update the copies in internal RAM
LABTOOL_OP_47|AA,55,Do,Do,...   - Gentle Sense Socket Pins (return 12 bytes)
LABTOOL_OP_48|AA,55,Do,Do,...   - Gentle Sense Socket Pins (return 96 bytes)(buggy - trash LED/Pullup DAC state)
LABTOOL_OP_49|AA,55             - Panic - Immediately Return to safe state
LABTOOL_OP_4A|AA,55,Nn,P2,P2,...- Burst Set Pin Array (buggy - stack leak!)
LABTOOL_OP_4C|Di,Do             - Echo Single Byte (Do := Di)
LABTOOL_OP_4D|AA,55,Nn,Di,Do,Di,Do... - Echo Many Bytes
LABTOOL_OP_4E|Tu                - Delay N us
LABTOOL_OP_4F|Tl,Tm             - Delay N/10 ms
LABTOOL_OP_50|AA,55             - Soft reset
LABTOOL_OP_51|AA,55,No,Do,Do,...- Firmware Version String (Length (No) includes NULL termination)
LABTOOL_OP_52|AA,55,Xi,Nn,Do,Do,... - Read Internal RAM
LABTOOL_OP_53|AA,55,Xi,Nn,Di,Di,... - Write Internal RAM
LABTOOL_OP_54|                  - If over-current has occured, panic! - return to safe state
LABTOOL_OP_55|Vc                - Set Current Limit DAC (buggy - overflow!)
LABTOOL_OP_56|Vc,Di             - Set Current Limit DAC (Vc, low nibble only) and a flag (Di, bit 0 only):
                                  sets/clears bit 24 of the VHH1B shift register (bit 0 of its copy at 0x2C).
                                  What the bit does is T.B.D.; presumably it controls the over-current detection.
LABTOOL_OP_57|AA,55,Do          - Read Stack Pointer
LABTOOL_OP_58|P2,P2,Nn,Di,Di,...- Serial Right Shift Out. 1st P2 -> Data, 2nd P2 -> Clock
LABTOOL_OP_59|P2,P2,Nn,Di,Di,...- Serial Left  Shift Out. 1st P2 -> Data, 2nd P2 -> Clock
LABTOOL_OP_5C|P2,P2,Nn,Do,Do,...- Serial Right Shift In with Initial Clock. 1st P2 -> Data, 2nd P2 -> Clock
LABTOOL_OP_5D|P2,P2,Nn,Do,Do,...- Serial Left  Shift In with Initial Clock. 1st P2 -> Data, 2nd P2 -> Clock
LABTOOL_OP_60|P2,P2,Nn,Do,Do,...- Serial Right Shift In. 1st P2 -> Data, 2nd P2 -> Clock 
LABTOOL_OP_61|P2,P2,Nn,Do,Do,...- Serial Left  Shift In. 1st P2 -> Data, 2nd P2 -> Clock
LABTOOL_OP_62|P2,P2,Nn,Do,Do,...- Serial Right Shift In with Final Clock. 1st P2 -> Data, 2nd P2 -> Clock
LABTOOL_OP_63|P2,P2,Nn,Do,Do,...- Serial Left  Shift In with Final Clock. 1st P2 -> Data, 2nd P2 -> Clock
LABTOOL_OP_70|??,??,...         - Soft Opcode at XMem/CMem[04000h]
LABTOOL_OP_71|??,??,...         - Soft Opcode at XMem/CMem[04100h]
LABTOOL_OP_72|??,??,...         - Soft Opcode at XMem/CMem[04200h]
LABTOOL_OP_73|??,??,...         - Soft Opcode at XMem/CMem[04300h]
LABTOOL_OP_74|??,??,...         - Soft Opcode at XMem/CMem[04400h]
LABTOOL_OP_75|??,??,...         - Soft Opcode at XMem/CMem[04500h]
LABTOOL_OP_76|??,??,...         - Soft Opcode at XMem/CMem[04600h]
LABTOOL_OP_77|??,??,...         - Soft Opcode at XMem/CMem[04700h]
```

## 9. Immediate code and Soft-Command Reference

The LT48 contains an Intel MCS-51, 80C51 compatible, ISSI IS80C32-40W MCU clocked at 24MHz. It can execute code provided by the PC over the parallel interface.

### 9.1. Opcodes relevant to Execution of custom MCS-51 subroutines.

Opcode **LABTOOL_OP_39** allows code or data to be WRITTEN to any writable address in the LT48 external memory space.\
Opcode **LABTOOL_OP_3A** allows code or data to be READ from an arbitrary address in the LT48 external memory space.\
Opcode **LABTOOL_OP_3B** allows code to be EXECUTED, after it is pre-loaded into the LT48 external memory space.\
Opcode **LABTOOL_OP_3C** is identical to **LABTOOL_OP_3B**. It is likely there are two opcodes for the same function for historical reasons.\
Opcode **LABTOOL_OP_3D** allows code to be WRITTEN and EXECUTED in a single operation. These code blocks are loaded into external memory and executed from address 0x4800.

Opcode **LABTOOL_OP_70** executes code at XRAM address 0x4000.\
Opcode **LABTOOL_OP_71** executes code at XRAM address 0x4100.\
Opcode **LABTOOL_OP_72** executes code at XRAM address 0x4200.\
Opcode **LABTOOL_OP_73** executes code at XRAM address 0x4300.\
Opcode **LABTOOL_OP_74** executes code at XRAM address 0x4400.\
Opcode **LABTOOL_OP_75** executes code at XRAM address 0x4500.\
Opcode **LABTOOL_OP_76** executes code at XRAM address 0x4600.\
Opcode **LABTOOL_OP_77** executes code at XRAM address 0x4700.

On reset, the LT48 loads a single "RET" instruction into the "soft opcode" buffers. This ensures that **LABTOOL_OP_70**..**LABTOOL_OP_77** are do-nothing operations by default.

**Calling convention for code run by the command interpreter.** This applies to every opcode that executes code: the soft opcodes **LABTOOL_OP_70**..**LABTOOL_OP_77** and the code run by **LABTOOL_OP_3B**, **LABTOOL_OP_3C** and **LABTOOL_OP_3D**. The command interpreter calls the code as a subroutine:

- On entry, the stack holds the return address into the command interpreter. The code returns with a plain RET, leaving the stack as it found it.
- Register bank 0 must be selected on return (PSW bits RS1 = RS0 = 0).
- Internal RAM 0x0C (R4 of register bank 1) should be left unchanged (section 8, LABTOOL_OP_1D).
- The other registers do not need to be preserved: R0..R7 of bank 0, A, B, DPTR, the other PSW bits, and the port 2 register (SFR P2, A0h, the high address byte for MOVX @R0/@R1; not the **P2** parameter of section 8).

### 9.2. LT48 MCU IO Port Connections

| Pin|   Label    | U43 - IS80C32-40W Application
|---:|:-----------|:-----------------------------
|  1 | P1.0/T2    | CN4_16M, FPGA Pin 32 - "M2",  EEPROM_CLK
|  2 | P1.1/T2EX  | CN4_15M, FPGA Pin 34 - "HDC", EEPROM_DI
|  3 | P1.2       | CN4_14M, FPGA Pin 36 - "LDC", EEPROM_DO
|  4 | P1.3       | CN4_13M, FPGA Pin 42 - "INIT"
|  5 | P1.4       | CN4_12M, FPGA Pin 73 - General Purpose Logic
|  6 | P1.5       | CN4_11M, FPGA Pin 54 - "RESET"
|  7 | P1.6       | CN4_10M, FPGA Pin 55 - "DONE"
|  8 | P1.7       | CN4_09M, FPGA Pin 14 - General Purpose Logic
|  9 | RST        | Reset - Resistor 10K to GND. Capacitor 10u to VCC. Transistor for CPLD to apply reset 
| 10 | P3.0/RxD   | CN4_05L, FPGA Pin 72 - "DIN", also U45_2,U48_2, Serial Data 
| 11 | P3.1/TxD   | CN4_04L, FPGA Pin 29 - "CLKA", via CPLD: CN4_03L, FPGA Pin 74 - "CCLK", Serial Clock
| 12 | P3.2/nINT0 | DB25 Pin 11 - **Busy**
| 13 | P3.3/nINT1 | (no connection)
| 14 | P3.4/T0    | CPLD Pin 33 - General Purpose Logic. (intention: Bank switching? Watchdog timer?)
| 15 | P3.5/T1    | DB25 Pin 16 - **nCommand**
| 16 | P3.6/nWR   | Address Bus Write Strobe
| 17 | P3.7/nRD   | Address Bus Read Strobe
| 18 | XTAL2      | 24 MHz clock input from crystal oscillator module
| 19 | XTAL1      | 24 MHz clock output. via U49 inverter/buffer: CPLD, CN4_03M, FPGA Pin 57   
| 20 | GND        | 0V Power return and logic 0 reference level
| 21 | P2.0/A8    | Address Bus
| 22 | P2.1/A9    | Address Bus
| 23 | P2.2/A10   | Address Bus
| 24 | P2.3/A11   | Address Bus
| 25 | P2.4/A12   | Address Bus
| 26 | P2.5/A13   | Address Bus
| 27 | P2.6/A14   | Address Bus
| 28 | P2.7/A15   | Address Bus
| 29 | nPSEN      | Program Store Enable, to CPLD for decode
| 30 | ALE        | Address Latch Enable, to discreet address latch
| 31 | nEA        | Ground. Logic 0 - select external address bus
| 32 | P0.7/AD7   | Shared Address / Data Bus
| 33 | P0.6/AD6   | Shared Address / Data Bus
| 34 | P0.5/AD5   | Shared Address / Data Bus
| 35 | P0.4/AD4   | Shared Address / Data Bus
| 36 | P0.3/AD3   | Shared Address / Data Bus
| 37 | P0.2/AD2   | Shared Address / Data Bus
| 38 | P0.1/AD1   | Shared Address / Data Bus
| 39 | P.0./AD0   | Shared Address / Data Bus
| 40 | VCC        | 5V Power supply and logic 1 reference level

### 9.3. LT48 MCU Internal Memory Map

| Internal Address | Firmware usage   |
| :--------------- | :-------------   |
| 0x0C | EEPROM word address of the last connected relay's cycle counter. Not initialized by the bootstrap. Also used, without being set, when LABTOOL_OP_1D disconnects (section 8)  |
| 0x10 | = 0x00. Bootstrap initialized  |
| 0x11 | = 0x00. Bootstrap initialized  |
| 0x12 | = 0x00. Bootstrap initialized  |
| 0x13 | = 0x00. Bootstrap initialized  |
| 0x14 | = 0x00. Bootstrap initialized  |
| 0x15 | = 0x00. Bootstrap initialized  |
| 0x16 | = 0x00. Bootstrap initialized  |
| 0x17 | = 0x00. Bootstrap initialized  |
| 0x18 | = 0x00. Bootstrap initialized  |
| 0x19 | = 0x00. Bootstrap initialized  |
| 0x1A | = 0x00. Bootstrap initialized  |
| 0x1B | = 0x00. Bootstrap initialized  |
| 0x1C | = 0x00. Bootstrap initialized  |
| 0x1D | = 0x00. Bootstrap initialized  |
| 0x1E | = Xmem[0xC400]. Last written value of write-only register  |
| 0x1F | = Xmem[0xF838]. Last written value of write-only register  |
| 0x20 | = Xmem[0xF830]. Last written value of write-only register  |
| 0x21 | = Xmem[0xF831]. Last written value of write-only register  |
| 0x22 | = Xmem[0xF832]. Last written value of write-only register  |
| 0x23 | = Xmem[0xF833]. Last written value of write-only register  |
| 0x24 | = Xmem[0xF834]. Last written value of write-only register  |
| 0x25 | = Xmem[0xF835]. Last written value of write-only register  |
| 0x26 | = Xmem[0xF836]. Last written value of write-only register  |
| 0x27 | = Xmem[0xF837]. Last written value of write-only register  |
| 0x28 | = VHH1A[31:24]. Last written value of UCN5833A write-only shift register. Switches relays, not VHH1  |
| 0x29 | = VHH1A[23:16]. Last written value of UCN5833A write-only shift register  |
| 0x2A | = VHH1A[15:08]. Last written value of UCN5833A write-only shift register  |
| 0x2B | = VHH1A[07:00]. Last written value of UCN5833A write-only shift register  |
| 0x2C | = VHH1B[31:24]. Last written value of UCN5833A write-only shift register. Switches relays, not VHH1; bit 0 is set or cleared by LABTOOL_OP_56 (its flag byte)  |
| 0x2D | = VHH1B[23:16]. Last written value of UCN5833A write-only shift register  |
| 0x2E | = VHH1B[15:08]. Last written value of UCN5833A write-only shift register  |
| 0x2F | = VHH1B[07:00]. Last written value of UCN5833A write-only shift register  |
| 0x30 | Initial stack pointer. memory byte is not actually used. PUSH increments before writing |
| 0x31 | Return address LSB from opcode handler back to main loop |
| 0x32 | Return address MSB from opcode handler back to main loop |
| 0x33 .. 0xFF | available to opcode handers |

### 9.4. LT48 MCU External Memory Map

| External Address  | Mapped function     |
| :---------------- | :------------------ |
| 0x0000 - 0x3FFF   | ROM. LT48 Firmware. 64K EEPROM but only 16K mapped. Is there a paging/banking scheme?  |
|   0x0000 - 0x00FF |   Vectors           |
|   0x0100 - 0x0235 |   Firmware 2.20 bootstrap               |
|   0x0236 - 0x026A |   Firmware 2.20 main loop               |
|   0x026B - 0x036A |   Firmware 2.20 opcode decode table. 128 pointers.  |
|   0x036B - 0x18EA |   Firmware 2.20 opcode handlers, utility functions. |
|   0x18EB - 0x2FFF |   Firmware 2.20 blank                   |
|   0x3000 - 0x3ADC |   Firmware 2.20 XC3030 default logic-map |
|   0x3ADD - 0x3FFF |   Firmware 2.20 blank                   |
| 0x4000 - 0xBFFF   | RAM. 32K               |
|   0x4000 - 0x403F |   INT0 ISR code (unused by firmware)      |
|   0x4040 - 0x407F |   Timer 0 ISR code  (unused by firmware)  |
|   0x4080 - 0x40BF |   INT1 ISR code (unused by firmware)      |
|   0x40C0 - 0x40FF |   Timer 1 ISR code (unused by firmware)   |
|   0x4000 - 0x40FF |   LABTOOL_OP_70 hander code (shared with ISR code) |
|   0x4100 - 0x41FF |   LABTOOL_OP_71 hander code |
|   0x4200 - 0x42FF |   LABTOOL_OP_72 hander code |
|   0x4300 - 0x43FF |   LABTOOL_OP_73 hander code |
|   0x4400 - 0x44FF |   LABTOOL_OP_74 hander code |
|   0x4500 - 0x45FF |   LABTOOL_OP_75 hander code |
|   0x4600 - 0x46FF |   LABTOOL_OP_76 hander code |
|   0x4700 - 0x47FF |   LABTOOL_OP_77 hander code |
|   0x4800 - ??     |   LABTOOL_OP_3D code buffer     |
|   0x4800 - ??     |   LABTOOL_OP_14 voltage ramp waveform storage |
|   0x4800 - ??     |   LABTOOL_OP_4A FPGA burst write data buffer |
| 0xC000 - 0xFFFF   | Periperals, memory mapped          |
| 0xC000 (write)    | MAX505 DAC VoutA - VCCP - 12.9V (50mV quanta) Routed by Mechanical Relays  |
| 0xC001 (write)    | MAX505 DAC VoutB - VHH1A - 26V (100mV quanta)  |
| 0xC002 (write)    | MAX505 DAC VoutC - VHH1B - 26V (100mV quanta)  |
| 0xC003 (write)    | MAX505 DAC VoutD - VHH2  - 26V (100mV quanta)  |
| 0xC400 (write)    | Over-Current Threshold 4-bit DAC; EEPROM chip selects. bit6->Top Board U21, bit7->Bottom board U52 |
| 0xC800 (rd/wr)    | PARALLEL PORT READ/WRITE Data.   | 
|                   |   Reading or Writing this address clears the BUSY flag on the PARALLEL PORT Pin. |
| 0xCC00 (write)    | "MODULE" interfaces. bits 6..0 map to DB9 pins 8..2. Bit 7 enables drivers.     |
| 0xCC00 (read)     | "MODULE" interfaces. bits 3..0 map to DB9 pins 5..2. upper nibble is undriven.  |
|                   | "MODULE" interfaces. DB9 pin 1 is +5V. DB9 pin 9 is GND                         |
| 0xD000 (write)    | Multiplex devices onto the serial interface. |
|                   | bit[0]    - Route "VHH1A". Enable Bottom Board U45(UCN5833A) 32 bit Shift Register clock input |
|                   | bit[1]    - Route "VHH1B". Enable Bottom Board U48(UCN5833A) 32 bit Shift Register clock input |
|                   | bit[2]    - FPGA Config. Enable Top Board U17(XC3030) Configuration Clock  |
|                   | bit[7:3]  - Not Used. Write '0'.  |
| 0xD000 (read)     | Pump Data from PC. Simultaneously Read C800 AND Write it's value to F000. Data value read by MCU is discarded. |
| 0xE000 (rd/wr)    | Over Current Flip Flop. To initialize, write 01h,00h,06h in sequence |
|                   | Bit[0]    - Sticky Flag - Over Current Has occurred.
|                   | Bit[1]    - ~Reset
|                   | Bit[2]    - Enable
|                   | bit[7:3]  - Not Used. Write '0'.
| 0xE800 (write)    | bit[0]    - Route "VHH1A". Strobe Bottom Board U45(UCN5833A) 32 bit Shift Register strobe input
|                   | bit[1]    - Route "VHH1B". Strobe Bottom Board U48(UCN5833A) 32 bit Shift Register strobe input
|                   | bit[7:2]  - Not Used. Write '0'.
| 0xE800 (read)     | bit[7:0]  - Pump Data to PC. Simultaniously Read F000 AND Write it's value to C800. |
|                   |              Data value read by MCU is discarded.            | 
|                   |   Reading this address clears the BUSY flag on the PARALLEL PORT Pin. |
| 0xF000 (rd/wr)    | XC3030 FPGA data. The FPGA can decode address lines A5:A0. The default logic-map does not do this. |
| 0xF800 (write)    | 74HC259N(U23) VHH2 virtual relay control. Socket Pins  1..8  |
| 0xF808 (write)    | 74HC259N(U16) VHH2 virtual relay control. Socket Pins  9..16 |
| 0xF810 (write)    | 74HC259N(U10) VHH2 virtual relay control. Socket Pins 17..24 |
| 0xF818 (write)    | 74HC259N(U3)  VHH2 virtual relay control. Socket Pins 25..32 |
| 0xF820 (write)    | 74HC259N(U11) VHH2 virtual relay control. Socket Pins 33..40 |
| 0xF828 (write)    | 74HC259N(U18) VHH2 virtual relay control. Socket Pins 41..48 |
| 0xF830 (write)    | TPIC6259N(x6) virtual GND. bit 0 for 6 chips. bit[5:0] routes to [U26 U6 U1 U2 U27 U28] respectively |  
| 0xF831 (write)    | TPIC6259N(x6) virtual GND. bit 1 for 6 chips. bit[5:0] routes to [U26 U6 U1 U2 U27 U28] respectively |  
| 0xF832 (write)    | TPIC6259N(x6) virtual GND. bit 2 for 6 chips. bit[5:0] routes to [U26 U6 U1 U2 U27 U28] respectively |  
| 0xF833 (write)    | TPIC6259N(x6) virtual GND. bit 3 for 6 chips. bit[5:0] routes to [U26 U6 U1 U2 U27 U28] respectively |  
| 0xF834 (write)    | TPIC6259N(x6) virtual GND. bit 4 for 6 chips. bit[5:0] routes to [U26 U6 U1 U2 U27 U28] respectively |  
| 0xF835 (write)    | TPIC6259N(x6) virtual GND. bit 5 for 6 chips. bit[5:0] routes to [U26 U6 U1 U2 U27 U28] respectively |  
| 0xF836 (write)    | TPIC6259N(x6) virtual GND. bit 6 for 6 chips. bit[5:0] routes to [U26 U6 U1 U2 U27 U28] respectively |  
| 0xF837 (write)    | TPIC6259N(x6) virtual GND. bit 7 for 6 chips. bit[5:0] routes to [U26 U6 U1 U2 U27 U28] respectively |  
| 0xF838 (write)    | Pullup DAC and LEDs  |
|                   | bit[3:0]  - Pullup DAC (Output on drain of MOSFETs M1/M2) 333mV per Quanta. |
|                   | bit[4]    - "BUSY" LED, Orange (D47)         |
|                   | bit[5]    - "ERROR" LED,   Red (D42)         |
|                   | bit[6]    - "GOOD" LED,  Green (D32)         |
|                   | bit[7]    - Pullup Enable - (Controls MOSFETs M6/M7) |

## 10. Xilinx XC3030A FPGA.

The LT48 contains a XC3030A (PLCC-84) FPGA from Xilinx. This IC is responsible for applying and detecting logic levels on the Device-Under-Test socket. It's configuration logic-map is held in volatile memory and is loaded with a default configuration by the firmware boot code. It may be reconfigured by the PC over the parallel interface.

When data is written to the parallel port with the **nCommand** signal high, this data is written to the FPGA. The specific FPGA configuration logic-map defines how these bytes are interpreted. By default the upper six bits are interpreted as a pin number and the lower two bits define a logic state to apply or test for. For each byte written to the FPGA, another byte is read and sent back to the PC before **Busy** goes low. With the default logic-map, bit 0 of the returned byte reads back the pin's level (measured, section 6).

### 10.1. Opcodes relevant to the re-configuration of the FPGA.

Opcode **LABTOOL_OP_38** allows the XC3030A to be reconfigured. The configuration will persist until it is overwritten or the next boot of the LT-48. This could be caused by a power-cycle, the **nReset** connector pin or **LABTOOL_OP_50** soft-reset.

The bytes sent are exactly those produced by the Xilinx logic fitting tools. Xilinx does not document how to interpret this logic-map. There are exactly 0ADAh bytes needed to specify the configuration of the XC3030A.

### 10.2. FPGA pinout.

This pinout can be used to create new configurations for the FPGA to adapt to the specifics of particular programmable devices.

The FPGA is in a PLCC-84 package, with 21 pins per edge. The table below show the function of each pin. The table is arranged in physical pin order. Pin numbering for this package starts in the middle of an edge, so the table below shows pin 1 half way down the first column.

```plaintext
| 75 <-- CN4_12L  "A4*"  | 12 <-- VCC   "/PWRDN"  | 33 <-> CN4_16M "P1.0"  | 54 <-> CN4_11M "P1.5"  |
| 76 <-- CN4_11L  "A5*"  | 13 <-> CN4_06L "/WR"   | 34 <-> CN4_15M "P1.1"  | 55 <-> CN4_10M "P1.6"  |
| 77 <+> CN1_12          | 14 <-> CN4_09M "P1.7"  | 35 <+> CN1_22          | 56 <+> CN1_40          |
| 78 <-> CN4_15R  "D1"   | 15 <-> CN4_13R  "D3"   | 36 <-> CN4_14M "P1.2"  | 57 <~~ CN4_03M  "24M"  |
| 79 <+> CN1_10          | 16 <+> CN1_13          | 37 <+> CN1_34          | 58 <+> CN1_37          |
| 80 <+> CN1_09          | 17 <-> CN4_11R  "D5"   | 38 <+> CN1_36          | 59 <+> CN1_39          |
| 81 <-> CN4_16R  "D0"   | 18 <+> CN1_16          | 39 <+> CN1_35          | 60 <+> CN1_38          |
| 82 <+> CN1_05          | 19 <+> CN1_20          | 40 <+> CN1_28          | 61 <+> CN1_47          |
| 83 <+> CN1_06          | 20 <-> CN4_09R  "D7"   | 41 <+> CN1_33          | 62 <+> CN1_48          |
| 84 <-> CN4_07L "/RD"   | 21 <+> CN1_19          | 42 <-> CN4_13M "P1.3"  | 63 <+> CN1_46          |
| 01 === GND             | 22 === VCC             | 43 === GND             | 64 === VCC             |
| 02 <+> CN1_07          | 23 <-> CN4_10R  "D6"   | 44 <+> CN1_27          | 65 <+> CN1_45          |
| 03 <-> CN4_14R  "D2"   | 24 <+> CN1_18          | 45 <+> CN1_26          | 66 <-- CN4_13L  "A3*"  |
| 04 <+> CN1_08          | 25 <+> CN1_23          | 46 <+> CN1_25          | 67 <+> CN1_44          |
| 05 <+> CN1_03          | 26 <+> CN1_17          | 47 <+> CN1_30          | 68 <+> CN1_42          |
| 06 <+> CN1_04          | 27 <+> CN1_24          | 48 <+> CN1_29          | 69 <+> CN1_41          |
| 07 <+> CN1_14          | 28 <=> CN1_21          | 49 <-- CN4_16L  "A0*"  | 70 <+> CN1_43          |
| 08 <+> CN1_02          | 29 <~~ CN4_04L "CLKA"  | 50 <+> CN1_31          | 71 <+> CN1_11          |
| 09 <+> CN1_15          | 30 <-> CN4_12R  "D4"   | 51 <+> CN1_32          | 72 <-> CN4_05L   "?"   |
| 10 <+> CN1_01          | 31 <-- VCC      "M1"   | 52 <-- CN4_15L  "A1*"  | 73 <-> CN4_12M "P1.4"  |
| 11 <+> (nowhere)       | 32 <-- VCC      "M0"   | 53 <-- CN4_14L  "A2*"  | 74 <~~ CN4_03L "CLKB"  |
 
=== DURING_CONFIGURATION ===
12 <-- "PWRDN" <- VCC    (Same function during normal operation)
32 <-- "M0"    <- VCC    [33(M2),31(M1),32(M0)] == (1,1,1) selects "SLAVE SERIAL" configuration mode.
31 <-- "M1"    <- VCC    [33(M2),31(M1),32(M0)] == (1,1,1) selects "SLAVE SERIAL" configuration mode.
33 <-- "M2"    <- "P1.0" [33(M2),31(M1),32(M0)] == (1,1,1) selects "SLAVE SERIAL" configuration mode.
34 <-- "HDC"   <- "P1.1" (General Purpose User I/O)
36 <-- "LDC"   <- "P1.2"
42 --> "INIT"  <- "P1.3"
54 <-- "RESET" <- "P1.5" (Same function during normal operation)
55 <-- "DONE"  <- "P1.6"
72 <-- "DIN"   <- CN4_05L <- U43 MCU "P3.0" "RXD" ("Dout" - Mode 0, Transmit)
73 --> "DOUT"  -> CN4_12M -> U43 MCU "P1.4"
74 <-- "CCLK"  <- CN4_03L <- U44 MCU "P3.1" "TXD" "("Shift Clock" - Mode 0, Transmit) conditioned by the CPLD (U44) and output on Pin 15.
 
n.b. The MCU serial port is multiplexed between several slave devices by steering the serial clock. Refer to the register at external memory address 0xD000. The register at 0xe800 is also used for multiplexing the serial port. The configuration clock delivered to the FPGA is a gated version of the serial clock provided by the MCU serial port.
 
<~~ connections are clocks (thicker traces) ( pins 57, 29 and 74 ).
<+> connections have a protection network.
    10K biasing resistor to the pullup/down DAC rail.
    560R/1nF, 390R, SP720AP clamping / protection circuit.

CN1_nn connect to pins of the Device-Under-Test socket
CN4_nnm connect to pins of the board-stacking connector and ultimately to the MCS-51 or the CPLD on the main board. "nn" is the pin position in the row (01..16), and "m" is the row (L-Left, M-Middle, R-Right).
D[7:0] is the MCS-51 data bus, 8 bits
A[5:0] is the MCS-51 address bus, lower 6 bits
/WR is a write strobe decoded from upper address bits (0xF000) by the CPLD (U44) on the main board
/RD is a read  strobe decoded from upper address bits (0xF000) by the CPLD (U44) on the main board
24M is the 24MHz clock generated by the MCS-51.
P1.x are MCS-51 GPIO port connections. 
```

## Changes in 1.1 (2026-12-08)

Corrections and measurements since 1.0 (2026-12-03):

- **VHH1A and VHH1B were swapped.** VHH1A feeds the even socket pins and
  VHH1B the odd ones: the DAC numbers (Vn: 1 = VHH1A, 2 = VHH1B), the pin
  lists of LABTOOL_OP_20/21, 28/29 and 30/31, and the strobe bits at
  0xE800 are corrected (sections 8 and 9).
- **LABTOOL_OP_44/45 and the copies at 0x28 and 0x2C:** the first shift
  register byte switches relays, not VHH1; OP_44/45 do not update the
  copies in internal RAM (sections 8 and 9).
- **FPGA data (section 6) rewritten from measurements:** state 1 puts a
  pin at the pull-up DAC level, state 0 drives it low, states 2 and 3 make
  it an input biased by the pull-up enable; the reply's bit 0 is the pin's
  level in states 2 and 3, with its threshold below about 2.4 V; pin
  numbers 48..63 act as 32..47; two bridged pins in states 0 and 1; bytes
  written by the MCU to F000h act the same, taking effect at the write.
- **The pull-up DAC (LABTOOL_OP_0F) is measured** (about 1.06 V at 0,
  0.32 V per step, about 5.25 V from D), and **LABTOOL_OP_11** is 0 off,
  F on (was T.B.C.).
- **The padding byte D0h (section 5.1)** is not harmless as FPGA data: it
  is pin number 52, state 0, and pulls socket pin 37 low. The claim that
  it helps recovery after lost synchronisation is removed.
- **LABTOOL_OP_3E** counts 16-bit words, not bytes (measured 2026-12-12).

## Changes in 1.2 (2027-01-01)

- **P1 is not range checked** (section 8): above pin 48, seven of the
  routing and pulse commands change a bit in internal RAM, and the three for
  VHH2 may change the virtual grounds or the LEDs.
- **LABTOOL_OP_1D adds to an EEPROM word when it disconnects**, at the
  address left in internal RAM 0x0C (sections 8, 9.1 and 9.3).
- **LABTOOL_OP_56 corrected** (sections 8 and 9.3): only the low nibble of
  Vc is used, and the second byte is a flag, of which only bit 0 is used. It
  sets or clears a bit of the VHH1B shift register. It was called an
  enable, which is not known.
