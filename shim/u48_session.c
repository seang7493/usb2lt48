/*
 * u48_session.c - transfers over a transport (see u48_session.h).
 *
 * Every USB2LT48 operation produces a reply, so every packet sent with the
 * right a bit produces one reply packet, in order. When an operation fails,
 * the FX2 toggles its expected a and discards the rest of that packet and
 * every packet already on its way (they carry the old a): those produce no
 * replies, and nothing is waited for them. The posted reads stay posted for
 * the next replies.
 */
#include "u48_session.h"

#include <string.h>

void (*u48_log)(const char *format, ...);

#define LOG(args) do { if (u48_log) u48_log args; } while (0)

#define MAX_OPS_PER_PACKET 128      /* 512 bytes of 4-byte operations */
#define MAX_DEPTH 4
#define REPLY_MARGIN_MS 3000        /* on top of the longest Busy waits */
#define LT48_RESET_MAX_MS 3000      /* LT48_RESET in the firmware: at most 3
                                       attempts x (74 ms + 2 x 450 ms), 2.92 s */

/* A fault in the LT48's firmware (docs/notes/lt48-firmware-errata.md, 1):
   disconnecting a ground relay (LABTOOL_OP_1D) adds one to the EEPROM word
   whose address is in internal RAM 0Ch. A relay connect sets that address,
   but nothing does after power-on, so the count could go to any word. After
   an LT48 reset the address is set to a word no relay's counter uses. */
#define TT_OPCODE  0x1D
#define TT_SEND_BYTES 0x2C
#define LABTOOL_OP_53 0x53          /* write internal RAM: AA, 55, Xi, Nn, Di... */
#define COUNTER_ADDRESS_RAM 0x0C
#define UNUSED_COUNTER_WORD 0x38    /* and 39h: the count is 32 bits */

/* An operation as sent: the core's operation, or one of the session's own
   (BusyDurationTimeout, ChangeOperatingMode), with its SequenceNumber. */
typedef struct {
    U48Op op;
    int from_job;
    u8 seq;
} SentOp;

typedef struct {
    u8 bytes[512];
    int len;
    int reply_max;
    SentOp ops[MAX_OPS_PER_PACKET];
    int n_ops;
    u32 waits;                      /* Busy waits it can make, for the timeout */
    u32 extra_ms;                   /* and anything else that takes time */
} Packet;

void u48_session_init(U48Session *s, U48Transport *t, u16 mode, u32 timeout)
{
    memset(s, 0, sizeof *s);
    s->t = t;
    s->mode = mode;
    s->need_init = 1;
    s->timeout = timeout;
    s->bus_byte = 0xFF;             /* the idle level after entering the mode */
    s->last_rc = -1;
}

void u48_session_set_timeout(U48Session *s, u32 timeout)
{
    s->timeout = timeout;
}

/* ---- Building packets ---------------------------------------------------- */
static int room_out(const U48Session *s, const Packet *p) { return s->t->max_packet - p->len; }
static int room_in(const U48Session *s, const Packet *p) { return s->t->max_packet - p->reply_max; }

static void add_config(U48Session *s, Packet *p, int option, u16 value, const U48Op *from_job)
{
    SentOp *so = &p->ops[p->n_ops++];
    memset(so, 0, sizeof *so);
    if (from_job) { so->op = *from_job; so->from_job = 1; }
    so->op.kind = U48_OP_CONFIG;
    so->op.option = option;
    so->op.value = value;
    so->seq = s->seq++;
    p->bytes[p->len++] = (u8)(OP_CONFIG | s->a | option);
    p->bytes[p->len++] = so->seq;
    p->bytes[p->len++] = (u8)(value & 0xFF);
    p->bytes[p->len++] = (u8)(value >> 8);
    p->reply_max += 2;
}

static void add_data(U48Session *s, Packet *p, const U48Op *op)
{
    SentOp *so = &p->ops[p->n_ops++];
    int i;
    so->op = *op;
    so->from_job = 1;
    so->seq = s->seq++;
    p->bytes[p->len++] = (u8)(op->opcode | s->a);
    p->bytes[p->len++] = so->seq;
    p->bytes[p->len++] = (u8)(1 + op->n_out);
    p->bytes[p->len++] = (u8)op->strobes;
    for (i = 0; i < op->n_out; i++)
        p->bytes[p->len++] = op->out ? op->out[i] : op->out_const;
    p->reply_max += 4 + op->max_in;
    p->waits += (u32)op->strobes + 1;
}

/* BusyDurationTimeout, if the FX2 does not have it yet. */
static void add_timeout_if_needed(U48Session *s, Packet *p)
{
    if (s->timeout_known && s->timeout_sent == s->timeout) return;
    if (s->timeout > 0xFFFF)
        add_config(s, p, OPT_HIGH_WORD, (u16)(s->timeout >> 16), NULL);
    add_config(s, p, OPT_BUSY_TIMEOUT, (u16)(s->timeout & 0xFFFF), NULL);
    s->timeout_known = 1;
    s->timeout_sent = s->timeout;
}

/* How long the FX2 may take for a packet: every Busy wait can last
   BusyDurationTimeout x 4 us (BUSY_TIMEOUT_SCALE of the firmware). */
static u32 reply_timeout_ms(const U48Session *s, const Packet *p)
{
    double ms = (double)p->waits * (double)s->timeout * 4.0 / 1000.0 + p->extra_ms
                + REPLY_MARGIN_MS;
    return ms > 3600000.0 ? 3600000UL : (u32)ms;
}

/* ---- Replies ----------------------------------------------------------------- */
/* Forget what the FX2 is known to hold: after an error, operations that
   set it may have been discarded. */
static void forget_configuration(U48Session *s)
{
    s->timeout_known = 0;
    s->ignore_known = 0;
}

/* After a reply went missing or made no sense: start the transport again
   and re-enter the mode before the next transfer. */
static void lost_sync(U48Session *s, const char *why)
{
    LOG(("u48: %s; resynchronising\n", why));
    s->t->reset(s->t->ctx);
    s->need_init = 1;
    forget_configuration(s);
    s->errors++;
}

/* Matches a reply packet to the packet sent and hands each result to the
   job. Returns 1 if every operation succeeded, 0 if one failed (the opcode "a" bit
   has been toggled), -1 if the reply does not fit the packet. */
static int take_reply(U48Session *s, Packet *p, const u8 *r, int len, U48Job *job, int *job_stopped)
{
    int i, pos = 0;
    for (i = 0; i < p->n_ops; i++) {
        SentOp *so = &p->ops[i];
        int rc;
        if (pos + 2 > len || r[pos + 1] != so->seq) return -1;
        rc = r[pos];
        if (so->op.kind == U48_OP_CONFIG) {
            pos += 2;
            if (so->from_job && so->op.option == OPT_IGNORE_BITS && rc == RC_SUCCESS) {
                s->ignore_known = 1;
                s->ignore_sent = so->op.value;
            }
            if (rc != RC_SUCCESS && job && !*job_stopped) {
                job->rc = RC_BUSY_TIMEOUT;      /* not run: as a timeout */
                *job_stopped = 1;
            }
        } else {
            int plen, strobes;
            if (pos + 4 > len) return -1;
            plen = r[pos + 2];
            strobes = r[pos + 3];
            if (plen < 1 || pos + 3 + plen > len || plen - 1 > so->op.max_in) return -1;
            if (job && !*job_stopped
                && !u48_job_result(job, &so->op, rc, strobes, r + pos + 4, plen - 1))
                *job_stopped = 1;
            pos += 3 + plen;
        }
        if (rc != RC_SUCCESS) {
            /* the FX2 discarded the rest of this packet, toggled a and
               expects the numbers from 0 again (shim spec 4.3) */
            s->a ^= ABORT_BIT;
            s->seq = 0;
            s->last_rc = rc;
            if (rc != RC_ASSERT_FAILED && rc != RC_BUSY_TIMEOUT) {
                LOG(("u48: ReturnCode %02X (sequence %02X)\n", rc, so->seq));
                if (rc != RC_LT48_UNPOWERED) s->need_init = 1;
            }
            forget_configuration(s);
            return pos == len ? 0 : -1;
        }
    }
    return pos == len ? 1 : -1;
}

/* Sends one packet of the session's own operations and checks the reply.
   Returns the first ReturnCode that is not SUCCESS, RC_SUCCESS, or -1. */
static int session_packet(U48Session *s, Packet *p)
{
    u8 reply[512];
    int len = 0, r, stopped = 0;
    if (!s->t->send(s->t->ctx, p->bytes, p->len)) {
        lost_sync(s, "sending failed");
        return -1;
    }
    r = s->t->receive(s->t->ctx, reply, &len, reply_timeout_ms(s, p));
    if (r != 1) {
        lost_sync(s, r == 0 ? "no reply" : "receiving failed");
        return -1;
    }
    r = take_reply(s, p, reply, len, NULL, &stopped);
    if (r < 0) {
        lost_sync(s, "reply does not match the request");
        return -1;
    }
    return r ? RC_SUCCESS : s->last_rc;
}

static int enter_once(U48Session *s)
{
    Packet p;
    int rc;
    u16 flags;
    memset(&p, 0, sizeof p);
    s->a = 0;                       /* RECOVERY_RESYNC: expected a := 0 */
    /* Entering happens only when a session opens and after a fault, so the
       extension's code is checked every time (about 20 ms). */
    flags = (u16)(s->mode | MODE_RECOVERY_RESYNC | MODE_CHECK_EXTENSION);
    if (s->reset_pending && (s->mode & MODE_DRIVER_POWER)) {
        flags |= MODE_LT48_RESET;
        p.extra_ms = LT48_RESET_MAX_MS;
    }
    add_config(s, &p, OPT_CHANGE_MODE, flags, NULL);
    /* the defaults after entering (shim spec 4.4) */
    s->timeout_known = 1;
    s->timeout_sent = 20000;
    s->ignore_known = 1;
    s->ignore_sent = 0xFFFE;
    s->bus_byte = 0xFF;
    rc = session_packet(s, &p);
    s->need_init = rc != RC_SUCCESS;
    LOG(("u48: entering USB2LT48_MODE (flags %04X): %d\n", flags, rc));
    if (flags & MODE_LT48_RESET) {
        /* Done or given up: a failed reset is not repeated at every entry.
           The FX2 is then in the mode with the board powered, as asked. */
        if (rc == RC_SUCCESS || rc == RC_LT48_RESET_FAILED) s->reset_pending = 0;
        if (rc == RC_LT48_RESET_FAILED) {
            LOG(("u48: the LT48 did not restart (LT48_RESET_FAILED)\n"));
            s->need_init = 0;
        }
    }
    return rc;
}

/* A lost or stale reply has made lost_sync() reset and drain the
   transport, so one more try starts clean. A damaged extension is loaded
   again (the FX2 has switched the Driver Board off), then entered again. */
/* The transport's prepare: a reconnected adapter (a fresh FX2, the
   extension loaded again) needs the mode entered again. */
static void prepare(U48Session *s)
{
    if (s->t->prepare && s->t->prepare(s->t->ctx) > 0) {
        LOG(("u48: the adapter was connected again: entering the mode again\n"));
        s->need_init = 1;
    }
}

/* Sets the address in the LT48's internal RAM 0Ch (above). Only right after
   a confirmed LT48 reset: the command interpreter is then known to wait for
   an opcode. Returns 1 if both transfers succeeded. */
static int set_counter_address(U48Session *s)
{
    static const u8 parameters[] = { 0xAA, 0x55, COUNTER_ADDRESS_RAM, 1 - 1, UNUSED_COUNTER_WORD };
    u8 buffer[sizeof parameters];
    U48Transfer x;
    memset(&x, 0, sizeof x);
    x.opcode_byte = LABTOOL_OP_53;
    if (u48_session_transfer(s, TT_OPCODE, &x) != 1) return 0;
    memcpy(buffer, parameters, sizeof buffer);
    memset(&x, 0, sizeof x);
    x.buffer = buffer;
    x.request_size = sizeof buffer;
    return u48_session_transfer(s, TT_SEND_BYTES, &x) == 1;
}

int u48_session_enter(U48Session *s)
{
    int rc, resetting = s->reset_pending && (s->mode & MODE_DRIVER_POWER);
    prepare(s);                     /* entering anyway: only clears the note */
    rc = enter_once(s);
    if (rc < 0) rc = enter_once(s);
    if (rc == RC_EXTENSION_CORRUPT && s->t->reload) {
        LOG(("u48: the extension is damaged; loading it again\n"));
        if (s->t->reload(s->t->ctx)) rc = enter_once(s);
    }
    if (rc == RC_SUCCESS && resetting && !s->reset_pending) {
        if (set_counter_address(s)) {
            LOG(("u48: the LT48's relay counter address (RAM 0Ch) set to the unused word %02Xh\n",
                 UNUSED_COUNTER_WORD));
        } else {
            /* Perhaps cut off inside the command: reset the LT48 once more
               and go on without it. */
            LOG(("u48: setting the LT48's relay counter address failed; resetting the LT48 again\n"));
            s->reset_pending = 1;
            rc = enter_once(s);
        }
    }
    return rc;
}

void u48_session_request_reset(U48Session *s)
{
    s->reset_pending = 1;
}

int u48_session_reset(U48Session *s)
{
    s->reset_pending = 1;
    return u48_session_enter(s);
}

int u48_session_leave(U48Session *s)
{
    Packet p;
    int rc;
    memset(&p, 0, sizeof p);
    s->a = 0;
    add_config(s, &p, OPT_CHANGE_MODE, MODE_RECOVERY_RESYNC, NULL);
    rc = session_packet(s, &p);
    s->need_init = 1;
    LOG(("u48: leaving USB2LT48_MODE: %d\n", rc));
    return rc;
}

/* ---- Carrying on after a dropout ----------------------------------------------- */
/* A dropout without power loss (a bumped cable that only made the adapter
   leave the bus, or the reconnection for a halted pipe) leaves the FX2
   running: every packet it took runs to its end, and the replies wait in
   its buffers until the host reads them, in order. So the transfer can go
   on where it was: the replies to the packets in flight are read as usual,
   and only a packet whose sending failed is in doubt; it is sent again if
   it never reached the FX2. The SequenceNumbers check both sides: a packet
   lost or run twice gives SEQUENCE_ERROR, a reply read twice does not fit.
   Without this the transfer would fail with the LT48 left in the middle of
   a command, and the application's next transfer would be out of step. */
#define MAX_RESUMES 3               /* dropouts carried on within one transfer */
#define DOUBT_REPLY_MS 200          /* a reply already on its way */

#ifdef U48_TRACE_RESUME
/* Test builds only: every packet sent and every reply received, kept in a
   ring; when a transfer has carried on after a dropout, the ring is logged
   from the start of the transfer before it. Kinds: B begin transfer (byte
   0 = TT), S sent, F send failed, A sent again (doubt settled), I reply,
   T no reply (timeout), E receive failed, D duplicate reply dropped,
   W request_waiting (byte 0), K resumed. */
#define TRACE_ENTRIES 256
static struct { char kind; int len; double ms; u8 b[512]; } trace_ring[TRACE_ENTRIES];
static unsigned trace_next;
#include <time.h>
#include <stdio.h>
static double trace_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
static void trace(char kind, const u8 *b, int len)
{
    unsigned at = trace_next++ % TRACE_ENTRIES;
    if (len < 0) len = 0;
    if (len > 512) len = 512;
    trace_ring[at].kind = kind;
    trace_ring[at].len = len;
    trace_ring[at].ms = trace_now();
    if (len) memcpy(trace_ring[at].b, b, (size_t)len);
}
static void trace_byte(char kind, int v)
{
    u8 b = (u8)v;
    trace(kind, &b, 1);
}
static void trace_dump(void)
{
    unsigned first = trace_next > TRACE_ENTRIES ? trace_next - TRACE_ENTRIES : 0, i, begins = 0;
    char line[1700];
    /* from the second-to-last B */
    for (i = trace_next; i-- > first; )
        if (trace_ring[i % TRACE_ENTRIES].kind == 'B' && ++begins == 2) { first = i; break; }
    for (i = first; i < trace_next; i++) {
        int k, n = 0;
        n += sprintf(line + n, "u48: trace %+9.1f %c %3d:", trace_ring[i % TRACE_ENTRIES].ms
                     - trace_ring[first % TRACE_ENTRIES].ms, trace_ring[i % TRACE_ENTRIES].kind,
                     trace_ring[i % TRACE_ENTRIES].len);
        for (k = 0; k < trace_ring[i % TRACE_ENTRIES].len; k++)
            n += sprintf(line + n, " %02X", trace_ring[i % TRACE_ENTRIES].b[k]);
        LOG(("%s\n", line));
    }
}
#define TRACE(kind, b, len) trace(kind, b, len)
#define TRACE_BYTE(kind, v) trace_byte(kind, v)
#define TRACE_DUMP() trace_dump()
#else
#define TRACE(kind, b, len) ((void)0)
#define TRACE_BYTE(kind, v) ((void)0)
#define TRACE_DUMP() ((void)0)
#endif

static int try_resume(U48Session *s, int *resumes, const char *what)
{
    if (!s->t->resume || *resumes >= MAX_RESUMES) return 0;
    if (!s->t->resume(s->t->ctx)) return 0;
    (*resumes)++;
    TRACE_BYTE('K', *resumes);
    LOG(("u48: %s; the adapter is back with its FX2 still running: carrying on with the transfer\n", what));
    return 1;
}

/* The reply to the packet whose sending failed, if it reached the FX2.
   Returns 1 with the reply, 2 if it never arrived (sent again now), 0 if
   that cannot be told, -1 if receiving or sending failed again. */
static int settle_doubt(U48Session *s, Packet *p, u8 *reply, int *len)
{
    int r, waiting;
    r = s->t->receive(s->t->ctx, reply, len, DOUBT_REPLY_MS);
    if (r != 0) return r;
    TRACE('T', NULL, 0);
    waiting = s->t->request_waiting ? s->t->request_waiting(s->t->ctx) : -1;
    TRACE_BYTE('W', waiting);
    if (waiting < 0) return 0;
    if (waiting) return s->t->receive(s->t->ctx, reply, len, reply_timeout_ms(s, p));
    /* Not waiting: never arrived, or run to its end just now (its reply on
       its way, as the FX2 frees the buffer only after the reply). */
    r = s->t->receive(s->t->ctx, reply, len, DOUBT_REPLY_MS);
    if (r != 0) return r;
    TRACE('T', NULL, 0);
    LOG(("u48: the packet from sequence %02X never reached the FX2: sending it again\n",
         p->n_ops ? p->ops[0].seq : 0));
    TRACE('A', p->bytes, p->len);
    return s->t->send(s->t->ctx, p->bytes, p->len) ? 2 : -1;
}

/* ---- Transfers ---------------------------------------------------------------- */
u32 u48_session_transfer(U48Session *s, int tt, U48Transfer *x)
{
    static Packet sent[MAX_DEPTH];
    static u8 last_reply[512];
    U48Job job;
    u32 result;
    int depth = s->t->depth < 1 ? 1 : s->t->depth > MAX_DEPTH ? MAX_DEPTH : s->t->depth;
    int oldest = 0, in_flight = 0, emitting = 1, stopped = 0;
    int doubt = 0;                  /* the newest packet in flight may not have reached the FX2 */
    int resumes = 0, failed = 0, last_len = 0;

    s->transfers++;
    TRACE_BYTE('B', tt);
    u48_job_start(&job, tt, x, s->bus_byte);
    prepare(s);
    if (s->need_init && u48_session_enter(s) != RC_SUCCESS) {
        job.rc = RC_BUSY_TIMEOUT;   /* nothing can be sent: as a first-wait timeout */
        return u48_job_finish(&job, &s->bus_byte);
    }

    for (;;) {
        /* Fill the pipeline; nothing more while a packet is in doubt */
        while (emitting && !stopped && !doubt && in_flight < depth) {
            Packet *p = &sent[(oldest + in_flight) % depth];
            memset(p, 0, sizeof *p);
            add_timeout_if_needed(s, p);
            for (;;) {
                U48Op op;
                int r;
                if (p->n_ops >= MAX_OPS_PER_PACKET - 2) break;
                r = u48_job_next(&job, &op, room_out(s, p), room_in(s, p));
                if (r < 0) { emitting = 0; break; }
                if (r == 0) break;
                if (op.kind == U48_OP_CONFIG) {
                    if (op.option == OPT_IGNORE_BITS && s->ignore_known && s->ignore_sent == op.value)
                        continue;           /* the FX2 has it already */
                    add_config(s, p, op.option, op.value, &op);
                } else {
                    add_data(s, p, &op);
                }
            }
            if (p->n_ops == 0) break;
            if (!s->t->send(s->t->ctx, p->bytes, p->len)) {
                TRACE('F', p->bytes, p->len);
                if (!try_resume(s, &resumes, "sending failed")) {
                    lost_sync(s, "sending failed");
                    job.rc = RC_BUSY_TIMEOUT;
                    return u48_job_finish(&job, &s->bus_byte);
                }
                doubt = 1;
            } else {
                TRACE('S', p->bytes, p->len);
            }
            in_flight++;
        }
        if (in_flight == 0) break;

        /* The reply to the oldest packet */
        {
            Packet *p = &sent[oldest];
            u8 reply[512];
            int len = 0, r;
            if (doubt && in_flight == 1) {
                r = settle_doubt(s, p, reply, &len);
                if (r == 2) {               /* sent again: now in flight as any other */
                    doubt = 0;
                    continue;
                }
                if (r == 0) {
                    failed = 1;
                    lost_sync(s, "a packet sent during a dropout cannot be accounted for");
                    if (!stopped) job.rc = RC_BUSY_TIMEOUT;
                    break;
                }
            } else {
                r = s->t->receive(s->t->ctx, reply, &len, reply_timeout_ms(s, p));
            }
            if (r == 1) TRACE('I', reply, len);
            else TRACE(r == 0 ? 'T' : 'E', NULL, 0);
            if (r < 0 && try_resume(s, &resumes, "receiving failed"))
                continue;                   /* the same packet's reply again */
            if (r != 1) {
                failed = 1;
                lost_sync(s, r == 0 ? "no reply" : "receiving failed");
                if (!stopped) job.rc = RC_BUSY_TIMEOUT;
                break;
            }
            if (resumes && len == last_len && memcmp(reply, last_reply, (size_t)len) == 0) {
                LOG(("u48: a reply came twice after the dropout; the second is dropped\n"));
                TRACE('D', NULL, 0);
                continue;
            }
            r = take_reply(s, p, reply, len, &job, &stopped);
            if (r < 0) {
                failed = 1;
                lost_sync(s, "reply does not match the request");
                if (!stopped) job.rc = RC_BUSY_TIMEOUT;
                break;
            }
            memcpy(last_reply, reply, (size_t)len);
            last_len = len;
            if (doubt && in_flight == 1) doubt = 0;
            oldest = (oldest + 1) % depth;
            in_flight--;
            if (r == 0) {
                /* Packets still on their way carry the old a: the FX2
                   discards them without replies. */
                stopped = 1;
                in_flight = 0;
            }
        }
    }
    if (resumes && !failed) {
        s->resumed++;
        LOG(("u48: carried on after %d dropout%s: nothing lost\n", resumes, resumes > 1 ? "s" : ""));
        TRACE_DUMP();
        if (s->t->resumed) s->t->resumed(s->t->ctx);
    }
    result = u48_job_finish(&job, &s->bus_byte);
    if (job.rc != RC_SUCCESS && job.rc != RC_ASSERT_FAILED) s->errors++;
    return result;
}
