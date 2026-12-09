# The LabTool-48, Application to Legacy Device Driver Interface Specification 1.0
USB2LT48 Project. Sean Gallagher. 2026.

The **LabTool-48** (LT48) is a production grade chip programmer produced by *Advanced Equipment Corporation (AEC) Taiwan*. It has been sold under various brands and model numbers.
The LT48 interfaces to and is controlled by a personal computer running (obsolete versions of) the Microsoft Windows operating system.

The LT48 software supplied by the manufacturer has several components, two of which are a Windows "User space" application program "LT48WDR.exe" and a Windows "Kernel space" device driver. The device driver in turn consists of several modules. This document specifies the interface between the application program and the device driver. The supplied device driver can no longer run on modern versions of Windows. 

This document has been produced by reverse engineering the LT48 system and is not in any way, an "offical" specification. This information is provided as-is, on a best-guess basis. No fitness for any purpose is implied and no legal liability is assumed.
The intention here is that this information might be used to interface existing LT48 devices to modern operating systems, thus enabling the continued use of these devices.

## 1. Introduction

The LT48 application controls the LT48 programmer via direct port access to a standard parallel port. (The port is standard, the protocol is not). The x86 architecture, as applied by the Windows operating system does not allow user space programs to perform direct port access and so a device driver is needed. The application requests the device driver to perform various functions using request data structures documented below. These requests operate at a higher level than basic port reads and writes. By reimplemeting these requests, the supplied application and all associated third-party design information can continue to be used on a newer operating system.

## 2. Windows API Entry Points

### 2.1. CreateFile()

The CreateFile() function is called to obtain a handle to the device driver. The driver is identified by name **"\\\\.\WINDRVR"**.

[CreateFile()](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilea)

    #include <handleapi.h>
    #include <fileapi.h>

    HANDLE drvhand;
    drvhand = CreateFileA("\\\\.\\WINDRVR",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,0,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,0);

### 2.2. DeviceIoControl()

The DeviceIoControl() function is called to make specific requests to the driver. This will typically be called many times over the lifespan of the driver handle. Specific dwIoControlCode codes used will be described in a section below.

[DeviceIoControl()](https://learn.microsoft.com/en-us/windows/win32/api/ioapiset/nf-ioapiset-deviceiocontrol)

    #include <ioapiset.h>

    DeviceIoControl(drvhand,dwIoControlCode,inBufPtr,inBufLen,outBufPtr==NULL,outBufLen==0,*outBufUsed==&dummy,*overlapped==NULL)


### 2.3. CloseHandle()

The device handle can be properly disposed of by calling CloseHandle()

[CloseHandle()](https://learn.microsoft.com/en-us/windows/win32/api/handleapi/nf-handleapi-closehandle)

    #include <handleapi.h>

    CloseHandle(drvhand)


## 3. Driver Framework IO Control Codes

The LT48 device driver is built using the "WinDriver V5.05b" framework from "Jungo". This section describes the IO control codes (IOCTLs) used by the LT48 application which are defined by the WinDriver framework.

The order of sections below follows the order the IOCTLs are called by the application

    #define <devioctl.h>

    #define DEVTYPE_WINDRVR  (0x8000 +   5432)
    #define FUNCTION_WINDRVR (0x0800 + 0x0101)
    #define WINDRVR_IOCTL(n) CTL_CODE( DEVTYPE_WINDRVR, FUNCTION_WINDRVR + (n), METHOD_NEITHER, FILE_ANY_ACCESS )

    #define IOCTL_02_INOUT_PORT                 WINDRVR_IOCTL(0x02)     /* 0x9538240F - 3.9 */
    #define IOCTL_03_INOUT_PORT_MACRO           WINDRVR_IOCTL(0x03)     /* 0x95382413 - 3.9 */
    #define IOCTL_0F_WINDRIVER_VERSION          WINDRVR_IOCTL(0x0F)     /* 0x95382443 - 3.1 */
    #define IOCTL_1A_KP_OPEN                    WINDRVR_IOCTL(0x1A)     /* 0x9538246F - 3.4 */
    #define IOCTL_1B_KP_CLOSE                   WINDRVR_IOCTL(0x1B)     /* 0x95382473 - 3.6 */
    #define IOCTL_1C_KP_CALL                    WINDRVR_IOCTL(0x1C)     /* 0x95382477 - 3.5 */
    #define IOCTL_26_SLEEP                      WINDRVR_IOCTL(0x26)     /* 0x9538249F - 3.8 */
    #define IOCTL_2A_CARD_UNLOCK_V40            WINDRVR_IOCTL(0x2A)     /* 0x953824AF - 3.7 */
    #define IOCTL_51_DO_LICENSE                 WINDRVR_IOCTL(0x51)     /* 0x9538254B - 3.2 */
    #define IOCTL_55_CARD_LOCK_V50              WINDRVR_IOCTL(0x55)     /* 0x9538255B - 3.3 */

### 3.1. IOCTL_0F_WINDRIVER_VERSION

The **IOCTL_0F_WINDRIVER_VERSION** IOCTL returns the framework driver version. The LT48 application expects to receive a (dwVer) version number greater than or equal to 505(decimal). The application ignores the cVer field. The buffer passed is allocated and must be freed by the caller. The information returned will remain valid for as long as the driver handle is open. 

    typedef struct {                /* WinDriver: WD_VERSION */
        DWORD      dwVer;           /* e.g 505. (Major_Version * 100) + (Minor_Version * 1) */
        UBYTE      cVer[100];       /* 100 bytes (decimal), e.g. "WinDriver V5.05b Jungo (c)2002 Build Date: Oct 21 2003 X86" */
    } WD_VERSION;

    WD_VERSION buffer_framework;

    DeviceIoControl(IOCTL_0F_WINDRIVER_VERSION,drvhand,buffer_framework,sizeof(buffer_framework))

### 3.2. IOCTL_51_DO_LICENSE

The **IOCTL_51_DO_LICENSE** IOCTL enables specific parts of the WinDriver framework that the LT48 application uses. The value passed is an obfuscated set of capabilities. The encoding has not been deduced. This is not relevant for a blank-slate reimplemetation.

    const unsigned char buffer_license[108] = "6b##<hexadecimal string redacted>###24.Advantech Equipment Corp";
    DeviceIoControl(IOCTL_51_DO_LICENSE,drvhand,buffer_license,sizeof(buffer_license))

### 3.3. IOCTL_55_CARD_LOCK_V50

The **IOCTL_55_CARD_LOCK_V50** IOCTL tells the framework what hardware resources we intend to access. If we subsequently attempt to access resources we have not explicitly requested, the framework will block the request. This is not relevant for a blank-slate reimplementation.

Note: this does not exclude other system drivers that are not built on top of the WinDriver framework from accessing the resources.

For the sake of documention, the LT48 application requests access to the LPT base address, the status port and the (STANDARD) control port. It does NOT request the EXTENDED control port, even though it does attempt to write to it. That write is bound to fail. Probably a bug.

The LT48 application also requests access to the ancient timer registers used to make beeps on the very early PCs. It would be doing everyone a favour by ignoring these requests.

The buffer passed is a WinDriver **WD_CARD_REGISTER** structure (177 DWORDs, 708 bytes). Field names and order are those of Jungo's public documentation of WD_CARD_REGISTER, WD_CARD and WD_ITEMS. Jungo's documentation does not give the value of WD_CARD_ITEMS or the size of the WD_ITEMS union for V5.05; the values below follow from the 177-DWORD buffer and the 7-DWORD item records the application writes.

    #define WD_CARD_ITEMS  20               /* follows from the buffer size */

    #define ITEM_IO        3                /* ITEM_TYPE value used by the application */

    typedef struct {                        /* WinDriver: WD_ITEMS, 7 DWORDs */
        DWORD      item;                    /* ITEM_TYPE: ITEM_IO for every item the application passes */
        DWORD      fNotSharable;            /* 1 = exclusive access */
        union {                             /* WinDriver: WD_ITEMS::I, 5 DWORDs in V5.05 */
            struct {                        /* WinDriver: WD_ITEMS::I::IO */
                DWORD  pAddr;               /* first I/O address (KPTR in Jungo's header; 32 bits here) */
                DWORD  dwBytes;             /* number of I/O addresses */
                DWORD  dwBar;               /* PCI only: 0 */
            } IO;
            DWORD      dwUnion[5];          /* size of the union in V5.05; the other members (memory, interrupt, bus) are not used by the application */
        } I;
    } WD_ITEMS;

    typedef struct {                        /* WinDriver: WD_CARD, 141 DWORDs */
        DWORD      dwItems;                 /* number of items used */
        WD_ITEMS   Item[WD_CARD_ITEMS];
    } WD_CARD;

    typedef struct {                        /* WinDriver: WD_CARD_REGISTER, 177 DWORDs */
        WD_CARD    Card;                    /* resources to lock */
        DWORD      fCheckLockOnly;          /* 1 = only check whether the resources could be locked */
        DWORD      hCard;                   /* returned: handle of the locked resources, 0 = failed */
        DWORD      dwOptions;               /* 0 */
        CHAR       cName[32];               /* name of card */
        CHAR       cDescription[100];       /* description */
    } WD_CARD_REGISTER;

    WD_CARD_REGISTER resourceDescriptors_LPT = (
        ( 1,                                /* dwItems */
          ( ( ITEM_IO, 1, 0x378, 3, 0 ) )   /* exclusive, 378h..37Ah */
        ),
        0, 0, 0, "", ""
    );
    WD_CARD_REGISTER resourceDescriptors_speaker = (
        ( 3,
          ( ( ITEM_IO, 0, 0x42, 1, 0 ),
            ( ITEM_IO, 0, 0x43, 1, 0 ),
            ( ITEM_IO, 0, 0x61, 1, 0 ) )
        ),
        0, 0, 0, "", ""
    );

    DeviceIoControl(IOCTL_55_CARD_LOCK_V50,drvhand,&resourceDescriptors_LPT,sizeof(resourceDescriptors_LPT))

**Expected result.** The IOCTL shall succeed (DeviceIoControl returns TRUE) and shall return a **non-zero hCard**. The application tests hCard, not the DeviceIoControl return value: with hCard 0 it treats the port as unavailable and does not go on to IOCTL_1A_KP_OPEN. Jungo's documentation shows hCard == 0 as a failed lock, and hCard = 1 as the answer to a successful fCheckLockOnly check. Nothing is actually locked by a reimplementation; any non-zero value will do, and the application passes it back unchanged to IOCTL_2A_CARD_UNLOCK_V40 (section 3.7).

### 3.4. IOCTL_1A_KP_OPEN

The LT48-specific kernel code is contained in a loadable "plugin". This is installed by the framework using an IOCTL. There is a separate plugin for each parallel port, that appear identical except for a base address. 

    const unsigned char LT48_P1[] = "LTKP1"; /* LPT1 device driver plugin */
    const unsigned char LT48_P2[] = "LTKP2"; /* LPT2 device driver plugin */
    const unsigned char LT48_P3[] = "LTKP3"; /* LPT3 device driver plugin */

    typedef struct LTPortSpec_s {
        DWORD      PortIoBaseAddress;   /* 378h, 3BCh or 278h */
        DWORD      PortInitialTimeout;  /* microsecionds */
    } LTPortSpec_t, *LTPortSpec_p;

    typedef struct {                  /* WinDriver: WD_KERNEL_PLUGIN */
        DWORD      hKernelPlugIn;     /* returns the plugin handle here */
        POINTER_32 pcDriverName;      /* "LTKP1", "LTKP2" or "LTKP3" */
        POINTER_32 pcDriverPath;      /* == 0 */
        POINTER_32 pOpenData;         /* LTPortSpec_p - opaque to WinDriver framework, passed to plugin */
    } WD_KERNEL_PLUGIN;
    /* Note: current Jungo documentation declares the two names as in-line arrays
       (CHAR cDriverName[], cDriverPath[]). In V5.05 as used by LT48WDR they are
       32-bit pointers, hence the "pc" (pointer to char) names used here. */

    struct LTPortSpec_s PortOne = ( 0x378, 20000 );
    WD_KERNEL_PLUGIN PluginOne = ( 0, LT48_P1, 0, &PortOne);

    DWORD ltkp;

    DeviceIoControl(IOCTL_1A_KP_OPEN, drvhand, &PluginOne, sizeof(PluginOne))
    ltkp = PluginOne.hKernelPlugIn;

### 3.5. IOCTL_1C_KP_CALL

The **IOCTL_1C_KP_CALL** IOCTL invokes a specific entry point in the Labtool-48 plugin. Many TransferType(s) have been defined, these will be specified in a later section.

    typedef struct {                    /* WinDriver: WD_KERNEL_PLUGIN_CALL */
        DWORD      hKernelPlugIn;       /* handle to the plugin returned by IOCTL_1A_KP_OPEN */
        DWORD      dwMessage;           /* the TransferType. Important! this selects the type of transfer. See below */
        POINTER_32 pData;               /* LtTransfer_p - see section "Kernel Plugin (KP) Transfer Types" below */
        DWORD      dwResult;            /* the plugin's return code */
    } WD_KERNEL_PLUGIN_CALL;

    DeviceIoControl(IOCTL_1C_KP_CALL,drvhand,(WD_KERNEL_PLUGIN_CALL *)p,sizeof(WD_KERNEL_PLUGIN_CALL))

### 3.6. IOCTL_1B_KP_CLOSE

The **IOCTL_1B_KP_CLOSE** IOCTL closes the Kernel Plugin - i.e. the LTKPn Labtool driver. This call passes the same structure that was passed to **IOCTL_1A_KP_OPEN**. The first member of the structure is the plugin handle.

    DeviceIoControl(IOCTL_1B_KP_CLOSE, drvhand, (WD_KERNEL_PLUGIN *)p, sizeof(WD_KERNEL_PLUGIN))

### 3.7. IOCTL_2A_CARD_UNLOCK_V40

The **IOCTL_2A_CARD_UNLOCK_V40** IOCTL releases the system resources used by the application. This call passes the same WD_CARD_REGISTER structure that was passed to **IOCTL_55_CARD_LOCK_V50** (section 3.3), with the hCard returned by that call. The IOCTL shall succeed (DeviceIoControl returns TRUE); nothing is returned in the structure.

    DeviceIoControl(IOCTL_2A_CARD_UNLOCK_V40,drvhand,&resourceDescriptors_LPT,sizeof(resourceDescriptors_LPT))

### 3.8. IOCTL_26_SLEEP

The **IOCTL_26_SLEEP** IOCTL exposes the Windows kernel KeDelayExecutionThread() function to user space. dwMicroSeconds used in the application is 100000 or more. emulating this does not require a very fast timer. It seems to be only used to time a pulse on the reset pin of the interface - which seems to be zombie code anyway. This probably isn't necessary at all.

    typedef struct {            /* WinDriver: WD_SLEEP */
        DWORD   dwMicroSeconds; /* microseconds */
        DWORD   dwOptions;      /* 0 = busy wait, SPIN_KeStallExecutionProcessor. (WinDriver: SLEEP_NON_BUSY selects a non-busy sleep) */
    } WD_SLEEP;

    DeviceIoControl(IOCTL_26_SLEEP,drvhand,(WD_SLEEP *)p,sizeof(WD_SLEEP))

### 3.9. IOCTL_02_INOUT_PORT, IOCTL_03_INOUT_PORT_MACRO

The application uses the **IOCTL_02_INOUT_PORT** IOCTL to set the mode of the parallel port once the ports have been locked. This is not necessary to emulate. This call is also used to make beeps on very old PC hardware. This seems highly inappropriate. just dont. The kernel plugin also uses these IOCTLs to access the hardware io ports. **IOCTL_03_INOUT_PORT_MACRO** is not used by the user-space application but IS used by the kernel plugin, it allows several WD_TRANSFER structures to be passed as an array. 

Performs IO port acesses

    typedef struct {            /* WinDriver: WD_TRANSFER */
        DWORD   cmdTrans;       /* RP_BYTE (0x0A) read port byte, WP_BYTE (0x0D) write port byte */
        DWORD   dwPort;         /* the port address to access */
        DWORD   dwBytes;        /* 1 for single access. the number of times to access */
        DWORD   fAutoinc;       /* always zero */
        DWORD   dwOptions;      /* always zero */
        DWORD   Data;           /* byte in or out (WinDriver: union, Data.Byte) */
    } WD_TRANSFER;
    /* Note: this field order (cmdTrans first, then dwPort) is as observed in
       LT48WDR with WinDriver V5.05 and is correct for this application.
       Current Jungo documentation lists the port (pPort) BEFORE cmdTrans.
       The discrepancy is known; follow the order above, not the Jungo docs. */

    DeviceIoControl(IOCTL_02_INOUT_PORT,      drvhand,(WD_TRANSFER *)p, 1 * sizeof(WD_TRANSFER))
    DeviceIoControl(IOCTL_03_INOUT_PORT_MACRO,drvhand,(WD_TRANSFER *)p, N * sizeof(WD_TRANSFER))

## 4. Kernel Plugin (KP) Transfer Types

The Kernel Plugin (KP) defines many "transfer types" (T.T.). The specific transfer type to use, specified as a small integer ID number, is passed in WD_KERNEL_PLUGIN_CALL.dwMessage which determines how to interpret the LtTransfer_t structure. The LtTransfer_t structure itself is passed in WD_KERNEL_PLUGIN_CALL.pData. All transfer types use the same LtTransfer_t structure but use a subset of the available fields. In general, not all fields of the LtTransfer_t structure will be used or needed for any given transfer type. If an undefined transfer type is requested, error 0x1000 is returned in WD_KERNEL_PLUGIN_CALL.dwResult.

    typedef struct LtTransfer_s { /* exact interpretation of this struct depends on TransferType */
        DWORD      ConfigTimeout_BaseAddr;
        POINTER_32 VersionInfoPtr;      /* WD_VERSION * */
        DWORD      ReturnData_ResumeData;  /* only byte used for ReturnData, only WORD used for ResumeData */
        DWORD      PaddingByte; /* only byte used */
        DWORD      OpcodeByte;  /* only byte used */
        DWORD      ParamByte_1; /* only byte used */
        DWORD      ParamByte_2; /* only byte used */
        DWORD      ParamByte_3; /* only byte used */
        DWORD      unused_20
        POINTER_32 BufferPtr;
        WORD       TestVecSize; /* number of bytes in test vector. */
        WORD       RequestSize; /* number of vectors for vectored transfers, otherwise number of bytes */
        DWORD      CheckFailed; /* BOOL - only single bit used */
        BYTE       CheckBitsActual; /* [OUT] The pattern of bits that failed the Check (Data Byte Read from the LabTool-48) */
        BYTE       CheckBitsIgnore; /* '1' bits block checks for that bit position */
        BYTE       unused_32;   /* it is unclear precisely how big this structure is as it is never malloc'd in the code. */
        BYTE       unused_33;   /* There is just one of these, statically allocated and used for all KP_CALL calls */
        DWORD      unused_34;   /* This is probably just 8-byte alignment and not really part of the structure */
    } LtTransfer_t, *LtTransfer_p;

There are two generations of transfer types, the second generation of transfer types largely re-implement the first generation but return more information in the case of a timeout. This enables the operation to be resumed if desired. Some new transfer types have been added to the second generation to allow for resumption at various possible points of timeout in the sequence of operations.

The first generation transfer type ID numbers lie in the range [0x01,0x1C] inclusive.
The second generation transfer type ID numbers lie in the range [0x1D,0x38] for re-implemented first generation and [0x39,0x45] for extra resumption handlers. The second-generation re-implementations of first generation transfer types have a predictable ID number, that is, the first generation transfer type ID plus 0x1C is the second generation re-implementation of the same function.  

The following table is a "cheat sheet" of all the transfer types. Each transfer type is represented as a three-character column in the table. The transfer types typically involve sending and receiving multiple bytes. During this process, the IO operations follow repeating phases of Polling, Addressing, Reading, Writing and Strobing for each byte. The rows represent phases of the byte transfer. Time progresses moving down the table. The "=" sign is used to draw horizontal lines that indicate the progression of cycles of the phases - strictly a visual aid. If a cell contains a vertical bar "|" or period ".", the corresponding transfer type performs no operation at that point in time, if the cell contains a "|", the transfer type is not complete. In the heading rows, a "." is simply an empty cell. Below the heading rows, cells holding a single letter are comments, written vertically.

Every transfer type, other than the configuration transfer types, start by waiting for not busy and then writing the desired or expected mode to the control port. This frees the user-space application from keeping track of the mode of the interface at any given time. Keeping track of the mode could be difficult in the case of timeouts, where the interface could be left in unexpected states. Changing the mode does not affect any data returned from the previous byte transfer, which may be subsequently collected. This is logically out-of-sequence, the mode for the NEXT transfer is setup BEFORE the data for the PREVIOUS transfer is read. This re-ordering of operations is however inconsequential.

**Row "H1"** is a table heading. A "vv" in this row signals that the transfer type returns data without producing a strobe. These transfers could be used to poll the LT48 without side-effects. A "VV" in this row signals a transfer type that reads data before producing a strobe. These could be used for "overlapped" operations, where a result from a previous transfer is collected and a new transfer started immediately and run while the result from the previous operation is processed.

**Row "H2"** is a table heading. This row shows the transfer type ID numbers for first generation transfers. These transfer types simply return literal 0 if a timeout occurs while polling for not-busy.

**Row "H3"** is a table heading. This row shows the transfer type ID numbers for second generation transfers. These transfer types return different error codes, depending on at what stage the timeout occured. The exact error code returned is specified in the table.

**Row "H4"** is a table heading. This row shows the recommended transfer type to use to resume the operation after a timeout in the second poll loop. If the timeout occurs at the first poll loop, it can be resumed with the same transfer type. A "##" in this row indicates a configuration operation that does not produce activity on the hardware interface. Some transfer types ONLY appear in this row as they are only used to resume other transfers.

**Row "H5"** is a table heading. A "x" in this row indicates that the transfer type is not actually used by the user-space application, as far as can be determined. A "?" in this row indicates that the transfer type "might" be used. Only one version of the user-space application has been analysed. Other versions could use other transfer types. Additionally, libraries of supported devices are implemented as Dynamically Loaded Libraries. These libraries could also use functions that are not used by the main application.

**Row "Pn"** is a Polling phase. A "W" in this row indicates the transfer type polls for not busy at this time. The number/letter after the "W" is the error code returned if a timeout occurs while polling. The letters after "W" represent numbers greater than 9. "A" is timeout 10, "B" is timeout 11, etc. The first generation API ignores this and always returns 0 on timeout.

**Row "An"** is an Addressing phase. A "CM" in this row indicates the transfer type puts the interface into **Command Mode**. A "DM" in this row indicates the transfer type puts the interface into **Default Mode**. In Default mode, command parameters can be sent and received and, if all bytes of a previous command have been handled, subsequent transfers go to and from the FPGA. It is not necessary to transfer command parameters in Default Mode but this seems to be the convention.

**Row "Rn"** is a Reading phase. In this row "8B" indicates that 8 bits are read as two nibbles and returned. "4B" indicates that the least significant nibble is read and returned as byte. "1B" indicates that the least significant bit is read and returned as a byte. "5B" indicates that the status register is read with least significant nibble selected and returned exactly as it appears in the IO address space. Returned bytes are padded with zero bits as required. "8K" in this row indicates that 8 bits are read as two nibbles and placed in **CheckBitsActual**. **CheckBitsIgnore** is used to de-select bits for assertion testing. If any selected bits are "0", the transfer is immediately halted with the location of the failed assertion returned in **RequestSize** and **BufferPtr**. "1K" in this row indicates that only the LSB is read and if it is "0", the transfer is immediately halted with the number of unsent bytes returned in **RequestSize** and **BufferPtr**. Transfers stopped because of failed assertions, return with **CheckFailed** equal to 1, and cannot be resumed as is the case for timeouts. If all assertion tests pass, **CheckFailed** is returned as 0.

**Row "Wn"** is a Writing phase. In this row "CC" indicates that OpcodeByte is written. "C0" indicates that a literal zero is written; the value comes from **OpcodeByte** but the application is known to always set this to zero - a NOP. "P1" indicates that **ParamByte_1** is written, "P2" for **ParamByte_2** and "P3" for **ParamByte_3**. "PP" indicates that **PaddingByte** is written (always 0xD0). "Dn" is the byte pointed to by **BufferPtr** with **RequestSize** bytes remaining. **BufferPtr** is incremented and **RequestSize** decremented as the transfer proceeds.

**Row "Xn"** is a Strobe phase. In this row, "CS" indicates a strobe pulse is generated after the **Command Mode** has been selected. "DS" indicates a strobe pulse is generated after the **Default Mode** has been selected.

**Variable-Length Transfer Types** have "{" indicating the start of the loop and "}" indicating the end of the loop in their table column. They require at least **BufferPtr** and **RequestSize** to be specified to provide an array of storage to work with.

More details of individual transfer types will be given in subsequent sections.

```plaintext
   +-------------------- LabTool-48 - Device Driver Kernel Plugin Transfer Types --------------------+
H1 |  .  .  .  .  .  .  .  .  .  . vv vv vv  .  .  .  .  .  . VV VV  .  .  . VV  .  .  .  .  .  .  . | H1
H2 | 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F 10 11 12 13 14 15 16 17 18 19 1A 1B 1C  .  .  .  . | H2
H3 | 1D 1E 1F 20 21 22 23 24 25 26 27 28 29 2A 2B 2C 2D 2E 2F 30 31 32 33 34 35 36 37 38 39 3A 3B 3C | H3
H4 |  | 25 39 3A 29 26 3B 3C  | 29  |  |  | ## ## 3E 3F 40 ##  |  | 3D 3D 41 42 43 44 45 25 39 26 3B | H4
H5 |  |  x  x  x  |  x  x  x  |  |  |  x  |  x  ?  |  x  |  |  x  |  ?  |  |  |  |  |  |  x  x  x  x | H5 
---|-------------------------------------------------------------------------------------------------|---
P1 |  |  |  |  |  |  |  |  |  |  |  |  |  |  P  T  |  |  |  P W2  |  |  |  |  |  |  |  |  |  |  |  | | P1
A1 |  |  |  |  |  |  |  |  |  |  |  |  |  |  O  I  |  |  |  L DM  |  |  |  |  |  |  |  |  |  |  |  | | A1
R1 |  |  |  |  |  |  |  |  |  |  |  |  |  |  R  M  |  |  |  U 8B  |  |  |  |  |  |  |  |  |  |  |  | | R1
== |  |  |  |  |  |  |  |  |  |  |  |  |  |  T  E  |  |  |  G  |  |  |  |  |  |  |  |  |  |  |  |  | | ==
P2 | W2 W2 W2 W2 W2 W2 W2 W2  |  |  |  |  |  A  O  |  |  |  I  |  | W2  |  |  | W2 W2  |  |  |  |  | | P2
A2 | CM CM CM CM CM CM CM CM  |  |  |  |  |  D  U  |  |  |  N CM  | CM  |  |  | CM CM  |  |  |  |  | | A2
W2 | CC CC CC CC C0 CC CC CC  |  |  |  |  |  D  T  |  |  |  | CC  | CC  |  |  |{Cn C0  |  |  |  |  | | W2
X2 | CS CS CS CS CS CS CS CS  |  |  |  |  |  R  .  |  |  |  V CS  | CS  |  |  | CS{CS  |  |  |  |  | | X2
== | ==  |  |  |  |  |  |  |  |  |  |  |  |  ====  |  |  |  E  =  |  |  |  |  |  |  |  |  |  |  |  | | ==
P3 |  . W3 W4 W5 W6 W7 W8 W9 W2 W2 W2 W2 W2  .  . W2 W2 W2  R  . W2 WD W2 W2 W2 WI WG W2 W2 W2 W2 W2 | P3
A3 |  . DM DM DM DM DM DM DM DM DM DM DM DM  .  . DM DM DM  .  . DM DM DM DM DM  } DM DM DM DM DM DM | A3
R3 |  .  |  |  | 8B  |  |  |  |  | 4B 4B 8B  .  .  {  {  {  .  . 8B 5B  |  {  |  . 8B  {  |  |  |  | | R3
W3 |  . P1 P1 P1  . P1 P1 P1 P1 P1  .  .  .  .  . Dn Dn  |  .  . P1  . P1 Dn PP  .  } Dn P1 P1 P1 P1 | W3
X3 |  . DS DS DS  . DS DS DS DS DS  .  .  .  .  . DS DS DS  .  . DS  . DS DS  |  .  . DS DS DS DS DS | X3
== | =====  |  |  =  |  |  |  =  |  =============  |  |  |  ==========  |  |  |  ====  |  |  |  |  | | ==
P4 |  .  . W3 W4  . W6 W7 W8  . W6  .  .  .  .  . WA WB WC  .  .  .  . WD WE  {  .  . WH W3 W4 W7 W8 | P4
R4 |  .  .  |  |  . 8B  |  |  . 8B  .  .  .  .  .  } 8K 8B  .  .  .  . 5B 1K 8B  .  . 5B  |  |  |  | | R4
W4 |  .  . P2 P2  .  . P2 P2  .  .  .  .  .  .  .  .  }  }  .  .  .  .  .  }  |  .  .  } P2 P2 P2 P2 | W4
X4 |  .  . DS DS  .  . DS DS  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  . DS  .  .  . DS DS DS DS | X4
== | ========  |  ====  |  |  ==============================================  |  ==========  |  |  | | ==
P5 |  .  .  . W3  .  . W6 W7  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  . WF  .  .  .  . W3 W6 W7 | P5
R5 |  .  .  .  |  .  . 8B  |  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  }  .  .  .  .  | 8B  | | R5
W5 |  .  .  . P3  .  .  . P3  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  . P3  . P3 | W5
X5 |  .  .  . DS  .  .  . DS  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  . DS  . DS | X5
== | ====================  |  ===================================================================  | | ==
P6 |  .  .  .  .  .  .  . W6  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  . W6 | P6
R6 |  .  .  .  .  .  .  . 8B  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  .  . 8B | R6
   +-------------------------------------------------------------------------------------------------+
```

### 4.1. Configuration KP transfer types

There are three "internal" transfer types that do not directly communicate with the LT48. These are used for configuration.

#### 4.1.1. TransferType 0E, 2A - Base Address

LtTransfer_t.ConfigTimeout_BaseAddr is the port base address to use. It should map to three byte-wide io registers, a writable data port, a readable status port and a writable control port. The value here replaces the value originally specified in LTPortSpec_t.PortIoBaseAddress, supplied when the plugin was initially opened.
This function attempts to initialize the following LPT registers. These accesses could cause system instability if the base address is not valid. Inconsistently, initially loading the plugin with a port specified in LTPortSpec_t.PortIoBaseAddress does NOT initialize any port registers.

| IO address space Register     | val. | Description
| :---------------------------- | ---: | :---
| ExtendedControlRegister (ECR) | 0x15 | "Standard Mode", "ECP Interrupt Bit", "ECP Service Bit", "FIFO Empty" 
| ControlRegister (CR)          | 0x04 | LT48 "Default Mode"

WD_KERNEL_PLUGIN_CALL.dwResult returns 1 on success, i.e. always. There is no validation, it does not seem able to fail.

#### 4.1.2. TransferType 0F, 2B - Timeout

LtTransfer_t.ConfigTimeout_BaseAddr is the timeout to use in microseconds. It replaces the value originally specified in LTPortSpec_t.PortInitialTimeout, supplied when the plugin was initially opened. The default value used by the application is 20000 microseconds or 20 milliseconds. An unfortunate choice. Due to a bug in the LT48 relay setting code, relay activation pulses last 22ms instead of the intended 10ms. This may cause timeouts on fast PCs - but re-starting the transfer will bring success. The actual timeouts will likely be much longer than the microseconds specified as the polling loop involved waits 1 microsecond, polls, then waits again. the time spent polling is not counted in the wait time. 

WD_KERNEL_PLUGIN_CALL.dwResult returns 1 on success, i.e. always.

#### 4.1.3. TransferType 13, 2F - Kernel Plugin Version

LtTransfer_t.VersionInfoPtr points to a caller-allocated WD_VERSION which receives the kernel plugin version. This is the same structure as used by **IOCTL_0F_WINDRIVER_VERSION** (section 3.1).
e.g. ( 158, "LTKP1 Driver V1.58 for ADVANTECH EQUIPMENT CORP." )
n.b. The Windows user-space application truncates the string before " for", it assumes this substring will be present. Expect instability if it isn't.

    typedef struct {                /* WinDriver: WD_VERSION, see section 3.1 */
        DWORD      dwVer;           /* e.g. 158. (Major_Version * 100) + (Minor_Version * 1) */
        UBYTE      cVer[100];       /* 100 bytes (decimal), null terminated, of the form "{what software} for{which company}" */
    } WD_VERSION;

LtTransfer_t.VersionInfoPtr, allocated and supplied by the caller is filled with the plugin version info. The supplied information will be valid for as long as the kernel plugin remains open.

WD_KERNEL_PLUGIN_CALL.dwResult returns 1 on success, i.e. always.

### 4.2. Fixed-Length KP transfer types

The fixed-length transfer types are relatively simple and require only a few parameters. Transfer types listed in the table below have an "I" where a byte is required for input and an "O" where a byte is returned as output. The number after the "O" indicates the number of valid bits. "O8" is a two-nibble reading. "O4" is a single least significant nibble reading, with the high nibble is packed with zeros. "O5" is a status register image with the least significant nibble having been selected. Usually bits [2:0] are undefined for legacy parallel ports but will be returned unmodified from the register.

```plaintext
   T.T. - transfer type ID number in hexadecimal. first gen, then second gen.
    |
    |       +-------------- CC - OpcodeByte  - always sent in Command Mode
    |       |  +----------- P1 - ParamByte_1 - always sent in Default Mode
    |       |  |  +-------- P2 - ParamByte_2 - always sent in Default Mode
    |       |  |  |  +----- P3 - ParamByte_3 - always sent in Default Mode
    |       |  |  |  |  +-- RD - ReturnData_ResumeData as ReturnData - always read in Default Mode
|  T.T.  | CC P1 P2 P3 RD | Transfer Type description
|-------:|:--------------:|:-------------------------
| 01, 1D |  I  -  -  -  - | Opcode, no parameters, nothing returned
| 02, 1E |  I  I  -  -  - | Opcode, 1 parameter, nothing returned
| 03, 1F |  I  I  I  -  - | Opcode, 2 parameters, nothing returned
| 04, 20 |  I  I  I  I  - | Opcode, 3 parameters, nothing returned
| 05, 21 |  I  -  -  - O8 | Opcode, no parameters, byte returned
| 06, 22 |  I  I  -  - O8 | Opcode, 1 parameter, byte returned
| 07, 23 |  I  I  I  - O8 | Opcode, 2 parameters, byte returned
| 08, 24 |  I  I  I  I O8 | Opcode, 3 parameters, byte returned
| 09, 25 |  -  I  -  -  - | no Opcode, 1 parameter, nothing returned
| 0A, 26 |  -  I  -  - O8 | no Opcode, 1 parameter, byte returned
| 0B, 27 |  -  -  -  - O4 | nothing sent, least significant nibble returned
| 0C, 28 |  -  -  -  - O4 | nothing sent, least significant nibble returned
| 0D, 29 |  -  -  -  - O8 | nothing sent, byte returned
|  ...   |                |
| 14, 30 |  I  -  -  - O8 | overlapped previous byte returned, then next Opcode
| 15, 31 |  -  I  -  - O8 | overlapped previous byte returned, then 1 parameter
| 16, 32 |  I  -  -  - O5 | Opcode, no parameters, status image returned
| 17, 33 |  -  I  -  - O5 | no Opcode, 1 parameter, status image returned
|  ...   |                |
| --, 39 |  -  I  I  -  - | no Opcode, 2 parameters, nothing returned
| --, 3A |  -  I  I  I  - | no Opcode, 3 parameters, nothing returned
| --, 3B |  -  I  I  - O8 | no Opcode, 2 parameters, byte returned
| --, 3C |  -  I  I  I O8 | no Opcode, 3 parameters, byte returned
| --, 3D |  -  -  -  - O5 | nothing sent, status image returned
n.b. 0B,27 and 0C,28 seem indistinguishable. They all return the LEAST significant nibble. The application uses 27.
```

### 4.3. Variable-Length KP transfer types

The variable-length transfer types offer an efficient way to send and receive large blocks of data. They are called with **RequestSize** indicating the number of items to handle and **BufferPtr** indicating where in memory the data is or will be located. There are 8 basic types of variable-length transfer offering combinations of sending or receiving, vectored or byte-wise, command or data mode, overlapped or not, with assertion tests or without. Not every combination of these is available.

**RequestSize** is the number of bytes for byte-wise transfer types, and the number of vectors for vector-wise transfer types. It is checked to be non-zero and decremented at the start of a while loop. When it is found to be zero, the transfer returns with success and a **RequestSize** of 0xFFFF, i.e. 16-bit decrement underflow from zero. In the pseudocode below, `RequestSize--` is a 16-bit decrement that wraps from 0x0000 to 0xFFFF. Note that, in the case of a return from timeout on the last item of the transfer, **RequestSize** may be zero while the transfer is not complete.

**BufferPtr** indicates the memory byte backing the in-progress byte exchange, or if no byte is in-progress, it indicates the memory location to use for the next byte exchange. The memory is allocated by the user-space application and the user-space application is responsible for freeing it after the transfer returns. The kernel plugin does NOT validate the pointer before de-referencing it, it is the caller's responsibility to ensure this pointer always points to a sufficiently large allocation of memory. At the end of a successful transfer, **BufferPtr** points past the last valid byte in the caller's buffer and must not be de-referenced. **BufferPtr** is incremented after each byte exchange completes, i.e the Busy signal on the connector is low, and any associated reads performed. If a timeout occurs while waiting for the busy signal to go low, there will be a discrepancy between **BufferPtr** and **RequestSize**, wherein **RequestSize** has been decremented but **BufferPtr** has not yet been incremented, for the in-progress byte exchange. The memory referenced by **BufferPtr** will be Read by transfers that send data to the LT48, and Written by transfers that receive data from the LT48. One transfer type (1C, 38, 45) both Reads and Writes the buffer, replacing outgoing bytes with received bytes as the transfer progresses.

**TestVecSize** is the number of bytes in a "vector", used by the vector-wise transfers. If the transfer operates with vectors, the total number of bytes pointed to by **BufferPtr** must be **RequestSize** multiplied by **TestVecSize**. **TestVecSize** has an allowable range of 1 to 0x7FFF. In the kernel driver, for each vector, a local variable is used to count from 0 up to **TestVecSize** as each byte exchange occurs. The local variable is incremented after each byte exchange completes and when it counts to **TestVecSize**, any end-of-vector processing is performed, such as an assertion test. If a timeout occurs while waiting for the busy signal to go low, the current value of the local variable is saved in **ReturnData_ResumeData.lowWord** and a timeout error code is returned. The resume transfer type uses this value to resume the transfer in the correct location. If a timeout does NOT occur, **ReturnData_ResumeData** is not modified from whatever value was passed in.

**CheckFailed** is a boolean value that indicates if an assertion test failed, for the transfer types that implement this. For these transfers, data is read back from the LT48 that contains assertion pass/fail bits. If a bit is '1', the assertion passes, if the bit is '0', the assertion fails. If an assertion fails the transfer is immediately aborted and **CheckFailed** is set to TRUE (1). One transfer type (18, 34, 41) only ever looks at the least significant bit. Another transfer type (11, 2D, 3F) may use any set of bits in the byte as assertion pass/fail bits. In this case **CheckBitsIgnore** selects which bits to use for assertion testing. If a bit in **CheckBitsIgnore** is a '1', the corresponding bit in the returned data is NOT used for assertion testing. The actual returned data used for assertion testing is saved to **CheckBitsActual** so the caller can determine exactly which assertion test(s) failed. The assertion tests may occur, either at the end of each vector or after every byte exchange. See the individual transfer descriptions for details.

**OpcodeByte** and **PaddingByte** are used for transfers that receive arrays of data from the LT48. They are used to send a predictable value in the outgoing data. **OpcodeByte** is used when receiving in **Command Mode** and **PaddingByte** is used when receiving in **DefaultMode**. One transfer type (12, 2E, 40) does not set the outgoing data before receiving bytes in **DefaultMode**. In this case, the outgoing data register should have been loaded in a previous transfer.

The following table is a summary of which fields of LtTransfer_t are read and or modified by each transfer type. In the table ...\
**"I"** is an input parameter. These are not modified by the transfer.\
**"O"** is an output parameter. These are written by the transfer and need not be initialized.\
**"IO"** is an input/output parameter that will be read as input, modified and returned as an output.

```plaintext
   T.T. - transfer type ID number in hexadecimal. first gen, then second gen.
    |
    |       +------------------------------ CC - OpcodeByte
    |       |  +--------------------------- PP - PaddingByte
    |       |  |  +------------------------ RS - RequestSize
    |       |  |  |  +--------------------- BP - BufferPtr
    |       |  |  |  |  +------------------ BD - BufferData (memory accessed via BufferPtr)
    |       |  |  |  |  |  +--------------- VS - TestVecSize
    |       |  |  |  |  |  |  +------------ CI - CheckBitsIgnore
    |       |  |  |  |  |  |  |  +--------- CA - CheckBitsActual
    |       |  |  |  |  |  |  |  |  +------ CF - CheckFailed
    |       |  |  |  |  |  |  |  |  |  +--- RD - ReturnData_ResumeData as ResumeData (second gen transfer types only)
|  T.T.  | CC PP RS BP BD VS CI CA CF RD | Transfer Type description
|-------:|:-----------------------------:|:-------------------------
| 10, 2C |  -  - IO IO  I  -  -  -  -  - | Send (RS) bytes to LT48
| --, 3E |  -  - IO IO  I  -  -  -  -  - |     Resume T.T. 2C
| 11, 2D |  -  - IO IO  I  I  I  O  O  O | Send (RS) vectors, each of (VS) bytes to LT48, assertion test bits 7..0 after each vector
| --, 3F |  -  - IO IO  I  I  I  O  O IO |     Resume T.T. 2D
| 12, 2E |  -  - IO IO  O  -  -  -  -  - | Receive (RS) bytes from LT48
| --, 40 |  -  - IO IO  O  -  -  -  -  - |     Resume T.T. 2E
| 18, 34 |  -  - IO IO  I  I  -  -  O  O | Send (RS) vectors, each of (VS) bytes to LT48, assertion test bit 0 after every byte
| --, 41 |  -  - IO IO  I  I  -  -  O IO |     Resume T.T. 34
| 19, 35 |  -  I IO IO  O  -  -  -  -  - | Receive Overlapped (before strobe) (RS) bytes from LT48, after loading (PP)
| --, 42 |  -  - IO IO  O  -  -  -  -  - |     Resume T.T. 35
| 1A, 36 |  -  - IO IO  I  -  -  -  -  - | Send (RS) bytes to LT48 in Command Mode
| --, 43 |  -  - IO IO  I  -  -  -  -  - |     Resume T.T. 36
| 1B, 37 |  I  - IO IO  O  -  -  -  -  - | Receive (RS) bytes from LT48 in Command Mode, after loading (CC)
| --, 44 |  -  - IO IO  O  -  -  -  -  - |     Resume T.T. 37
| 1C, 38 |  -  - IO IO IO  -  -  -  -  - | Send/Receive (RS) bytes to LT48 and back from the low nibble status register image
| --, 45 |  -  - IO IO IO  -  -  -  -  - |     Resume T.T. 38
```

The following sections describe each variable-length transfer type. There are three transfer type ID numbers given for each section. The first is the first generation transfer type, the second is the second generation transfer type for initiating the transfer, and the third is the second generation transfer type for resuming the transfer after a timeout. These sections are written in C-like pseudo code. They do not necessarily translate directly into the assembly level instructions, but rather specify the meaning of the fields of the LtTransfer_t structure after returning, normally or abnormally from the Kernel Plugin. To keep the (pseudo) code clean, the __wait_until_not_busy()__ function will never return on timeout, instead it follows its own path back to the caller. This notational shortcut is illustrated more concretely below with the C setjmp() / longjmp() functions.

    jmp_buf timeout_env;
    if ((return_timeout = setjmp(timeout_env))) {
        /* first generation transfer types return 0 on timeout */
        return ( TransferType >= 0x1D ? return_timeout : 0 );
    }

    wait_until_not_busy( DWORD return_timeout ) {
        for (;;) {
            /*  gloss over uninteresting and ugly loop ..
                with IOCTL_02_INOUT_PORT, poll the **Busy** signal in the status register 
                with IOCTL_26_SLEEP sleep in increments of 1us 
            */

            if (busy_flag_not_set()) break;
            if (timeout_condition_satisfied()) {
                longjmp(timeout_env, return_timeout)
            }
        }
    }

    wait_until_not_busy_vec( DWORD return_timeout, WORD resume_pos ) {
        for (;;) {
            if (busy_flag_not_set()) break;
            if (timeout_condition_satisfied()) {
                ReturnData_ResumeData.lowWord = resume_pos;
                longjmp(timeout_env, return_timeout)
            }
        }
    }

#### 4.3.1. TransferType 10, 2C, 3E - Send bytes

    wait_until_not_busy( return_timeout = 2 );
    select_mode( DEFAULT_MODE );
    if ( TransferType == 0x3E ) goto resume;

    while ( RequestSize-- != 0) {
        load_outgoing_data( *BufferPtr );
        generate_strobe( DEFAULT_MODE );
        wait_until_not_busy( return_timeout = 10 );
    resume:
        ++BufferPtr;
    }
    return 1;

#### 4.3.2. TransferType 11, 2D, 3F - Send test vectors with periodic assertion testing

    int16 current_pos = ReturnData_ResumeData.lowWord; /* speculative - ignored if not resumption */
    
    wait_until_not_busy( return_timeout = 2 );
    select_mode( DEFAULT_MODE );
    if ( TransferType == 0x3F ) goto resume;

    while ( RequestSize-- != 0 ) {
        for (current_pos = 0; current_pos < (int16)TestVecSize; ++current_pos ) {
            load_outgoing_data( *BufferPtr );
            generate_strobe( DEFAULT_MODE );
            wait_until_not_busy_vec( return_timeout = 11, resume_pos = current_pos );
        resume:    
            ++BufferPtr;
        }
        CheckBitsActual = read_byte( DEFAULT_MODE );
        if ((CheckBitsActual | CheckBitsIgnore) != 0xFF) {
            CheckFailed = TRUE;
            return 1;
        }
    }
    CheckFailed = FALSE;
    return 1;

#### 4.3.3. TransferType 12, 2E, 40 - Receive bytes

    wait_until_not_busy( return_timeout = 2 );
    select_mode( DEFAULT_MODE );
    if ( TransferType == 0x40 ) goto resume;

    while ( RequestSize-- != 0 ) {
        generate_strobe( DEFAULT_MODE );
        wait_until_not_busy( return_timeout = 12 );
    resume:
        *BufferPtr = read_byte( DEFAULT_MODE );
        ++BufferPtr;
    }
    return 1;

#### 4.3.4. TransferType 18, 34, 41 - Send test vectors with continuous assertion testing

    int16 current_pos = ReturnData_ResumeData.lowWord;  /* speculative - ignored if not resumption */

    wait_until_not_busy( return_timeout = 2 );
    select_mode( DEFAULT_MODE );
    if ( TransferType == 0x41 ) goto resume;

    /* normally, RequestSize (16-bit) is returned as 0xFFFF, even when passed as 0x0000. Here is an exception */
    if (RequestSize == 0) {
        CheckFailed = FALSE;
        return 1;
    }

    while ( RequestSize-- != 0 ) {
        for (current_pos = 0; current_pos < (int16)TestVecSize; ++current_pos ) {
            load_outgoing_data( *BufferPtr );
            generate_strobe( DEFAULT_MODE );
            wait_until_not_busy_vec( return_timeout = 14, resume_pos = current_pos );
        resume:    
            ++BufferPtr;

            if ((read_low_nibble( DEFAULT_MODE ) | 0xFE) != 0xFF) {
                CheckFailed = TRUE;
                return 1;
            }
        }
    }
    CheckFailed = FALSE;
    return 1;


#### 4.3.5. TransferType 19, 35, 42 - Receive bytes overlapped

    wait_until_not_busy( return_timeout = 2 );
    select_mode( DEFAULT_MODE );
    if ( TransferType == 0x42 ) goto resume;
    load_outgoing_data( PaddingByte );
 
    while ( RequestSize-- != 0 ) {
        *BufferPtr = read_byte( DEFAULT_MODE );
        ++BufferPtr;
        generate_strobe( DEFAULT_MODE );
        wait_until_not_busy( return_timeout = 15 );
    resume:
    }
    return 1;

#### 4.3.6. TransferType 1A, 36, 43 - Send bytes in Command Mode

    wait_until_not_busy( return_timeout = 2 );
    select_mode( COMMAND_MODE );
    if ( TransferType == 0x43 ) goto resume;

    while ( RequestSize-- != 0 ) {
        load_outgoing_data( *BufferPtr );
        generate_strobe( COMMAND_MODE );
        wait_until_not_busy( return_timeout = 18 );
    resume:
        ++BufferPtr;
    }
    return 1;

#### 4.3.7. TransferType 1B, 37, 44 - Receive bytes in Command Mode

    wait_until_not_busy( return_timeout = 2 );
    select_mode( COMMAND_MODE );
    if ( TransferType == 0x44 ) goto resume;
    load_outgoing_data( OpcodeByte );

    while ( RequestSize-- != 0 ) {
        generate_strobe( COMMAND_MODE );
        wait_until_not_busy( return_timeout = 16 );
    resume:
        /* read occurs in DEFAULT_MODE - inconsequential */
        *BufferPtr = read_byte( DEFAULT_MODE );
        ++BufferPtr;
    }
    return 1;

#### 4.3.8. TransferType 1C, 38, 45 - Send bytes and Receive nibbles

    wait_until_not_busy( return_timeout = 2 );
    select_mode( DEFAULT_MODE );
    if ( TransferType == 0x45 ) goto resume;

    while ( RequestSize-- != 0 ) {
        load_outgoing_data( *BufferPtr );
        generate_strobe( DEFAULT_MODE );
        wait_until_not_busy( return_timeout = 17 );
    resume:
        /* least significant nibble is multiplexed into the status reg */
        *BufferPtr = read_status( DEFAULT_MODE ); 
        ++BufferPtr;
    }
    return 1;



