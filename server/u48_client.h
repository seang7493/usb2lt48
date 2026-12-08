/*
 * u48_client.h - a client of the LT48 server (docs/specs/LT48
 * Server RPC Protocol Specification (draft).md), first cut: one request at
 * a time, notifications skipped, no slicing of large test-vector transfers.
 *
 * u48c_transfer takes the same U48Transfer as u48_session_transfer and
 * leaves the same results in it, so a caller can switch between running the
 * session in-process and running it in the LT48 server.
 *
 * POSIX sockets on Linux, Winsock 2 on Windows (the shim's remote back
 * end; ws2_32.dll, functions Windows XP has).
 */
#ifndef U48_CLIENT_H
#define U48_CLIENT_H

#include "u48_core.h"
#include "u48_msgpack.h"

typedef struct U48Client U48Client;

/* Status codes in an error response (draft, section 4) */
enum {
    U48C_BAD_MESSAGE = 1, U48C_UNKNOWN_METHOD, U48C_VERSION_MISMATCH, U48C_BAD_STATE,
    U48C_NO_ADAPTER, U48C_IN_USE, U48C_FIRMWARE_UNKNOWN, U48C_FIRMWARE_MODIFIED,
    U48C_EXTENSION_FAILED, U48C_TOO_LARGE, U48C_NOT_FOUND, U48C_INTERNAL, U48C_REFUSED
};

/* Connects and says hello, waiting at most 5 s for its answer (a server
   that accepts but does not answer is stuck, or busy). NULL on failure,
   with the reason in why. */
U48Client *u48c_connect(const char *host, int port, const char *name, char *why, int why_size);
void u48c_close(U48Client *c);

/* 1 once sending or receiving has failed: every later call fails at once
   and the client is only good for u48c_close. */
int u48c_link_failed(const U48Client *c);

/* A response */
typedef struct {
    int code;                   /* 0: success; else the error's status code */
    char text[300];             /* the error's text */
    const MpVal *result;        /* success: the result (points into root) */
    MpVal *root;                /* free with u48c_reply_free */
    unsigned char *bytes;
} U48Reply;

/* Sends [0, msgid, method, params] (params: an encoded array, NULL for [])
   and waits for its response. Returns 1 with *r filled, 0 if the link
   failed (r->text says why). */
int u48c_call(U48Client *c, const char *method, const MpWriter *params, U48Reply *r);
void u48c_reply_free(U48Reply *r);

/* Runs one transfer type in the LT48 server. Returns dwResult, with the
   results in x as from u48_session_transfer. If the LT48 server could not run
   it (link failed, an error response), *problem (may be NULL) gets the
   reason and the result is a timeout at the first wait, as the session
   gives when nothing can be sent. */
u32 u48c_transfer(U48Client *c, int tt, U48Transfer *x, char *problem, int problem_size);

/* After u48c_transfer: the error's status code if the LT48 server did not run
   it (U48C_NO_ADAPTER: the adapter is unplugged, nothing was done), -1 if
   the link failed, 0 if it ran; and 1 if the adapter disappeared during
   the transfer (adapter_lost, draft 5.8.2). */
int u48c_transfer_code(const U48Client *c);
int u48c_adapter_lost(const U48Client *c);

/* TT 0F/2B: the timeout for the transfers that follow. 1 if the LT48 server
   took it; 0 with *problem (may be NULL) set if not. */
int u48c_set_timeout(U48Client *c, int tt, u32 timeout, char *problem, int problem_size);

#endif
