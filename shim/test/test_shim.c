/*
 * test_shim.c - layer 1 and 2 tests of the shim (docs/notes/test-plan.md).
 *
 * Three parts, all in this file:
 *   - a simulated LT48: takes a byte per strobe, answers through a reply
 *     register, and can be told to hang (Busy stays high) after a given
 *     strobe, or from the start;
 *   - a reference model of the old kernel plug-in, written directly from the
 *     driver interface spec: the phase table (section 4, fixed-length TTs)
 *     and the pseudo-code of section 4.3 (variable-length TTs). It drives a
 *     simulated parallel port connected to its own simulated LT48;
 *   - a software FX2 that runs the USB2LT48 protocol (shim spec section 4)
 *     on another simulated LT48, behind a test transport for the session.
 *
 * Every test runs a transfer type through the reference model and through
 * the shim (core + session + software FX2) with identical LT48s, and
 * compares dwResult, every LtTransfer field, the buffer, and every byte the
 * LT48 received with its nCommand level. After a timeout both LT48s are
 * released and the resume TT is run the same way.
 *
 * Usage: test_shim [iterations] [seed]
 */
#include "../u48_session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Random numbers ------------------------------------------------------- */
static u32 rng_state = 1;
static u32 rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}
static u32 below(u32 n) { return n ? rnd() % n : 0; }

/* ---- Simulated LT48 ---------------------------------------------------------- */
#define MAX_RECEIVED 70000
typedef struct {
    u8 reply;               /* the reply register */
    u8 pending;             /* reply loaded when Busy clears */
    int busy;               /* 1 = Busy stays high (hung) */
    long hang_after;        /* hang after this many strobes; -1 = never */
    u32 strobes;
    u8 response[2][256];    /* reply for a data byte [1] or a command byte [0] */
    u8 *received;           /* bytes received ... */
    u8 *received_command;   /* ... and their nCommand levels */
    int violations;         /* strobes while Busy was high */
} Lt48;

static void lt48_init(Lt48 *m, u32 seed, int fail_odds)
{
    u32 save = rng_state;
    int i, c;
    memset(m, 0, sizeof *m);
    m->received = malloc(MAX_RECEIVED);
    m->received_command = malloc(MAX_RECEIVED);
    rng_state = seed ? seed : 1;
    for (c = 0; c < 2; c++)
        for (i = 0; i < 256; i++) {
            u8 r = (u8)rnd();
            /* bit 0 is the pass/fail bit of the test vectors: mostly 1 */
            if (fail_odds && below((u32)fail_odds) != 0) r |= 1;
            m->response[c][i] = r;
        }
    m->reply = (u8)rnd();
    m->hang_after = -1;
    rng_state = save;
}

static void lt48_free(Lt48 *m)
{
    free(m->received);
    free(m->received_command);
}

static void lt48_strobe(Lt48 *m, u8 byte, int ncommand)
{
    if (m->busy) m->violations++;
    if (m->strobes < MAX_RECEIVED) {
        m->received[m->strobes] = byte;
        m->received_command[m->strobes] = (u8)ncommand;
    }
    m->strobes++;
    m->pending = m->response[ncommand ? 1 : 0][byte];
    if ((long)m->strobes == m->hang_after) m->busy = 1;
    else m->reply = m->pending;
}

static void lt48_release(Lt48 *m)
{
    if (m->busy) {
        m->busy = 0;
        m->reply = m->pending;
    }
    m->hang_after = -1;
}

/* ---- Reference model of the old kernel plug-in -------------------------------- */
/* The LtTransfer_t fields, as the old driver saw them */
typedef struct {
    u32 return_data;
    u8 padding, opcode, p[3];
    u8 *buffer;             /* BufferPtr */
    u16 test_vec_size, request_size;
    u32 check_failed;
    u8 check_bits_actual, check_bits_ignore;
} RefTransfer;

typedef struct {
    Lt48 *lt;
    u8 bus;                 /* the data register */
    int command_mode;       /* nCommand low */
} RefPort;

/* wait_until_not_busy: 0 if not busy, else the timeout code; resume_pos
   goes into the low WORD of ReturnData_ResumeData, the only part used for
   ResumeData (driver spec section 4) */
#define WAIT(code) do { if (port->lt->busy) { result = (code); goto timeout; } } while (0)
#define WAIT_VEC(code, pos) do { if (port->lt->busy) { \
                                    x->return_data = (x->return_data & 0xFFFF0000UL) | ((u32)(pos) & 0xFFFF); \
                                    result = (code); goto timeout; } } while (0)

static void strobe(RefPort *port) { lt48_strobe(port->lt, port->bus, !port->command_mode); }
static u8 read_byte(RefPort *port) { return port->lt->reply; }
static u8 read_status(RefPort *port)
{
    /* Busy (low now) inverted in bit 7, the low nibble in bits 6..3, 2..0 = 1 */
    return (u8)(0x80 | ((port->lt->reply & 0x0F) << 3) | 0x07);
}

/* Fixed-length TTs: the phase table of the driver spec, column by column */
static const struct { int tt; const char *phases; } ref_fixed[] = {
    { 0x1D, "W2 CM CC CS" },
    { 0x1E, "W2 CM CC CS W3 DM P1 DS" },
    { 0x1F, "W2 CM CC CS W4 DM P1 DS W3 P2 DS" },
    { 0x20, "W2 CM CC CS W5 DM P1 DS W4 P2 DS W3 P3 DS" },
    { 0x21, "W2 CM C0 CS W6 DM 8B" },
    { 0x22, "W2 CM CC CS W7 DM P1 DS W6 8B" },
    { 0x23, "W2 CM CC CS W8 DM P1 DS W7 P2 DS W6 8B" },
    { 0x24, "W2 CM CC CS W9 DM P1 DS W8 P2 DS W7 P3 DS W6 8B" },
    { 0x25, "W2 DM P1 DS" },
    { 0x26, "W2 DM P1 DS W6 8B" },
    { 0x27, "W2 DM 4B" },
    { 0x28, "W2 DM 4B" },
    { 0x29, "W2 DM 8B" },
    { 0x30, "W2 DM 8B CM CC CS" },
    { 0x31, "W2 DM 8B P1 DS" },
    { 0x32, "W2 CM CC CS WD DM 5B" },
    { 0x33, "W2 DM P1 DS WD 5B" },
    { 0x39, "W2 DM P1 DS W3 P2 DS" },
    { 0x3A, "W2 DM P1 DS W4 P2 DS W3 P3 DS" },
    { 0x3B, "W2 DM P1 DS W7 P2 DS W6 8B" },
    { 0x3C, "W2 DM P1 DS W8 P2 DS W7 P3 DS W6 8B" },
    { 0x3D, "W2 DM 5B" },
};

static u32 ref_fixed_tt(RefPort *port, int tt, RefTransfer *x)
{
    size_t i;
    const char *ph = NULL;
    u32 result;
    for (i = 0; i < sizeof ref_fixed / sizeof ref_fixed[0]; i++)
        if (ref_fixed[i].tt == tt) ph = ref_fixed[i].phases;
    for (; *ph; ph += ph[2] ? 3 : 2) {
        char a = ph[0], b = ph[1];
        if (a == 'W') {
            int code = b >= 'A' ? b - 'A' + 10 : b - '0';
            WAIT(code);
        } else if (a == 'C' && b == 'M') port->command_mode = 1;
        else if (a == 'D' && b == 'M') port->command_mode = 0;
        else if (a == 'C' && (b == 'C' || b == '0')) port->bus = x->opcode;
        else if (a == 'P') port->bus = x->p[b - '1'];
        else if ((a == 'C' || a == 'D') && b == 'S') strobe(port);
        else if (a == '8') x->return_data = (x->return_data & 0xFFFFFF00UL) | read_byte(port);
        else if (a == '4') x->return_data = (x->return_data & 0xFFFFFF00UL) | (read_byte(port) & 0x0F);
        else if (a == '5') x->return_data = (x->return_data & 0xFFFFFF00UL) | read_status(port);
    }
    return 1;
timeout:
    return result;
}

/* Variable-length TTs: the pseudo-code of driver spec 4.3, nearly verbatim */
static u32 ref_variable_tt(RefPort *port, int tt, RefTransfer *x)
{
    u32 result;
    short current_pos;
    switch (tt) {
    case 0x2C: case 0x3E:                       /* 4.3.1 send bytes */
        WAIT(2);
        port->command_mode = 0;
        if (tt == 0x3E) goto resume_1;
        while (x->request_size-- != 0) {
            port->bus = *x->buffer;
            strobe(port);
            WAIT(10);
        resume_1:
            ++x->buffer;
        }
        return 1;

    case 0x2D: case 0x3F:                       /* 4.3.2 vectors, periodic test */
        current_pos = (short)x->return_data;
        WAIT(2);
        port->command_mode = 0;
        if (tt == 0x3F) goto resume_2;
        while (x->request_size-- != 0) {
            for (current_pos = 0; current_pos < (short)x->test_vec_size; ++current_pos) {
                port->bus = *x->buffer;
                strobe(port);
                WAIT_VEC(11, current_pos);
            resume_2:
                ++x->buffer;
            }
            x->check_bits_actual = read_byte(port);
            if ((u8)(x->check_bits_actual | x->check_bits_ignore) != 0xFF) {
                x->check_failed = 1;
                return 1;
            }
        }
        x->check_failed = 0;
        return 1;

    case 0x2E: case 0x40:                       /* 4.3.3 receive bytes */
        WAIT(2);
        port->command_mode = 0;
        if (tt == 0x40) goto resume_3;
        while (x->request_size-- != 0) {
            strobe(port);
            WAIT(12);
        resume_3:
            *x->buffer = read_byte(port);
            ++x->buffer;
        }
        return 1;

    case 0x34: case 0x41:                       /* 4.3.4 vectors, continuous test */
        current_pos = (short)x->return_data;
        WAIT(2);
        port->command_mode = 0;
        if (tt == 0x41) goto resume_4;
        if (x->request_size == 0) {
            x->check_failed = 0;
            return 1;
        }
        while (x->request_size-- != 0) {
            for (current_pos = 0; current_pos < (short)x->test_vec_size; ++current_pos) {
                port->bus = *x->buffer;
                strobe(port);
                WAIT_VEC(14, current_pos);
            resume_4:
                ++x->buffer;
                if (((read_byte(port) & 0x0F) | 0xFE) != 0xFF) {
                    x->check_failed = 1;
                    return 1;
                }
            }
        }
        x->check_failed = 0;
        return 1;

    case 0x35: case 0x42:                       /* 4.3.5 receive overlapped */
        WAIT(2);
        port->command_mode = 0;
        if (tt == 0x42) goto resume_5;
        port->bus = x->padding;
        while (x->request_size-- != 0) {
            *x->buffer = read_byte(port);
            ++x->buffer;
            strobe(port);
            WAIT(15);
        resume_5:
            ;
        }
        return 1;

    case 0x36: case 0x43:                       /* 4.3.6 send bytes, command mode */
        WAIT(2);
        port->command_mode = 1;
        if (tt == 0x43) goto resume_6;
        while (x->request_size-- != 0) {
            port->bus = *x->buffer;
            strobe(port);
            WAIT(18);
        resume_6:
            ++x->buffer;
        }
        return 1;

    case 0x37: case 0x44:                       /* 4.3.7 receive bytes, command mode */
        WAIT(2);
        port->command_mode = 1;
        if (tt == 0x44) goto resume_7;
        port->bus = x->opcode;
        while (x->request_size-- != 0) {
            strobe(port);
            WAIT(16);
        resume_7:
            *x->buffer = read_byte(port);
            ++x->buffer;
        }
        return 1;

    case 0x38: case 0x45:                       /* 4.3.8 send bytes, receive nibbles */
        WAIT(2);
        port->command_mode = 0;
        if (tt == 0x45) goto resume_8;
        while (x->request_size-- != 0) {
            port->bus = *x->buffer;
            strobe(port);
            WAIT(17);
        resume_8:
            *x->buffer = read_status(port);
            ++x->buffer;
        }
        return 1;
    }
    return TT_UNDEFINED_RESULT;
timeout:
    return result;
}

static u32 ref_transfer(RefPort *port, int tt, RefTransfer *x)
{
    int g2 = tt < TT_GEN2_FIRST ? tt + TT_GEN1_TO_GEN2 : tt;
    u32 r = (g2 >= 0x2C && g2 <= 0x38 && g2 != 0x2F && g2 != 0x30 && g2 != 0x31
             && g2 != 0x32 && g2 != 0x33) || g2 >= 0x3E
          ? ref_variable_tt(port, g2, x) : ref_fixed_tt(port, g2, x);
    if (tt < TT_GEN2_FIRST && r != 1) r = 0;   /* first generation: 0 on a timeout */
    return r;
}

/* ---- Software FX2 ------------------------------------------------------------- */
typedef struct {
    Lt48 *lt;
    int in_mode;
    u8 expected_a;
    u16 high_word;
    u8 ignore;
    u16 period, counter;
    u8 tested;                  /* ArrayTest: the byte of the op's last test */
    u8 bus;
    int ncommand;
    int max_packet;
    int limit_violations;       /* packets or replies over the limits */
    u8 expected_seq;            /* SequenceNumbers count up (shim spec 4.3) */
    int sequence_errors;
    int lt48_resets;            /* mode entries with LT48_RESET */
    u8 reply[1024];
    int reply_len;
} SoftFx2;

static void fx2_reply(SoftFx2 *f, u8 b) { f->reply[f->reply_len++] = b; }

static const u8 fx2_actions[8][3] = {   /* over, mid, last: W(ait) S(kip) R(ead) T(est) A(rray test) */
    { 'W', 'W', 'S' }, { 'W', 'W', 'W' }, { 'W', 'W', 'T' }, { 'W', 'W', 'R' },
    { 'R', 'R', 'S' }, { 'R', 'R', 'W' }, { 'A', 'A', 'A' }, { 'W', 'R', 'R' },
};

/* One read opportunity. Returns RC_SUCCESS or the code that ends the op. */
static int fx2_opportunity(SoftFx2 *f, int action, u8 fill, int *n_in, u8 *in)
{
    u8 b;
    if (action == 'S') return RC_SUCCESS;
    if (f->lt->busy) return RC_BUSY_TIMEOUT;
    b = (u8)(f->lt->reply | fill);
    if (action == 'R') { in[(*n_in)++] = b; return RC_SUCCESS; }
    if (action == 'A') {
        if (f->counter != f->period) return RC_SUCCESS;
        f->counter = 0;
        f->tested = b;          /* the reply's one byte (shim spec 4.2) */
        return (u8)(b | f->ignore) != 0xFF ? RC_ASSERT_FAILED : RC_SUCCESS;
    }
    if (action == 'T') {
        if ((u8)(b | f->ignore) != 0xFF) { in[(*n_in)++] = b; return RC_ASSERT_FAILED; }
    }
    return RC_SUCCESS;
}

static void fx2_packet(SoftFx2 *f, const u8 *p, int len)
{
    int pos = 0;
    static const u8 fills[4] = { 0xFF, 0xF0, 0x0F, 0x00 };
    f->reply_len = 0;
    if (len > f->max_packet) f->limit_violations++;
    while (pos < len) {
        u8 op = p[pos];
        u16 hw = f->high_word;
        f->high_word = 0;
        if (op < 0x30) { f->limit_violations++; return; }  /* the shim never sends these */
        if (op < 0x40) {                                    /* configuration */
            u8 seq = p[pos + 1];
            u16 v = (u16)(p[pos + 2] | p[pos + 3] << 8);
            int opt = op & 7, rc = RC_SUCCESS;
            pos += 4;
            if (opt == OPT_CHANGE_MODE && (v & MODE_RECOVERY_RESYNC))
                f->expected_a = op & ABORT_BIT;
            else if (f->in_mode && (op & ABORT_BIT) != f->expected_a)
                continue;
            else if (f->in_mode && seq != f->expected_seq)
                rc = RC_SEQUENCE_ERROR;
            f->expected_seq = (u8)(seq + 1);
            if (rc != RC_SUCCESS) f->sequence_errors++;
            else switch (opt) {
            case OPT_HIGH_WORD: f->high_word = v; break;
            case OPT_CHANGE_MODE:
                f->in_mode = v & MODE_USB2LT48;
                if (v & MODE_LT48_RESET) { f->lt48_resets++; if (f->lt->busy) lt48_release(f->lt); }
                f->ignore = 0xFE; f->period = 1; f->counter = 0;
                f->expected_a = (v & MODE_RECOVERY_RESYNC) ? (op & ABORT_BIT) : 0;
                break;
            case OPT_BUSY_TIMEOUT: break;
            case OPT_IGNORE_BITS: if (hw) rc = RC_BAD_PARAMETER; else f->ignore = (u8)v; break;
            case OPT_CHECK_PERIOD:
                if (hw || v == 0) rc = RC_BAD_PARAMETER; else { f->period = v; f->counter = 0; }
                break;
            case OPT_CHECK_COUNTER:
                if (hw || v > f->period) rc = RC_BAD_PARAMETER; else f->counter = v;
                break;
            default: rc = RC_BAD_OPCODE;
            }
            fx2_reply(f, (u8)rc);
            fx2_reply(f, seq);
            if (rc != RC_SUCCESS) { f->expected_a ^= ABORT_BIT; f->expected_seq = 0; return; }
        } else {                                            /* data transfer */
            u8 seq = p[pos + 1], plen = p[pos + 2], strobes = p[pos + 3];
            const u8 *out = p + pos + 4;
            int n_out = plen - 1, rrr = op & 7, rc = RC_SUCCESS, done = 0, n_in = 0, k;
            int cc = op >> 6;
            u8 in[256], fill = fills[(op >> 4) & 3];
            pos += 3 + plen;
            if (f->in_mode && (op & ABORT_BIT) != f->expected_a) continue;
            if (f->in_mode && seq != f->expected_seq) {
                f->sequence_errors++;
                fx2_reply(f, RC_SEQUENCE_ERROR);
                fx2_reply(f, seq);
                fx2_reply(f, 1);
                fx2_reply(f, 0);
                f->expected_a ^= ABORT_BIT;
                f->expected_seq = 0;
                return;
            }
            f->expected_seq++;
            if (u48_max_in_bytes(rrr, strobes) > MAX_IN_BYTES
                || f->reply_len + 4 + u48_max_in_bytes(rrr, strobes) > f->max_packet
                || (strobes && n_out < 1) || pos > len)
                f->limit_violations++;
            f->tested = 0;
            /* no strobes: FinalTest and FinalRead apply "last" to the over byte */
            rc = fx2_opportunity(f, fx2_actions[rrr][strobes == 0 && (rrr == RS_FINAL_TEST || rrr == RS_FINAL_READ)
                                                     ? 2 : 0], fill, &n_in, in);
            for (k = 0; rc == RC_SUCCESS && k < strobes; k++) {
                u8 b = out[k < n_out ? k : n_out - 1];
                int command = (cc == 3) || (cc == 2 && k == 0);
                f->bus = b;
                f->ncommand = !command;
                lt48_strobe(f->lt, b, !command);
                done++;
                if (rrr == RS_ARRAY_TEST) f->counter++;
                rc = fx2_opportunity(f, fx2_actions[rrr][k + 1 < strobes ? 1 : 2], fill, &n_in, in);
            }
            if (rc == RC_SUCCESS && n_out > strobes) f->bus = out[strobes];
            if (rrr == RS_ARRAY_TEST) in[n_in++] = f->tested;  /* always one byte */
            fx2_reply(f, (u8)rc);
            fx2_reply(f, seq);
            fx2_reply(f, (u8)(1 + n_in));
            fx2_reply(f, (u8)done);
            for (k = 0; k < n_in; k++) fx2_reply(f, in[k]);
            if (rc != RC_SUCCESS) { f->expected_a ^= ABORT_BIT; f->expected_seq = 0; return; }
        }
    }
}

/* ---- Test transport ---------------------------------------------------------- */
#define QUEUE 16
typedef struct {
    SoftFx2 *fx2;
    u8 replies[QUEUE][1024];
    int lengths[QUEUE];
    int head, count;
    u8 log[4096];               /* the last packets sent, for golden tests */
    int log_len;
    int drop;                   /* > 0: the drop-th packet from now gets lost */
    /* Dropouts (carrying on, u48_session.c) */
    int send_fail;              /* > 0: the send_fail-th send from now fails */
    int fail_arrives;           /* ...after its packet reached the FX2 (1) or not (0) */
    int receive_fail;           /* > 0: the receive_fail-th receive from now fails */
    int duplicate;              /* after the next resume, the next reply comes twice */
    int fresh_fx2;              /* resume: the adapter came back with a fresh FX2 */
    int resumes, resumed;
} TestTransport;

static int verbose;

static void dump(const char *what, const u8 *b, int n)
{
    int i;
    printf("%s", what);
    for (i = 0; i < n; i++) printf(" %02X", b[i]);
    printf("\n");
}

static int tt_send(void *ctx, const u8 *packet, int len)
{
    TestTransport *t = ctx;
    if (verbose) dump(">", packet, len);
    if (t->log_len + len <= (int)sizeof t->log) {
        memcpy(t->log + t->log_len, packet, (size_t)len);
        t->log_len += len;
    }
    if (t->drop > 0 && --t->drop == 0) return 1;
    if (t->send_fail > 0 && --t->send_fail == 0 && !t->fail_arrives) return 0;
    fx2_packet(t->fx2, packet, len);
    if (verbose) dump("<", t->fx2->reply, t->fx2->reply_len);
    if (t->fx2->reply_len) {
        int slot = (t->head + t->count) % QUEUE;
        memcpy(t->replies[slot], t->fx2->reply, (size_t)t->fx2->reply_len);
        t->lengths[slot] = t->fx2->reply_len;
        t->count++;
    }
    if (t->fail_arrives && t->send_fail == 0) {     /* arrived, but the send reports a failure */
        t->fail_arrives = 0;
        return 0;
    }
    return 1;
}

static int tt_receive(void *ctx, u8 *reply, int *len, u32 timeout_ms)
{
    TestTransport *t = ctx;
    (void)timeout_ms;
    if (t->receive_fail > 0 && --t->receive_fail == 0) return -1;
    if (!t->count) return 0;
    memcpy(reply, t->replies[t->head], (size_t)t->lengths[t->head]);
    *len = t->lengths[t->head];
    t->head = (t->head + 1) % QUEUE;
    t->count--;
    return 1;
}

static int tt_reset(void *ctx)
{
    TestTransport *t = ctx;
    t->count = 0;
    return 1;
}

/* The soft FX2 runs every packet at once, so after a dropout its replies
   are all queued and nothing waits in it. */
static int tt_resume(void *ctx)
{
    TestTransport *t = ctx;
    t->resumes++;
    if (t->fresh_fx2) return 0;
    if (t->duplicate && t->count && t->count < QUEUE) {
        int slot = (t->head + QUEUE - 1) % QUEUE;   /* the next reply, once more in front */
        memcpy(t->replies[slot], t->replies[t->head], (size_t)t->lengths[t->head]);
        t->lengths[slot] = t->lengths[t->head];
        t->head = slot;
        t->count++;
        t->duplicate = 0;
    }
    return 1;
}

static int tt_request_waiting(void *ctx)
{
    (void)ctx;
    return 0;
}

static void tt_resumed(void *ctx)
{
    ((TestTransport *)ctx)->resumed++;
}

/* ---- Comparing the two paths ------------------------------------------------------ */
static int failures, runs;

#define BUFFER_SIZE 70000

typedef struct {
    Lt48 lt;
    u8 buffer[BUFFER_SIZE];
} Side;

static void fail(const char *what, int tt, u32 seed, u32 a, u32 b)
{
    failures++;
    if (failures <= 20)
        printf("FAIL TT %02X (seed %lu): %s: reference %lX, shim %lX\n", tt, (unsigned long)seed,
               what, (unsigned long)a, (unsigned long)b);
}

/* Resume TT for a variable-length TT (row H4 of the phase table) */
static int resume_tt(int tt)
{
    switch (tt < TT_GEN2_FIRST ? tt + TT_GEN1_TO_GEN2 : tt) {
    case 0x2C: case 0x3E: return 0x3E;
    case 0x2D: case 0x3F: return 0x3F;
    case 0x2E: case 0x40: return 0x40;
    case 0x34: case 0x41: return 0x41;
    case 0x35: case 0x42: return 0x42;
    case 0x36: case 0x43: return 0x43;
    case 0x37: case 0x44: return 0x44;
    case 0x38: case 0x45: return 0x45;
    }
    return 0;
}

static const int all_tts[] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D,
    0x10, 0x11, 0x12, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C,
    0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29,
    0x2C, 0x2D, 0x2E, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38,
    0x39, 0x3A, 0x3B, 0x3C, 0x3D,
};

static U48Session session;
static TestTransport transport;
static SoftFx2 fx2;
static U48Transport tr;
static RefPort port;
static Side ref_side, shim_side;

/* Runs one TT both ways from the same fields and compares everything. */
static int compare_run(int tt, RefTransfer *start, u32 seed, u32 *result_out, RefTransfer *ref_out)
{
    RefTransfer rx = *start;
    U48Transfer ux;
    u32 r_ref, r_shim;
    u32 i;
    int n_before = failures;
    size_t offset = (size_t)(start->buffer - ref_side.buffer);
    static u8 before[BUFFER_SIZE];
    u32 extent;
    long moved;

    memset(&ux, 0, sizeof ux);
    ux.return_data = start->return_data;
    ux.opcode_byte = start->opcode;
    ux.padding_byte = start->padding;
    ux.buffer = shim_side.buffer + offset;
    ux.test_vec_size = start->test_vec_size;
    ux.request_size = start->request_size;
    extent = u48_buffer_extent(tt, &ux);        /* what the capture records */
    memcpy(before, ref_side.buffer, BUFFER_SIZE);

    rx.buffer = ref_side.buffer + offset;
    r_ref = ref_transfer(&port, tt, &rx);

    /* The extent against the reference model: it changes nothing outside
       it, its BufferPtr never moves past it, and a clean success ends
       exactly at it (so it is not larger than needed). */
    for (i = 0; i < BUFFER_SIZE; i++)
        if (ref_side.buffer[i] != before[i] && (i < offset || i - offset >= extent)) {
            fail("buffer change outside u48_buffer_extent (index)", tt, seed, (u32)(i - offset), extent);
            break;
        }
    moved = (long)(rx.buffer - (ref_side.buffer + offset));
    if (moved > (long)extent) fail("BufferPtr past u48_buffer_extent", tt, seed, (u32)moved, extent);
    if (r_ref == 1 && rx.check_failed == 0 && moved != (long)extent && rx.request_size == 0xFFFF)
        fail("u48_buffer_extent on a success", tt, seed, (u32)moved, extent);

    memset(&ux, 0, sizeof ux);
    ux.return_data = start->return_data;
    ux.padding_byte = start->padding;
    ux.opcode_byte = start->opcode;
    memcpy(ux.param, start->p, 3);
    ux.buffer = shim_side.buffer + offset;
    ux.test_vec_size = start->test_vec_size;
    ux.request_size = start->request_size;
    ux.check_failed = start->check_failed;
    ux.check_bits_actual = start->check_bits_actual;
    ux.check_bits_ignore = start->check_bits_ignore;
    r_shim = u48_session_transfer(&session, tt, &ux);
    runs++;

    if (r_ref != r_shim) fail("dwResult", tt, seed, r_ref, r_shim);
    if (rx.request_size != ux.request_size) fail("RequestSize", tt, seed, rx.request_size, ux.request_size);
    if (rx.buffer - (ref_side.buffer + offset) != ux.buffer_advance)
        fail("BufferPtr advance", tt, seed, (u32)(rx.buffer - (ref_side.buffer + offset)), (u32)ux.buffer_advance);
    if (rx.return_data != ux.return_data) fail("ReturnData_ResumeData", tt, seed, rx.return_data, ux.return_data);
    if (rx.check_failed != ux.check_failed) fail("CheckFailed", tt, seed, rx.check_failed, ux.check_failed);
    /* CheckBitsActual after a timeout too: every ArrayTest reply carries
       the byte of its last test (extension 0.26) */
    if (rx.check_bits_actual != ux.check_bits_actual)
        fail("CheckBitsActual", tt, seed, rx.check_bits_actual, ux.check_bits_actual);
    /* The LT48 Server RPC Protocol (draft 5.8) returns only the fields marked in
       written, ReturnData as its low byte: a client that applies those to
       the application's values must end with the old driver's. */
    {
        u32 rd = start->return_data;
        u16 rs = start->request_size;
        u32 cf = start->check_failed;
        u8 cba = start->check_bits_actual;
        if (ux.written & U48_WROTE_RETURN_DATA) rd = (rd & 0xFFFFFF00UL) | (ux.return_data & 0xFF);
        if (ux.written & U48_WROTE_RESUME_DATA) rd = (rd & 0xFFFF0000UL) | (ux.return_data & 0xFFFF);
        if (ux.written & U48_WROTE_REQUEST_SIZE) rs = ux.request_size;
        if (ux.written & U48_WROTE_CHECK_FAILED) cf = ux.check_failed;
        if (ux.written & U48_WROTE_CHECK_BITS_ACTUAL) cba = ux.check_bits_actual;
        if (rd != rx.return_data) fail("written: ReturnData_ResumeData", tt, seed, rx.return_data, rd);
        if (rs != rx.request_size) fail("written: RequestSize", tt, seed, rx.request_size, rs);
        if (cf != rx.check_failed) fail("written: CheckFailed", tt, seed, rx.check_failed, cf);
        if (cba != rx.check_bits_actual) fail("written: CheckBitsActual", tt, seed, rx.check_bits_actual, cba);
    }
    for (i = 0; i < BUFFER_SIZE; i++)
        if (ref_side.buffer[i] != shim_side.buffer[i]) {
            fail("buffer byte", tt, seed, i, ((u32)ref_side.buffer[i] << 8) | shim_side.buffer[i]);
            break;
        }
    if (ref_side.lt.strobes != shim_side.lt.strobes)
        fail("strobes at the LT48", tt, seed, ref_side.lt.strobes, shim_side.lt.strobes);
    for (i = 0; i < ref_side.lt.strobes && i < shim_side.lt.strobes && i < MAX_RECEIVED; i++)
        if (ref_side.lt.received[i] != shim_side.lt.received[i]
            || ref_side.lt.received_command[i] != shim_side.lt.received_command[i]) {
            fail("byte or nCommand at the LT48 (index)", tt, seed, i,
                 ((u32)shim_side.lt.received[i] << 8) | shim_side.lt.received_command[i]);
            break;
        }
    if (shim_side.lt.violations) fail("strobes while Busy was high", tt, seed, 0, shim_side.lt.violations);
    if (fx2.sequence_errors) fail("SequenceNumbers out of order", tt, seed, 0, fx2.sequence_errors);
    if (fx2.limit_violations) fail("packet or reply over the limits", tt, seed, 0, fx2.limit_violations);
    *result_out = r_ref;
    *ref_out = rx;
    return failures == n_before;
}

/* A random test: random TT, fields, buffer and hang point. The session,
   the software FX2 and both LT48s carry over from the previous test of the
   same sequence (the opcode "a" bit, the settings sent, the data lines, the LT48's
   reply register). */
static void random_test(u32 seed)
{
    RefTransfer x;
    u32 result;
    int tt, g2, big;
    long strobes_guess;

    rng_state = seed;
    big = below(8) == 0;
    tt = all_tts[below(sizeof all_tts / sizeof all_tts[0])];
    g2 = tt < TT_GEN2_FIRST ? tt + TT_GEN1_TO_GEN2 : tt;

    ref_side.lt.strobes = shim_side.lt.strobes = 0;
    memset(&x, 0, sizeof x);
    x.return_data = rnd();
    x.padding = (u8)rnd();
    x.opcode = (u8)rnd();
    x.p[0] = (u8)rnd(); x.p[1] = (u8)rnd(); x.p[2] = (u8)rnd();
    x.request_size = (u16)(big ? below(1200) : below(12));
    if (below(20) == 0) x.request_size = (u16)(below(3) == 0 ? 0 : 254 + below(4));
    x.test_vec_size = (u16)(1 + below(big ? 40 : 6));
    if (g2 != 0x2D && g2 != 0x34) x.test_vec_size = (u16)below(5);
    if ((u32)x.request_size * (x.test_vec_size ? x.test_vec_size : 1) > BUFFER_SIZE - 8)
        x.request_size = (u16)((BUFFER_SIZE - 8) / (x.test_vec_size ? x.test_vec_size : 1));
    x.check_failed = rnd() & 1;
    x.check_bits_ignore = below(2) ? 0xFE : (u8)rnd();
    x.check_bits_actual = (u8)rnd();
    {
        u32 i;
        for (i = 0; i < BUFFER_SIZE; i++) ref_side.buffer[i] = shim_side.buffer[i] = (u8)rnd();
    }
    x.buffer = ref_side.buffer + 2;

    /* hang: never, at the start, or after some strobe */
    strobes_guess = (long)x.request_size * (g2 == 0x2D || g2 == 0x34 ? x.test_vec_size : 1) + 4;
    switch (below(5)) {
    case 0: ref_side.lt.busy = shim_side.lt.busy = 1; break;
    case 1: case 2: ref_side.lt.hang_after = shim_side.lt.hang_after = 1 + (long)below((u32)strobes_guess); break;
    default: break;
    }

    /* After a timeout in a later wait: release the LT48 and resume, as the
       application does. (A timeout in the first wait, code 2, is retried
       with the same TT; it left ResumeData as it was.) */
    if (compare_run(tt, &x, seed, &result, &x)
        && result != 1 && result != 2 && resume_tt(tt) && tt >= TT_GEN2_FIRST) {
        RefTransfer again = x;
        lt48_release(&ref_side.lt);
        lt48_release(&shim_side.lt);
        ref_side.lt.strobes = shim_side.lt.strobes = 0;
        compare_run(resume_tt(tt), &again, seed, &result, &x);
    }
    lt48_release(&ref_side.lt);
    lt48_release(&shim_side.lt);
}

/* A sequence of tests on one session and one pair of LT48s. */
static void random_sequence(u32 seed, int length)
{
    int k;
    int max_packet = (seed % 5 == 4) ? 64 : 512;
    memset(&fx2, 0, sizeof fx2);
    fx2.lt = &shim_side.lt;
    fx2.max_packet = max_packet;
    tr.max_packet = max_packet;
    tr.depth = 1 + (int)(seed % 4);
    transport.count = transport.head = 0;
    u48_session_init(&session, &tr, MODE_USB2LT48 | MODE_LOOPBACK, 1000);
    port.lt = &ref_side.lt;
    port.bus = 0xFF;                /* both start with the data lines idle */
    port.command_mode = 0;
    lt48_init(&ref_side.lt, seed * 7 + 1, 40);
    lt48_init(&shim_side.lt, seed * 7 + 1, 40);
    for (k = 0; k < length; k++)
        random_test(seed * 31 + (u32)k);
    lt48_free(&ref_side.lt);
    lt48_free(&shim_side.lt);
}

/* ---- Golden packets ------------------------------------------------------------------ */
static void expect_packets(const char *what, const u8 *expect, int n)
{
    int ok = transport.log_len == n && memcmp(transport.log, expect, (size_t)n) == 0;
    int i;
    runs++;
    if (!ok) {
        failures++;
        printf("FAIL %s: sent", what);
        for (i = 0; i < transport.log_len && i < 40; i++) printf(" %02X", transport.log[i]);
        printf("\n");
    } else {
        printf("PASS %s\n", what);
    }
}

static void golden_tests(void)
{
    U48Transfer ux;
    u8 buf[8] = { 0x11, 0x22, 0x33 };
    lt48_init(&shim_side.lt, 5, 0);
    fx2.lt = &shim_side.lt;
    fx2.max_packet = tr.max_packet = 512;
    tr.depth = 4;
    u48_session_init(&session, &tr, MODE_USB2LT48 | MODE_LOOPBACK, 20000);

    transport.log_len = 0;
    memset(&ux, 0, sizeof ux);
    ux.opcode_byte = 0x4C;
    ux.param[0] = 0x5A;
    ux.param[1] = 0xD0;
    u48_session_transfer(&session, 0x23, &ux);
    {   /* enter with RESYNC and CHECK_EXTENSION, then One_Command_Byte FinalRead 3 strobes */
        static const u8 e[] = { 0x31, 0x00, 0x1D, 0x00, 0xB3, 0x01, 0x04, 0x03, 0x4C, 0x5A, 0xD0 };
        expect_packets("TT 23 (opcode, 2 parameters, byte returned): enter, then one operation", e, sizeof e);
    }
    transport.log_len = 0;
    u48_session_set_timeout(&session, 0x12345);
    memset(&ux, 0, sizeof ux);
    ux.buffer = buf;
    ux.request_size = 3;
    u48_session_transfer(&session, 0x2C, &ux);
    {   /* timeout (with its high word), then FinalWait 3 strobes */
        static const u8 e[] = { 0x30, 0x02, 0x01, 0x00, 0x32, 0x03, 0x45, 0x23,
                                0x41, 0x04, 0x04, 0x03, 0x11, 0x22, 0x33 };
        expect_packets("TT 2C (send 3 bytes) after TT 2B: BusyDurationTimeout, then FinalWait", e, sizeof e);
    }
    transport.log_len = 0;
    memset(&ux, 0, sizeof ux);
    ux.buffer = buf;
    ux.request_size = 2;
    ux.test_vec_size = 3;
    ux.check_bits_ignore = 0xF0;
    u48_session_transfer(&session, 0x2D, &ux);
    {   /* ignore bits, period, ArrayTest of 6 strobes (its reply byte: CheckBitsActual) */
        static const u8 e[] = { 0x33, 0x05, 0xF0, 0xFF, 0x34, 0x06, 0x03, 0x00,
                                0x76, 0x07, 0x07, 0x06, 0x11, 0x22, 0x33, 0x00, 0x00, 0x00 };
        expect_packets("TT 2D (2 vectors of 3): assertion settings, ArrayTest", e, sizeof e);
    }
    lt48_free(&shim_side.lt);
}

/* A packet lost on its way to the FX2: the packets after it must not run
   (SEQUENCE_ERROR), and the next transfer works again. */
static void lost_packet_test(void)
{
    static u8 bytes[1500];
    U48Transfer ux;
    u32 sent, rc;
    int stopped;
    memset(&fx2, 0, sizeof fx2);
    lt48_init(&shim_side.lt, 5, 0);
    fx2.lt = &shim_side.lt;
    fx2.max_packet = tr.max_packet = 512;
    tr.depth = 4;
    transport.count = transport.head = 0;
    u48_session_init(&session, &tr, MODE_USB2LT48 | MODE_LOOPBACK, 20000);
    memset(&ux, 0, sizeof ux);
    ux.buffer = bytes;
    ux.request_size = 3;
    u48_session_transfer(&session, 0x2C, &ux);          /* enters the mode */
    sent = shim_side.lt.strobes;
    memset(&ux, 0, sizeof ux);
    ux.buffer = bytes;
    ux.request_size = sizeof bytes;
    transport.drop = 2;                                 /* of three or more */
    u48_session_transfer(&session, 0x2C, &ux);
    stopped = fx2.sequence_errors == 1 && shim_side.lt.strobes > sent
              && shim_side.lt.strobes - sent <= 508;    /* the first packet only */
    rc = session.errors;
    sent = shim_side.lt.strobes;
    memset(&ux, 0, sizeof ux);
    ux.buffer = bytes;
    ux.request_size = 3;
    u48_session_transfer(&session, 0x2C, &ux);
    runs++;
    if (stopped && rc == 2 /* the fault, and its transfer */ && shim_side.lt.strobes - sent == 3 && fx2.sequence_errors == 1) {
        printf("PASS a lost packet: the ones after it do not run, the next transfer does\n");
    } else {
        failures++;
        printf("FAIL a lost packet: sequence errors %d, session errors %lu, strobes after it %lu\n",
               fx2.sequence_errors, (unsigned long)rc, (unsigned long)(shim_side.lt.strobes - sent));
    }
    lt48_free(&shim_side.lt);
}

/* After an LT48 reset the session points the relay counter address in the
   LT48's RAM (0Ch) at an unused EEPROM word: LABTOOL_OP_53 AA 55 0C 00 38,
   the opcode as a command byte. Only after a reset, and if it fails the
   LT48 is reset once more, without it. */
static void counter_address_test(void)
{
    static const u8 expected[] = { 0x53, 0xAA, 0x55, 0x0C, 0x00, 0x38 };
    static const u8 expected_ncommand[] = { 0, 1, 1, 1, 1, 1 };
    static const struct { const char *what; int reset; long hang; u32 strobes; int resets; } cases[] = {
        { "entering with an LT48 reset sets the LT48's relay counter address", 1, -1, 6, 1 },
        { "entering without a reset sends the LT48 nothing", 0, -1, 0, 0 },
        { "setting the address fails: one more reset, not sent again", 1, 3, 3, 2 },
    };
    size_t i;
    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        Lt48 *lt = &shim_side.lt;
        int rc, ok;
        memset(&fx2, 0, sizeof fx2);
        lt48_init(lt, 5, 0);
        lt->hang_after = cases[i].hang;
        fx2.lt = lt;
        fx2.max_packet = tr.max_packet = 512;
        tr.depth = 4;
        transport.count = transport.head = 0;
        u48_session_init(&session, &tr, MODE_USB2LT48 | MODE_DRIVER_POWER, 20000);
        if (cases[i].reset) u48_session_request_reset(&session);
        rc = u48_session_enter(&session);
        ok = rc == RC_SUCCESS && !session.need_init && !session.reset_pending && !lt->busy
             && lt->strobes == cases[i].strobes && fx2.lt48_resets == cases[i].resets
             && lt->violations == 0 && fx2.sequence_errors == 0 && fx2.limit_violations == 0
             && memcmp(lt->received, expected, lt->strobes) == 0
             && memcmp(lt->received_command, expected_ncommand, lt->strobes) == 0;
        runs++;
        if (!ok) failures++;
        printf("%s %s\n", ok ? "PASS" : "FAIL", cases[i].what);
        if (!ok) printf("     rc %d, strobes %lu, resets %d\n", rc, (unsigned long)lt->strobes, fx2.lt48_resets);
        lt48_free(lt);
    }
}

/* A transfer of several packets on a fresh session in loopback, with the
   given dropout. Returns its dwResult; strobes and bytes as it left them. */
static u32 dropout_run(int tt, u8 *bytes, u32 size, int send_fail, int arrives, int receive_fail,
                       int duplicate, int fresh, u32 *strobes)
{
    U48Transfer ux;
    u32 r, before;
    u32 i;
    memset(&fx2, 0, sizeof fx2);
    lt48_init(&shim_side.lt, 5, 0);
    fx2.lt = &shim_side.lt;
    fx2.max_packet = tr.max_packet = 512;
    tr.depth = 3;
    transport.count = transport.head = 0;
    u48_session_init(&session, &tr, MODE_USB2LT48 | MODE_LOOPBACK, 20000);
    for (i = 0; i < size; i++) bytes[i] = (u8)(i * 7 + 3);  /* in loopback the bytes sent come back */
    memset(&ux, 0, sizeof ux);
    ux.buffer = bytes;
    ux.request_size = 3;
    u48_session_transfer(&session, 0x2C, &ux);          /* enters the mode */
    transport.send_fail = send_fail;
    transport.fail_arrives = arrives;
    transport.receive_fail = receive_fail;
    transport.duplicate = duplicate;
    transport.fresh_fx2 = fresh;
    transport.resumes = transport.resumed = 0;
    before = shim_side.lt.strobes;
    memset(&ux, 0, sizeof ux);
    ux.buffer = bytes;
    ux.request_size = (u16)size;
    r = u48_session_transfer(&session, tt, &ux);
    *strobes = shim_side.lt.strobes - before;
    transport.send_fail = transport.receive_fail = transport.duplicate = transport.fresh_fx2 = 0;
    transport.fail_arrives = 0;
    lt48_free(&shim_side.lt);
    return r;
}

/* A dropout without power loss in the middle of a transfer: the transfer
   carries on and ends exactly as without the dropout (same result, same
   strobes, same bytes, no SEQUENCE_ERROR). With a fresh FX2 it fails. */
static void dropout_tests(void)
{
    static const struct {
        const char *what;
        int send_fail, arrives, receive_fail, duplicate, fresh;
    } cases[] = {
        { "sending the 2nd packet fails, it never arrived: sent again", 2, 0, 0, 0, 0 },
        { "sending the 3rd packet fails after it arrived: not sent again", 3, 1, 0, 0, 0 },
        { "the 2nd receive fails: read again", 0, 0, 2, 0, 0 },
        { "sending fails and a reply comes twice: the second dropped", 2, 0, 0, 1, 0 },
        { "back with a fresh FX2: the transfer fails", 2, 0, 0, 0, 1 },
    };
    static const int tts[] = { 0x2C, 0x2E };
    static u8 base_bytes[1500], bytes[1500];
    size_t c, k;
    tr.resume = tt_resume;
    tr.request_waiting = tt_request_waiting;
    tr.resumed = tt_resumed;
    for (k = 0; k < sizeof tts / sizeof tts[0]; k++) {
        u32 base_strobes, strobes, base, r;
        base = dropout_run(tts[k], base_bytes, sizeof base_bytes, 0, 0, 0, 0, 0, &base_strobes);
        for (c = 0; c < sizeof cases / sizeof cases[0]; c++) {
            int ok;
            r = dropout_run(tts[k], bytes, sizeof bytes, cases[c].send_fail, cases[c].arrives,
                            cases[c].receive_fail, cases[c].duplicate, cases[c].fresh, &strobes);
            runs++;
            if (cases[c].fresh)
                ok = r != base && transport.resumes == 1 && transport.resumed == 0;
            else
                ok = r == base && strobes == base_strobes && memcmp(bytes, base_bytes, sizeof bytes) == 0
                     && fx2.sequence_errors == 0 && transport.resumes == 1 && transport.resumed == 1
                     && session.resumed == 1;
            if (ok) {
                printf("PASS TT %02X, %s\n", tts[k], cases[c].what);
            } else {
                size_t d = 0;
                while (d < sizeof bytes && bytes[d] == base_bytes[d]) d++;
                if (d < sizeof bytes)
                    printf("  first difference at byte %u: %02X, without the dropout %02X\n",
                           (unsigned)d, bytes[d], base_bytes[d]);
                failures++;
                printf("FAIL TT %02X, %s: result %lX (without %lX), strobes %lu (%lu), bytes %s, "
                       "sequence errors %d, resumes %d, carried on %d\n", tts[k], cases[c].what,
                       (unsigned long)r, (unsigned long)base, (unsigned long)strobes,
                       (unsigned long)base_strobes, memcmp(bytes, base_bytes, sizeof bytes) ? "differ" : "same",
                       fx2.sequence_errors, transport.resumes, transport.resumed);
            }
        }
    }
    tr.resume = NULL;
    tr.request_waiting = NULL;
    tr.resumed = NULL;
}

int main(int argc, char **argv)
{
    u32 iterations = argc > 1 ? (u32)strtoul(argv[1], NULL, 10) : 20000;
    u32 seed0 = argc > 2 ? (u32)strtoul(argv[2], NULL, 10) : 12345;
    u32 i;
    verbose = argc > 3;

    transport.fx2 = &fx2;
    tr.ctx = &transport;
    tr.send = tt_send;
    tr.receive = tt_receive;
    tr.reset = tt_reset;

    if (!verbose) {
        golden_tests();
        lost_packet_test();
        counter_address_test();
        dropout_tests();
    }

    /* iterations = sequences of 1..20 transfers, each on a fresh session */
    for (i = 0; i < iterations; i++)
        random_sequence(seed0 + i, 1 + (int)((seed0 + i) % 20));
    printf("%d transfers compared, %d failures\n", runs, failures);
    printf(failures ? "FAILED\n" : "ALL PASS\n");
    return failures ? 1 : 0;
}
