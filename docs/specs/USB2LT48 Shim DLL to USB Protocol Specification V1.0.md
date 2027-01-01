# USB2LT48 Shim DLL to USB Protocol Specification 1.1
USB2LT48 Project. Sean Gallagher. 2026.

The **LabTool-48** (LT48) is a production grade chip programmer produced by *Advanced Equipment Corporation (AEC) Taiwan*. It has been sold under various brands and model numbers.
The LT48 interfaces to and is controlled by a personal computer running (obsolete versions of) the Microsoft Windows operating system.

## 1. Introduction 

The LT48 software supplied by the manufacturer has several components, two of which are a Windows "User space" application program "LT48WDR.exe" and a Windows "Kernel space" device driver. The kernel-space driver of this application is not compatible with modern versions of Windows. The aim of this project is to bypass the kernel-mode driver. Producing a new driver would require having it signed by Microsoft which is costly and tedious. To avoid this impost, the current project builds upon an existing project which has a properly signed Windows driver. In particular, the "USB2LPT" project. 

In the most general terms, this projects aims to inject a "shim" DLL into the LT48 user-space application to intercept calls to the legacy device driver. Re-package those calls and send them over USB via the USB2LPT device driver to a USB2LPT device. The USB2LPT device runs custom code which implements the LT48 protocol. 

Our scope within the whole system therefore, starts at [1] the legacy device driver interface protocol and ends at [2] the physical interface protocol of the LT48. These two interfaces have been reverse engineered and documented in the documents :

[1] **The LabTool-48, Application to Legacy Device Driver Interface Specification**\
[2] **The LabTool-48 to PC Parallel Interface Specification**\
[4] **USB2LPT Release 1.7 Hardware Description** (including the Driver Board)

In this document we specify a protocol suitable for repacking the device driver transfer types as described in [1], in a manner that works efficiently and harmoniously with the USB2LPT system.

## 2. The USB2LPT application

Details of the USB2LPT project can be found here :

[3] [ USB2LPT API Documentation ](https://heha.fwh.is/usb/USB2LPT/api.en.htm)\
[ USB2LPT home page ](https://heha.fwh.is/usb/USB2LPT/index.en.htm?i=1)\
[ USB2LPT software and source ](https://heha.fwh.is/usb/USB2LPT/usb2lpt.zip) Firmware source is in file "USB2LPT2.A51" \
[ USB2LPT 1.7 Schematic ](https://heha.fwh.is/usb/USB2LPT/ul-17.gif)\
or here ...\
[3] [ USB2LPT API Documentation mirror on github ](https://mike-shevchenko.github.io/usb2lpt/api.en.htm)\
[ USB2LPT homepage mirror github ](https://mike-shevchenko.github.io/usb2lpt/index.en.htm)\
[ USB2LPT 1.7 Schematic mirror on github](https://mike-shevchenko.github.io/usb2lpt/ul-17.gif)\
[ USB2LPT 1.7 Firmware mirror on github](https://mike-shevchenko.github.io/usb2lpt/usb2lpt/src/firmware/USB2LPT2.IIC)

The USB2LPT project offers serveral ways for the PC to communicate with the remote processor...

1) IEEE 1284.4 printer port via USB device class for Printing Devices - i.e. a standard printer adapter
2) Debug hardware traps on LPT io port address space - redirected to Custom API
3) DriverLess - HID access - Custom API
4) Direct Driver access with IoControls - Custom API
 
**Method 1**. Emulating a dumb printer adapter will not work is this application as the LT48 is not IEEE 1284.4 compliant. We need to implement a custom protocol. If this were a valid path forward, there are many parallel to USB adapters on the market. These typically implement the USB specification "Universal Serial Bus Device Class Definition for Printing Devices". This specification is narrowly aimed at printers. Such adapters have locked-down functionallity. They cannot be programmed to interface to devices that are not printers or not compliant with IEEE 1284.4 - such as the LT48.

**Method 2**. The USB2LPT project attempts to make _any_ program designed to access a parallel port with io register accesses run over USB. The approach taken here is to trap accesses to the relevant io ports using the debug capture registers of the CPU and send those accesses over USB to a small processor that then emulates the original PC parallel port and has a physical printer port to connect the parallel device. This approach does not work very well for extremely IO-heavy applications such as the LT48. Additionaly, the Debug hardware is not well managed in the operating system leading to reliability issues. This is best avoided.

**Method 3**. HID access is limited. The firmware's HID report descriptor defines feature reports with IDs 1 to 7, carrying 1 to 7 microcode bytes (at most 8 bytes including the report ID, compatible with the low-speed USB2LPT versions), which are sent over the control endpoint. The FX2 version adds report ID 8, carrying up to 62 microcode bytes over a 64-byte interrupt endpoint. Either way, every report is a small transfer that Windows schedules at a fixed polling interval, so throughput is far below the bulk endpoints used by Method 4. This would be fine to toggle a few IOs but we need high bandwidth.

**Method 4**. Direct Driver access seems to be the best option for us.

The USB2LPT project has several "Releases". These are not simple bug fixes or feature additions. Each release is built around a different microcontroller. We will use USB2LPT "Release 1.7". This supports USB High Speed. It uses the Cypress EZ-USB CY7C68013A-56LFXC microcontroller which uses the "FX2LP" core or simply **FX2**. It contains a 8051 ISA core clocking at 48 MHz. Instructions execute in a small number of clock cycles, compared to the 12-cycle units of the original 8051, so code runs much faster. It bootloads it's firmware from an external I2C EEPROM, up to 16K bytes, which can be reprogrammed. The EEPROM specified on the schematic is 8K bytes. The EEPROM on the board purchased by the author is 16K bytes. Less than 4K is used for the "factory" firmware.

The FX2 version of the USB2LPT adapter (release 1.7) appears in Windows as interface 0 of a USB device, with the hardware ID "USB\VID_16C0&PID_06B3&REV_4621&MI_00" (REV_4620 on some units). The USB2LPT windows installer causes the "usb2lpt[.ntx86|.ntamd64].sys" kernel driver to be loaded when the device is inserted. The kernel driver creates a "\\\\.\LPTn" parallel port for user space applications to open. An unprogrammed FX2 device will be at "USB\VID_04B4&PID_8613"

**Finding the adapter.** Opening every `\\.\LPTn` in turn and probing it, as documented in [3], is not acceptable: it sends USB2LPT-private IOCTLs to ports served by other drivers. LPT names are also unreliable: the driver numbers its `\DosDevices\LPTn` links itself, independently of the name Windows displays. Instead, the adapter is found with SetupAPI (setupapi.h), without talking to any device until the right one is identified.

**Supported Windows versions:** Windows XP (32-bit) and later. Windows XP was current while the LT48 was being sold, and PCs of that time often still had a parallel port, so users may well have an XP machine set up for the LT48. Modern PCs have no parallel port, plug-in parallel port cards are unlikely to sit at the I/O address the application expects, and laptops have no way to add one. The shim DLL therefore has to work on both old and current Windows, and may only link functions that exist on XP. Newer functions (for example CancelIoEx, or the DEVPKEY property functions CM_Get_Device_Interface_Property and CM_Get_DevNode_Property, all Vista and later) may only be used if looked up at run time with a working fallback. The discovery steps below use only functions available on XP:

1. **SetupDiGetClassDevs** with the driver's interface class GUID (Vlpt_GUID = GUID_DEVINTERFACE_PARALLEL) and DIGCF_PRESENT | DIGCF_DEVICEINTERFACE, then **SetupDiEnumDeviceInterfaces**. This also lists real parallel ports.
2. For each interface: **SetupDiGetDeviceInterfaceDetail**, which returns the interface path and the device it belongs to, then **SetupDiGetDeviceRegistryProperty** with **SPDRP_SERVICE**. Keep only devices whose service is **"usb2lpt"** (the AddService name in usb2lpt.inf). This identifies the kernel-mode driver without opening anything.
3. Check the hardware IDs (SetupDiGetDeviceRegistryProperty with **SPDRP_HARDWAREID**). Hardware IDs are compared as **whole strings**, ignoring case, the way Windows matches them against an INF file; they are never taken apart into fields. (Device instance IDs are opaque. They are not used to recognise an adapter, only to tell one from another, see below.) The device is accepted if its hardware ID list contains one of:
   - `USB\VID_16C0&PID_06B3&REV_4620&MI_00`
   - `USB\VID_16C0&PID_06B3&REV_4621&MI_00`
   - any extra ID listed by the user in the environment variable **USB2LT48_ACCEPT_HWID** (several IDs separated by ';'), in case a future Windows version builds the IDs differently. Tools may also take extra IDs on their command line.

   USB2LPT.SYS also serves adapters built on other chips. Their IDs, as listed in usb2lpt.inf, are `USB\VID_16C0&PID_06B4&MI_00`, `USB\VID_16C0&PID_06B5` and `USB\VID_16C0&PID_06B6&MI_00`, and `USB\VID_16C0&PID_06B3&MI_00` without an accepted revision (for example the AVR version, REV_0513). A device with one of these is rejected with a message saying the adapter is not the FX2 (CY7C68013A) version; any other device with a message saying it is not a supported USB2LPT, and how to add an ID if it is.
4. Open the **device interface path** with CreateFile, not an LPT name.
5. Read the XRAM from 0x0000 (IOCTL_VLPT_XramRead) and check the firmware fingerprint: LJMP (0x02) at 0x0000, firmware date 2011-09-22 (bytes 0x36 0x3F at 0x0006) and the RESUME interrupt routine at 0x0033 (0xC2 0xDC 0x32). This is needed because the older EZ-USB AN2131 firmware (USB2LPT.A51) shares VID, PID and REV with the FX2 version. A mismatch gives a message saying the adapter does not run the firmware USB2LT48 is built for, with the bytes found. The user can override the check, at their own risk, with the environment variable **USB2LT48_FORCE_FIRMWARE** (any value but empty or `0`); tools also take `--force-firmware`. The extension then assumes the 2011-09-22 firmware's hooks, variables and calling convention.
6. Compare the stock firmware in RAM with its copy in the boot EEPROM: read the EEPROM's boot image (IOCTL_VLPT_EepromRead with wIndex 0, which makes the firmware pick the boot EEPROM; the image is in the Cypress "C2" format: an 8-byte header, then records of length, address and data, the last one marked by bit 15 of its length) and compare every byte it loads below 0x4000 with the RAM (IOCTL_VLPT_XramRead). Skipped are the hooks (0x002F..0x0030, 0x0036) and the bytes the 2011-09-22 firmware rewrites while running: the targets of its two patched LCALLs (0x11CB..0x11CC, 0x11EA..0x11EB) and, on revision-2 boards, seven LED bit addresses (0x1839, 0x1867, 0x186F, 0x1875, 0x19AD, 0x19E0, 0x19FC). A difference means the firmware in RAM is damaged (e.g. by a brown-out that did not reset the FX2); the message tells the user to unplug and replug the adapter, which reloads the firmware from the EEPROM. The EEPROM is only read, never written. The check is repeated after **EXTENSION_CORRUPT**, before the extension is reloaded. If the EEPROM cannot be read, or the firmware was accepted with USB2LT48_FORCE_FIRMWARE (its rewritten bytes are not known), a difference is reported but does not stop the shim.

**One program per adapter.** USB2LPT.SYS lets several programs open an adapter at once, whatever share mode they ask for. The shim DLL and the tools therefore claim an adapter before opening it, with a named semaphore `Global\USB2LT48 adapter <device instance ID>` (upper case, with '/' for '\'), whose count is the process ID times 4: if it exists already and that process is running, another program uses the adapter. The claim belongs to the process and ends with it. A process killed while it has reads posted cannot end, but has an exit code and no longer counts as running: the next program creates the semaphore with ` 2` (then ` 3`, ...) after the name, keeps the earlier ones open, and finishes the killed process's reads with IOCTL_VLPT_AbortPipe. The DLL keeps it while the plug-in is closed and while the adapter is unplugged. IOCTL_55_CARD_LOCK_V50 has no part in this.

**Several adapters.** The shim DLL stays with one adapter until the process ends. If that adapter is unplugged, only the same one is accepted again, or one that was not plugged in beside it before (the same adapter moved to another USB port). The choice is remembered per Windows user and program file, as the device instance ID, in `HKEY_CURRENT_USER\Software\USB2LT48\Adapters`. The first KP_OPEN of a process takes:

- the remembered adapter, if it is free;
- if another program uses it: any free one (the remembered one stays);
- if it is missing: the only free one, or, if several are free, the one the user chooses. It is remembered, unless other adapters are plugged in and in use;
- if none is remembered: the first free one.

An adapter without a Driver Board is passed over for the next free one, unless a Driver Board was found earlier in the process. If all are in use, KP_OPEN fails with a message.

Each step has its own error message, so a user with the wrong adapter is told so instead of the software "just not working".

The firmware date at 0x0006 is a FAT (MS-DOS) date, as described in [3].

**Extension version.** The USB2LT48 firmware extension stores its version next to the firmware date, so both can be read with one **IOCTL_VLPT_XramRead** of 5 bytes at address 0x0006:

```plaintext
| Address | Size | Contents
|--------:|-----:|:-------------------------
| 0x0006  | WORD | Stock USB2LPT firmware date (FAT date, little-endian)
| 0x0008  | WORD | USB2LT48 extension version (little-endian)
| 0x000A  | BYTE | Check byte: low byte of the version XOR 0xA5
```

The stock firmware does not initialize 0x0008..0x002D (the firmware image has a gap there), so after power-up these bytes hold whatever the RAM contains. The check byte guards against random contents being taken for a version. The extension counts as loaded only if the check byte matches AND the hook at 0x002F has been patched (it reads 0xD3 0x22, the stock `SETB C; RET`, otherwise).

The shim DLL carries its own copy of the extension and loads it unless the same one is already there. With the environment variable **USB2LT48_EXTENSION** set to an Intel HEX file it loads that one instead. It refuses an extension older than version 0.27, the first that checks the sequence numbers (section 4.3), with a message.

In the vector area the extension writes only the version block, an LJMP at 0x0026..0x0028 (the unused tail of a vector slot) and the two hooks: an AJMP at 0x002F to that LJMP (the hook has room for 2 bytes, and an AJMP reaches only 0x0000..0x07FF) and an LJMP at 0x0036..0x0038. Its code lies above the stock firmware, from 0x2800. The loader writes the code first, then the version and check byte, the LJMP at 0x0026, the hook at 0x0036, and patches 0x002F last.

The shim must confirm that the extension is loaded before sending any opcode >= 0x21. The stock firmware silently discards those and sends no reply, so the shim's read of the reply would never complete.

**Using IOCTL_VLPT_OutIn.** Of the IOCTLs implemented by usb2lpt.sys (table below), only IOCTL_VLPT_OutIn carries the protocol. The DeviceIoControl input buffer (lpInBuffer) is sent to the FX2 over USB pipe 0 to endpoint 2. The output buffer (lpOutBuffer) receives one packet from endpoint 6 over USB pipe 1. Rules:

- **One call sends at most one USB packet** (512 bytes at high speed, 64 at full speed). The driver itself accepts up to 65535 bytes and lets the USB stack split them, but the firmware processes and answers each packet separately, so a call spanning several packets breaks the pairing of requests and replies.
- A call may have only an input buffer (a pure write), only an output buffer (a pure read), or both.
- An output buffer smaller than the packet the FX2 sends is a USB data overrun: the call fails. The size rules for read buffers are given below.
- **OVERLAPPED I/O is supported.** With the device opened with FILE_FLAG_OVERLAPPED, IOCTL_VLPT_OutIn returns ERROR_IO_PENDING and completes later, and requests complete in submission order. Packing each packet as full as possible and keeping 2 to 4 packets in flight hides most of the USB round trip. Measurements are in `docs/notes/usb2lpt-findings.md`.

**Request and reply model.** The shim sends requests as OUT-only calls and collects replies with a pool of IN-only reads posted in advance. Replies are matched to requests by **sequence number**, not by which read they land in. A missing reply then shows up as a gap in the sequence numbers instead of shifting all later replies onto the wrong requests. The FX2 checks the numbers of the requests in the same way (section 4.3), so it does not go on after a USB packet lost on its way to it.

Rules for the read buffers:

- Each IN-only read uses a buffer of **exactly one maximum packet size** (512 bytes at high speed, 64 at full speed; bit 7 of USBCS, read before the first read is posted, tells which). The driver always sets USBD_SHORT_TRANSFER_OK on this path, so the read completes on the first short packet, or when a full packet fills it. It never waits for more data.
- A buffer **larger** than one packet must not be used: a reply of exactly 512 bytes would then neither be short nor fill the buffer, and the read would wait for the next packet.
- At **full speed** a 512-byte buffer must not be used either: after a reply of exactly 64 bytes the read would wait for the next packet.

**Finishing posted reads.** The driver has no cancel routine, so CancelIo and CancelIoEx have no effect on a pending request. Reads still posted (at shutdown, or after a reply that will never come) are finished with **IOCTL_VLPT_AbortPipe** on the IN pipe; they complete with ERROR_OPERATION_ABORTED (995). Two driver bugs must be respected:

- The pipe number is used as an array index without a range check. **Pass only 0 (OUT) or 1 (IN).** Any other value can crash Windows.
- The driver requires an **output buffer of at least 4 bytes** for this IOCTL, although it reads the pipe number from the input buffer and never uses the output buffer. Without it the call fails with ERROR_INVALID_PARAMETER (87).

If posted reads are not finished this way, closing the handle hangs until the adapter is unplugged.

| IOCTL name                | literal    | IOCTL Symbolic Value
|:--------------------------|-----------:|:--------------------
| IOCTL_VLPT_UserCfg        | 0x00222008 | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+(    2 ),METHOD_BUFFERED,   FILE_ANY_ACCESS)<br>used by usb2lpt.dll ( configuration GUI ) to configure the driver. See Usb2lpt.h: TUserCfg<br>
| IOCTL_VLPT_AccessCnt      | 0x0022200C | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+(    3 ),METHOD_BUFFERED,   FILE_ANY_ACCESS)<br>Returns statistics for use in device driver development. See Usb2lpt.h: TAccessCnt<br>
| IOCTL_VLPT_OutIn          | 0x00222010 | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+(    4 ),METHOD_BUFFERED,   FILE_ANY_ACCESS)<br>The **USB2LPT API** handler. User space method to send and receive commands to the FX2<br>
| IOCTL_VLPT_AbortPipe      | 0x0022203C | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+(   15 ),METHOD_BUFFERED,   FILE_ANY_ACCESS)<br>Flush out any pending requests on the pipe<br>
| IOCTL_VLPT_GetLastError   | 0x0022205C | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+(   23 ),METHOD_BUFFERED,   FILE_ANY_ACCESS)<br>Return LastFailedUrbStatus. Saved from UrbHeader.Status<br>
| IOCTL_VLPT_AnchorDownload | 0x00222281 | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+( 0xA0 ),METHOD_IN_DIRECT,  FILE_ANY_ACCESS)<br>Expose Cypress-defined "Firmware Load" (0xA0) vendor request for endpoint zero of the FX2<br>
| IOCTL_VLPT_RamRead        | 0x00222286 | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+( 0xA1 ),METHOD_OUT_DIRECT, FILE_ANY_ACCESS)<br>(Not implemented on the USB2LPT published firmware)<br>
| IOCTL_VLPT_RamWrite       | 0x00222285 | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+( 0xA1 ),METHOD_IN_DIRECT,  FILE_ANY_ACCESS)<br>(Not implemented on the USB2LPT published firmware)<br>
| IOCTL_VLPT_EepromRead     | 0x0022228A | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+( 0xA2 ),METHOD_OUT_DIRECT, FILE_ANY_ACCESS)<br>Read or write the I2C EEPROM. Careful! this chip holds the firmware.<br>
| IOCTL_VLPT_EepromWrite    | 0x00222289 | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+( 0xA2 ),METHOD_IN_DIRECT,  FILE_ANY_ACCESS)<br>Read or write the I2C EEPROM. Careful! this chip holds the firmware.<br>
| IOCTL_VLPT_XramRead       | 0x0022228E | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+( 0xA3 ),METHOD_OUT_DIRECT, FILE_ANY_ACCESS)<br>Read or write the XRAM memory of the FX2<br>
| IOCTL_VLPT_XramWrite      | 0x0022228D | CTL_CODE(FILE_DEVICE_UNKNOWN,0x0800+( 0xA3 ),METHOD_IN_DIRECT,  FILE_ANY_ACCESS)<br>Read or write the XRAM memory of the FX2<br>

the CTL_CODE() macro is defined in <ntddk.h> from Microsoft. 

## 3. The USB2LPT protocol

The USB2LPT protocol is implemented on the USB2LPT devices. 

To access the protocol from user-space

    void outb(BYTE emulated_port_address, BYTE write_value) {
        BYTE IoData[2];
        DWORD BytesRet;
        IoData[0] = emulated_port_address;
        IoData[1] = write_value;
        DeviceIoControl(hAccess,IOCTL_VLPT_OutIn,IoData,sizeof(IoData),NULL,0,&BytesRet,NULL);
    }

    BYTE inb(BYTE emulated_port_address) {
        BYTE IoData[1];
        DWORD BytesRet;
        IoData[0] = emulated_port_address | 0x10; // set the bit for read operations
        DeviceIoControl(hAccess,IOCTL_VLPT_OutIn,IoData,sizeof(IoData),IoData,sizeof(IoData),&BytesRet,NULL);
        BYTE read_value = IoData[0];

        return read_value;
    }

### 3.1. USB2LPT opcodes

The USB2LPT API documentation defines Opcodes bytes over the range 0x00..0x24, but the source code for Version 1.7 implements only up to and including Opcode 0x20. Higher opcodes are redirected to a user-defined opcode handler. Opcodes 0x00..0x0F encode writes to the emulated io address space, Opcodes 0x10..0x1F encode reads from the emulated io address space. Opcode 0x20 is a short delay with an 8-bit duration parameter (see the table below). To err on the side of caution, we reserve all opcodes up to 0x2F for functions defined by the USB2LPT project. The USB2LPT protocol makes the size of every operation predictable from its opcode, so we assume that any future special function opcode in the range 0x21..0x2F, like 0x20, takes one parameter byte and returns no data. The USB2LT48 firmware extension treats opcodes 0x21..0x2F accordingly: it skips the opcode and its parameter byte, does nothing, returns nothing and continues with the next operation. No error is reported, because a reply would break the assumption that these opcodes return no data. The shim DLL never sends them. The API documentation [3] already defines 0x21 to 0x24 as bit operations on the emulated ports (set, reset and toggle a bit, and wait for a bit to reach a level). Each takes one bit-address byte and returns nothing, which fits this assumption. **TENTATIVE:** the extension may implement them as documented in [3], for example to toggle the nReset line. Opcode 0x24 (wait for a bit) would need a timeout, since [3] defines none. We define our own custom opcodes over the range 0x30..0xFF. These are documented in section 4.1 below.

```
| bitfield |
| 76543210 | Nominal Use
|---------:|:-----------
| 0000eeee | Write to  emulated port Base + (binary)eeee
| 0001eeee | Read from emulated port Base + (binary)eeee
| 0010ffff | Special Functions defined by the USB2LPT project
| 00110000 | Lowest of the "user" defined opcodes - the USB2LT48 protocol uses this opcode space
```

**"eeee"** is a 4-bit offset into a bank of emulated registers

```plaintext
| ----eeee | Description
|---------:|:-----------
| ----0000 | data port
| ----0001 | status port (with bits “Busy”, “Acknowledge”, “Paper End” etc.) 
| ----0010 | control port (real line states) 
| ----0011 | EPP address read cycle
| ----0100 | EPP data read cycle
| ----0101 | EPP data read cycle
| ----0110 | EPP data read cycle
| ----0111 | EPP data read cycle
| ----1000 | ECP FIFO read or reading of “Configuration Register A” 
| ----1001 | read “Configuration Register B” (always 0) 
| ----1010 | read ECP Configuration Register “ECR” (e.g. FIFO state) 
| ----1011 | (unused)
| ----1100 | direction register for data port (default: 0xFF, i.e. all outputs) 
| ----1101 | direction register for status port (default: 0x07)
| ----1110 | direction register for control port (default: 0x0F)
| ----1111 | USB2LPT Feature Register (default: 0x00, High-Speed: 0x24). See [3] 
```

**"ffff"** is a function identifer for higher-level functions as defined by the USB2LPT project

```plaintext
| ----ffff | Description
|---------:|:-----------
| ----0000 | Wait. Parameter n gives n+1 delay loop passes of ~1.33us each
| ----???? | All other values reserved for USB2LPT project use.
```

### 3.2. USB2LPT Packet formats

Packets for the USB2LPT protocol are very simple. The maximum size for a single operation is two bytes from PC to FX2. Operations can be bundled together into a USB packet and there are no alignment requirements between USB packet boundaries and USB2LPT operation boundaries. The kernel driver itself, does not split operation packets accross USB packets when it traps writes to the virtual hardware and forwards those accesses. User space requests via IOCTL_VLPT_OutIn are forwarded as supplied. It is recommended that the user-space application also avoid splitting operation packets accross USB packets.

**Writes** (opcode 0x00..0x0F) are two bytes, an opcode followed by a data byte, and nothing is returned.

| Offset | FieldName      | (PC to FX2) Description
| ------:|:---------------|:-------------------------
|      0 | Opcode         | Write Opcode (Bits[7:4] == '0000'), **eeee** identifies emulated register to write
|      1 | WriteValue     | Byte value to be written

| Offset | FieldName      | (FX2 to PC) Description
| ------:|:---------------|:-----------------------
|        |                | _nothing returned_

**Reads** (opcode 0x10..0x1F) are a single opcode byte, which return a single byte.

| Offset | FieldName      | (PC to FX2) Description
| ------:|:---------------|:-------------------------
|      0 | Opcode         | Read Opcode (Bits[7:4] == '0001'), **eeee** identifies emulated register to read

| Offset | FieldName      | Description
| ------:|:---------------|:-------------
|      0 | ReadValue      | Byte value read

**Higher-Level Functions** (opcode 0x20) are two bytes, an opcode followed by a parameter byte, and nothing is returned (for currently defines operations).

| Offset | FieldName      | (PC to FX2) Description
| ------:|:---------------|:-----------------------
|      0 | Opcode         | Function Opcode (Bit[7:4] == '0010'), **ffff** identifies special Function
|      1 | ParmValue      | Byte parameter value

| Offset | FieldName      | (FX2 to PC) Description
| ------:|:---------------|:-----------------------
|        |                | _nothing returned_

## 4. The USB2LT48 protocol

The USB2LPT48 protocol specified in this document uses the same communication method as the USB2LPT protocol and builds "on top" of that protocol by assigning meanings to opcodes that were not defined in the underlying USB2LPT protocol. It is expected that a DLL translating the TransferType(s) of [1] into requests conforming to this protocol will use the usb2lpt.sys driver and IOCTL_VLPT_OutIn IO Control to send packets to and receive packets from the FX2.

### 4.1. Busy Duration Timeout

Each time the LT48 accepts a byte from the PC, a Busy flag (a pin on the parallel connector - reference [2]), is set. The LT48 MCU also reads this flag, and when it is set, collects the byte and dispatches it appropriately. Finally the LT48 firmware clears the flag to signal the PC that it is ready to accept more data. The length of time the Busy flag is high, the "Busy Duration" is fully determined by the LT48 firmware. Normally, LT48 operations finish quickly and predictably but situations can arise when the LT48 takes an abnormally long (or infinte) time to respond. Some operations naturally take a long time to execute such as **LABTOOL_OP_4F**, a programmed delay that can take up to 6.5 seconds. But also the LT48 firmware can hang, and in this case a reboot of the LT48 is required. In any case, the FX2 (which monitors the Busy flag) needs to know how long an operation could reasonably take. Specifically, this is the maximum allowable duration of the Busy-high period. This value can be set with the **BusyDurationTimeout** command. This sets a 32-bit count in the **original units** of the legacy driver: the value the application passes as the timeout (ConfigTimeout, nominally microseconds, see [1]) is sent unchanged. The shim does not convert it, so every protocol layer uses the same numerical range. The old driver counted only its 1 microsecond sleeps and not the time spent polling between them, so its real timeout was several times longer than the nominal value. To match this, the FX2 multiplies the count by a small integer constant **BUSY_TIMEOUT_SCALE** and times the result in real microseconds with a hardware timer. The value of BUSY_TIMEOUT_SCALE is **T.B.D.**, probably 2 or 4. A generous timeout is harmless: a real timeout means the LT48 has hung. The arguement to the command is 16 bits, which should be sufficient for almost all situations, but if necessary, a high-order 16 bits may be specified by placing the **HighOrderWordForNext** command immediately before the **BusyDurationTimeout** command.

If the FX2 does determine that the Busy Duration has exceeded the effective BusyDurationTimeout (the count times BUSY_TIMEOUT_SCALE), it initiates an abort sequence with **ReturnCode** of **BUSY_TIMEOUT**, as described below.

### 4.2. Assertion Testing

A feature of the LT48 system is the ability to check assertions. These may be used for program verification or logic test vectors. When an opcode is specified with a **Receive Schedule** value of **FinalTest** or **ArrayTest**, The FX2 compares bits in the received data from the LT48 with an expected bit pattern and if the received bits are not as expected, the received byte giving rise to the failed assertion is returned to the PC in **InBytes** (for **ArrayTest** as its one reply byte, see below), **ReturnCode** is set to **ASSERT_FAILED**  and an abort sequence, described below, is initiated. 

The actual assertion test takes place in the LT48 FPGA. The FPGA reports pass/fail bits. It is these pass/fail bits that the FX2 is verifying. Not all bits need to be pass/fail bits. By default, only the least significant bit is valid but this can be specified explicitly. The **AssertionCheckIgnoreBits** command provides a mask of bits to include in the assertion check. For any '1' bits in **AssertionCheckIgnoreBits**, the corresponding bit in the data received from the LT48 is NOT a pass/fail bit and is ignored in the assertion test. If the assertion test fails, i.e. one or more pass/fail bits is '0' - false, the ignored bits will also be sent to the PC exactly as they were received from the LT48. i.e. The **AssertionCheckIgnoreBits** do not mask the returned data, only the check itself. The configuration commands take 16 bit value parameters. The upper 8 bits of **AssertionCheckIgnoreBits** will be ignored, but should be sent as '1's. 

The **Receive Nibble Options** field specified in the opcode should be set such that any bits required for an assertion test are actually read. The FX2 does not enforce this. Any nibbles not read from the LT48 will be filled with '1's. As such, assertion testing bits that are not actually read will never lead to a failed assertion test. 

For a **Receive Schedule** of **ArrayTest**, the assertion test may be applied after every strobe, or only after the last byte of each test vector. Periodic testing is not sampling: every byte sent drives the pins of the test socket, the bytes within a vector set up the logic inputs of the device under test, and the byte at the end of the vector is the one whose returned pass/fail bits check its outputs. The test must therefore happen after exactly the strobes the transfer request specifies, never earlier, later or skipped. The vector length and the position within the vector are set with two configuration commands, **AssertionCheckPeriod** and **AssertionCheckCounter**. After every **AssertionCheckPeriod** generated data strobes to the LT48, counted exactly, a byte is read and assertion tested. An **AssertionCheckPeriod** of one is the default. It requests that every byte read from the LT48 be assertion tested. An **AssertionCheckPeriod** of zero is non-sensical, especially if Strobe-Count is non-zero. Such an operation could never finish. The FX2 will respond to an **AssertionCheckPeriod** of zero with a **ReturnCode** of **BAD_PARAMETER** and initiate an abort sequence. 

The number of generated strobes before the first assertion test can also be specified with the **AssertionCheckCounter** operation. By default the assertion test data strobe counter is initialized to zero whenever an **AssertionCheckPeriod** is specified. If both are to be specified, **AssertionCheckPeriod** must be specified before **AssertionCheckCounter**. The counter increments after each data strobe and when it reaches **AssertionCheckPeriod**, the assertion check is performed and the counter is reset to zero. specifying an **AssertionCheckCounter** equal to **AssertionCheckPeriod** means that the value readable before the first strobe is generated has a pending assertion test. This may be useful for recovering from a timeout of a previous assertion testing operation. Specifying an **AssertionCheckCounter** greater than **AssertionCheckPeriod** is illegal and will cause the FX2 to abort with a **ReturnCode** of **BAD_PARAMETER**.

**The ArrayTest reply byte.** Every reply to an **ArrayTest** operation that was executed carries exactly one **InByte**, whatever its **ReturnCode** (SUCCESS, ASSERT_FAILED, BUSY_TIMEOUT, or on the pins NO_DRIVER_BOARD or LT48_UNPOWERED found while waiting): the byte used in the last assertion test this operation performed, exactly as received (nibbles not read filled with '1's, **AssertionCheckIgnoreBits** not applied), or 00h if it performed none. After a failed test it is the errant byte. An operation rejected before it starts (the checks of section 4.7.2, and on the pins the Driver Board and LT48 power checks; **StrobeCount** 0 in the reply) has no **InBytes**. The value 00h does not tell that no test was performed, since it can also be a real byte: the shim DLL works that out from the strobes produced, **AssertionCheckPeriod** and **AssertionCheckCounter**.

Like every configuration value (section 4.4), the assertion counter persists across operations and USB packets, so a long vector split into many operations is checked at the same period as one long operation. Unlike the other values, it also changes by itself: it counts every data strobe produced by an **ArrayTest** operation. Operations with other Receive Schedules leave it unchanged. After an abort it holds the count reached at the point the transfer stopped; the shim DLL may set it explicitly with **AssertionCheckCounter** before resuming.

### 4.3. Abort Recovery

The high level transfer types from [1] may be represented as several operations from this protocol. These operations can be bundled into USB packets together and even queued with several USB packets "in flight" at any given time. If an error occurs and a transfer needs to be aborted, the operations already sent after the failed one must not be executed. This is managed with the **a** bit: bit 3 of the opcode of **every USB2LT48 operation**, data transfer and configuration operations alike. USB2LPT operations (opcodes 0x00..0x2F) have no **a** bit.

- The FX2 keeps an **expected a** value while in USB2LT48_MODE. Entering the mode sets it to '0' (section 4.4.1, step 7). The shim DLL keeps its own copy. Outside USB2LT48_MODE there is no expected **a**, and the **a** bit of ChangeOperatingMode is not checked.
- If the shim DLL is unsure of the FX2's expected **a** (for example after its own state was lost), it sends ChangeOperatingMode with the **RECOVERY_RESYNC** flag. That request is executed whatever its **a** bit: the FX2 first sets its expected **a** to the request's **a** bit, then processes the request. If the request fails, the expected **a** is toggled as for any failed operation. Either way the shim DLL knows the result: the request's **a** bit after SUCCESS, its opposite after an error.
- An operation whose **a** bit equals the expected **a** is executed. An operation whose **a** bit differs is discarded without a reply, with one exception: a ChangeOperatingMode request with the **RECOVERY_RESYNC** flag. Instead of discarding it, the FX2 takes its **a** bit as the new expected **a** and executes it normally.
- When an operation fails, i.e. its **ReturnCode** is anything other than **SUCCESS**, the FX2 sends that error reply, toggles its expected **a**, and discards the remainder of the current USB packet, including any USB2LPT operations in it.
- When the shim DLL receives an error reply, it stops sending the failed transfer, toggles its own **a**, and sends all new operations with the new value. Operations still in flight with the old value are discarded by the FX2 and produce no replies; the shim DLL recognises them by their missing sequence numbers.
- All USB2LT48 operations bundled into one USB packet must have the same **a** bit value.

**Sequence numbers.** The **SequenceNumber** counts up: each USB2LT48 packet, data transfer or configuration, carries the number of the USB2LT48 packet before it plus 1, also across USB packet boundaries. The field is one byte, so 0xFF is followed by 0x00. USB2LPT operations and the special functions (opcodes 0x00..0x2F) have no **SequenceNumber** and are not counted.

- The FX2 keeps an **expected SequenceNumber** while in USB2LT48_MODE. The first number expected after entering the mode is that of the ChangeOperatingMode request that entered it, plus 1.
- An operation whose **a** bit matches but whose **SequenceNumber** is not the expected one shows that an earlier USB packet was lost. It is not executed: the reply carries **ReturnCode** **SEQUENCE_ERROR** (with **StrobeCount** 0 and no **InBytes** for a data transfer), and the usual abort follows.
- After every abort the numbers start again at 0: the first operation sent with the new **a** value has **SequenceNumber** 0.
- Operations discarded for their **a** bit are not checked and not counted.
- A ChangeOperatingMode request with the **RECOVERY_RESYNC** flag is accepted with any **SequenceNumber**. The FX2 takes it as the new starting point: the next number expected is that one plus 1 (or 0 if the request fails, as after any abort).
- Outside USB2LT48_MODE the numbers are not checked.

### 4.4. Configuration

Configuration settings are changed with configuration opcodes and associated packets. Configuration values live in the FX2's environment: once set, a value persists across operations, USB packets and aborts until it is changed by another configuration operation, or reset to its default by entering USB2LT48_MODE (section 4.4.1, step 6). **ChangeOperatingMode** and **HighOrderWordForNext** are accepted at any time. All other configuration opcodes are only accepted in USB2LT48_MODE; outside it they are rejected with **BAD_MODE** (section 4.4.1). Configuration options are write only. Each opcode is followed by a **SequenceNumber** and a two-byte parameter, and each produces a reply carrying the **ReturnCode** and the same **SequenceNumber** (section 4.7.1). If the opcode is undefined below, an abort is initiated with a **ReturnCode** of **BAD_OPCODE**. If the parameter value is illegal, an abort is initiated with a **ReturnCode** of **BAD_PARAMETER**. Otherwise, the configuration is changed and **ReturnCode** is set to **SUCCESS**. The FX2 will continue processing operations. The 
**HighOrderWordForNext** setting must immediately preceed the word it extends. It resets to zero after any other operation. It will produce a **SUCCESS** **ReturnCode**. Only **BusyDurationTimeout** and **ChangeOperatingMode** take a high-order word. The other configuration values are intrinsically word values: preceded by a non-zero **HighOrderWordForNext**, they are rejected with **BAD_PARAMETER** and nothing is changed.

Default values, set on entering USB2LT48_MODE:

```plaintext
| Option                   | Default
|:-------------------------|:--------
| BusyDurationTimeout      | 20000 (the application's own default timeout, in the same units, see [1])
| AssertionCheckIgnoreBits | 0xFFFE (only the least significant bit is a pass/fail bit)
| AssertionCheckPeriod     | 1
| AssertionCheckCounter    | 0
| HighOrderWordForNext     | 0
| LoopbackBusyDuration     | 0 (no simulated Busy, see Loopback in section 4.4.1)
```

#### 4.4.1. Preparing for LabTool-48 requests

The **ChangeOperatingMode** configuration option prepares or undoes the hardware configuration needed for executing USB2LT48 requests. Its parameter WORD is a set of flags:

```plaintext
|  bit  | Name          | Meaning
|------:|:--------------|:-------------------------
|     0 | USB2LT48_MODE | '1' = enter "USB2LT48_MODE" and prepare for requests with opcodes >= 0x40.
|       |               | '0' = return to normal "SIMPLE_MODE" (stock USB2LPT behaviour).
|     1 | DRIVER_POWER  | '1' = detect and power up the Driver Board. Only valid together with bit 0 = '1'.
|       |               | '0' = Driver Board unpowered.
|     2 | LOOPBACK      | '1' = diagnostic loopback: simulate an LT48 that returns what it was sent (see below).
|       |               | Only valid together with bit 0 = '1' and bit 1 = '0'.
|       |               | '0' = normal operation on the port pins.
|     3 | RECOVERY_RESYNC | '1' = execute this request whatever its **a** bit, first setting the expected **a** to this request's **a** bit
|       |               | (section 4.3). Lets the shim DLL resynchronise without knowing the FX2's current expected **a**.
|       |               | Its SequenceNumber is accepted whatever it is, and the numbers count up from there (section 4.3).
|       |               | '0' = the request obeys the normal **a** bit and SequenceNumber rules, and entering USB2LT48_MODE sets the expected **a** to '0'.
|     4 | CHECK_EXTENSION | '1' = check the extension's code against its CRC first (see below); valid with any other bits.
|       |               | '0' = no check.
|     5 | LT48_RESET    | '1' = hard-reset the LT48 through nReset and confirm that its MCU restarted (see below).
|       |               | Only valid together with bit 0 = '1' and bit 1 = '1'. Done after the power-up.
|       |               | '0' = no reset.
| 15..6 | (reserved)    | Must be '0'. Any '1' here is rejected with BAD_PARAMETER and nothing is changed.
| 31..16 | (reserved)   | Upper flag bits, given with a preceding **HighOrderWordForNext** (zero if none). Must be '0', as above.
```

**TENTATIVE** list of actions. More initialization is expected to be added here as the firmware develops.

Entering USB2LT48_MODE (bit 0 = '1'):

1. Port D (PD0..PD7) all inputs. This removes the stock firmware's simulated ground pins on PD0..PD2 and leaves PD1 (Driver Board power) off.
2. All signals towards the LT48 set to their idle level: Data 1-8 (port B) = 0xFF, nStrobe, nReset, BackMux and nCommand high. For nStrobe, nReset and BackMux the high level is set in **both** places that can drive them: the GPIF idle state of CTL0..2 (still driving) and the port A output register IOA (about to drive), so the level does not change during the hand-over in step 3.
3. Take ownership of the control lines from port A (see [4], footnote 3): first disable the CTL0..2 outputs (GPIF idle control), then make PA0, PA1 and PA3 outputs. CTL0..2 and PA0/1/3 are wired to the same pins and must never drive at the same time. The two writes are made in consecutive instructions, so the lines are undriven for only a few instruction cycles and their capacitance holds them high. If port A already owns the lines (re-entering USB2LT48_MODE), this step changes nothing.
4. LEDs off by making PA4 and PA5 inputs (never drive them high, see [4], footnote 1). Then, if the stock firmware's LED instructions are exactly those of the known build (section 2), the LEDs are taken over: the stock firmware's writes to its LED levels are redirected to two bits in internal RAM, PA4 and PA5 are held at a low level, and each LED pin is made an output while its bit is low (LED on) and an input while it is high (LED off), updated on every pass of the stock firmware's main loop. The LEDs then go on showing the stock firmware's state (USB activity, high speed), open drain: PA4 and PA5 never drive high. During a long transfer the main loop does not run and the LEDs hold their state. With any other stock firmware the LEDs stay off.
5. Drive port B and the control lines push-pull, overriding the stock firmware's open-collector emulation. The feature register (port +407h) can enable this emulation (bits OCData and OCControl, stored in EEPROM). With it, those outputs only drive low and float when high. The Driver Board provides the open-collector outputs, so the FX2 side must drive both levels. The feature register itself is not written. Then switch off the pull-up transistor of the FX2 side connector by making PA6 and PA7 inputs ([4] section 4, footnote 5): every line is now driven, and its pull-ups would only feed current from 5V into the FX2's 3.3V rail.
6. All other configuration options reset to their defaults: **BusyDurationTimeout**, **AssertionCheckIgnoreBits**, **AssertionCheckPeriod**, **AssertionCheckCounter**, **HighOrderWordForNext**, **LoopbackBusyDuration**.
7. The expected abort bit **a** is set to '0'. With RECOVERY_RESYNC = '1' it is instead left at the **a** bit of this request (set when the request was accepted). The next SequenceNumber expected is this request's plus 1.

With bit 2 (LOOPBACK) = '1', only steps 6 and 7 are performed. Steps 1 to 5 are skipped: the port pins, LEDs and Driver Board stay exactly as the stock firmware left them.

Powering the Driver Board (bit 1 = '1', after the steps above). See [4] section 5 for the electrical background:

1. With PD0..PD2 as inputs, toggle nStrobe and check that PD0 follows it, in both directions and several times (allow >= 10us settling through the 100K resistor). If not: **ReturnCode** = **NO_DRIVER_BOARD**, power stays off.
2. Check that PD2 reads high (powered LT48 on the far side). If not: **ReturnCode** = **LT48_UNPOWERED**, power stays off.
3. Make PD1 a high output and wait >= 2ms for the supply to settle.

**Monitoring while powered.** While the Driver Board is powered, the FX2 checks regularly that it is still there and that the LT48 is still powered (see [4] section 5.1 for the electrical test). The checks are only made while nStrobe rests high: between operations, and while waiting for Busy, so a long Busy wait does not delay them. The checks come about 1ms apart (measured: 1.02ms to 1.1ms).

- **Driver Board gone** (PD0 does not return high after being briefly pulled low): PD1 is switched off at once and all signals towards the LT48 are set idle. The FX2 stays in USB2LT48_MODE, but as if DRIVER_POWER had been cleared. The operation in progress, if any, and every later data transfer operation fail with **NO_DRIVER_BOARD** and the usual abort (section 4.3), without producing strobes. The shim DLL recovers by sending ChangeOperatingMode with DRIVER_POWER again.
- **LT48 unpowered** (PD2 low): nothing is endangered, so the Driver Board stays powered. The operation in progress, if any, ends at once with **LT48_UNPOWERED** instead of waiting for its Busy timeout, and every data transfer operation fails the same way, without producing strobes, as long as PD2 stays low. When PD2 is high again, the LT48 still counts as unpowered (the same **LT48_UNPOWERED**) until PD2 has read high at every check for a hold time (TENTATIVE: 500ms): a strobe while the LT48's peripherals are still in reset is lost without **Busy** rising, which the FX2 would take as accepted, and the LT48 then boots (LabTool-48 parallel interface specification, section 5.3). A low reading during the hold starts it again. After the hold, operations run normally; re-initialising the LT48 after its power cycle is up to the application. Entering the mode does not start a hold (step 2 only checks that PD2 is high).

**USB suspend.** When the host suspends the bus (no SOF for 3ms), the stock firmware makes every port pin an input, puts the FX2 to sleep, and makes them outputs again when it wakes. The undriven lines drift (see [4] section 4, footnote 5), and with the Driver Board powered the LT48 took this as a strobe: one byte the FX2 never sent (findings, "The phantom strobe of a USB suspend"). So in USB2LT48_MODE on the pins, a powered Driver Board is switched off before the stock firmware sleeps: all signals idle, PD1 low, 2ms, as when leaving. The FX2 checks on every pass of the stock firmware's main loop, before the stock firmware looks at the suspend request: the board is switched off when the FX2 requests a suspend, or as soon as no SOF has come for 2.5ms (TENTATIVE), whichever is first. For the second, the FX2 does not make up missing SOFs in USB2LT48_MODE on the pins (USBCS.NOSYNSOF, bit 2 of 0xE680, set; cleared again when the pins are handed back, as the stock firmware has it). With the board unpowered its open-collector outputs are off, and the LT48 sees its own pull-ups: its idle levels. When the bus is back (the first SOF after the suspend, or a data transfer operation that comes first), the Driver Board is powered again with the detection checks of "Powering the Driver Board". If they fail, the board stays off, as after a failed power-up: data transfer operations fail with **NO_DRIVER_BOARD** or **LT48_UNPOWERED** until the shim DLL sends ChangeOperatingMode with DRIVER_POWER again. Nothing else changes: the mode, the configuration values, the expected **a** and SequenceNumber stay as they are, and the LT48 itself is not reset. Leaving the mode or entering it again ends this: the board is then powered only as that request asks.

Leaving USB2LT48_MODE (bit 0 = '0'), or clearing bit 1:

1. All signals towards the LT48 to their idle level (high).
2. PD1 low (Driver Board power off), then wait >= 2ms. If only bit 1 was cleared, stop here.
3. Release the control lines, the reverse of entry step 3: first set the GPIF idle state of CTL0..2 to the current (idle, high) levels, then make PA0, PA1 and PA3 inputs and enable the CTL0..2 outputs in consecutive instructions, so the lines are undriven for only a few instruction cycles. The Driver Board is already unpowered at this point (step 2), so the LT48 does not see the hand-over in any case.
4. Restore the remaining stock firmware state (port D directions, LEDs, the pull-up transistor, the open-collector emulation as set in the feature register) so that SIMPLE_MODE opcodes behave as they did before. This comes after step 3: the stock firmware drives PD0 low, and PD0 is connected to nStrobe through the Driver Board's 100K resistor, so nStrobe must already be driven again when that happens. Taken-over LEDs are handed back first: the stock firmware's LED writes go to PA4 and PA5 again, which get the levels it last wrote, then its output enables.

**Checking the extension (bit 4 = '1').** Before anything else in the request is done, the FX2 computes a CRC-16 (CCITT polynomial 0x1021, initial value 0xFFFF) over the parts of the extension that never change: the version block, the hook jumps (0x002F, 0x0026 and 0x0036) and the code, which ends with the expected CRC, stored by the build. Variables are not included. If the CRC does not match, the request fails with **EXTENSION_CORRUPT**: a powered Driver Board is switched off at once (PD1 low, signals idle, as when the Driver Board is gone), and nothing else in the request is done. The routines that would leave the mode are part of the damaged code and are not run. The shim DLL then reloads the extension. The check takes some tens of milliseconds, during which the monitoring of a powered Driver Board pauses. It is meant for opening a session and for reconnecting after a USB fault, not for every request.

**Resetting the LT48 (bit 5 = '1').** An nReset pulse may reset the LT48's peripherals without its MCU (LabTool-48 parallel interface specification, section 5.3), so each attempt is confirmed by the MCU's boot time:

1. Pulse nReset low once (TENTATIVE: about 10us low, then 10us high; T_rstmin is 5.3us). The LT48's reset starts on the falling edge; more pulses, or a longer one, add nothing (LabTool-48 parallel interface specification, section 5.3).
2. Wait for the LT48's peripherals to come out of reset: at least T_blackout (71ms, LabTool-48 parallel interface specification, section 5.1); 74ms in the FX2's timer steps. A strobe in this time is lost.
3. Busy must be low (the peripheral reset clears it); if it is still high 1ms later, the attempt has failed.
4. Send LABTOOL_OP_00 (NOP, a command byte) and time Busy. A restarted MCU keeps it high while it boots; an MCU that kept running clears it within microseconds. The attempt is confirmed if Busy stays high for 150ms to 450ms (TENTATIVE). Waiting stops at 450ms.
5. Soft reset: send LABTOOL_OP_50 (a command byte) and its confirmation bytes AA and 55 (nCommand high), each taken within 1ms, then LABTOOL_OP_00 again. The MCU and the CPLD, which decodes the addresses of the LT48's peripherals, come out of the hard reset in an order that differs between units (LabTool-48 parallel interface specification, section 5.3), so writes the MCU's bootstrap makes before the CPLD runs may be lost. The soft reset runs the same bootstrap again with the CPLD certainly running. The attempt is confirmed if Busy stays high on this NOP for 150ms to 450ms (TENTATIVE; T_sreset is 240ms). Waiting stops at 450ms.

The wait in step 2 needs no large margin. How long strobes are lost depends on each LT48's reset components (LabTool-48 parallel interface specification, section 5.3). If an LT48 loses the first attempt's NOP, the second attempt's pulse comes while that LT48 is still in reset and does not restart it, so the second NOP, about 133ms after the first pulse, is taken in the same boot and is confirmed. This covers a blackout of up to about 133ms, nearly 3 times the one measured. A longer wait would lose this: with 100ms, the second NOP would come too late in the boot for Busy to last 150ms.

Up to 3 attempts are made. If none is confirmed, the request fails with **LT48_RESET_FAILED**; the Driver Board stays powered and the FX2 stays in USB2LT48_MODE. The monitoring of the Driver Board goes on during the waits (NO_DRIVER_BOARD, LT48_UNPOWERED as in a data transfer). A confirmed reset takes about 0.6s; the request can take up to about 2.9s, so the shim DLL must allow for that when waiting for its reply. After a confirmed reset the LT48's command interpreter has taken the NOP and waits for an opcode.

**Reconnecting.** Windows halts its end of a bulk pipe after a transfer on it fails (a STALL handshake, or a transfer corrupted on the cable), and USB2LPT.SYS has no request that resets a pipe, so every later transfer on that pipe would wait for ever. The extension gives the host a way out that needs no bulk transfer. When the PC sets DISCON (bit 3 of the FX2's USBCS register, 0xE680) with an XRAM write (vendor request 0xA3), the adapter leaves the bus at once. On the next pass of the stock firmware's main loop (which runs between operations), the extension keeps it off the bus for at least 100ms (TENTATIVE), sets the stock firmware's USB state as after power-up (not configured, full speed until the host grants high speed, no pending USB interrupt requests), and clears DISCON. The host sees a detach and a new attach and builds the device again, with new pipes. Nothing else changes: the extension, its mode, the configuration values, the expected **a** and SequenceNumber, the pins and a powered Driver Board stay as they are, and the Driver Board is still monitored while the adapter is off the bus. After the reconnection the host may take longer than 2.5ms to send SOFs again; the Driver Board is then switched off and on again as for a USB suspend (above). This works in SIMPLE_MODE as well as in USB2LT48_MODE. Without the extension nothing clears DISCON, and the adapter stays off the bus until it is unplugged (section 5.8). Replies and requests left in the FX2's endpoint buffers survive the reconnection: the stock firmware resets the endpoint buffers only at start-up, and on a USB reset only its configuration and the data toggles. Waiting replies are read after it in their order, and waiting requests are executed once there is room for their replies.

Loopback (bit 2 = '1'). A diagnostic setting for testing the USB transport and the FX2's protocol handling without the Driver Board or the LT48 (see `docs/notes/test-plan.md`, section 7.1). Data transfer operations are executed as usual, except:

- No port pin is driven or read. Command Mode selection and strobes have no effect outside the FX2.
- Each byte sent with a strobe is kept as the **last sent byte**. An excess OutByte that only pre-conditions the data bus (section 4.7.2) is not strobed and does not change it. Every read opportunity of the Receive Schedule (over, mid, last) returns the last sent byte, with the Receive Nibble options applied as usual (unselected nibbles filled with '1' bits). After entering the mode, the last sent byte is 0xFF, the idle level of the data lines.
- Busy follows **LoopbackBusyDuration** (below). With its default 0, Busy is always ready and BUSY_TIMEOUT cannot occur.
- Assertion tests are applied to the returned byte as usual.

**LoopbackBusyDuration** (WORD) simulates the LT48's Busy, to test timeouts and resume without an LT48. With a value D from 1 to 0xFFFE, every strobe sets a simulated Busy. The next Busy wait, i.e. the next read opportunity that is not "skip" (this can be the "over" opportunity of a later operation), sees Busy high for at least D microseconds, counted from the start of that wait, and then low. Busy is timed in steps of 64 microseconds, so it may stay high up to about 200 microseconds longer than D. With 0xFFFF, Busy never clears. A simulated Busy is subject to **BusyDurationTimeout** as a real one is (section 4.1). If the wait times out, the operation ends with **BUSY_TIMEOUT** and the simulated Busy stays high, as for a hung LT48, so the next Busy wait starts again with the full D. Giving **LoopbackBusyDuration** again, or entering USB2LT48_MODE, clears a pending simulated Busy. LoopbackBusyDuration is a word value (section 4.4). It is only accepted in loopback: in USB2LT48_MODE without LOOPBACK it is rejected with **BAD_PARAMETER**.

Corner cases:

- Entering USB2LT48_MODE while already in it repeats the full initialization and returns **SUCCESS** (or a power-up error code). This lets a new session start cleanly after the application crashed without leaving the mode. It is also what a ChangeOperatingMode with **RECOVERY_RESYNC** does (section 4.3). One exception: if the Driver Board is already powered and the request still has DRIVER_POWER = '1', the power is left on. PD1 stays a high output through step 1, and the detection and power-up steps are skipped. The Driver Board holds no state that a power cycle would clear; the only latch on it (nCommand) is refreshed by step 2, which sets nCommand to its idle level while Busy is low.
- Leaving USB2LT48_MODE while not in it does nothing and returns **SUCCESS**. With CHECK_EXTENSION this is a pure check.
- Bit 1 = '1' with bit 0 = '0' is rejected with **BAD_PARAMETER**.
- Bit 2 = '1' with bit 0 = '0', or with bit 1 = '1', is rejected with **BAD_PARAMETER**.
- Bit 5 = '1' without bit 0 = '1' and bit 1 = '1' (which excludes bit 2) is rejected with **BAD_PARAMETER**. With a Driver Board that is already powered and kept powered, the reset is done without power-cycling the board.
- Switching between normal USB2LT48_MODE and loopback (re-entering with bit 2 changed) first performs the steps for leaving USB2LT48_MODE, so the Driver Board is powered down and the pins are released before loopback starts.
- Any USB2LT48 opcode other than ChangeOperatingMode and HighOrderWordForNext (i.e. any other configuration opcode, or any opcode >= 0x40) received while NOT in USB2LT48_MODE is rejected with **BAD_MODE** and nothing is changed or driven. As for any error, the remainder of the USB packet is discarded; there is no expected **a** to toggle outside USB2LT48_MODE.

While in USB2LT48_MODE, the original SIMPLE_MODE opcodes should not be used, except where this table allows them. The firmware cannot block them (the stock firmware handles opcodes 0x00..0x20 before the extension sees them), so the shim must obey these rules:

```plaintext
| Opcode           | In USB2LT48_MODE
|:-----------------|:------------------
| 0x10..0x1F       | Allowed. Reads only.
| 0x20             | Allowed. Delay only, no pins touched.
| 0x01             | FORBIDDEN. Writes port D, including PD1 (Driver Board power).
| 0x02             | FORBIDDEN. Rewrites the GPIF idle control, re-enabling CTL0..2 against PA0/1/3.
| 0x0C             | FORBIDDEN. Changes the data bus (port B) direction.
| 0x0D             | FORBIDDEN. Changes port D directions (Driver Board power and detect lines).
| 0x0E             | FORBIDDEN. Changes control line directions via the GPIF idle control.
| 0x0F             | FORBIDDEN. Feature register: written to EEPROM, and changing DirectIo also flips IOD.7.
| 0x00, 0x03..0x0B | Not needed. Avoid.
```

### 4.5. The USB2LT48 Opcode Encoding

**Low Opcode bit Permutations** where 2 MSBs are zero ( cc == 00 )

```plaintext
|  binary  | interpretation
|---------:|:----------------
| 0000eeee | USB2LPT: Write to  emulated port, Base + (binary)eeee
| 0001eeee | USB2LPT: Read from emulated port, Base + (binary)eeee
| 0010nnnn | USB2LPT: Higher-Level Functions
|          |
|          | Configuration Opcodes.
|          |
| 0011afff | Configuration Opcodes. General Form.
| 0011a000 | HighOrderWordForNext     (WORD) See section **Busy Duration Timeout**
| 0011a001 | ChangeOperatingMode      (WORD) See section **Preparing for LabTool-48 requests**
| 0011a010 | BusyDurationTimeout      (WORD) See section **Busy Duration Timeout**
| 0011a011 | AssertionCheckIgnoreBits (WORD) See section **Assertion Testing**
| 0011a100 | AssertionCheckPeriod     (WORD) See section **Assertion Testing**
| 0011a101 | AssertionCheckCounter    (WORD) See section **Assertion Testing**
| 0011a110 | LoopbackBusyDuration     (WORD) See section **Preparing for LabTool-48 requests**, Loopback
| 0011a111 | (undefined) 
```

**High Opcode bit Permutations** where 2 MSBs are not zero ( cc != 00 )

```plaintext
| bitfield |
| 76543210 | ( cc != 00 )  Data Transfer Operation
|---------:|:--------------------------------------
| cc------ | Command Mode options
| --nn---- | Receive Nibble options
| ----a--- | Abort bit
| -----rrr | Receive Schedule
```

**"cc"** Command Mode options. There are three defined values. The contructed opcode is an "executive" opcode if (**cc** != 00) 

```plaintext
| cc------ | Description
|---------:|:------------------------
| 00------ | this permutation is allocated for USB2LPT protocol and configuration operations
| 01------ | Not_Command_Bytes (All "Default Mode" bytes)
| 10------ | One_Command_Byte
| 11------ | All_Command_Bytes
```

**"nn"** Receive Nibble Options

```plaintext
| --nn---- | ( cc != 00 ) Description
|---------:|:-------------------------
| --00---- | Receive Nothing
| --01---- | Receive Least Significant Nibble
| --10---- | Receive Most  Significant Nibble
| --11---- | Receive Byte
```
The **Receive Nibble Options** selects WHICH nibbles are retrieved but not IF or WHEN they are retrieved. See **Receive Schedule** for details on which read opportunities are acted on and how. If a nibble is not required to be read, it's bits will be filled with '1' bits in any byte returned.

**"a"** Abort bit. See section 4.3, Abort Recovery.

```plaintext
| ----a--- | ( cc != 00 ) Description
|---------:|:-------------------------
| ----0--- | PC has been in abort state "0" since the most recent abort occured
| ----1--- | PC has been in abort state "1" since the most recent abort occured
```

**"rrr"** Receive Schedule

There are various ways the PC deals with incomming bytes. A new byte potentially becomes available after each data strobe is generated and the Busy signal returns low. The following options give the FX2 specific instructions on what to do at each read opportunity. The "over" column in the table refers to "overlapping" operations - the data readable from the LT48 before the operation specified by the opcode generates any strobes. It is potentially needed and unread from a previous operation. for schedules showing "read" in this column the overlapp byte is appended to **InBytes** and returned to the PC. The "last" column is an instruction on what to do after the final strobe is generated. If there are no strobes specified in the operation (Strobe_Count == 0), the "over" byte is also the "last" byte: for the Final schedules (FinalSkip, FinalWait, FinalTest, FinalRead) the FX2 waits for Busy to clear, as for any "over" byte, and then applies the "last" action to that byte. So with Strobe_Count == 0, FinalSkip and FinalWait wait for the LT48 to become idle, FinalTest tests the byte the LT48 presents, and FinalRead reads it. For the other schedules the "last" column is ignored when Strobe_Count == 0; their "over" column applies as usual. The "mid" column is a instruction on what to do at read opportunities between two consecutive strobes generated by this operation. if there is less than two strobes, this column is ignored. 

```plaintext
| -----rrr | over |  mid | last | Symbolic_Name
|---------:|:----:|:----:|:----:|:--------------
| -----000 | wait | wait | skip | FinalSkip
| -----001 | wait | wait | wait | FinalWait
| -----010 | wait | wait | test | FinalTest
| -----011 | wait | wait | read | FinalRead
| -----100 | read | read | skip | OverlappedSkip
| -----101 | read | read | wait | OverlappedWait
| -----110 | wait*| test*| test*| ArrayTest
| -----111 | wait | read | read | ArrayRead
(*) - ArrayTest "over"lapp byte may be "test"ed if AssertionCheckCounter == AssertionCheckPeriod. a rare use case.
(*) - ArrayTest "test" bytes are only "wait"ed on, not read, when periodic testing is configured and the strobe is not the end of a vector (the counter has not reached AssertionCheckPeriod).

| code | Description
|:----:|:-----------
| over | This is any byte available to be read, once the Busy flag clears but before any strobe for this operation is generated.
| mid  | These are bytes able to be read between data stobes. Less than two strobes means no "mid" read opportunities.
| last | This is the final byte available to be read after the last data strobe. With zero strobes, the Final schedules take the "over" byte as the "last" byte (see above).
|      |
|      | After a data strobe is generated ...
| skip | Return immediately
| wait | Poll for not Busy, waiting for the operation to complete but do not collect, test or return any data
| test | Apply the assertion tests to this byte. Normally nothing is returned. The operation terminates if the test fails - returning the errant byte. (ArrayTest returns one byte in every reply instead: section 4.2, "The ArrayTest reply byte".)
| read | Read the data byte from the LT48, append it to InBytes[] and return it to the PC
```

### 4.6. ReturnCode values

```plaintext
|  val | Symbolic Name | Description
|-----:|:--------------|:-------------
| 0x00 | SUCCESS       | Success. operation ran to normal completion.
| 0x01 | ASSERT_FAILED | An assertion test failed
| 0x02 | BAD_OPCODE    | An opcode has been sent by the PC that is not defined in this specification.
| 0x03 | BAD_PARAMETER | An illegal parameter value was specified.
| 0x04 | BAD_PACKING   | Sizes of various packet components do not make sense, or the reply would not fit (section 4.7.2). The operation is not executed.
| 0x05 | BUSY_TIMEOUT  | Busy Duration has exceeded specified limit.
| 0x06 | BAD_MODE      | A USB2LT48 opcode other than ChangeOperatingMode or HighOrderWordForNext was received while not in USB2LT48_MODE.
| 0x07 | NO_DRIVER_BOARD | Driver Board not detected (PD0 does not follow nStrobe): at power-up by ChangeOperatingMode, or later by the monitoring (section 4.4.1). Power left off, or switched off.
| 0x08 | LT48_UNPOWERED  | Driver Board present but no powered LT48 detected (PD2 low): at power-up by ChangeOperatingMode (power left off), or later by the monitoring (section 4.4.1; Driver Board stays powered).
| 0x09 | EXTENSION_CORRUPT | ChangeOperatingMode with CHECK_EXTENSION: the CRC over the extension's code does not match (section 4.4.1). The Driver Board has been switched off; nothing else was done.
| 0x0A | LT48_RESET_FAILED | ChangeOperatingMode with LT48_RESET: no attempt was confirmed by the LT48's boot time (section 4.4.1). The Driver Board stays powered.
| 0x0B | SEQUENCE_ERROR | The SequenceNumber is not the expected one: an earlier USB packet was lost (section 4.3). The operation is not executed.
```

### 4.7. The USB2LT48 packet formats

This section describes the USB packet formats sent between the PC and the FX2 remote processor. Packets sent from the PC to the FX2 are sent over USB Pipe 0 to FX2 End Point 2 on the FX2. Packets sent from the FX2 to the PC are sent over USB Pipe 1 from FX2 End Point 6.

#### 4.7.1. Configuration packets

```plaintext
| Offset | FieldName      | (PC to FX2) Description
| ------:|:---------------|:-------------------------
|      0 | Opcode         | Configuration Opcode (Bits[7:4] == '0011'), bit 3 is the **a** bit, **fff** identifies configuration option to set
|      1 | SequenceNumber | Counts up by 1 for each USB2LT48 packet (section 4.3). Copied from request into response, used to associate responses with requests.
|      2 | ConfigOptLSB   | Least Significant Byte value to be written
|      3 | ConfigOptMSB   | Most  Significant Byte value to be written
```

```plaintext
| Offset | FieldName      | (FX2 to PC) Description
| ------:|:---------------|:-----------------------
|      0 | ReturnCode     | SUCCESS or BAD_OPCODE or BAD_PARAMETER or SEQUENCE_ERROR, or for ChangeOperatingMode also NO_DRIVER_BOARD or LT48_UNPOWERED. If not SUCCESS, this will signal an abort condition.
|      1 | SequenceNumber | Copied into response from request, used to associate responses with requests.
```

The configuration and data transfer packets share the same first two fields (Opcode or ReturnCode, then SequenceNumber), so every USB2LT48 reply identifies the request it belongs to.

#### 4.7.2. Data Transfer Packets

No USB2LT48 packet may cross a USB packet boundary. There may be several USB2LT48 (including USB2LPT) packets in a single USB packet. All the responses for all the USB2LT48 packets in a single USB packet must fit in a single USB response packet. USB2LT48 Response packets can exceed the size of request packets. Care must be taken when packing operations into USB packets. It is the requester's, i.e. shim DLL's responsibility to ensure that all responses will fit in their USB packet. A single data transfer reply can hold at most 254 **InBytes**, because **PacketLength** is one byte and also counts **StrobeCount**. Before executing an operation, the FX2 works out the largest reply it could produce (from **StrobeCount** and the **Receive Schedule**) and checks it against both limits: 254 **InBytes**, and the space left in the current reply packet. If either would be exceeded, the operation is not executed: no strobe is produced, the reply carries **ReturnCode** **BAD_PACKING** and **StrobeCount** 0, and the usual abort follows (section 4.3). A correctly working shim DLL never causes this error.

**Mixing with USB2LPT operations.** USB2LPT (SIMPLE_MODE) operations may be placed in the same USB packet as USB2LT48 operations, unless forbidden in USB2LT48_MODE (section 4.4.1). Their contract is unchanged from the USB2LPT protocol (section 3.2): a read returns one raw byte with no header and no SequenceNumber, and a write returns nothing. Their reply bytes appear in the reply packet in request order, between the USB2LT48 replies, so the shim locates them by parsing the reply packet in the order of its requests. As before, they rely on the USB link alone for delivery. A reply packet that contains only USB2LPT read replies carries no SequenceNumber and can only be matched to its request by order. If the FX2 discards the remainder of a USB packet (section 4.3), USB2LPT operations in that remainder are discarded too and return nothing.

```plaintext
| Offset | FieldName      | (PC to FX2) Description
| ------:|:---------------|:-------------------------
|      0 | Opcode         | (cc != 00). i.e. >= 0x40 - Data Transfer Operation
|      1 | SequenceNumber | Counts up by 1 for each USB2LT48 packet (section 4.3). Copied from request into response, used to associate responses with requests.
|      2 | PacketLength   | Length of this packet, not including Opcode, SequenceNumber or PacketLength fields.
|      3 | StrobeCount    | The number of strobes this operation will produce if no abort occurs.
|    ... | OutBytes[]     | array of bytes to send, one for each strobe. (PacketLength-1) bytes.
```

if StobeCount is greater than the length of OutBytes, the last of OutBytes will be re-transmitted
if StobeCount is less than the length of OutBytes, the first excess of OutBytes will be used to pre-condition the data bus, any other excess OutBytes will be silently discarded.
An operation with a non-zero StrobeCount needs at least one OutByte. With StrobeCount 0, OutBytes may be empty (PacketLength 1). A PacketLength of 0, a non-zero StrobeCount without OutBytes, or OutBytes running past the end of the USB packet are rejected with **BAD_PACKING**.

The largest number of **InBytes** an operation can return, used for the reply size checks above, depends only on its **Receive Schedule** and **StrobeCount** (S). Every failed assertion test ends the operation, so a test schedule returns at most one byte.

```plaintext
| Receive Schedule              | Largest number of InBytes
|:------------------------------|:--------------------------
| FinalSkip, FinalWait          | 0
| FinalTest, FinalRead          | 1
| OverlappedSkip, OverlappedWait| S, but at least 1
| ArrayTest                     | 1 (always exactly 1 once executed, section 4.2)
| ArrayRead                     | S
```

```plaintext
| Offset | FieldName      | (FX2 to PC) Description
| ------:|:---------------|:-------------------------
|      0 | ReturnCode     | See section "ReturnCode values" for possibile values.
|      1 | SequenceNumber | Copied into response from request, used to associate responses with requests.
|      2 | PacketLength   | Length of this packet, not including ReturnCode, SequenceNumber or PacketLength fields
|      3 | StrobeCount    | The number of strobes actually produced before any abort occured
|    ... | InBytes[]      | array of bytes read from the LT48 as required by the **Receive Schedule**.  (PacketLength-1) bytes.
```

## 5. The Shim DLL

This section records the architecture of the DLL as written. `shim/README.md` has the details.

### 5.1. Structure

The shim DLL has three layers:

- **Interception layer.** Receives the application's calls on the WinDriver device (`\\.\WINDRVR`): CreateFileA / CreateFileW, DeviceIoControl and CloseHandle, and dispatches the WinDriver IOCTLs of [1].
- **Core.** Translates each kernel plug-in call (a TransferType with its LtTransfer_t data, see [1]) into USB2LT48 operations, and the replies back into the results the application expects. The core is plain C with no dependency on how it was called or on the transport, so it can be tested on its own (see `docs/notes/test-plan.md`).
- **Transport.** Sends USB packets to the FX2 and collects the replies (section 2: OUT-only writes, a pool of IN-only reads, matching by SequenceNumber). Test transports can replace it.

### 5.2. Two ways to use the DLL

**Shim mode.** A small shim loader starts LT48WDR.exe with the DLL loaded into it, then asks the DLL to install its hooks.

- Loading the DLL never installs hooks by itself. The loader calls the export **U48_InstallHooks** after injection (DWORD WINAPI, one LPVOID parameter that is ignored, so it can be started as a thread). This also keeps hook installation out of DllMain.
- Only the import table of LT48WDR.exe is patched: the entries for CreateFileA (and CreateFileW, if imported), DeviceIoControl and CloseHandle. The device-library DLLs are not hooked: the application gives them wrapper functions for the driver, and they are not expected to call the driver directly.
- Each hook handles a call only if it concerns the WinDriver device (a CreateFile on `\\.\WINDRVR`, or a handle the DLL issued, see 5.3). Everything else is passed to the original Windows function unchanged.

The shim loader is `usb2lt48_run.exe`; usb2lt48_setup installs a copy without a console beside the application, under the application's name, and the Start menu shortcut points to it. Without a program name it starts LT48WDR.exe or DatamanWDR.exe from its own folder. Its options set the DLL's environment variables (5.8, section 2) for that one start, so a shortcut can carry them:

| Option              | Sets                         |
|:--------------------|:-----------------------------|
| `--log FILE`        | USB2LT48_LOG                 |
| `--capture FILE`    | USB2LT48_CAPTURE             |
| `--extension FILE`  | USB2LT48_EXTENSION           |
| `--force-firmware`  | USB2LT48_FORCE_FIRMWARE=1    |
| `--passthrough`     | USB2LT48_PASSTHROUGH=1       |

**Normal-DLL mode.** Any program can load the DLL with LoadLibrary and call it directly, without the loader. The DLL exports its own versions of the Windows calls used on the old driver, with **identical signatures**: same parameters, WINAPI calling convention, return values and SetLastError codes. Code written for the old WinDriver kernel driver then works with the DLL after renaming these calls:

| Windows call    | DLL export                 |
|:----------------|:---------------------------|
| CreateFileA     | U48_CreateFileA            |
| CreateFileW     | U48_CreateFileW            |
| DeviceIoControl | U48_DeviceIoControl        |
| CloseHandle     | U48_CloseHandle            |

The hooks of shim mode are thin wrappers around these same exports, so both modes run identical code, and recorded application traffic can be replayed through the plain DLL.

Programs written for the shim can also call **U48_SetOptions** (DWORD options; returns the options in force before) before their first KP_OPEN. The only option so far is **U48_OPTION_NO_LT48_RESET** (0x00000001): the first session does not reset the LT48 (5.7). The application never calls it.

### 5.3. Handles

U48_CreateFileA / U48_CreateFileW on `\\.\WINDRVR` return a real Windows handle to the NUL device (`\\.\NUL`, opened non-inheritable), so the application can pass it to any Windows function without harm. The DLL keeps a table of the handles it issued.

- U48_DeviceIoControl and U48_CloseHandle act on a handle only if it is in the table, and pass any other handle to the Windows function.
- U48_CloseHandle removes the handle from the table **before** closing the NUL handle, because Windows may reuse the handle value at once.
- If such a handle is closed some other way (for example with the plain CloseHandle in normal-DLL mode), its table entry goes stale. Before using a handle from the table, the DLL may check that it still refers to the NUL device (NtQueryObject, available on Windows XP). In normal-DLL mode the caller must close the handle with U48_CloseHandle.
- A duplicate made with DuplicateHandle is not in the table; calls on it reach the real NUL device and fail harmlessly.

### 5.4. Restrictions

- **No OVERLAPPED.** U48_DeviceIoControl fails with ERROR_NOT_SUPPORTED if lpOverlapped is not NULL; every call completes before it returns. The application never passes one. FILE_FLAG_OVERLAPPED in CreateFile is accepted and ignored, because the application opens `\\.\WINDRVR` with that flag.
- **Windows XP and later**, as in section 2: only functions available on XP are linked; newer ones are looked up at run time with a fallback.

### 5.5. Status register images

Some transfer types of [1] return a status register image ("O5" or "5B": transfer types 16/32, 17/33, 1C/38 and 3D) in the layout of a legacy PC parallel port: **Busy** inverted in bit 7, the selected **BackData** nibble in bits 6..3, and bits 2..0 undefined. The shim DLL builds this image from the data it receives from the FX2 and sets **bits 2..0 to '1'**, as most legacy parallel ports and the stock USB2LPT firmware (with DirectIo off) do. The application is not known to use these bits, and returning ones does no harm. The FX2's own port D bits 2..0 (Driver Board detection and power) are never passed through.

### 5.6. Transfer types that do not load the data bus

Transfer types 12/2E (receive bytes) do not load the data bus: [1] expects the outgoing data register to have been loaded by a previous transfer. Every USB2LT48 data transfer operation carries at least one OutByte, so for these transfer types the shim DLL sends the last byte it put on the data bus, which it keeps for this purpose. In normal operation this rewrites the value already there and changes nothing. Even if it does cause transitions on the data lines, they have no effect until the next strobe, when the expected value is in place.

### 5.7. Resetting the LT48

The shim DLL hard-resets the LT48 with ChangeOperatingMode **LT48_RESET** (section 4.4.1), keeping a powered Driver Board powered:

- **When the first session of a process opens** (the first KP_OPEN), with the entry into USB2LT48_MODE, so the application does not depend on the state an earlier program left the LT48 in. A program that set **U48_OPTION_NO_LT48_RESET** (5.2) is not reset, so it can build on what an earlier run of it set (the LT48 debugging tool does). A later session of the same process (KP_OPEN after the last KP_CLOSE) does not reset it: the old driver did not touch the LT48 at KP_OPEN, and what the application loaded into it (soft opcodes, an FPGA configuration) must survive. If the first reset could not be made (no Driver Board), the next session tries it. Re-entering the mode after a fault (a lost reply, a USB fault, EXTENSION_CORRUPT) does not reset the LT48 again.
- **When the application resets it.** [1] drives nReset through bit 1 of the printer port's control register (base + 2; bit 1 = '1' drives the pin low), with IOCTL_26_SLEEP to time the pulse. The shim DLL keeps the last byte written to the control register with IOCTL_02/03 (WP_BYTE). When bit 1 goes from '0' to '1' (nReset asserted: the pin's falling edge, on which the LT48 starts its own reset, LabTool-48 parallel interface specification, section 5.3), it resets the LT48 before the IOCTL returns. Holding nReset and releasing it do nothing, so the length of the application's pulse does not matter. The base address is taken from TT 0E/2A, or else from KP_OPEN's LTPortSpec_t, or else from the card lock (IOCTL_55). The application is not known to use this; it would appear as these IOCTL calls.

After each confirmed reset, the shim DLL (or the LT48 server) writes 38h to the LT48's internal RAM 0Ch with **LABTOOL_OP_53** (53, AA, 55, 0C, 00, 38). This works around a fault in the LT48's firmware: disconnecting a ground relay (**LABTOOL_OP_1D**) adds one to the EEPROM word whose address is there, and nothing sets that address between power-on and the first relay connect (LabTool-48 parallel interface specification, section 8). No relay's counter uses words 38h and 39h. If the write fails, the LT48 is reset once more and the write is not repeated.

If the reset is not confirmed (**LT48_RESET_FAILED**), the DLL tells the user in a message box that the LT48 did not restart and may need to be switched off and on, and carries on in USB2LT48_MODE.

### 5.8. Opening, closing, errors and logging

- **Open.** KP_OPEN finds and claims the adapter (section 2), checks the stock firmware, loads the firmware extension unless the same one is already there, and enters USB2LT48_MODE with DRIVER_POWER and CHECK_EXTENSION. The first session of a process also resets the LT48 (5.7). Without an adapter the user is asked to retry or give up; without the Driver Board or a powered LT48 the session still opens, the user is told, and every transfer tries to enter the mode again.
- **Close.** The last KP_CLOSE, or CloseHandle of the last handle, leaves USB2LT48_MODE: the Driver Board is powered down and the pins return to the stock firmware. An application that exits without either is handled the same way when the DLL is unloaded.
- **Errors.** BUSY_TIMEOUT and ASSERT_FAILED are returned as the old driver returns them ([1]). Every other FX2 ReturnCode, a lost reply and a reply that does not match are returned to the application as a timeout at the wait where the transfer stopped, as a pulled parallel cable would look. The session then enters USB2LT48_MODE again before the next transfer (except after LT48_UNPOWERED). An **unrecoverable** USB disconnect during a transfer is handled the same way. A disconnect is unrecoverable when any of these holds:
  - the FX2 lost its state: the extension has to be loaded again after a power loss, or EXTENSION_CORRUPT;
  - the replies do not account for every packet in flight (SEQUENCE_ERROR, or a packet sent during the dropout that cannot be accounted for);
  - the adapter does not come back: the user chose Ignore (shim DLL), or 3 s passed (Linux LT48 server, TENTATIVE).

  Any other disconnect is recovered and the transfer carries on (Dropouts, below). An adapter that disappears while no transfer runs is reconnected without asking.
- **Halted pipes.** If a bulk transfer fails, or a receive times out while a reply waits in the FX2 (EP6CS, 0xE6A5, not empty) and still does not arrive, while the adapter answers control requests, the shim DLL takes the pipe for halted (section 4.4.1, "Reconnecting"). It sets DISCON (keeping RENUM and NOSYNSOF as they are) only if the extension it manages is hooked in, at version 0.28 or later, on the known stock firmware build (section 2), and handles the adapter's departure as an unplug: the adapter is reconnected as after a bumped cable, and the transfer carries on (Dropouts, below). Otherwise the transfer fails as before.
- **Dropouts.** If the adapter leaves the bus during a transfer and comes back with the extension still loaded (no power loss: a bumped cable that only broke the USB link, or the reconnection for a halted pipe), the FX2 has kept running: every packet it took has run, or runs, to its end, and the replies wait in it (section 4.4.1, "Reconnecting"). The transfer then carries on where it was, without entering the mode again: the replies to the packets in flight are read in order, and a packet whose sending failed is sent again only if it never reached the FX2. That is the case when no reply to it comes and the FX2's request endpoint is empty (EP2CS, 0xE6A3, EMPTY set), because the stock firmware frees a request's buffer only after it has run the request and committed its reply. The SequenceNumbers check the result: a packet lost or run twice gives SEQUENCE_ERROR, and the transfer fails as under Errors. A reply that arrives twice (the same bytes as the one before) is dropped. The application sees the transfer complete; the user is not told, because nothing was lost. The shim DLL waits for the adapter as after any loss (2 s, then it asks); the LT48 server on Linux waits up to 3 s (TENTATIVE) during the transfer. If the adapter comes back with a fresh FX2 (the extension had to be loaded again), or the replies do not account for every packet, the transfer fails as under Errors and the LT48 may be left in the middle of a command.
- **Logging.** With the environment variable `USB2LT48_LOG` set to a file name, the DLL logs every IOCTL and TransferType with its parameters and results. With `USB2LT48_CAPTURE` set to a file name, it also writes a capture in pcapng with the same events, their buffers and the USB packets. Both also record device names other than `\\.\WINDRVR` that the application opens, which go to Windows unchanged, and the IOCTLs sent on them. With `USB2LT48_PASSTHROUGH=1` the DLL takes nothing over: `\\.\WINDRVR` goes to the real driver and its calls are recorded the same way, so that captures from the original driver and from the shim can be compared. The shim loader's `--log` and `--capture` options set these for one start (5.2). Log and capture files are appended to: one header line, or one pcapng section, per process.
- **Version.** The DLL, the shim loader and usb2lt48_setup carry a Windows version resource: MAJOR.MINOR.BUILD, where BUILD is the number of commits in the project's history, and as text also the commit and the version of the bundled extension, e.g. `1.0.137 (fe64ef8), extension 0.27`. The log's first line gives the same text, so a log or capture names the build that wrote it.

## Changes since 1.1

- **Relay counter address** (section 5.7): after each LT48 reset, the LT48's
  internal RAM 0Ch is set to 38h, a work-around for a fault in its firmware.

## Changes in 1.1 (2026-12-08)

Since 1.0 (2026-12-03):

- **One program per adapter** (section 2): the shim DLL and the tools
  claim an adapter with a named semaphore per device instance ID before
  opening it.
- **Several adapters** (section 2): how the shim DLL chooses an adapter,
  remembered per user and program in the registry; adapters without a
  Driver Board are passed over.
- **Full speed** (section 2): each IN-only read is exactly one packet, 64
  bytes at full speed, told by USBCS; replaces the TENTATIVE rule about
  replies of exactly the packet size.
- **USB suspend** (section 4.4.1, extension 0.29): in USB2LT48_MODE the
  pull-up transistor is off, and a powered Driver Board is switched off
  while the bus is suspended and on again after it, as the undriven lines
  gave the LT48 a strobe nobody sent.
- **Reconnecting** (section 4.4.1, extension 0.28): DISCON set by the PC
  makes the extension reconnect the FX2, the way out of a halted pipe.
- **Halted pipes, dropouts and unrecoverable faults** (section 5.8): when
  the shim DLL reconnects, how a transfer carries on after the adapter
  briefly left the bus, and which faults look to the application like a
  pulled parallel cable.
