/*
 * usb2lpt_dev.h - finding and talking to a USB2LPT 1.7 (FX2) adapter through
 * the stock USB2LPT.SYS driver.
 *
 * Shared by the USB2LT48 tools. Follows section 2 of
 *   docs/specs/USB2LT48 Shim DLL to USB Protocol Specification V1.0.md
 * Uses only Windows functions available on Windows XP.
 */
#ifndef USB2LPT_DEV_H
#define USB2LPT_DEV_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#ifndef MAX_DEVICE_ID_LEN
#define MAX_DEVICE_ID_LEN 200       /* from cfgmgr32.h */
#endif

/* ---- USB2LPT.SYS I/O controls (decimal function numbers from Usb2lpt.h) --- */
#define VLPT_CTL(f, m) CTL_CODE(FILE_DEVICE_UNKNOWN, 0x0800 + (f), (m), FILE_ANY_ACCESS)
#define IOCTL_VLPT_UserCfg      VLPT_CTL(2,    METHOD_BUFFERED)
#define IOCTL_VLPT_OutIn        VLPT_CTL(4,    METHOD_BUFFERED)   /* in = bulk OUT, out = bulk IN */
#define IOCTL_VLPT_AbortPipe    VLPT_CTL(15,   METHOD_BUFFERED)
#define IOCTL_VLPT_GetLastError VLPT_CTL(23,   METHOD_BUFFERED)
#define IOCTL_VLPT_XramRead     VLPT_CTL(0xA3, METHOD_OUT_DIRECT) /* in = WORD addr, out = data read */
#define IOCTL_VLPT_XramWrite    VLPT_CTL(0xA3, METHOD_IN_DIRECT)  /* in = WORD addr, out = data written */
#define IOCTL_VLPT_EepromRead   VLPT_CTL(0xA2, METHOD_OUT_DIRECT) /* in = WORD addr, out = data read */
/* IOCTL_VLPT_EepromWrite (0xA2, METHOD_IN_DIRECT) is deliberately not
   defined: the EEPROM holds the adapter's firmware. */

#define USB2LPT_MAX_PACKET 512      /* bulk packet size at high speed */

/* ---- Discovery ------------------------------------------------------------- */
#define USB2LPT_HWIDS_CHARS 1024

typedef struct {
    WCHAR path[512];                        /* device interface path, for CreateFileW */
    WCHAR instance[MAX_DEVICE_ID_LEN];      /* opaque: only compared as a whole (usb2lpt_same_adapter) */
    WCHAR name[128];                        /* friendly name, e.g. "USB2LPT (LPT1)" */
    WCHAR hwids[USB2LPT_HWIDS_CHARS];       /* hardware ID list (multi-string) */
    int supported;                          /* 1 = accepted hardware ID; firmware not yet checked */
    const char *verdict;                    /* human-readable result of the hardware ID check */
} Usb2lptAdapter;

/* Adds an extra accepted hardware ID (from a command line option). */
void usb2lpt_accept_hwid(const char *id);

/* Reads extra accepted hardware IDs from the environment variable
   USB2LT48_ACCEPT_HWID (separated by ';'). */
void usb2lpt_accept_hwids_from_environment(void);

/* Fills up to max adapters served by USB2LPT.SYS. Returns how many were
   found (may exceed max), or -1 if the SetupAPI query failed. */
int usb2lpt_find_adapters(Usb2lptAdapter *list, int max);

/* Whether the USB2LPT driver is installed and serves an adapter (for
   installers; reads only, no administrator rights needed). */
typedef enum {
    USB2LPT_DRIVER_READY,               /* serves a supported adapter now */
    USB2LPT_DRIVER_NO_ADAPTER,          /* installed; no adapter plugged in */
    USB2LPT_DRIVER_UNSUPPORTED_ADAPTER, /* serves only USB2LPTs on another chip */
    USB2LPT_DRIVER_ADAPTER_NOT_WORKING, /* adapter has the driver but no device
                                           interface (problem in Device Manager) */
    USB2LPT_DRIVER_NOT_FOR_ADAPTER,     /* a USB2LPT is plugged in without it */
    USB2LPT_DRIVER_MISSING              /* not installed, no adapter seen */
} Usb2lptDriverState;
Usb2lptDriverState usb2lpt_driver_state(void);

/* Prints one adapter of the list, with its hardware IDs and the verdict. */
void usb2lpt_print_adapter(int index, const Usb2lptAdapter *a);

/* Picks an adapter: the given index, or with index < 0 the first supported
   one no other program uses, and claims it. Prints the list and, on
   failure, the reason. Returns the chosen index, or -1. */
int usb2lpt_choose_adapter(Usb2lptAdapter *list, int found, int index);

/* Opens the adapter for OVERLAPPED I/O. INVALID_HANDLE_VALUE on failure;
   GetLastError() is ERROR_BUSY if another program uses it. */
HANDLE usb2lpt_open(const Usb2lptAdapter *a);

/* The bulk packet size: 512 at high speed, 64 at full speed, 0 if it could
   not be read. usb2lpt_open reads it too; usb2lpt_transact and
   usb2lpt_drain use the size read last. */
int usb2lpt_packet_size(HANDLE h);

/* ---- One program per adapter ------------------------------------------------
   USB2LPT.SYS lets any number of programs open an adapter at once, whatever
   share mode they ask for, so the USB2LT48 programs keep each other out with
   a named object per adapter. It belongs to the process, not to a thread or
   a handle: claiming an adapter again is fine, and Windows frees it when
   the process ends. A program killed while it has reads pending cannot end;
   its adapter counts as free, and usb2lpt_open finishes those reads. Not
   thread-safe: one thread at a time. */

/* 1 if the adapter is now (or already was) this process's, 0 if another
   program uses it. */
int usb2lpt_claim(const Usb2lptAdapter *a);

/* 1 if another program uses the adapter. Claims nothing. */
int usb2lpt_in_use(const Usb2lptAdapter *a);

/* Gives a claimed adapter up before the process ends. */
void usb2lpt_release(const WCHAR *instance);

/* 1 if two instance IDs are the same (whole strings, ignoring case). */
int usb2lpt_same_adapter(const WCHAR *instance_a, const WCHAR *instance_b);

/* ---- Firmware ------------------------------------------------------------ */

/* Checks the stock USB2LPT2 firmware of 2011-09-22 (FX2) by its fingerprint
   in XRAM. Returns 1 if it matches. Otherwise prints what was found and
   returns 0, or 2 if forced: by usb2lpt_force_firmware() (a tool's
   --force-firmware) or the environment variable USB2LT48_FORCE_FIRMWARE
   (anything but empty or "0"). */
int usb2lpt_check_firmware(HANDLE h);

/* Makes usb2lpt_check_firmware accept any firmware (it then returns 2). */
void usb2lpt_force_firmware(void);

/* XRAM access over EP0 (vendor request A3h). len up to 4096 bytes per call.
   Return TRUE if all len bytes were transferred. */
BOOL usb2lpt_xram_read(HANDLE h, WORD addr, BYTE *buf, DWORD len);
BOOL usb2lpt_xram_write(HANDLE h, WORD addr, const BYTE *buf, DWORD len);

/* Reads the boot EEPROM (vendor request A2h with wIndex 0: the stock
   firmware picks the boot EEPROM and its address length itself). len up
   to 4096 bytes per call. Read only: nothing here writes the EEPROM. */
BOOL usb2lpt_eeprom_read(HANDLE h, WORD addr, BYTE *buf, DWORD len);

/* ---- Bulk transfers -------------------------------------------------------- */

/* Sends one packet (out, outlen <= USB2LPT_MAX_PACKET) and waits up to
   timeout_ms for one reply packet. The reply buffer must hold
   USB2LPT_MAX_PACKET bytes. Returns 1 with *got set, 0 on a timeout (the
   pending read is finished with AbortPipe), -1 on an error. */
int usb2lpt_transact(HANDLE h, const BYTE *out, DWORD outlen,
                     BYTE *reply, DWORD *got, DWORD timeout_ms);

/* Reads and throws away replies still queued in the FX2 (left by a program
   that ended with packets in flight), until none comes within 100 ms.
   Returns the number of replies thrown away. */
int usb2lpt_drain(HANDLE h);

/* Prints "what failed: Win32 error N, last USBD status X" to stderr. */
void usb2lpt_report_error(HANDLE h, const char *what);

#endif
