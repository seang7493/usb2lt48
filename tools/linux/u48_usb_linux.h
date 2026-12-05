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

/* Finishes the posted reads and closes the adapter. */
void u48_usb_linux_close(U48UsbLinux *u);

#endif
