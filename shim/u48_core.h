/*
 * u48_core.h - the shim's core: one kernel plug-in transfer type (TT) of the
 * LT48 driver (driver interface spec, section 4) as a stream of USB2LT48
 * operations (shim spec, section 4), and the operations' results back as the
 * transfer's results.
 *
 * Plain C with no Windows dependency, so it can be tested on its own
 * (docs/notes/test-plan.md, layer 1). It does not send anything: the session
 * (u48_session.c) asks it for operations, sends them, and hands the results
 * back in order.
 *
 * Use:
 *   u48_job_start()   with the TT and a copy of its transfer fields
 *   u48_job_next()    until it returns 0; each operation is sized to fit the
 *                     room left in the current USB packet
 *   u48_job_result()  for each data operation's reply, in order, until it
 *                     returns 0 (the transfer stopped there)
 *   u48_job_finish()  writes the transfer's results and returns dwResult
 */
#ifndef U48_CORE_H
#define U48_CORE_H

#include "u48_protocol.h"

/* Transfer types handled here (second-generation numbers; the first
   generation's are 1Ch lower). Configuration TTs (2Ah, 2Bh, 2Fh) and
   undefined ones are handled by the driver interface. */
#define TT_GEN2_FIRST       0x1D
#define TT_GEN1_TO_GEN2     0x1C
#define TT_UNDEFINED_RESULT 0x1000

/* The fields of LtTransfer_t a transfer type reads or writes, with
   BufferPtr as a pointer. The driver interface copies them in and out. */
typedef struct {
    u32 return_data;        /* ReturnData_ResumeData */
    u8  padding_byte;       /* PaddingByte */
    u8  opcode_byte;        /* OpcodeByte */
    u8  param[3];           /* ParamByte_1..3 */
    u8 *buffer;             /* BufferPtr (in) */
    long buffer_advance;    /* out: how far BufferPtr moved */
    u16 test_vec_size;      /* TestVecSize */
    u16 request_size;       /* RequestSize (in and out) */
    u32 check_failed;       /* CheckFailed */
    u8  check_bits_actual;  /* CheckBitsActual */
    u8  check_bits_ignore;  /* CheckBitsIgnore */
    unsigned written;       /* out: U48_WROTE_... for each result field the
                               transfer wrote (the others are as they were) */
} U48Transfer;

/* U48Transfer.written. ReturnData: only the low byte of return_data was
   replaced (the fixed-length TTs); ResumeData: only the low WORD. The
   LT48 Server RPC Protocol returns exactly these fields (draft 5.8).
   buffer_advance is always written. */
#define U48_WROTE_RETURN_DATA       0x01
#define U48_WROTE_RESUME_DATA       0x02
#define U48_WROTE_REQUEST_SIZE      0x04
#define U48_WROTE_CHECK_FAILED      0x08
#define U48_WROTE_CHECK_BITS_ACTUAL 0x10

/* One operation for the session to send. */
#define U48_OP_CONFIG 1
#define U48_OP_DATA   2
typedef struct {
    int kind;
    /* configuration: option and value (BusyDurationTimeout is set by the
       session itself; the core asks only for the assertion settings) */
    int option;
    u16 value;
    /* data transfer: opcode without its "a" bit, strobes and OutBytes */
    u8 opcode;
    int strobes;
    const u8 *out;          /* OutBytes, or NULL for the single byte out_const */
    u8 out_const;
    int n_out;              /* number of OutBytes sent */
    int max_in;             /* largest number of InBytes */
    u32 first_strobe;       /* strobes of this transfer before this operation */
    int role;               /* U48_ROLE_...: where its InBytes go */
} U48Op;
#define U48_ROLE_MAIN     0
#define U48_ROLE_PRE      1     /* over read before the main part (resume) */

typedef struct {
    int tt;                 /* second-generation number */
    int gen1;               /* 1: first generation (returns 0 on a timeout) */
    U48Transfer *x;
    int kind;               /* K_... in u48_core.c */
    /* what to send */
    u8 cc, nn, schedule;
    const u8 *data;         /* bytes to strobe, one per strobe, or NULL */
    u8 data_const;
    u8 fixed[4];            /* the bytes of a fixed-length TT */
    const int *codes;       /* fixed TTs: timeout code of the wait after strobe k */
    u32 total;              /* strobes in the main part */
    int max_per_op;
    int pre_read;           /* a 0-strobe over-read operation first */
    int read_kind;          /* R_... in u48_core.c */
    int resume;             /* resume TT: BufferPtr is incremented first */
    u32 n;                  /* RequestSize at the start */
    u32 vs;                 /* TestVecSize */
    u32 k0;                 /* resume of a vector TT: strobes left in its vector */
    u32 p0;                 /* ... and the position it timed out at */
    /* configuration operations to send first */
    int n_config;
    int config_option[3];
    u16 config_value[3];
    /* progress */
    int stage, config_done, main_ops;
    u32 emitted;            /* strobes of the main part handed out */
    /* results */
    u32 strobes_done;
    int rc;                 /* RC_SUCCESS, or why the transfer stopped */
    u8 errant;              /* the failing byte of an assertion test */
    int have_tested;        /* 2D/3F: a test was made (CheckBitsActual) */
    u8 tested;              /* ... and the byte it tested */
    u32 c0;                 /* AssertionCheckCounter at the start */
    u8 bus_byte;            /* the byte on the data lines */
    u32 read_after;         /* 38/45: the last strobe whose byte was replaced */
    u8 sent_before_read;    /* ... and the byte it sent */
} U48Job;

/* 1 if this TT is handled by the core (a hardware transfer type). */
int u48_is_hardware_tt(int tt);

/* How many bytes from BufferPtr a transfer may read or write, from its TT
   and fields as they are before the call (the most it can touch; a
   timeout or failed test touches less). 0 for the TTs that do not use the
   buffer (fixed-length, test vectors with TestVecSize 0) and for those the
   core does not handle. Up to about 4 GB for test vectors (RequestSize
   times TestVecSize, both 16 bits): a reader must cap what it copies. */
u32 u48_buffer_extent(int tt, const U48Transfer *x);

/* Starts a transfer. bus_byte is the byte the data lines hold (used by the
   transfer types that do not load them). */
void u48_job_start(U48Job *j, int tt, U48Transfer *x, u8 bus_byte);

/* Next operation, sized to fit out_room bytes of request and in_room bytes
   of reply. Returns 1 with *op filled, 0 if the next operation does not fit
   (the session then starts a new packet and asks again), -1 when there are
   no more operations. */
int u48_job_next(U48Job *j, U48Op *op, int out_room, int in_room);

/* The reply of a data operation: ReturnCode, StrobeCount and InBytes.
   Returns 1 to carry on, 0 if the transfer stopped here (the rest of its
   operations are not executed). A rc that is not a valid reply (the
   transport failed) is passed as RC_BUSY_TIMEOUT with the strobes known. */
int u48_job_result(U48Job *j, const U48Op *op, int rc, int strobes, const u8 *in, int n_in);

/* Writes the results into the transfer and returns dwResult. *bus_byte is
   updated to what the data lines hold now. */
u32 u48_job_finish(U48Job *j, u8 *bus_byte);

#endif
