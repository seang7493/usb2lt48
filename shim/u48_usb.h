/*
 * u48_usb.h - the real transport to the FX2 through USB2LPT.SYS.
 *
 * Owns the connection to the adapter and the firmware extension in it:
 * finds the adapter, loads the extension the shim carries (or the one named
 * by USB2LT48_EXTENSION) unless the same one is already there, and, when
 * the adapter disappears (a bumped or pulled cable), finds it again.
 */
#ifndef U48_USB_H
#define U48_USB_H

#include "u48_session.h"

#include <stdlib.h>
#include <stdio.h>

typedef struct U48Usb U48Usb;

/* Asks the user what to do while no adapter is connected. Returns 1 to look
   for it again (Retry, clicked by the user), 2 for Retry pressed without
   the user (the adapter came back while the box was open: the user may
   never have seen it), 0 to carry on without it (Ignore). */
typedef int (*U48AskRetry)(const char *text);

/* Tells the user something and waits for OK. */
typedef void (*U48Tell)(const char *text);

/* The adapter is held by another program: -1 = Abort (the caller ends
   the program and does not return), 1 = Retry, 0 = Ignore. */
typedef int (*U48AskInUse)(const char *text);

/* Asks the user a question: 1 = Yes, 0 = No. */
typedef int (*U48Confirm)(const char *text);

/* Connects: finds the adapter (the process's own, or at first the one
   remembered for this program, or a free one; confirm() may be asked which,
   NULL: take the first), checks the stock firmware, loads the
   extension if needed and posts the reads. If no adapter is plugged in,
   ask() decides between looking again and giving up (ask may be NULL:
   give up). If it is held by another program, ask_in_use() decides
   between trying again and giving up (may be NULL: give up). tell() (may be NULL) reports a disconnect that was recovered
   without the user clicking past a box: quietly, or by a Retry pressed by
   itself; it must not wait for the user (a handle held while the adapter
   goes and comes back leaves it unusable). NULL on failure, with the reason in why (empty if the
   user chose Ignore). */
U48Usb *u48_usb_open(U48AskRetry ask, U48AskInUse ask_in_use, U48Tell tell, U48Confirm confirm,
                     char *why, int why_size);

U48Transport *u48_usb_transport(U48Usb *u);

/* 1 if the adapter is connected. While it is not (after Ignore), looks for
   it quietly at most once a second and connects if it is back. */
int u48_usb_ready(U48Usb *u);

/* For the idle watcher, with no transfer running (the caller holds the
   lock the transfers run under): notices that the adapter has gone (its
   posted reads failed) and closes it quietly; while it is disconnected,
   connects again as soon as it is back (at most once a second): the
   extension is loaded again and the next transfer enters the mode again.
   Nothing is shown to the user. */
void u48_usb_idle(U48Usb *u);

/* After NO_DRIVER_BOARD: 1 if u48_usb_next has another adapter to go to.
   Never once a Driver Board was found in this process. */
int u48_usb_has_next(U48Usb *u);

/* Connects to the next free adapter (the session has left the mode).
   Returns 1, or 0 if none is left: then back on the first one. Either way
   the session must enter the mode again. */
int u48_usb_next(U48Usb *u);

/* A Driver Board was found: the process stays with this adapter, and it is
   remembered for the program's next start. */
void u48_usb_keep(U48Usb *u);

/* 1 if an adapter this process may connect to is plugged in. */
int u48_usb_adapter_present(void);

/* Finishes the posted reads and closes the adapter. */
void u48_usb_close(U48Usb *u);

#endif
