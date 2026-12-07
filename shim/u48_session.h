/*
 * u48_session.h - runs transfers over a transport: packs the core's
 * operations into USB packets, keeps several packets in flight, matches the
 * replies by sequence number, follows the "a" bit rule (shim spec 4.3) and
 * remembers the configuration values already sent.
 *
 * Plain C; the transport hides how packets reach the FX2.
 */
#ifndef U48_SESSION_H
#define U48_SESSION_H

#include "u48_core.h"

/* How packets reach the FX2 and replies come back. Requests are sent
   OUT-only; replies are collected in the order the FX2 sends them. */
typedef struct {
    void *ctx;
    int max_packet;         /* 512 at high speed, 64 at full speed */
    int depth;              /* packets that may be in flight (1..4) */
    /* Sends one packet. Returns 1, or 0 on an error. */
    int (*send)(void *ctx, const u8 *packet, int len);
    /* Waits for the next reply packet. Returns 1 with *len set, 0 if none
       came within timeout_ms, -1 on an error. */
    int (*receive)(void *ctx, u8 *reply, int *len, u32 timeout_ms);
    /* After a lost reply: finish everything still pending and start again
       (AbortPipe on the real transport). Returns 1 if that worked. */
    int (*reset)(void *ctx);
    /* After EXTENSION_CORRUPT: load the extension into the FX2 again.
       Returns 1 if that worked. NULL if the transport cannot. */
    int (*reload)(void *ctx);
    /* Before a transfer or a mode entry: makes sure the adapter is there
       (may wait for it and ask the user). Returns 1 if it was connected
       again since the last call (the FX2 must be set up again), 0 if not,
       -1 if there is no adapter. NULL if the transport never reconnects. */
    int (*prepare)(void *ctx);
    /* After send or receive failed: is the adapter connected again (or its
       pipes working again) with its FX2 still running, as after a dropout
       without power loss? Then every packet it took has run or will run,
       and its replies are still to come: replies the transport had already
       received are kept for receive(). Returns 1 then (and takes back the
       note for prepare), 0 if not. May wait a few seconds for the adapter.
       NULL if the transport cannot tell. */
    int (*resume)(void *ctx);
    /* After resume: 1 if a request packet waits in the FX2 or is being run
       (the FX2 frees a request's buffer only after its reply), 0 if not,
       -1 if it cannot be read. */
    int (*request_waiting)(void *ctx);
    /* The transfer went on to its end after resume, nothing lost: the
       transport need not tell the user that data may have been lost. */
    void (*resumed)(void *ctx);
} U48Transport;

typedef struct {
    U48Transport *t;
    u16 mode;               /* ChangeOperatingMode flags to (re-)enter with */
    int need_init;          /* enter the mode before the next transfer */
    int reset_pending;      /* the next entry also resets the LT48 (LT48_RESET) */
    u8 seq;                 /* next SequenceNumber */
    u8 a;                   /* the opcode "a" bit in use: 0 or ABORT_BIT */
    u8 bus_byte;            /* the byte on the LT48's data lines */
    u32 timeout;            /* BusyDurationTimeout wanted (the application's count) */
    int timeout_known;      /* 1: the FX2 has timeout_sent */
    u32 timeout_sent;
    int ignore_known;       /* 1: the FX2 has ignore_sent */
    u16 ignore_sent;
    int last_rc;            /* the last ReturnCode other than SUCCESS, or -1 */
    u32 transfers, errors;  /* statistics */
    u32 resumed;            /* transfers carried on after a dropout */
} U48Session;

/* Sets up a session; nothing is sent yet. mode is MODE_USB2LT48 plus
   MODE_DRIVER_POWER (normal) or MODE_LOOPBACK (tests). */
void u48_session_init(U48Session *s, U48Transport *t, u16 mode, u32 timeout);

/* Enters USB2LT48_MODE with RECOVERY_RESYNC and CHECK_EXTENSION. Returns
   the ReturnCode (RC_SUCCESS, RC_NO_DRIVER_BOARD, RC_LT48_UNPOWERED,
   RC_EXTENSION_CORRUPT, ...), or -1 if the
   FX2 did not answer. */
int u48_session_enter(U48Session *s);

/* Hard-resets the LT48 (ChangeOperatingMode LT48_RESET, shim spec 4.4.1):
   enters the mode again with LT48_RESET, keeping a powered Driver Board
   powered; about 0.33 s. Only with MODE_DRIVER_POWER (not in loopback).
   u48_session_request_reset makes the next entry do it instead. Returns
   the ReturnCode (RC_SUCCESS, RC_LT48_RESET_FAILED, ...), or -1. After
   RC_LT48_RESET_FAILED the session goes on in the mode without a reset. */
int u48_session_reset(U48Session *s);
void u48_session_request_reset(U48Session *s);

/* Leaves USB2LT48_MODE (Driver Board off, pins back to the stock
   firmware). Returns the ReturnCode or -1. */
int u48_session_leave(U48Session *s);

/* Runs one hardware transfer type and returns its dwResult. */
u32 u48_session_transfer(U48Session *s, int tt, U48Transfer *x);

/* BusyDurationTimeout for the following transfers (TT 0F/2B). */
void u48_session_set_timeout(U48Session *s, u32 timeout);

/* Optional log, set by the driver interface: printf-like, NULL = none. */
extern void (*u48_log)(const char *format, ...);

#endif
