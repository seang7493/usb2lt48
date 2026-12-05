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
 * Compared with the Windows transport, a first cut: one adapter (the first
 * accepted one), no reconnection after an unplug (prepare is NULL), no
 * questions to the user. The extension comes from a HEX file.
 */
#ifndef U48_USB_LINUX_H
#define U48_USB_LINUX_H

#include "u48_session.h"

typedef struct U48UsbLinux U48UsbLinux;

/* Opens the adapter, checks the stock firmware against the boot EEPROM,
   loads the extension from hex_path unless the same one is already there
   (USB2LT48_EXTENSION overrides hex_path), and posts the reads. NULL on
   failure, with the reason in why. */
U48UsbLinux *u48_usb_linux_open(const char *hex_path, char *why, int why_size);

U48Transport *u48_usb_linux_transport(U48UsbLinux *u);

/* Finishes the posted reads and closes the adapter. */
void u48_usb_linux_close(U48UsbLinux *u);

#endif
