/*
 * u48_guard.h - lets only harmless commands through to the LT48, for the
 * experiment of running the LabTool-48XP's software against an LT48
 * (USB2LT48_XP_ON_LT48, shim/README.md).
 *
 * The guard follows the bytes as the LT48's command interpreter takes them
 * (parallel spec, sections 7 and 8): each strobe is the opcode, a parameter
 * or a read of the command in progress. A transfer passes only if every
 * strobe it would make belongs to a command on the list (no EEPROM write, no
 * DAC, routing or pin command, memory only within the data RAM, and running
 * only a program whose fingerprint was allowed) or is an FPGA byte (Default Mode, no
 * command in progress), which only moves socket pins: keep the ZIF socket
 * empty. A transfer that does not pass must not be sent at all; the LT48 is
 * then where it was, so a later one may pass again. After a refused command
 * the Default Mode bytes are refused too, until a command passes: they are
 * most likely its parameters.
 */
#ifndef U48_GUARD_H
#define U48_GUARD_H

#include "u48_core.h"

typedef struct {
    u8 op;                  /* the command in progress */
    u32 taken;              /* bytes of it strobed so far, opcode included */
    u32 left;               /* strobes it still takes; 0: none in progress */
    u8 last[4];             /* its last bytes, by position modulo 4 */
    u32 address, length;    /* the last memory command's, refused ones too */
    u32 memory_ops;         /* memory commands that passed */
    unsigned long long allowed; /* fingerprint of the one program that may be
                               run; 0: none. Kept by u48_guard_reset */
    unsigned long long fingerprint; /* FNV-1a, 64 bits, of the last XMem Write Array */
    u32 writes_done;        /* those completed */
    u32 entry;              /* where the allowed program is, while it is ready */
    int ready;              /* written last, and nothing written since */
    int want_count;         /* Firmware Version String: its length is read next */
    int lost;               /* a transfer failed: out of step until a reset */
    int refused;            /* a command was refused: no FPGA bytes for now */
    int blocked;            /* after a refusal: the opcode, or -1 */
} U48Guard;

/* After a reset of the LT48. */
void u48_guard_reset(U48Guard *g);

/* 1 if the transfer may be sent, with *next the state after it; 0 if not
   (g->blocked: the opcode refused, -1 if it was something else: a test
   vector or resume transfer, a wrong confirmation byte, the data of a
   refused command, out of step). */
int u48_guard_check(U48Guard *g, U48Guard *next, int tt, const U48Transfer *x);

/* After a transfer that passed was sent: next from the check, its dwResult
   and *x with its results. */
void u48_guard_done(U48Guard *g, const U48Guard *next, int tt, u32 result, const U48Transfer *x);

#endif
