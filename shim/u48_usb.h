/*
 * u48_usb.h - the real transport to the FX2 through USB2LPT.SYS.
 */
#ifndef U48_USB_H
#define U48_USB_H

#include "u48_session.h"

#include <stdlib.h>
#include <stdio.h>

typedef struct U48Usb U48Usb;

/* Finds the adapter, checks the firmware and that the extension (0.6 or
   later) is loaded, and posts the reads. NULL on failure, with the reason
   in why. */
U48Usb *u48_usb_open(char *why, int why_size);

U48Transport *u48_usb_transport(U48Usb *u);

/* Finishes the posted reads and closes the adapter. */
void u48_usb_close(U48Usb *u);

#endif
