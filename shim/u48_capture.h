/*
 * u48_capture.h - the capture file: everything the shim sees and does, in
 * pcapng (Wireshark's file format), for reports from systems we cannot
 * test (for example a later LabTool-48 model). Set the environment variable
 * USB2LT48_CAPTURE to a file name; each process adds a section to it.
 *
 * Two interfaces in one file, on one time line (microseconds):
 *   0  the driver interface (LINKTYPE_USER0): one record per event, the
 *      format below; tools\wireshark\usb2lt48.lua decodes it, and
 *      tools\u48_capture_dump.py prints it without Wireshark.
 *   1  the USB packets to and from the adapter (LINKTYPE_USBPCAP, the
 *      USBPcap layout): EP2 OUT requests, EP6 IN replies. Wireshark's USB
 *      dissector reads them; the Lua file decodes the USB2LT48 packets.
 *
 * Driver interface records, little-endian. Every record starts with
 *   u8 kind, u8 version (1), u16 reserved, u32 call, u32 thread id
 * "call" pairs a BEGIN with its END. Then, by kind:
 *   OPEN        u32 handle, u32 taken (1: the shim's \\.\WINDRVR, 0: passed
 *               to Windows), u32 access, u32 error, name (UTF-8, to the end)
 *   CLOSE       u32 handle, u32 taken
 *   IOCTL_BEGIN u32 handle, u32 code, u32 in_size, u32 out_size, u32 taken,
 *               u32 n, n bytes of the input buffer
 *   IOCTL_END   u32 handle, u32 code, u32 ok, u32 error, u32 returned,
 *               u32 n, n bytes of the input buffer after the call,
 *               u32 m, m bytes of the output buffer
 *   TT_BEGIN    u32 hKernelPlugIn, u32 TT (dwMessage), u32 class (0 not
 *               defined, 1 hardware, 2 configuration), u32 n, n bytes
 *               LtTransfer_t (52; 54: the LabTool-48XP's layout, BufferPtr
 *               64 bits, the fields after it 4 bytes further), u32 extent, u32 m, m bytes at BufferPtr
 *               (undefined TTs only: up to 64 bytes of what the buffer may
 *               hold; it may never have been set)
 *   TT_END      u32 TT, u32 dwResult, u32 n, n bytes LtTransfer_t after,
 *               u32 extent, u32 m, the m bytes from the old BufferPtr
 *               before the call, then the same m bytes after it
 * extent: how many bytes from BufferPtr the TT can read or write, from
 * what the core knows of it (u48_buffer_extent; 0 for TTs that do not use
 * the buffer, and for undefined ones). m is the extent cut at 64 KB or
 * where the memory stops being readable.
 *   NOTE        text (UTF-8, to the end): the lines of the text log
 * Pointers into the application are followed only when not NULL (nor in
 * the lowest 64 KB) and when VirtualQuery shows committed, readable memory
 * without PAGE_GUARD: an unset pointer records nothing, never a fault.
 */
#ifndef U48_CAPTURE_H
#define U48_CAPTURE_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define U48_CAP_OPEN        1
#define U48_CAP_CLOSE       2
#define U48_CAP_IOCTL_BEGIN 3
#define U48_CAP_IOCTL_END   4
#define U48_CAP_TT_BEGIN    5
#define U48_CAP_TT_END      6
#define U48_CAP_NOTE        7

#define U48_CAP_IF_DRIVER   0
#define U48_CAP_IF_USB      1

/* Opens the capture named by USB2LT48_CAPTURE, if set; mode is written
   into the section header ("USB2LT48 over USB", "pass-through to the real
   driver"). Returns 1 if capturing. Safe to call more than once. */
int u48_capture_init(const char *mode);

/* 1 while capturing. */
int u48_capture_on(void);

/* Closes the file. */
void u48_capture_close(void);

/* A new call number for a BEGIN / END pair. */
DWORD u48_capture_call(void);

/* Builds a driver interface record: start, add fields, then send. Not
   reentrant across threads by itself: start..send run under the capture's
   own lock, taken in start and given back in send. */
void u48_cap_start(int kind, DWORD call);
void u48_cap_u32(DWORD v);
void u48_cap_bytes(const void *p, DWORD n);         /* as they are */
void u48_cap_sized(const void *p, DWORD n);         /* u32 n, then the bytes (n cut
                                                       where it stops being readable) */
void u48_cap_text(const char *text);                /* to the end of the record */
void u48_cap_send(void);

/* A NOTE record. */
void u48_capture_note(const char *text);

/* USB packets (interface 1). out: a request sent to EP2 (before the
   write); in: a reply received from EP6. status 0, or a Win32 error. */
void u48_capture_usb(int in, const void *data, DWORD len, DWORD status);

/* Copies up to n bytes from p, stopping at the first unreadable page.
   Returns the number copied. */
DWORD u48_safe_copy(void *dst, const void *p, DWORD n);

#endif
