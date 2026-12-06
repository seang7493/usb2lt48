/*
 * u48_client.h - a client of the USB2LT48 burner (docs/specs/USB2LT48
 * Burner RPC Protocol Specification (draft).md), first cut: one request at
 * a time, notifications skipped, no slicing of large test-vector transfers.
 *
 * u48c_transfer takes the same U48Transfer as u48_session_transfer and
 * leaves the same results in it, so a caller can switch between running the
 * session in-process and running it in the burner.
 *
 * POSIX sockets for now (Linux); a Winsock build for the shim comes later.
 */
#ifndef U48_CLIENT_H
#define U48_CLIENT_H

#include "u48_core.h"
#include "u48_msgpack.h"

typedef struct U48Client U48Client;

/* Connects and says hello. NULL on failure, with the reason in why. */
U48Client *u48c_connect(const char *host, int port, const char *name, char *why, int why_size);
void u48c_close(U48Client *c);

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

/* Runs one transfer type in the burner. Returns dwResult, with the
   results in x as from u48_session_transfer. If the burner could not run
   it (link failed, an error response), *problem (may be NULL) gets the
   reason and the result is a timeout at the first wait, as the session
   gives when nothing can be sent. */
u32 u48c_transfer(U48Client *c, int tt, U48Transfer *x, char *problem, int problem_size);

#endif
