/*
 * u48_core.c - kernel plug-in transfer types as USB2LT48 operations.
 *
 * The behaviour of every transfer type (TT) is defined in the driver
 * interface spec (section 4: the phase table and the pseudo-code of 4.3).
 * Each TT becomes one or more data transfer operations whose Receive
 * Schedule does the same waits, strobes and reads in the same order:
 *
 *   fixed TTs          one operation: FinalSkip, FinalRead or, for the
 *                      types that read before strobing, OverlappedSkip
 *   send bytes         FinalWait (a wait after every strobe)
 *   receive bytes      ArrayRead (wait and read after every strobe)
 *   receive overlapped OverlappedWait (read, strobe, wait, ...)
 *   send/receive nibbles ArrayRead, low nibble, as status images
 *   test vectors       ArrayTest, AssertionCheckPeriod = TestVecSize
 *                      (periodic) or 1 (continuous, low nibble, bit 0)
 *
 * Every wait the old driver made is a read opportunity of some operation,
 * so a BUSY_TIMEOUT reply tells exactly which wait timed out: the one after
 * the transfer's w-th strobe, where w counts the strobes produced (w = 0:
 * the first wait, before any strobe). The timeout code and the values left
 * in RequestSize, BufferPtr and ResumeData follow from w and the pseudo-code.
 *
 * Throughout, "off" is 1 for a resume TT: it increments BufferPtr before
 * carrying on, so its strobe i (from 0) uses BufferPtr[1 + i].
 */
#include "u48_core.h"

#include <string.h>

/* Kinds of transfer type */
enum {
    K_FIXED,            /* fixed-length: up to 4 strobes and one read */
    K_SEND,             /* 2C, 3E, 36, 43: send bytes, wait after each */
    K_RECV,             /* 2E, 40, 37, 44: strobe, wait, read */
    K_RECV_OVERLAPPED,  /* 35, 42: read, strobe, wait */
    K_NIBBLES,          /* 38, 45: send a byte, wait, read the status image */
    K_VEC_PERIODIC,     /* 2D, 3F: test vectors, test after each vector */
    K_VEC_CONTINUOUS,   /* 34, 41: test vectors, test bit 0 after every byte */
};

/* How a byte read is returned */
enum { R_NONE, R_BYTE, R_NIBBLE, R_STATUS };

/* Timeout codes of the variable-length TTs (the "W" entries of the phase
   table): every wait after a strobe has the same code. */
#define CODE_FIRST_WAIT 2

/* Writes a result field of the transfer and marks it in x->written
   (U48_WROTE_...): every result field is written through this. */
#define WROTE(x, field, flag, value) ((x)->field = (value), (x)->written |= (flag))

int u48_max_in_bytes(int schedule, int strobes)
{
    switch (schedule) {
    case RS_FINAL_SKIP: case RS_FINAL_WAIT: return 0;
    case RS_FINAL_TEST: case RS_FINAL_READ: return 1;  /* the over byte if no strobes */
    case RS_OVERLAPPED_SKIP: case RS_OVERLAPPED_WAIT: return strobes > 0 ? strobes : 1;
    case RS_ARRAY_TEST: return 1;
    default: return strobes;            /* RS_ARRAY_READ */
    }
}

/* ---- Fixed-length transfer types (driver spec 4.2 and the phase table) ---- */
typedef struct {
    int tt;                 /* second generation */
    const char *bytes;      /* 'C' = OpcodeByte, '1'..'3' = ParamByte_1..3 */
    int read;               /* R_... */
    int read_first;         /* 1: read before the strobes ("VV" in row H1) */
    int codes[4];           /* timeout code of the wait after strobe 1, 2, ... */
} FixedTT;

static const FixedTT fixed_tts[] = {
    { 0x1D, "C",    R_NONE,   0, { 0 } },
    { 0x1E, "C1",   R_NONE,   0, { 3 } },
    { 0x1F, "C12",  R_NONE,   0, { 4, 3 } },
    { 0x20, "C123", R_NONE,   0, { 5, 4, 3 } },
    { 0x21, "C",    R_BYTE,   0, { 6 } },
    { 0x22, "C1",   R_BYTE,   0, { 7, 6 } },
    { 0x23, "C12",  R_BYTE,   0, { 8, 7, 6 } },
    { 0x24, "C123", R_BYTE,   0, { 9, 8, 7, 6 } },
    { 0x25, "1",    R_NONE,   0, { 0 } },
    { 0x26, "1",    R_BYTE,   0, { 6 } },
    { 0x27, "",     R_NIBBLE, 1, { 0 } },
    { 0x28, "",     R_NIBBLE, 1, { 0 } },
    { 0x29, "",     R_BYTE,   1, { 0 } },
    { 0x30, "C",    R_BYTE,   1, { 0 } },
    { 0x31, "1",    R_BYTE,   1, { 0 } },
    { 0x32, "C",    R_STATUS, 0, { 13 } },
    { 0x33, "1",    R_STATUS, 0, { 13 } },
    { 0x39, "12",   R_NONE,   0, { 3 } },
    { 0x3A, "123",  R_NONE,   0, { 4, 3 } },
    { 0x3B, "12",   R_BYTE,   0, { 7, 6 } },
    { 0x3C, "123",  R_BYTE,   0, { 8, 7, 6 } },
    { 0x3D, "",     R_STATUS, 1, { 0 } },
};

static const FixedTT *find_fixed(int tt)
{
    size_t i;
    for (i = 0; i < sizeof fixed_tts / sizeof fixed_tts[0]; i++)
        if (fixed_tts[i].tt == tt) return &fixed_tts[i];
    return NULL;
}

/* Variable-length transfer types: kind, resume flag, timeout code */
typedef struct { int tt, kind, resume, code; } VariableTT;

static const VariableTT variable_tts[] = {
    { 0x2C, K_SEND, 0, 10 },            { 0x3E, K_SEND, 1, 10 },
    { 0x2D, K_VEC_PERIODIC, 0, 11 },    { 0x3F, K_VEC_PERIODIC, 1, 11 },
    { 0x2E, K_RECV, 0, 12 },            { 0x40, K_RECV, 1, 12 },
    { 0x34, K_VEC_CONTINUOUS, 0, 14 },  { 0x41, K_VEC_CONTINUOUS, 1, 14 },
    { 0x35, K_RECV_OVERLAPPED, 0, 15 }, { 0x42, K_RECV_OVERLAPPED, 1, 15 },
    { 0x36, K_SEND, 0, 18 },            { 0x43, K_SEND, 1, 18 },
    { 0x37, K_RECV, 0, 16 },            { 0x44, K_RECV, 1, 16 },
    { 0x38, K_NIBBLES, 0, 17 },         { 0x45, K_NIBBLES, 1, 17 },
};

static const VariableTT *find_variable(int tt)
{
    size_t i;
    for (i = 0; i < sizeof variable_tts / sizeof variable_tts[0]; i++)
        if (variable_tts[i].tt == tt) return &variable_tts[i];
    return NULL;
}

static int gen2(int tt)
{
    return tt < TT_GEN2_FIRST ? tt + TT_GEN1_TO_GEN2 : tt;
}

int u48_is_hardware_tt(int tt)
{
    /* First-generation TTs exist up to 1Ch; resume TTs only in gen. 2 */
    if (tt < 0x01 || tt > 0x45) return 0;
    if (tt < TT_GEN2_FIRST && tt + TT_GEN1_TO_GEN2 > 0x38) return 0;
    tt = gen2(tt);
    return find_fixed(tt) != NULL || find_variable(tt) != NULL;
}

u32 u48_buffer_extent(int tt, const U48Transfer *x)
{
    U48Job j;
    U48Transfer copy = *x;          /* u48_job_start only reads it; a copy keeps that so */
    if (!u48_is_hardware_tt(tt)) return 0;
    u48_job_start(&j, tt, &copy, 0);
    switch (j.kind) {
    case K_FIXED:
        return 0;
    case K_RECV_OVERLAPPED:
        return j.n;                 /* BufferPtr[0 .. n-1], no offset */
    case K_VEC_PERIODIC:
    case K_VEC_CONTINUOUS:
        return j.vs == 0 ? 0 : (u32)j.resume + j.total;
    default:                        /* send, receive, nibbles: BufferPtr[0 .. off+n-1] */
        return (u32)j.resume + j.n;
    }
}

/* A legacy status register image of the low nibble (shim spec 5.5): Busy
   inverted in bit 7 (Busy is low after the wait), the nibble in bits 6..3,
   bits 2..0 set. */
static u8 status_image(u8 b)
{
    return (u8)(0x80 | ((b & 0x0F) << 3) | 0x07);
}

static u8 returned(int read_kind, u8 b)
{
    switch (read_kind) {
    case R_NIBBLE: return (u8)(b & 0x0F);
    case R_STATUS: return status_image(b);
    default: return b;
    }
}

static void add_config(U48Job *j, int option, u16 value)
{
    j->config_option[j->n_config] = option;
    j->config_value[j->n_config] = value;
    j->n_config++;
}

/* ---- Starting a transfer ------------------------------------------------------ */
void u48_job_start(U48Job *j, int tt, U48Transfer *x, u8 bus_byte)
{
    const FixedTT *f;
    const VariableTT *v;
    u32 off;

    memset(j, 0, sizeof *j);
    x->written = 0;
    j->gen1 = tt < TT_GEN2_FIRST;
    j->tt = gen2(tt);
    j->x = x;
    j->bus_byte = bus_byte;
    j->rc = RC_SUCCESS;
    j->max_per_op = MAX_STROBES;

    f = find_fixed(j->tt);
    if (f) {
        size_t i, n = strlen(f->bytes);
        j->kind = K_FIXED;
        for (i = 0; i < n; i++)
            j->fixed[i] = f->bytes[i] == 'C' ? x->opcode_byte : x->param[f->bytes[i] - '1'];
        j->data = j->fixed;
        j->total = (u32)n;
        j->cc = (n && f->bytes[0] == 'C') ? CC_ONE_COMMAND : CC_NOT_COMMAND;
        j->read_kind = f->read;
        j->nn = f->read == R_BYTE ? NN_BOTH : f->read == R_NONE ? NN_NONE : NN_LOW;
        j->schedule = f->read == R_NONE ? RS_FINAL_SKIP
                    : f->read_first ? RS_OVERLAPPED_SKIP : RS_FINAL_READ;
        j->codes = f->codes;
        return;
    }

    v = find_variable(j->tt);
    j->kind = v->kind;
    j->resume = v->resume;
    off = (u32)j->resume;
    j->n = x->request_size;
    j->vs = x->test_vec_size;
    j->cc = CC_NOT_COMMAND;

    switch (v->kind) {
    case K_SEND:
        if (j->tt == 0x36 || j->tt == 0x43) j->cc = CC_ALL_COMMAND;
        j->schedule = RS_FINAL_WAIT;
        j->nn = NN_NONE;
        j->data = x->buffer + off;
        j->total = j->n;
        break;

    case K_RECV:
    case K_NIBBLES:
        j->schedule = RS_ARRAY_READ;
        if (v->kind == K_NIBBLES) {
            j->nn = NN_LOW;
            j->read_kind = R_STATUS;
            j->data = x->buffer + off;
        } else {
            j->nn = NN_BOTH;
            j->read_kind = R_BYTE;
            j->data = NULL;
            /* 2E does not load the data lines (shim spec 5.6); 37 loads
               OpcodeByte, but its resume (44) does not. */
            j->data_const = (j->tt == 0x37) ? x->opcode_byte : bus_byte;
            if (j->tt == 0x37 || j->tt == 0x44) j->cc = CC_ALL_COMMAND;
        }
        j->pre_read = j->resume;        /* resume: read for the timed-out strobe */
        j->total = j->n;
        j->max_per_op = MAX_IN_BYTES;
        break;

    case K_RECV_OVERLAPPED:
        j->schedule = RS_OVERLAPPED_WAIT;
        j->nn = NN_BOTH;
        j->read_kind = R_BYTE;
        j->data = NULL;
        j->data_const = j->resume ? bus_byte : x->padding_byte;
        j->total = j->n;
        j->max_per_op = MAX_IN_BYTES;
        break;

    case K_VEC_PERIODIC:
    case K_VEC_CONTINUOUS:
        j->schedule = RS_ARRAY_TEST;
        j->data = x->buffer + off;
        if (j->resume) {
            /* current_pos = ResumeData (int16); the rest of its vector */
            int next = (short)(x->return_data & 0xFFFF) + 1;
            if (next >= (int)j->vs) j->k0 = 0;
            else if (next < 0) j->k0 = j->vs;   /* not expected; clamped */
            else j->k0 = j->vs - (u32)next;
            j->p0 = j->vs - j->k0 - 1;          /* the position that timed out */
        }
        if (j->vs == 0) {
            /* No strobes at all: only the waits and, for 2D, the checks of
               the byte already there (done here from one read). */
            j->schedule = RS_FINAL_WAIT;
            j->nn = NN_NONE;
            j->total = 0;
            if (v->kind == K_VEC_PERIODIC && j->n > 0) {
                j->pre_read = 1;
                j->nn = NN_BOTH;
            }
            break;
        }
        j->total = j->k0 + j->n * j->vs;
        if (v->kind == K_VEC_PERIODIC) {
            j->nn = NN_BOTH;
            add_config(j, OPT_IGNORE_BITS, (u16)(0xFF00 | x->check_bits_ignore));
            add_config(j, OPT_CHECK_PERIOD, (u16)j->vs);        /* counter := 0 */
            if (j->resume) add_config(j, OPT_CHECK_COUNTER, (u16)(j->vs - j->k0));
            /* CheckBitsActual: every ArrayTest reply carries the byte of
               its last test (shim spec 4.2); tested_in_op says if there
               was one */
            j->c0 = j->resume ? j->vs - j->k0 : 0;
        } else {
            j->nn = NN_LOW;
            add_config(j, OPT_IGNORE_BITS, 0xFFFE);             /* bit 0 only */
            add_config(j, OPT_CHECK_PERIOD, 1);                 /* every byte */
            if (j->resume) add_config(j, OPT_CHECK_COUNTER, 1); /* test the over byte */
        }
        break;
    }
}

/* ---- Operations ---------------------------------------------------------------- */
static int fill_data_op(U48Job *j, U48Op *op, int strobes, int out_room, int in_room)
{
    memset(op, 0, sizeof *op);
    op->kind = U48_OP_DATA;
    op->opcode = (u8)(j->cc | j->nn | j->schedule);
    if (strobes == 0 && j->schedule == RS_OVERLAPPED_WAIT)
        op->opcode = (u8)(j->cc | RS_FINAL_WAIT);   /* RequestSize 0: the wait only */
    op->strobes = strobes;
    op->first_strobe = j->emitted;
    if (strobes == 0) op->n_out = 0;
    else if (j->data) { op->out = j->data + j->emitted; op->n_out = strobes; }
    else { op->out_const = j->data_const; op->n_out = 1; }
    op->max_in = u48_max_in_bytes(j->schedule, strobes);
    return 4 + op->n_out <= out_room && 4 + op->max_in <= in_room;
}

/* A 0-strobe operation that reads the byte waiting before any strobe:
   FinalRead with no strobes reads the "over" byte (shim spec 4.5). */
static int fill_over_read(U48Job *j, U48Op *op, int role, int out_room, int in_room)
{
    memset(op, 0, sizeof *op);
    op->kind = U48_OP_DATA;
    op->opcode = (u8)(CC_NOT_COMMAND | (j->nn ? j->nn : NN_BOTH) | RS_FINAL_READ);
    op->first_strobe = 0;
    op->max_in = 1;
    op->role = role;
    return 4 <= out_room && 5 <= in_room;
}

int u48_job_next(U48Job *j, U48Op *op, int out_room, int in_room)
{
    for (;;) {
        switch (j->stage) {
        case 0:                                 /* configuration first */
            if (j->config_done < j->n_config) {
                if (out_room < 4 || in_room < 2) return 0;
                memset(op, 0, sizeof *op);
                op->kind = U48_OP_CONFIG;
                op->option = j->config_option[j->config_done];
                op->value = j->config_value[j->config_done];
                j->config_done++;
                return 1;
            }
            j->stage = 1;
            break;

        case 1:                                 /* resume: the pending read */
            j->stage = 2;
            if (j->pre_read) {
                if (!fill_over_read(j, op, U48_ROLE_PRE, out_room, in_room)) {
                    j->stage = 1;
                    return 0;
                }
                return 1;
            }
            break;

        case 2: {                               /* the main part */
            u32 left = j->total - j->emitted;
            int s;
            if (left == 0 && (j->main_ops > 0 || j->pre_read)) {
                j->stage = 3;           /* done */
                break;
            }
            s = left > (u32)j->max_per_op ? j->max_per_op : (int)left;
            if (j->kind == K_FIXED) {
                if (!fill_data_op(j, op, s, out_room, in_room)) return 0;
            } else {
                /* as many strobes as fit; PacketLength (one byte) counts
                   StrobeCount and the OutBytes */
                if (j->data && s > MAX_OUT_BYTES) s = MAX_OUT_BYTES;
                if (j->data && s > out_room - 4) s = out_room - 4;
                if (u48_max_in_bytes(j->schedule, s) > in_room - 4
                    && (j->schedule == RS_ARRAY_READ || j->schedule == RS_OVERLAPPED_WAIT))
                    s = in_room - 4;
                if (s < 0 || (s == 0 && left > 0)) return 0;
                if (!fill_data_op(j, op, s, out_room, in_room)) return 0;
            }
            j->emitted += (u32)s;
            j->main_ops++;
            return 1;
        }

        default:
            return -1;
        }
    }
}

/* ---- Results ----------------------------------------------------------------------- */
/* A byte read at read opportunity r (r strobes done before it). */
static void store_read(U48Job *j, const U48Op *op, u32 r, u8 b)
{
    U48Transfer *x = j->x;
    switch (j->kind) {
    case K_FIXED:
        WROTE(x, return_data, U48_WROTE_RETURN_DATA, (x->return_data & 0xFFFFFF00UL) | returned(j->read_kind, b));
        break;
    case K_RECV:
    case K_NIBBLES:
        /* The read after strobe r goes to BufferPtr[off + r - 1]. A resume
           first reads for the strobe that timed out: BufferPtr[0]. */
        if (op->role == U48_ROLE_PRE) x->buffer[0] = returned(j->read_kind, b);
        else {
            u8 *p = &x->buffer[(u32)j->resume + r - 1];
            /* 38/45 replace the byte sent with the image read: keep the
               byte, it is what the data lines hold */
            j->sent_before_read = *p;
            j->read_after = r;
            *p = returned(j->read_kind, b);
        }
        break;
    case K_RECV_OVERLAPPED:
        x->buffer[r] = b;
        break;
    case K_VEC_PERIODIC:
        /* TestVecSize 0: the byte the checks look at */
        j->have_tested = 1;
        j->tested = b;
        break;
    }
}

/* 2D/3F: did this ArrayTest operation make a test? Its read opportunity
   after t strobes of the transfer (t from 0) tests when the counter gets to
   the period there: (c0 + t) a non-zero multiple of TestVecSize. The
   opportunities it completed: from its "over" (unless the operation before
   it already had that one as its "last") up to its last strobe, or the one
   before if the wait after that one failed. */
static int tested_in_op(const U48Job *j, const U48Op *op, int rc, int strobes)
{
    u32 lo = op->first_strobe == 0 ? 0 : op->first_strobe + 1;
    u32 hi = op->first_strobe + (u32)strobes;
    u32 first;
    if (rc != RC_SUCCESS) {
        if (strobes == 0) return 0;
        hi--;
    }
    if (hi < lo) return 0;
    lo += j->c0;
    hi += j->c0;
    if (lo == 0) lo = 1;
    first = (lo + j->vs - 1) / j->vs * j->vs;
    return first <= hi;
}

int u48_job_result(U48Job *j, const U48Op *op, int rc, int strobes, const u8 *in, int n_in)
{
    u32 first_read;
    int k;

    if (op->kind != U48_OP_DATA) {
        if (rc != RC_SUCCESS) { j->rc = rc; return 0; }
        return 1;
    }
    if (op->role == U48_ROLE_MAIN)
        j->strobes_done = op->first_strobe + (u32)strobes;

    if (op->strobes == 0 || op->role != U48_ROLE_MAIN) first_read = op->first_strobe;
    else switch (op->opcode & 7) {
        case RS_OVERLAPPED_SKIP:
        case RS_OVERLAPPED_WAIT: first_read = op->first_strobe; break;
        case RS_FINAL_READ:      first_read = op->first_strobe + (u32)op->strobes; break;
        default:                 first_read = op->first_strobe + 1; break;
    }

    if (rc == RC_ASSERT_FAILED && n_in > 0) {
        j->errant = in[n_in - 1];
        j->rc = rc;
        return 0;
    }
    if ((op->opcode & 7) == RS_ARRAY_TEST && j->kind == K_VEC_PERIODIC && n_in > 0
        && tested_in_op(j, op, rc, strobes)) {
        j->have_tested = 1;
        j->tested = in[n_in - 1];
    }
    if ((op->opcode & 7) != RS_ARRAY_TEST && (op->opcode & 7) != RS_FINAL_TEST)
        for (k = 0; k < n_in; k++)
            store_read(j, op, first_read + (u32)k, in[k]);
    if (rc != RC_SUCCESS) {
        j->rc = rc == RC_ASSERT_FAILED ? RC_BUSY_TIMEOUT : rc;
        return 0;
    }
    return 1;
}

/* ---- Finishing ----------------------------------------------------------------------- */
static u32 timed_out(const U48Job *j, int code)
{
    return j->gen1 ? 0 : (u32)code;
}

u32 u48_job_finish(U48Job *j, u8 *bus_byte)
{
    U48Transfer *x = j->x;
    u32 w = j->strobes_done;
    u32 off = (u32)j->resume;
    int ok = j->rc == RC_SUCCESS;
    int failed = j->rc == RC_ASSERT_FAILED;
    const VariableTT *v = find_variable(j->tt);
    int code = v ? v->code : 0;

    x->buffer_advance = 0;
    if (w > 0)
        *bus_byte = j->kind == K_NIBBLES && j->read_after == w ? j->sent_before_read
                  : j->data ? j->data[w - 1] : j->data_const;
    /* 35 and 37 load PaddingByte or OpcodeByte once the first wait has
       passed, before their loop, even if they then send nothing. */
    if ((ok || failed || w > 0) && !j->resume
        && (j->kind == K_RECV_OVERLAPPED || j->tt == 0x37))
        *bus_byte = j->data_const;

    if (!ok && !failed && w == 0)
        return timed_out(j, CODE_FIRST_WAIT);   /* the first wait: nothing changed */

    switch (j->kind) {
    case K_FIXED:
        return ok ? 1 : timed_out(j, j->codes[w - 1]);

    case K_SEND:
    case K_RECV:
    case K_NIBBLES:
        if (ok) {
            WROTE(x, request_size, U48_WROTE_REQUEST_SIZE, 0xFFFF);
            x->buffer_advance = (long)(off + j->n);
            return 1;
        }
        WROTE(x, request_size, U48_WROTE_REQUEST_SIZE, (u16)(j->n - w));
        x->buffer_advance = (long)(off + w - 1);
        return timed_out(j, code);

    case K_RECV_OVERLAPPED:
        if (ok) {
            WROTE(x, request_size, U48_WROTE_REQUEST_SIZE, 0xFFFF);
            x->buffer_advance = (long)j->n;
            return 1;
        }
        WROTE(x, request_size, U48_WROTE_REQUEST_SIZE, (u16)(j->n - w));
        x->buffer_advance = (long)w;
        return timed_out(j, code);

    case K_VEC_PERIODIC:
    case K_VEC_CONTINUOUS: {
        u32 vs = j->vs, n = j->n;
        if (vs == 0) {
            /* No strobes: 2D checks the byte already there N times. */
            if (j->kind == K_VEC_PERIODIC && n > 0 && j->have_tested) {
                WROTE(x, check_bits_actual, U48_WROTE_CHECK_BITS_ACTUAL, j->tested);
                if ((u8)(j->tested | x->check_bits_ignore) != 0xFF) {
                    WROTE(x, check_failed, U48_WROTE_CHECK_FAILED, 1);
                    WROTE(x, request_size, U48_WROTE_REQUEST_SIZE, (u16)(n - 1));
                    return 1;
                }
            }
            WROTE(x, check_failed, U48_WROTE_CHECK_FAILED, 0);
            if (!(j->kind == K_VEC_CONTINUOUS && n == 0 && !j->resume))
                WROTE(x, request_size, U48_WROTE_REQUEST_SIZE, 0xFFFF);
            return 1;
        }
        if (ok) {
            WROTE(x, check_failed, U48_WROTE_CHECK_FAILED, 0);
            /* 34 with RequestSize 0 returns at once, leaving it at 0 */
            if (!(j->kind == K_VEC_CONTINUOUS && n == 0 && !j->resume))
                WROTE(x, request_size, U48_WROTE_REQUEST_SIZE, 0xFFFF);
            x->buffer_advance = (long)(off + j->k0 + n * vs);
            if (j->have_tested) WROTE(x, check_bits_actual, U48_WROTE_CHECK_BITS_ACTUAL, j->tested);
            return 1;
        }
        if (failed) {
            WROTE(x, check_failed, U48_WROTE_CHECK_FAILED, 1);
            x->buffer_advance = (long)(off + w);
            if (j->kind == K_VEC_PERIODIC) {
                WROTE(x, check_bits_actual, U48_WROTE_CHECK_BITS_ACTUAL, j->errant);
                WROTE(x, request_size, U48_WROTE_REQUEST_SIZE, (u16)(n - (w - j->k0) / vs));
            } else {
                WROTE(x, request_size, U48_WROTE_REQUEST_SIZE, (u16)(w <= j->k0 ? n : n - (w - j->k0 - 1) / vs - 1));
            }
            return 1;
        }
        /* timed out in the wait after strobe w; CheckBitsActual is the
           byte of the last vector that passed, if there was one */
        if (j->have_tested) WROTE(x, check_bits_actual, U48_WROTE_CHECK_BITS_ACTUAL, j->tested);
        if (w <= j->k0) {
            WROTE(x, request_size, U48_WROTE_REQUEST_SIZE, (u16)n);
            WROTE(x, return_data, U48_WROTE_RESUME_DATA, (x->return_data & 0xFFFF0000UL) | ((j->p0 + w) & 0xFFFF));
        } else {
            u32 jj = w - j->k0 - 1;
            WROTE(x, request_size, U48_WROTE_REQUEST_SIZE, (u16)(n - jj / vs - 1));
            WROTE(x, return_data, U48_WROTE_RESUME_DATA, (x->return_data & 0xFFFF0000UL) | ((jj % vs) & 0xFFFF));
        }
        x->buffer_advance = (long)(off + w - 1);
        return timed_out(j, code);
    }
    }
    return timed_out(j, CODE_FIRST_WAIT);
}
