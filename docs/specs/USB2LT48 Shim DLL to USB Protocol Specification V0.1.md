# USB2LT48 Shim DLL to USB Protocol Specification V0.1
USB2LT48 Project. Sean Gallagher. 2026.

The **LabTool-48** (LT48) is a production grade chip programmer produced by *Advanced Equipment Corporation (AEC) Taiwan*. It has been sold under various brands and model numbers.
The LT48 interfaces to and is controlled by a personal computer running (obselete versions of) the Microsoft Windows operating system.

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

**Method 3**. HID access is extremely limited. packets must fit in 8 bytes and are bandwidth limited. This would be fine to toggle a few IOs but we need high bandwidth.

**Method 4**. Direct Driver access seems to be the best option for us.

The USB2LPT project has several "Releases". These are not simple bug fixes or feature additions. Each release is built around a different microcontroller. We will use USB2LPT "Release 1.7". This supports USB High Speed. It uses the Cypress EZ-USB CY7C68013A-56LFXC microcontroller which uses the "FX2LP" core or simply **FX2**. It contains a 8051 ISA core clocking at 48 MHz. Instructions execute in a small number of clock cycles, compared to the 12-cycle units of the original 8051, so code runs much faster. It bootloads it's firmware from an external I2C EEPROM, up to 16K bytes, which can be reprogrammed. The EEPROM specified on the schematic is 8K bytes. The EEPROM on the board purchased by the author is 16K bytes. Less than 4K is used for the "factory" firmware.

The USB2LPT adapter devices have USB vendor / product strings of "USB\VID_16C0&PID_06B3&MI_00". The USB2LPT windows installer causes the "usb2lpt[.ntx86|.ntamd64].sys" kernel driver to be loaded when the device is inserted. The kernel driver creates a "\\\\.\LPTn" parallel port for user space applications to open. An unprogrammed FX2 device will be at "USB\VID_04B4&PID_8613"

The documented [3] method of opening the device.

    HANDLE hAccess;
    
    for (int n=9; n; n--) {	// try backwards
        TCHAR DevName[12];
        wsprintf(DevName,"\\\\.\\LPT%u",n);
        hAccess = CreateFile(DevName,GENERIC_READ|GENERIC_WRITE,0,NULL,OPEN_EXISTING,0 /* FILE_FLAG_OVERLAPPED ? */,0);
        if (hAccess!=INVALID_HANDLE_VALUE) goto found;
     }
     hAccess = 0;
     found:

The property page DLL way of opening the device with Win32 API.

    TCHAR dev_ID[200],dev_interface[MAX_PATH];
    PDEVINST pdid; // passed to EnumPropPages() in PSP_PROPSHEETPAGE_REQUEST.DeviceInfoData parameter

    if (CM_Get_Device_ID(pdid->DevInst,dev_ID,elemof(dev_ID),0)!=CR_SUCCESS) {
        return false;
    }
    // DEFINE_GUID(Vlpt_GUID,0x97F76EF0L,0xF883,0x11D0,0xAF,0x1F,0x00,0x00,0xF8,0x00,0x84,0x5C);
    // == ntddpar.h: GUID_DEVINTERFACE_PARALLEL - any IEEE1284.4 parallel port
    if (CM_Get_Device_Interface_List((LPGUID)&Vlpt_GUID,
         device_ID,dev_interface,elemof(dev_interface),0)!=CR_SUCCESS) {
        return false;
    }
    S->dev=CreateFile(dev_interface,GENERIC_READ|GENERIC_WRITE,
          FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_EXISTING,0,0);
    if (S->dev==INVALID_HANDLE_VALUE) {
        S->dev=0;	// hier: 0 = kein Handle
        return false;
    }

Devguid.h: DEFINE_GUID( GUID_DEVCLASS_PORTS,               0x4d36e978L, 0xe325, 0x11ce, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 );
Cfgmgr32.h
Use config manager API (Cfgmgr32.h) ...
    CM_Get_Device_ID_List_Size
    CMAPI CONFIGRET CM_Get_Device_ID_ListA(
        [in, optional] PCSTR  pszFilter,
        [out]          PZZSTR Buffer,
        [in]           ULONG  BufferLen,
        [in]           ULONG  ulFlags
    );


**USB2LT48 method (adopted; implemented in `tools/usb2lpt_probe`).** Opening every `\\.\LPTn` in turn and probing it is not acceptable: it sends USB2LPT-private IOCTLs to ports served by other drivers. LPT names are also unreliable: the driver creates its `\DosDevices\LPTn` link from its own instance count, independently of the name the Ports class installer shows. (On the development PC, Device Manager shows "h#s USB to LPT converter (LPT3)", but the device opens as `\\.\LPT1`.) Instead, the adapter is found with SetupAPI (setupapi.h), without talking to any device until the right one is identified.

**Supported Windows versions:** Windows XP (32-bit) and later. XP is the last version on which the original LT48 software ran with its own driver, so it is the most likely test platform. The shim may therefore only link functions that exist on XP. Newer functions (for example CancelIoEx, or the DEVPKEY property functions CM_Get_Device_Interface_Property and CM_Get_DevNode_Property, all Vista and later) may only be used if looked up at run time with a working fallback. The discovery steps below use only functions available on XP:

1. **SetupDiGetClassDevs** with the driver's interface class GUID (Vlpt_GUID = GUID_DEVINTERFACE_PARALLEL) and DIGCF_PRESENT | DIGCF_DEVICEINTERFACE, then **SetupDiEnumDeviceInterfaces**. This also lists real parallel ports.
2. For each interface: **SetupDiGetDeviceInterfaceDetail**, which returns the interface path and the device it belongs to, then **SetupDiGetDeviceRegistryProperty** with **SPDRP_SERVICE**. Keep only devices whose service is **"usb2lpt"** (the AddService name in usb2lpt.inf). This identifies the kernel-mode driver without opening anything.
3. Check the first hardware ID (SetupDiGetDeviceRegistryProperty with **SPDRP_HARDWAREID**): it must be USB\VID_16C0&PID_06B3&**REV_4620** or **REV_4621**. USB2LPT.SYS also serves adapters built on other chips (PIDs 06B4, 06B5, 06B6, and PID 06B3 with REV_0513 for the AVR version). These are rejected with a message saying the adapter is not the FX2 (CY7C68013A) version.
4. Open the **device interface path** with CreateFile, not an LPT name.
5. Read the XRAM from 0x0000 (IOCTL_VLPT_XramRead) and check the firmware fingerprint: LJMP (0x02) at 0x0000, firmware date 2011-09-22 (bytes 0x36 0x3F at 0x0006) and the RESUME interrupt routine at 0x0033 (0xC2 0xDC 0x32). This is needed because the older EZ-USB AN2131 firmware (USB2LPT.A51) shares VID, PID and REV with the FX2 version. A mismatch gives a message saying the adapter does not run the firmware USB2LT48 is built for.

Each step has its own error message, so a user with the wrong adapter is told so instead of the software "just not working". Confirmed on the development adapter: REV_4621, fingerprint matches.

The firmware date can be read and displayed as follows (from [3]):

    // Read the 8051 XRAM or ATmega flash address 6 where you get the firmware date as FAT date.
    // If this fails, this is not a USB2LPT.
    #include "usb2lpt.h"
    WORD addr = 6;
    WORD date = 0;		// Date as FAT date
    DWORD BytesRet;
    if (DeviceIoControl(hAccess,IOCTL_VLPT_XramRead,&adr,sizeof(adr),&date,sizeof(date),&BytesRet,NULL)) {
        // this is a USB2LPT device of any version! Check firmware date .. and the firmware date can be made visible using
        FILETIME ft;
        DosDateTimeToFileTime(date,0,&ft);
        SYSTEMTIME st;
        FileTimeToSystemTime(&ft,&st);
        TCHAR s[20];		// the string buffer where the date is put
        GetDateFormat(LOCALE_USER_DEFAULT,0,&st,NULL,s,20);
    } else {
        // this is a standard parallel port or something else
    }

**Extension version (TENTATIVE).** The USB2LT48 firmware extension stores its version next to the firmware date, so both can be read with one **IOCTL_VLPT_XramRead** of 5 bytes at address 0x0006:

```plaintext
| Address | Size | Contents
|--------:|-----:|:-------------------------
| 0x0006  | WORD | Stock USB2LPT firmware date (FAT date, little-endian)
| 0x0008  | WORD | USB2LT48 extension version (little-endian)
| 0x000A  | BYTE | Check byte: low byte of the version XOR 0xA5
```

The stock firmware does not initialize 0x0008..0x002D (the firmware image has a gap there), so after power-up these bytes hold whatever the RAM contains. The check byte guards against random contents being taken for a version. The extension counts as loaded only if the check byte matches AND the hook at 0x002F has been patched (it reads 0xD3 0x22, the stock `SETB C; RET`, otherwise). The loader writes the code first, then the version and check byte, and patches 0x002F last. Addresses from 0x000B upward are 8051 interrupt vectors and stay free in case the extension uses timer interrupts.

The shim must confirm that the extension is loaded before sending any opcode >= 0x21. The stock firmware silently discards those and sends no reply, so the shim's read of the reply would never complete.

The usb2lpt.sys driver implements the IOCTLs listed in the table below, but only one is of significance here. IOCTL_VLPT_OutIn is the primary method of sending and receiving protocol packets to and from the FX2. The kernel driver (usb2lpt.sys) takes the DeviceIoControl(), lpOutBuffer, if provided, and sends it to the FX2 over USB pipe 0 to USB endpoint 2. if DeviceIoControl is provided with lpInBuffer, the driver reads any returned packet on USB pipe 1 from USB endpoint 6 into that buffer. If the outgoing buffer is greater than the maximum USB packet size, the DeviceIoControl() call returns with an error (STATUS_INVALID_PARAMETER). If the incoming buffer is smaller than the next incomming packet, bytes are dropped??. It is best to always provide a buffer that can contain the maximum packet size. If the DeviceIoControl() lpBytesReturned parameter is given, the driver sets the USBD_SHORT_TRANSFER_OK flag in the USB request packet, but otherwise does nothing differently.

**OVERLAPPED io is supported (tested 2026-11-23, `usb2lpt_probe --overlapped`).** Open the device with FILE_FLAG_OVERLAPPED and pass an OVERLAPPED structure to each DeviceIoControl() call. IOCTL_VLPT_OutIn returns ERROR_IO_PENDING and completes later. Several requests can be in flight at once, and replies pair with requests in submission order (8 in flight, 296 requests, no mismatch), provided every request that asks for a reply gets exactly one reply packet. Keeping requests in flight hides most of the USB round trip:

```plaintext
| Requests in flight | Packet of 1 status read | Packet of 60 status reads
|-------------------:|:------------------------|:--------------------------
|                  1 | 111..117 us per packet  | 479 us per packet
|                  2 |  56..57 us              | 351 us
|                  4 |  36..38 us              | 351 us
|                  8 |  28..31 us              | 351 us
```

Small packets gain from a deep queue because the host's turnaround (~100 us) dominates. Large packets are limited by the FX2 from a depth of 2: one packet is processed while the next waits in the FX2's second endpoint buffer. Fitting both series gives a fixed cost of **~26 us per packet** on the FX2 plus **~5.4 us per stock opcode**. Conclusion for the shim: pack as much as possible into each packet, and keep 2 to 4 packets in flight.

The driver has **no cancel routine**: CancelIoEx() cannot cancel a pending request. A request whose reply never comes (for example an opcode >= 0x21 sent to the stock firmware, which discards it silently) can only be finished with **IOCTL_VLPT_AbortPipe** on the IN pipe. **Warning:** the driver uses the pipe number passed to IOCTL_VLPT_AbortPipe as an array index without a range check. Only 0 (OUT) or 1 (IN) may ever be passed; any other value can crash Windows. **Second driver bug:** for this IOCTL the driver checks the *output* buffer length (it must be >= 4 bytes) although it reads the pipe number from the *input* buffer and never uses the output buffer. Without a 4-byte dummy output buffer the call fails with error 87 (invalid parameter).

Recovery tested (`usb2lpt_probe --overlapped-abort`): a request whose reply never comes stays pending, CancelIoEx() has no effect, and IOCTL_VLPT_AbortPipe(1) finishes it with error 995 (ERROR_OPERATION_ABORTED). Normal requests work again afterwards. Until the abort, the stuck request is the oldest pending IN, so the **next reply that arrives is given to it** and every later reply is one request late. The shim must therefore never carry on after a missing reply: abort the IN pipe first, then resynchronize. If the abort itself fails, the process cannot close the handle (it hangs) until the adapter is unplugged.

**Decoupled requests and replies (tested 2026-11-23, `usb2lpt_probe --overlapped`, test E).** IOCTL_VLPT_OutIn also works with only an OUT buffer (a pure write) or only an IN buffer (a pure read). The shim can therefore send requests as OUT-only calls and collect replies with a pool of IN-only reads posted in advance, matching replies to requests by **sequence number** instead of by which read they land in. A missing reply then shows up as a gap in the sequence numbers rather than shifting all later replies, and IOCTL_VLPT_AbortPipe is only needed at shutdown to collect the reads still posted. Test result: a pool of 4 reads, each with a 512-byte buffer; 200 replies of 1 to 512 bytes, each completed on its own with exactly the right length, and AbortPipe(IN) finished all 4 posted reads at shutdown.

Rules for the read buffers:

- Each IN-only read uses a buffer of **exactly one maximum packet size** (512 bytes at high speed). The driver always sets USBD_SHORT_TRANSFER_OK on this path, so the read completes on the first short packet, or when a full 512-byte packet fills it. It never waits for more data.
- A buffer **larger** than one packet must not be used: a reply of exactly 512 bytes would then neither be short nor fill the buffer, and the read would wait for the next packet.
- If the adapter runs at **full speed** (maximum packet 64 bytes), a 512-byte buffer would wait after a reply of exactly 64 bytes. **TENTATIVE:** to keep one buffer size safe at both speeds, the firmware extension either never sends a reply of exactly the maximum packet size, or follows such a reply with a zero-length packet.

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

The USB2LPT API documentation defines Opcodes bytes over the range 0x00..0x24, but the source code for Version 1.7 implements only up to and including Opcode 0x20. Higher opcodes are redirected to a user-defined opcode handler. Opcodes 0x00..0x0F encode writes to the emulated io address space, Opcodes 0x10..0x1F encode reads from the emulated io address space. Opcode 0x20 is a short delay with a 8-bit duration specifying the number of 4us increments. To err on the side of caution, we reserve all opcodes up to 0x2F for functions defined by the USB2LPT project. We define our own custom opcodes over the range 0x30..0xFF. These are documented in section 4.1 below.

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
| ----0000 | Wait. Parameter n gives n+1 delay loop passes of ~1.33us each (measured; the USB2LPT source comments say 1us or 4us)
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

**Higher-Level Functions** (opcode 0x20..??) are two bytes, an opcode followed by a parameter byte, and nothing is returned (for currently defines operations).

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

A feature of the LT48 system is the ability to check assertions. These may be used for program verification or logic test vectors. When an opcode is specified with a **Receive Schedule** value of **FinalTest** or **ArrayTest**, The FX2 compares bits in the received data from the LT48 with an expected bit pattern and if the received bits are not as expected, the received byte giving rise to the failed assertion is appended to **InBytes** and returned to the PC, **ReturnCode** is set to **ASSERT_FAILED**  and an abort sequence, described below, is initiated. 

The actual assertion test takes place in the LT48 FPGA. The FPGA reports pass/fail bits. It is these pass/fail bits that the FX2 is verifying. Not all bits need to be pass/fail bits. By default, only the least significant bit is valid but this can be specified explicitly. The **AssertionCheckIgnoreBits** command provides a mask of bits to include in the assertion check. For any '1' bits in **AssertionCheckIgnoreBits**, the corresponding bit in the data received from the LT48 is NOT a pass/fail bit and is ignored in the assertion test. If the assertion test fails, i.e. one or more pass/fail bits is '0' - false, the ignored bits will also be sent to the PC exactly as they were received from the LT48. i.e. The **AssertionCheckIgnoreBits** do not mask the returned data, only the check itself. The configuration commands take 16 bit value parameters. The upper 8 bits of **AssertionCheckIgnoreBits** will be ignored, but should be sent as '1's. 

The **Receive Nibble Options** field specified in the opcode should be set such that any bits required for an assertion test are actually read. The FX2 does not enforce this. Any nibbles not read from the LT48 will be filled with '1's. As such, assertion testing bits that are not actually read will never lead to a failed assertion test. 

For a **Receive Schedule** of **ArrayTest**, the assertion test need not occur on every byte read from the LT48, but instead may be performed periodically. Periodic checks are requested with two configuration commands **AssertionCheckPeriod** and **AssertionCheckCounter**. Only after each **AssertionCheckPeriod** generated data strobes to the LT48 will a byte be read and assertion tested. An **AssertionCheckPeriod** of one is the default. It requests that every byte read from the LT48 be assertion tested. An **AssertionCheckPeriod** of zero is non-sensical, especially if Strobe-Count is non-zero. Such an operation could never finish. The FX2 will respond to an **AssertionCheckPeriod** of zero with a **ReturnCode** of **BAD_PARAMETER** and initiate an abort sequence. 

The number of generated strobes before the first assertion test can also be specified with the **AssertionCheckCounter** operation. By default the assertion test data strobe counter is initialized to zero whenever an **AssertionCheckPeriod** is specified. If both are to be specified, **AssertionCheckPeriod** must be specified before **AssertionCheckCounter**. The counter increments after each data strobe and when it reaches **AssertionCheckPeriod**, the assertion check is performed and the counter is reset to zero. specifying an **AssertionCheckCounter** equal to **AssertionCheckPeriod** means that the value readable before the first strobe is generated has a pending assertion test. This may be useful for recovering from a timeout of a previous assertion testing operation. Specifying an **AssertionCheckCounter** greater than **AssertionCheckPeriod** is illegal and will cause the FX2 to abort with a **ReturnCode** of **BAD_PARAMETER**.

### 4.3. Abort Recovery

 The high level transfer types from [1] may be represented as several operations from this protocol. These operations can be bundled into USB packets together and even queued with several USB packets "in flight" at any given time. If an error occurs and a transfer needs the be aborted, this can be managed with the **a** bit. The **a** bits written to operation packets are initially "0". When the the PC receives an error report that the transfer will be aborted, it stops sending that transfer and toggles it's **a** state, such that any new transfers will be sent with the opposite **a** bit. When a situation arises where a transfer needs to be abandoned, the remote processor sends an error message informing the PC that it is aborting and discards all operation packets received with the same **a** bit as the aborted operation. All operation packets bundled into a USB packet must have the same **a** bit value.

### 4.4. Configuration

Configuration settings are changed with configuration opcodes and associated packets. Configuration options are write only. Each opcode is followed by two bytes. If the opcode is undefined below, an abort is initiated with a **ReturnCode** of **BAD_OPCODE**. If the parameter value is illegal, an abort is initiated with a **ReturnCode** of **BAD_PARAMETER**. Otherwise, the configuration is changed and **ReturnCode** is set to **SUCCESS**. The FX2 will continue processing operations. The 
**HighOrderWordForNext** setting must immediately preceed the word it extends. It resets to zero after any other operation. It will produce a **SUCCESS** **ReturnCode**.

#### 4.4.1. Preparing for LabTool-48 requests

The **ChangeOperatingMode** configuration option prepares or undoes the hardware configuration needed for executing USB2LT48 requests. Its parameter WORD is a set of flags:

```plaintext
|  bit  | Name          | Meaning
|------:|:--------------|:-------------------------
|     0 | USB2LT48_MODE | '1' = enter "USB2LT48_MODE" and prepare for requests with opcodes >= 0x40.
|       |               | '0' = return to normal "SIMPLE_MODE" (stock USB2LPT behaviour).
|     1 | DRIVER_POWER  | '1' = detect and power up the Driver Board. Only valid together with bit 0 = '1'.
|       |               | '0' = Driver Board unpowered.
| 15..2 | (reserved)    | Must be '0'. Any '1' here is rejected with BAD_PARAMETER and nothing is changed.
```

**TENTATIVE** list of actions. More initialization is expected to be added here as the firmware develops.

Entering USB2LT48_MODE (bit 0 = '1'):

1. Port D (PD0..PD7) all inputs. This removes the stock firmware's simulated ground pins on PD0..PD2 and leaves PD1 (Driver Board power) off.
2. All signals towards the LT48 set to their idle level: Data 1-8 (port B) = 0xFF, nStrobe, nReset, BackMux and nCommand high.
3. Take ownership of the control lines from port A (see [4], footnote 3): first disable the CTL0..2 outputs (GPIF idle control), then make PA0, PA1 and PA3 outputs. CTL0..2 and PA0/1/3 are wired to the same pins and must never drive at the same time.
4. LEDs off by making PA4 and PA5 inputs (never drive them high, see [4], footnote 1).
5. Drive port B and the control lines push-pull, overriding the stock firmware's open-collector emulation. The feature register (port +407h) can enable this emulation (bits OCData and OCControl, stored in EEPROM; both were found set on the development adapter). With it, those outputs only drive low and float when high. The Driver Board provides the open-collector outputs, so the FX2 side must drive both levels. The feature register itself is not written.
6. All other configuration options reset to their defaults: **BusyDurationTimeout**, **AssertionCheckIgnoreBits**, **AssertionCheckPeriod**, **AssertionCheckCounter**, **HighOrderWordForNext**.
7. The expected abort bit **a** is reset to '0'.

Powering the Driver Board (bit 1 = '1', after the steps above). See [4] section 5 for the electrical background:

1. With PD0..PD2 as inputs, toggle nStrobe and check that PD0 follows it, in both directions and several times (allow >= 10us settling through the 100K resistor). If not: **ReturnCode** = **NO_DRIVER_BOARD**, power stays off.
2. Check that PD2 reads high (powered LT48 on the far side). If not: **ReturnCode** = **LT48_UNPOWERED**, power stays off.
3. Make PD1 a high output and wait >= 2ms for the supply to settle.

Leaving USB2LT48_MODE (bit 0 = '0'), or clearing bit 1:

1. All signals towards the LT48 to their idle level (high).
2. PD1 low (Driver Board power off), then wait >= 2ms. If only bit 1 was cleared, stop here.
3. Release the control lines: PA0, PA1, PA3 back to inputs, then CTL0..2 back to the stock firmware's idle configuration.
4. Restore the remaining stock firmware state (port D directions, LEDs, the open-collector emulation as set in the feature register) so that SIMPLE_MODE opcodes behave as they did before.

Corner cases:

- Entering USB2LT48_MODE while already in it repeats the full initialization and returns **SUCCESS** (or a power-up error code). This lets a new session start cleanly after the application crashed without leaving the mode.
- Leaving USB2LT48_MODE while not in it does nothing and returns **SUCCESS**.
- Bit 1 = '1' with bit 0 = '0' is rejected with **BAD_PARAMETER**.
- Any opcode >= 0x40 received while NOT in USB2LT48_MODE is rejected with **BAD_MODE** and nothing is driven.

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
| 0011ffff | Configuration Opcodes. General Form.
| 00110000 | HighOrderWordForNext     (WORD) See section **Busy Duration Timeout**
| 00110001 | ChangeOperatingMode      (WORD) See section **Preparing for LabTool-48 requests**
| 00110010 | BusyDurationTimeout      (WORD) See section **Busy Duration Timeout**
| 00110011 | AssertionCheckIgnoreBits (WORD) See section **Assertion Testing**
| 00110100 | AssertionCheckPeriod     (WORD) See section **Assertion Testing**
| 00110101 | AssertionCheckCounter    (WORD) See section **Assertion Testing**
| 00110110 | (undefined) 
| 00110111 | (undefined) 
| 00111000 | (undefined) 
| 00111001 | (undefined) 
| 00111010 | (undefined) 
| 00111011 | (undefined) 
| 00111100 | (undefined)
| 00111101 | (undefined) 
| 00111110 | (undefined) 
| 00111111 | (undefined)
```

**High Opcode bit Permutations** where 2 MSBs are not zero ( cc != 00 )

```plaintext
| bitfield |
| 76543210 | ( cc != 00 )  Data Transfer Operation
|---------:|:--------------------------------------
| cc------ | Command Mode options
| --nn---- | Receive Nibble options
| ----a--- | Acknowledge bit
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

**"a"** Acknowledge bit. See the section on error recovery.

```plaintext
| ----a--- | ( cc != 00 ) Description
|---------:|:-------------------------
| ----0--- | PC has been in acknowledge state "0" since the most recent abort occured
| ----1--- | PC has been in acknowledge state "1" since the most recent abort occured
```

**"rrr"** Receive Schedule

There are various ways the PC deals with incomming bytes. A new byte potentially becomes available after each data strobe is generated and the Busy signal returns low. The following options give the FX2 specific instructions on what to do at each read opportunity. The "over" column in the table refers to "overlapping" operations - the data readable from the LT48 before the operation specified by the opcode generates any strobes. It is potentially needed and unread from a previous operation. for schedules showing "read" in this column the overlapp byte is appended to **InBytes** and returned to the PC. The "last" column is an instruction on what to do after the final strobe is generated. If there are no strobes specified in the operation (Strobe_Count == 0), this column is ignored. The "mid" column is a instruction on what to do at read opportunities between two consecutive strobes generated by this operation. if there is less than two strobes, this column is ignored. 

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
(*) - ArrayTest "test" bytes may be "wait"ed on and not read if periodic testing is configured and a test is not due.

| code | Description
|:----:|:-----------
| over | This is any byte available to be read, once the Busy flag clears but before any strobe for this operation is generated.
| mid  | These are bytes able to be read between data stobes. Less than two strobes means no "mid" read opportunities.
| last | This is the final byte available to be read after the last data strobe. Zero strobes means no "last" read opportunity.
|      |
|      | After a data strobe is generated ...
| skip | Return immediately
| wait | Poll for not Busy, waiting for the operation to complete but do not collect, test or return any data
| test | Apply the assertion tests to this byte. Normally nothing is returned. The operation terminates if the test fails - returning the errant byte.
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
| 0x04 | BAD_PACKING   | Sizes of various packet components do not make sense.
| 0x05 | BUSY_TIMEOUT  | Busy Duration has exceeded specified limit.
| 0x06 | BAD_MODE      | A USB2LT48 opcode (>= 0x40) was received while not in USB2LT48_MODE.
| 0x07 | NO_DRIVER_BOARD | ChangeOperatingMode: Driver Board not detected (PD0 does not follow nStrobe). Power left off.
| 0x08 | LT48_UNPOWERED  | ChangeOperatingMode: Driver Board present but no powered LT48 detected (PD2 low). Power left off.
```

### 4.7. The USB2LT48 packet formats

This section describes the USB packet formats sent between the PC and the FX2 remote processor. Packets sent from the PC to the FX2 are sent over USB Pipe 0 to FX2 End Point 2 on the FX2. Packets sent from the FX2 to the PC are sent over USB Pipe 1 from FX2 End Point 6.

#### 4.7.1. Configuration packets

```plaintext
| Offset | FieldName      | (PC to FX2) Description
| ------:|:---------------|:-------------------------
|      0 | Opcode         | Configuration Opcode (Bits[7:4] == '0011'), **ffff** identifies configuration option to set
|      1 | ConfigOptLSB   | Least Significant Byte value to be written
|      2 | ConfigOptMSB   | Most  Significant Byte value to be written
```

```plaintext
| Offset | FieldName      | (FX2 to PC) Description
| ------:|:---------------|:-----------------------
|      0 | ReturnCode     | SUCCESS or BAD_OPCODE or BAD_PARAMETER, or for ChangeOperatingMode also NO_DRIVER_BOARD or LT48_UNPOWERED. If not SUCCESS, this will signal an abort condition.
```

#### 4.7.2. Data Transfer Packets

No USB2LT48 packet may cross a USB packet boundary. There may be several USB2LT48 (including USB2LPT) packets in a single USB packet. All the responses for all the USB2LT48 packets in a single USB packet must fit in a single USB response packet. USB2LT48 Response packets can exceed the size of request packets. Care must be taken when packing operations into USB packets to ensure that responses will fit in their USB packet.

```plaintext
| Offset | FieldName      | (PC to FX2) Description
| ------:|:---------------|:-------------------------
|      0 | Opcode         | (cc != 00). i.e. >= 0x40 - Data Transfer Operation
|      1 | SequenceNumber | Opaque value copied from request into response, used to associate responses with requests.
|      2 | PacketLength   | Length of this packet, not including Opcode, SequenceNumber or PacketLength fields.
|      3 | StrobeCount    | The number of strobes this operation will produce if no abort occurs.
|    ... | OutBytes[]     | array of bytes to send, one for each strobe. (PacketLength-1) bytes.
```

if StobeCount is greater than the length of OutBytes, the last of OutBytes will be re-transmitted
if StobeCount is less than the length of OutBytes, the first excess of OutBytes will be used to pre-condition the data bus, any other excess OutBytes will be silently discarded.

```plaintext
| Offset | FieldName      | (FX2 to PC) Description
| ------:|:---------------|:-------------------------
|      0 | ReturnCode     | See section "ReturnCode values" for possibile values.
|      1 | SequenceNumber | Opaque value copied into response from request, used to associate responses with requests.
|      2 | PacketLength   | Length of this packet, not including ReturnCode, SequenceNumber or PacketLength fields
|      3 | StrobeCount    | The number of strobes actually produced before any abort occured
|    ... | InBytes[]      | array of bytes read from the LT48 as required by the **Receive Schedule**.  (PacketLength-1) bytes.
```