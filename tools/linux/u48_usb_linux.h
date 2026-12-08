/*
 * u48_usb_linux.h - the shim session's transport on Linux: USB packets
 * through libusb (the same requests as shim/u48_usb.c sends through
 * USB2LPT.SYS; docs/notes/usb2lpt-findings.md, "On the wire").
 *
 * Requests go out as OUT-only bulk transfers; replies come in through a
 * pool of IN-only reads of exactly one packet, posted in advance (libusb
 * completes them in the order they were submitted, which is the order the
 * FX2 sends its replies). A read whose reply never comes is cancelled
 * (libusb_cancel_transfer; on Windows that is IOCTL_VLPT_AbortPipe).
 *
 * Compared with the Windows transport: one adapter (the first accepted
 * one, or the one asked for), no questions to the user. The extension
 * comes from a HEX file. An unplugged adapter is closed when a call fails
 * (or u48_usb_linux_idle notices it); the next call, or the idle check,
 * opens it again once it is back at the same place (instance ID) and has
 * stayed there for 0.5 s (a contact being made can come and go), checks
 * its firmware, loads the extension again if it is not there, and prepare
 * then makes the session enter the mode again.
 */
#ifndef U48_USB_LINUX_H
#define U48_USB_LINUX_H

#include "u48_session.h"

typedef struct U48UsbLinux U48UsbLinux;

/* Why u48_usb_linux_open failed */
enum {
    U48L_OK,
    U48L_NO_ADAPTER,            /* none plugged in (or not that instance) */
    U48L_IN_USE,                /* another program has claimed it */
    U48L_FIRMWARE_UNKNOWN,      /* not the known stock firmware, not forced */
    U48L_FIRMWARE_MODIFIED,     /* the stock firmware in RAM differs from the EEPROM */
    U48L_EXTENSION_FAILED,      /* the extension could not be read or loaded */
    U48L_FAILED                 /* anything else */
};

/* Opens the adapter with this instance ID (NULL or "": the first that can
   be claimed), checks the stock firmware against the boot EEPROM (an
   unknown build only with force_firmware), loads the extension from
   hex_path unless the same one is already there (USB2LT48_EXTENSION
   overrides hex_path), and posts the reads. NULL on failure, with *reason
   (U48L_..., may be NULL) and a text in why. */
U48UsbLinux *u48_usb_linux_open(const char *instance, const char *hex_path, int force_firmware,
                                int *reason, char *why, int why_size);

/* The open adapter: its instance ID, the version of the extension loaded
   (0x001B is 0.27), and 1 at high speed. */
const char *u48_usb_linux_instance(U48UsbLinux *u);
unsigned u48_usb_linux_extension_version(U48UsbLinux *u);
int u48_usb_linux_high_speed(U48UsbLinux *u);

U48Transport *u48_usb_linux_transport(U48UsbLinux *u);

/* 1 if the adapter is connected; if not, looks for it at its place (at
   most every 0.1 s) and connects again once it has been there for 0.5 s
   without a gap (returns 1 then). A device still listed with the address
   of the one that went does not count, until nothing is listed there or
   for 2 s at most (then the address may be given out again). */
int u48_usb_linux_ready(U48UsbLinux *u);

/* 1 if the adapter is connected (looks for nothing). */
int u48_usb_linux_connected(U48UsbLinux *u);

/* 1 if the adapter has gone since the last call (it may be back). */
int u48_usb_linux_take_lost(U48UsbLinux *u);

/* For a program waiting between calls, about 10 times a second: notices an
   unplug (returns -1, the adapter closed), or, while disconnected, connects
   again as soon as it is back (returns 1); else 0. */
int u48_usb_linux_idle(U48UsbLinux *u);

/* How long a transfer waits for an adapter that dropped out, to carry on
   with it (default 3000 ms). */
void u48_usb_linux_set_resume_wait(U48UsbLinux *u, unsigned ms);

/* Keeps each place's boot EEPROM image in a file in folder (created, mode
   0700), so that another process (lt48d serves each client in a process of
   its own) need not read the EEPROM again. "" or never called: only in
   this process's memory. */
void u48_usb_linux_keep_images_in(const char *folder);

/* Finishes the posted reads and closes the adapter. */
void u48_usb_linux_close(U48UsbLinux *u);

#endif
