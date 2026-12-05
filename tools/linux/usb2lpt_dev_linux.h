/*
 * usb2lpt_dev_linux.h - the USB2LPT adapter through libusb on Linux: the
 * calls of tools/common/usb2lpt_dev.h that tools/common/u48_ext.c needs,
 * with the same names and meaning, so u48_ext.c builds unchanged.
 *
 * The USB requests behind each call: docs/notes/usb2lpt-findings.md, "On the
 * wire: the USB requests behind each IOCTL". Interface 0 is claimed while
 * open; Linux lets only one program claim it ("one program per adapter").
 */
#ifndef USB2LPT_DEV_LINUX_H
#define USB2LPT_DEV_LINUX_H

#include <stdint.h>
#include <stdio.h>
#include <libusb.h>

/* The Windows types u48_ext.c uses */
typedef unsigned char BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD;
typedef unsigned long long ULONGLONG;
typedef int BOOL;
typedef libusb_device_handle *HANDLE;

#define LOBYTE(w) ((BYTE)((w) & 0xFF))
#define HIBYTE(w) ((BYTE)(((w) >> 8) & 0xFF))
#define _vsnprintf vsnprintf

/* The last libusb error as a positive number (libusb_error_name(-n) gives
   its name). u48_ext.c prints it as "Win32 error N". */
DWORD GetLastError(void);

#define USB2LPT_MAX_PACKET 512      /* bulk packet size at high speed */
#define USB2LPT_EP_OUT     0x02     /* USB2LPT.SYS's pipe 0 */
#define USB2LPT_EP_IN      0x86     /* USB2LPT.SYS's pipe 1 */

/* ---- Opening ------------------------------------------------------------- */

/* Finds the first adapter whose interface 0 has an accepted hardware ID
   (built from the descriptors as Windows builds it, compared as a whole
   string; USB2LT48_ACCEPT_HWID adds IDs), opens it, claims interface 0
   and reads the packet size. Prints what it finds. NULL on failure. */
HANDLE usb2lpt_linux_open(void);

/* Releases interface 0 and closes the adapter (and libusb). */
void usb2lpt_linux_close(HANDLE h);

/* The libusb context of the open adapter, for asynchronous transfers
   (libusb_handle_events_timeout_completed). */
libusb_context *usb2lpt_linux_context(void);

/* Prints "what failed: libusb error name" to stderr. */
void usb2lpt_report_error(HANDLE h, const char *what);

/* ---- As in usb2lpt_dev.h --------------------------------------------------- */

int usb2lpt_packet_size(HANDLE h);
int usb2lpt_check_firmware(HANDLE h);
void usb2lpt_force_firmware(void);
BOOL usb2lpt_xram_read(HANDLE h, WORD addr, BYTE *buf, DWORD len);
BOOL usb2lpt_xram_write(HANDLE h, WORD addr, const BYTE *buf, DWORD len);
BOOL usb2lpt_eeprom_read(HANDLE h, WORD addr, BYTE *buf, DWORD len);

/* Sends one packet (none if outlen is 0) and waits up to timeout_ms for
   one reply packet. Returns 1 with *got set, 0 on a timeout (the read is
   cancelled), -1 on an error. */
int usb2lpt_transact(HANDLE h, const BYTE *out, DWORD outlen,
                     BYTE *reply, DWORD *got, DWORD timeout_ms);

/* Reads and throws away queued replies until none comes within 100 ms. */
int usb2lpt_drain(HANDLE h);

#endif
