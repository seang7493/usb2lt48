/*
 * usb2lt48_stress - USB transport stress test for the USB2LT48 firmware
 * extension (docs/notes/test-plan.md, section 7.1).
 *
 * The extension is put into USB2LT48_MODE with LOOPBACK, where every read
 * returns the byte last sent with a strobe and Busy is always ready (or
 * busy for a fixed time per strobe, with --busy). The
 * tool then sends pseudo-random packets of data transfer operations (plus
 * some configuration and stock operations), keeps several packets in
 * flight with OUT-only writes and a pool of IN-only reads, and checks every
 * reply byte against a model of the loopback. No driver board or LT48 is
 * needed; the port pins are not touched.
 *
 * Usage:
 *   usb2lt48_stress [options]
 *     --index K         use the K-th adapter listed (default: first supported one)
 *     --accept-hwid ID  also accept this hardware ID (may be repeated)
 *     --depth N         packets in flight, 1..32 (default 4)
 *     --seconds N       stop after N seconds (default: run until Ctrl+C)
 *     --packets N       stop after N packets
 *     --seed N          seed for the packet generator (default: from the clock)
 *     --full            only full packets: 512 bytes out, 512 bytes back
 *     --interval N      progress report every N seconds (default 10)
 *     --stop-on-error   stop at the first fault instead of recovering
 *     --inject-faults N make every N-th packet fail on purpose (PacketLength
 *                       0 in its first operation: BAD_PACKING), to test
 *                       fault detection and recovery. Injected faults and
 *                       the packets discarded after them are counted apart.
 *     --busy US         simulated Busy of US microseconds after every strobe
 *                       (LoopbackBusyDuration). The
 *                       random BusyDurationTimeout values are then kept
 *                       above 131 ms, so they never time out.
 *     --inject-timeouts N  make every N-th packet end in BUSY_TIMEOUT: a Busy
 *                       that never clears, a 1 ms timeout and one strobe.
 *                       Counted like --inject-faults.
 *     --inject-drops N  before every N-th packet leave out SequenceNumbers,
 *                       as if a packet had been lost on its way to the FX2:
 *                       SEQUENCE_ERROR. Counted like --inject-faults.
 *
 * The extension (version 0.27 or later: SequenceNumbers are checked)
 * must be loaded first with
 * usb2lt48_load. Works at high and at full speed (512- and 64-byte
 * packets). The extension is left outside USB2LT48_MODE at the end.
 *
 * Packets: each one is generated from the run's seed and its own packet
 * number, and is self-contained (the loopback state it relies on is set up
 * inside it), so a lost or repeated packet is reported as exactly that and
 * does not upset the checks of later ones. The first operation of every
 * packet is a data transfer, and a reply is matched to its packet by that
 * operation's SequenceNumber. The numbers count up by 1 for every operation
 * (protocol spec 4.3). Sizes mix
 * random packets with edge cases (requests and replies of 4, 5, 63, 64,
 * 65, 255..258, 511 and 512 bytes) and full 512/512-byte packets.
 *
 * Faults counted: replies with wrong bytes (and the number of bit errors),
 * wrong reply lengths, lost packets (a later packet answered first),
 * unexpected replies (matching no packet in flight), reads that time out,
 * failed calls, and recoveries. After a fault that leaves the pipeline in
 * doubt (timeout, failed call, error ReturnCode), the tool aborts the
 * posted reads, drains stale replies, resynchronises with
 * ChangeOperatingMode + RECOVERY_RESYNC and carries on.
 *
 * Build (32- or 64-bit; Windows XP and later):
 *   cl /W4 /O2 /I tools\common tools\usb2lt48_stress\usb2lt48_stress.c tools\common\usb2lpt_dev.c
 * Build on Linux (libusb; the I/O is the one part written per system,
 * below "The adapter"):
 *   gcc -Wall -Wextra -O2 -I tools/linux -o usb2lt48_stress \
 *       tools/usb2lt48_stress/usb2lt48_stress.c tools/linux/usb2lpt_dev_linux.c \
 *       $(pkg-config --cflags --libs libusb-1.0)
 *   (--index and --accept-hwid are Windows only; USB2LT48_ACCEPT_HWID works
 *   on both.)
 */
#ifdef _WIN32
#include "usb2lpt_dev.h"
#else
#include "usb2lpt_dev_linux.h"
#include <signal.h>
#include <time.h>
#include <unistd.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Limits and timing ----------------------------------------------------- */
#define MAX_DEPTH           32
#define PACKET_SIZE         USB2LPT_MAX_PACKET  /* buffers */
static int packet_size = USB2LPT_MAX_PACKET;    /* 512, or 64 at full speed */
#define READ_TIMEOUT_MS     2000    /* a reply later than this is a fault, */
                                    /* plus the simulated Busy (--busy) */
#define MAX_STROBES_PER_PACKET 510  /* a full packet has 504 */
#define BUSY_ROUNDING_US    192     /* the extension may add this to --busy */
static DWORD read_timeout_ms = READ_TIMEOUT_MS;
static WORD loopback_busy_us;       /* --busy */
#define DRAIN_TIMEOUT_MS    200     /* while draining stale replies */
#define MAX_FAULT_DETAILS   10      /* faults described in full */

/* ---- Protocol (docs/specs/USB2LT48 Shim DLL to USB Protocol Specification) */
#define RC_SUCCESS          0x00
#define RC_BAD_PACKING      0x04
#define RC_BUSY_TIMEOUT     0x05
#define RC_SEQUENCE_ERROR   0x0B

#define OP_STOCK_WAIT       0x20    /* USB2LPT: n+1 delay loops, no reply */
#define OP_FIRST_SPECIAL    0x21    /* 21h..2Fh: one parameter, no reply */
#define OP_CONFIG           0x30    /* 0011afff */
#define OPT_HIGH_ORDER_WORD 0
#define OPT_CHANGE_MODE     1
#define OPT_BUSY_TIMEOUT    2
#define OPT_IGNORE_BITS     3
#define OPT_LOOPBACK_BUSY   6
#define LOOPBACK_BUSY_NEVER 0xFFFF
#define LONG_TIMEOUT_BIT    0x8000  /* BusyDurationTimeout >= 32768 x 4 us */
#define INJECTED_TIMEOUT    250     /* BusyDurationTimeout: 250 x 4 us = 1 ms */
#define OP_FINAL_WAIT_NO_NIBBLES 0x41   /* cc = 01, nn = 00, a = 0, FinalWait */

#define MODE_LEAVE          0x0000
#define MODE_USB2LT48       0x0001
#define MODE_LOOPBACK       0x0004
#define MODE_RECOVERY_RESYNC 0x0008

#define REPLY_HEADER_SIZE   4       /* ReturnCode, SequenceNumber, PacketLength, StrobeCount */
#define MAX_IN_BYTES        254
#define MAX_OUT_BYTES       254     /* PacketLength is one byte and counts StrobeCount */
#define MAX_STROBES         255

/* Receive Schedules ("rrr") */
enum { FINAL_SKIP, FINAL_WAIT, FINAL_TEST, FINAL_READ,
       OVERLAPPED_SKIP, OVERLAPPED_WAIT, ARRAY_TEST, ARRAY_READ };
/* Receive Nibble options ("nn") */
enum { NIBBLES_NONE, NIBBLE_LOW, NIBBLE_HIGH, NIBBLES_BOTH };

/* What happens at a read opportunity: over, mid, last (protocol spec 4.5) */
enum { ACT_WAIT, ACT_SKIP, ACT_READ, ACT_TEST };
static const BYTE schedule_actions[8][3] = {
    { ACT_WAIT, ACT_WAIT, ACT_SKIP },   /* FinalSkip */
    { ACT_WAIT, ACT_WAIT, ACT_WAIT },   /* FinalWait */
    { ACT_WAIT, ACT_WAIT, ACT_TEST },   /* FinalTest */
    { ACT_WAIT, ACT_WAIT, ACT_READ },   /* FinalRead */
    { ACT_READ, ACT_READ, ACT_SKIP },   /* OverlappedSkip */
    { ACT_READ, ACT_READ, ACT_WAIT },   /* OverlappedWait */
    { ACT_TEST, ACT_TEST, ACT_TEST },   /* ArrayTest (tested only when due) */
    { ACT_WAIT, ACT_READ, ACT_READ },   /* ArrayRead */
};
/* The "over" action. With no strobes the over byte is also the last one:
   FinalTest and FinalRead apply their "last" action to it. */
static int over_action(int schedule, int strobes)
{
    if (strobes == 0 && (schedule == FINAL_TEST || schedule == FINAL_READ))
        return schedule_actions[schedule][2];
    return schedule_actions[schedule][0];
}

/* Bits filled with 1s for the nibbles not read, by "nn" */
static const BYTE nibble_fill[4] = { 0xFF, 0xF0, 0x0F, 0x00 };

/* Largest number of InBytes an operation can return (protocol spec 4.7.2).
   The extension refuses (BAD_PACKING) an operation whose largest reply would
   not fit, so the generator must use exactly the same rule. */
static int max_in_bytes(int schedule, int strobes)
{
    switch (schedule) {
    case FINAL_TEST: case FINAL_READ:           return 1;   /* the over byte if no strobes */
    case OVERLAPPED_SKIP: case OVERLAPPED_WAIT: return strobes > 0 ? strobes : 1;
    case ARRAY_TEST:                            return 1;
    case ARRAY_READ:                            return strobes;
    default:                                    return 0;
    }
}

/* ---- Pseudo-random numbers (xorshift32) ------------------------------------ */
static DWORD rng_next(DWORD *state)
{
    DWORD x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *state = x;
}

static int rng_below(DWORD *state, int n)       /* 0..n-1 */
{
    return n > 0 ? (int)(rng_next(state) % (DWORD)n) : 0;
}

/* The generator state for one packet, from the run seed and packet number */
static DWORD packet_seed(DWORD run_seed, ULONGLONG number)
{
    DWORD x = (DWORD)number * 2654435761u ^ (DWORD)(number >> 32) * 40503u ^ run_seed;
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    return x ? x : 1;
}

/* ---- Packets and the loopback model --------------------------------------- */
typedef struct {
    BYTE out[PACKET_SIZE];
    DWORD outlen;
    BYTE expect[PACKET_SIZE];
    DWORD expectlen;
} Packet;

typedef struct {
    Packet *p;
    DWORD rng;
    int last_sent;      /* loopback: last byte sent with a strobe, -1 = not known */
} Builder;

/* SequenceNumber of the next operation; counts up across packets. resync()
   starts it again. */
static BYTE next_seq;

static int room_out(const Builder *b) { return packet_size - (int)b->p->outlen; }
static int room_in(const Builder *b)  { return packet_size - (int)b->p->expectlen; }

/* Appends a data transfer operation (a = 0) with random OutBytes, and its
   expected reply from the loopback model: every read returns the last byte
   sent with a strobe, nibbles not read are 1s, and AssertionCheckIgnoreBits
   is FFFFh (set at resync) so assertion tests never fail. ArrayTest
   returns the byte of its last test (extension 0.26): with the default
   AssertionCheckPeriod 1 the last strobed byte, 00h without strobes (the
   counter is 0 at every operation's start, so the over byte is not tested).
   The caller has checked that it fits. */
static void add_data_op(Builder *b, int command, int nibbles, int schedule, int strobes, int n_out)
{
    Packet *p = b->p;
    BYTE *o = p->out + p->outlen;
    BYTE *e = p->expect + p->expectlen;
    BYTE fill = nibble_fill[nibbles];
    int i, n_in = 0;

    /* a FinalRead without strobes would read a byte not known yet */
    if (b->last_sent < 0 && over_action(schedule, strobes) == ACT_READ) schedule = FINAL_WAIT;
    o[0] = (BYTE)((command << 6) | (nibbles << 4) | schedule);
    o[1] = next_seq;
    o[2] = (BYTE)(1 + n_out);
    o[3] = (BYTE)strobes;
    for (i = 0; i < n_out; i++) o[4 + i] = (BYTE)rng_next(&b->rng);

    e[0] = RC_SUCCESS;
    e[1] = next_seq;
    e[3] = (BYTE)strobes;
    if (over_action(schedule, strobes) == ACT_READ)
        e[4 + n_in++] = (BYTE)(b->last_sent | fill);
    for (i = 0; i < strobes; i++) {
        int action = schedule_actions[schedule][i < strobes - 1 ? 1 : 2];
        b->last_sent = o[4 + (i < n_out ? i : n_out - 1)];
        if (action == ACT_READ)
            e[4 + n_in++] = (BYTE)(b->last_sent | fill);
    }
    if (schedule == ARRAY_TEST)
        e[4 + n_in++] = strobes ? (BYTE)(b->last_sent | fill) : 0;
    e[2] = (BYTE)(1 + n_in);

    p->outlen += 4 + n_out;
    p->expectlen += 4 + n_in;
    next_seq++;
}

static void add_config_op(Builder *b, int option, WORD value)
{
    Packet *p = b->p;
    BYTE *o = p->out + p->outlen;
    o[0] = (BYTE)(OP_CONFIG | option);
    o[1] = next_seq;
    o[2] = LOBYTE(value);
    o[3] = HIBYTE(value);
    p->expect[p->expectlen] = RC_SUCCESS;
    p->expect[p->expectlen + 1] = next_seq;
    p->outlen += 4;
    p->expectlen += 2;
    next_seq++;
}

static void add_two_byte_op(Builder *b, BYTE opcode, BYTE parameter)  /* no reply */
{
    b->p->out[b->p->outlen++] = opcode;
    b->p->out[b->p->outlen++] = parameter;
}

/* Picks a schedule that does not read the "over" byte while the last sent
   byte is not known yet (at the start of a packet). */
static int pick_schedule(Builder *b)
{
    int s = rng_below(&b->rng, 8);
    if (b->last_sent < 0 && schedule_actions[s][0] == ACT_READ)
        s = ARRAY_READ;
    return s;
}

/* Appends a data transfer of exactly n_out OutBytes and a reply of at most
   in_limit InBytes, with a random schedule and StrobeCount. */
static void add_sized_data_op(Builder *b, int n_out, int in_limit)
{
    int schedule = pick_schedule(b);
    int strobes = n_out > 0 ? rng_below(&b->rng, n_out + 1) : 0;
    if (strobes > in_limit) strobes = in_limit;
    if (max_in_bytes(schedule, strobes) > in_limit) schedule = FINAL_SKIP;
    if (strobes > 0 && n_out == 0) strobes = 0;
    add_data_op(b, 1 + rng_below(&b->rng, 3), rng_below(&b->rng, 4), schedule, strobes, n_out);
}

/* A random data transfer that fits what is left. Returns 0 if none fits. */
static int add_random_data_op(Builder *b)
{
    int schedule = pick_schedule(b), strobes, n_out, avail_in, size_class;

    if (room_out(b) < 4 || room_in(b) < REPLY_HEADER_SIZE) return 0;
    size_class = rng_below(&b->rng, 10);
    strobes = rng_below(&b->rng, (size_class < 5 ? 8 : size_class < 8 ? 64 : MAX_STROBES) + 1);
    switch (rng_below(&b->rng, 4)) {
    case 0:  n_out = 1; break;
    case 1:  n_out = rng_below(&b->rng, strobes + 4); break;
    default: n_out = strobes; break;
    }
    if (n_out > MAX_OUT_BYTES) n_out = MAX_OUT_BYTES;
    if (n_out > room_out(b) - 4) n_out = room_out(b) - 4;
    if (strobes > 0 && n_out == 0) {
        if (room_out(b) >= 5) n_out = 1; else strobes = 0;
    }
    avail_in = room_in(b) - REPLY_HEADER_SIZE;
    if (avail_in > MAX_IN_BYTES) avail_in = MAX_IN_BYTES;
    if (max_in_bytes(schedule, strobes) > avail_in) {
        if (schedule == ARRAY_READ || schedule == OVERLAPPED_SKIP || schedule == OVERLAPPED_WAIT)
            strobes = avail_in;
        if (max_in_bytes(schedule, strobes) > avail_in) schedule = FINAL_SKIP;
    }
    if (strobes > 0 && n_out == 0) strobes = 0;
    add_data_op(b, 1 + rng_below(&b->rng, 3), rng_below(&b->rng, 4), schedule, strobes, n_out);
    return 1;
}

/* A packet whose request is exactly `total` bytes (4..512) */
static void fill_request(Builder *b, int total)
{
    int extra = total - 4;                       /* OutBytes over one header */
    if (extra <= MAX_OUT_BYTES) {
        add_sized_data_op(b, extra, MAX_IN_BYTES);
    } else {
        int second = extra - 4 - MAX_OUT_BYTES;  /* two operations */
        if (second < 0) second = 0;
        add_sized_data_op(b, extra - 4 - second, MAX_IN_BYTES);
        add_sized_data_op(b, second, room_in(b) - REPLY_HEADER_SIZE < MAX_IN_BYTES
                                     ? room_in(b) - REPLY_HEADER_SIZE : MAX_IN_BYTES);
    }
}

/* A packet whose reply is exactly `total` bytes (4..512): ArrayRead returns
   exactly StrobeCount InBytes. */
static void fill_reply(Builder *b, int total)
{
    int in = total - REPLY_HEADER_SIZE, first, second;
    if (in <= MAX_IN_BYTES) {
        first = in;
        second = -1;
    } else {
        first = in - REPLY_HEADER_SIZE > MAX_IN_BYTES ? MAX_IN_BYTES : in - REPLY_HEADER_SIZE;
        second = in - REPLY_HEADER_SIZE - first;
    }
    add_data_op(b, 1 + rng_below(&b->rng, 3), rng_below(&b->rng, 4), ARRAY_READ, first,
                first > 0 ? 1 + rng_below(&b->rng, first) : rng_below(&b->rng, 2));
    if (second >= 0)
        add_data_op(b, 1 + rng_below(&b->rng, 3), rng_below(&b->rng, 4), ARRAY_READ, second,
                    second > 0 ? 1 + rng_below(&b->rng, second) : rng_below(&b->rng, 2));
}

static const int edge_sizes[] = { 4, 5, 63, 64, 65, 255, 256, 257, 258, 511, 512 };
#define N_EDGE_SIZES ((int)(sizeof edge_sizes / sizeof edge_sizes[0]))

/* One of the edge sizes that fit a packet */
static int edge_size(Builder *b)
{
    int n = N_EDGE_SIZES;
    while (edge_sizes[n - 1] > packet_size) n--;
    return edge_sizes[rng_below(&b->rng, n)];
}

/* After each operation of a random packet, stop with odds 1 in N */
static const int stop_odds_choices[] = { 2, 8, 64 };

/* Builds packet number `number`. Only `full` packets with --full. */
static void build_packet(Packet *p, DWORD run_seed, ULONGLONG number, int full_only)
{
    Builder b;
    int kind, stop_odds, i;
    /* With a simulated Busy, a random timeout must not run out. */
    WORD long_timeout = loopback_busy_us ? LONG_TIMEOUT_BIT : 0;

    memset(p, 0, sizeof *p);
    b.p = p;
    b.rng = packet_seed(run_seed, number);
    b.last_sent = -1;

    kind = full_only ? 0 : rng_below(&b.rng, 10);
    switch (kind) {
    case 0:     /* full both ways: 4+254 + 4+250 bytes out and back */
        if (packet_size < PACKET_SIZE) {        /* full speed: 4+60 */
            add_data_op(&b, 1, NIBBLES_BOTH, ARRAY_READ, packet_size - 4, packet_size - 4);
            return;
        }
        add_data_op(&b, 1, NIBBLES_BOTH, ARRAY_READ, 254, 254);
        add_data_op(&b, 1, NIBBLES_BOTH, ARRAY_READ, 250, 250);
        return;
    case 1:
        fill_request(&b, edge_size(&b));
        return;
    case 2:
        fill_reply(&b, edge_size(&b));
        return;
    default:
        break;
    }

    /* Random mix. The first operation is a data transfer. */
    add_random_data_op(&b);
    stop_odds = stop_odds_choices[rng_below(&b.rng, 3)];
    for (i = 0; i < 300 && rng_below(&b.rng, stop_odds) != 0; i++) {
        int what = rng_below(&b.rng, 16);
        if (what == 0 && room_out(&b) >= 2) {
            add_two_byte_op(&b, OP_STOCK_WAIT, (BYTE)rng_below(&b.rng, 4));
        } else if (what == 1 && room_out(&b) >= 2) {
            add_two_byte_op(&b, (BYTE)(OP_FIRST_SPECIAL + rng_below(&b.rng, 15)), (BYTE)rng_next(&b.rng));
        } else if (what == 2 && room_out(&b) >= 8 && room_in(&b) >= 4) {
            add_config_op(&b, OPT_HIGH_ORDER_WORD, (WORD)rng_next(&b.rng));
            add_config_op(&b, OPT_BUSY_TIMEOUT, (WORD)(rng_next(&b.rng) | long_timeout));
        } else if (what == 3 && room_out(&b) >= 4 && room_in(&b) >= 2) {
            add_config_op(&b, OPT_BUSY_TIMEOUT, (WORD)(rng_next(&b.rng) | long_timeout));
        } else if (!add_random_data_op(&b)) {
            break;
        }
    }
}

/* ---- Statistics ------------------------------------------------------------- */
static const double latency_limits_us[] = { 100, 200, 500, 1000, 2000, 5000, 10000, 50000 };
#define N_LATENCY_BINS ((int)(sizeof latency_limits_us / sizeof latency_limits_us[0]) + 1)

typedef struct {
    ULONGLONG packets_sent, replies_ok, bytes_out, bytes_in;
    ULONGLONG data_errors, bit_errors, length_errors, lost, unexpected;
    ULONGLONG timeouts, failed_calls, error_codes, recoveries;
    ULONGLONG injected, discarded;      /* --inject-faults, --inject-timeouts */
    ULONGLONG latency[N_LATENCY_BINS];
    double latency_max_us;
    int details_printed;
} Stats;

static Stats st;

static ULONGLONG faults(void)
{
    return st.data_errors + st.length_errors + st.lost + st.unexpected
         + st.timeouts + st.failed_calls + st.error_codes;
}

static int bit_count(BYTE x)
{
    int n = 0;
    for (; x; x &= (BYTE)(x - 1)) n++;
    return n;
}

static void print_bytes(const BYTE *b, DWORD n)
{
    DWORD i;
    for (i = 0; i < n && i < 12; i++) printf(" %02X", b[i]);
    if (n > 12) printf(" ...");
}

static int want_details(void)
{
    if (st.details_printed >= MAX_FAULT_DETAILS) return 0;
    if (++st.details_printed == MAX_FAULT_DETAILS)
        printf("  (further faults are counted but not described)\n");
    return 1;
}

/* ---- The adapter ------------------------------------------------------------
   The one part written per system. Both versions give the same calls:
     now_us()               a monotonic clock in microseconds
     io_setup(op)           prepares a Read's or a Slot's I/O state
     post_read(r)           an IN-only read of one packet, left pending
     send_slot(s)           an OUT-only write of s->pkt, left pending
     wait_read(r, ms, &n)   1 the read finished (n bytes), 0 not within ms,
                            -1 it failed
     wait_write(s, ms)      1 the write finished (ok or not), 0 not within ms
     finish_write(s)        waits for a write; counts it if it failed
     abort_write(s)         makes a pending write finish
     abort_reads()          makes every posted read finish
     install_stop_handler() Ctrl+C sets stop_requested
   Windows: USB2LPT.SYS with OVERLAPPED I/O (IOCTL_VLPT_OutIn OUT-only and
   IN-only, IOCTL_VLPT_AbortPipe). Linux: libusb's asynchronous transfers
   on EP 02h and 86h; cancelling a transfer takes the place of AbortPipe. */

#ifdef _WIN32
typedef struct { OVERLAPPED ov; } IoOp;
#else
typedef struct {
    struct libusb_transfer *t;
    volatile int busy;                  /* submitted, not yet completed */
} IoOp;
#endif

typedef struct {
    IoOp op;
    BYTE buf[PACKET_SIZE];
    int posted;
} Read;

typedef struct {
    IoOp op;
    Packet pkt;
    ULONGLONG number;
    double sent;        /* now_us() when the write was submitted */
    int injected;       /* made to fail on purpose */
    double min_us;      /* an injected timeout must take at least this long */
} Slot;

static HANDLE dev;
static Read reads[MAX_DEPTH];
static Slot slots[MAX_DEPTH];
static int depth = 4;
static int oldest_slot, in_flight, next_read;

#ifdef _WIN32
/* ---- Windows: USB2LPT.SYS ---------------------------------------------------- */
static volatile LONG stop_requested;
static LARGE_INTEGER qpc_freq;

static double now_us(void)
{
    LARGE_INTEGER t;
    if (qpc_freq.QuadPart == 0) QueryPerformanceFrequency(&qpc_freq);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e6 / (double)qpc_freq.QuadPart;
}

static BOOL WINAPI on_console_ctrl(DWORD type)
{
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
        InterlockedExchange(&stop_requested, 1);
        return TRUE;
    }
    return FALSE;
}

static void install_stop_handler(void)
{
    SetConsoleCtrlHandler(on_console_ctrl, TRUE);
}

static int io_setup(IoOp *op)
{
    op->ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    return op->ov.hEvent != NULL;
}

static int post_read(Read *r)
{
    DWORD dummy = 0;
    ResetEvent(r->op.ov.hEvent);
    r->op.ov.Internal = r->op.ov.InternalHigh = 0;
    if (!DeviceIoControl(dev, IOCTL_VLPT_OutIn, NULL, 0, r->buf, (DWORD)packet_size, &dummy, &r->op.ov)
        && GetLastError() != ERROR_IO_PENDING) {
        usb2lpt_report_error(dev, "Posting an IN-only read");
        st.failed_calls++;
        r->posted = 0;
        return 0;
    }
    r->posted = 1;
    return 1;
}

static int send_slot(Slot *s)
{
    DWORD dummy = 0;
    ResetEvent(s->op.ov.hEvent);
    s->op.ov.Internal = s->op.ov.InternalHigh = 0;
    s->sent = now_us();
    if (!DeviceIoControl(dev, IOCTL_VLPT_OutIn, s->pkt.out, s->pkt.outlen, NULL, 0, &dummy, &s->op.ov)
        && GetLastError() != ERROR_IO_PENDING) {
        usb2lpt_report_error(dev, "OUT-only write");
        st.failed_calls++;
        return 0;
    }
    st.packets_sent++;
    st.bytes_out += s->pkt.outlen;
    return 1;
}

static int wait_read(Read *r, DWORD timeout_ms, DWORD *n)
{
    if (WaitForSingleObject(r->op.ov.hEvent, timeout_ms) != WAIT_OBJECT_0) return 0;
    r->posted = 0;
    if (!GetOverlappedResult(dev, &r->op.ov, n, FALSE)) {
        usb2lpt_report_error(dev, "IN-only read");
        return -1;
    }
    return 1;
}

static int wait_write(Slot *s, DWORD timeout_ms)
{
    return WaitForSingleObject(s->op.ov.hEvent, timeout_ms) == WAIT_OBJECT_0;
}

/* Waits for a slot's write to finish before the slot is reused. */
static void finish_write(Slot *s)
{
    DWORD n;
    if (!wait_write(s, READ_TIMEOUT_MS) || !GetOverlappedResult(dev, &s->op.ov, &n, FALSE))
        st.failed_calls++;
}

/* Aborts a pipe (0 = OUT, 1 = IN; never any other value: the driver does
   not check it). The driver needs an output buffer of at least 4 bytes. */
static void abort_pipe(DWORD pipe)
{
    DWORD unused = 0, dummy = 0;
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ov.hEvent) return;
    if (DeviceIoControl(dev, IOCTL_VLPT_AbortPipe, &pipe, sizeof pipe, &unused, sizeof unused, &dummy, &ov)
        || GetLastError() == ERROR_IO_PENDING)
        GetOverlappedResult(dev, &ov, &dummy, TRUE);
    CloseHandle(ov.hEvent);
}

/* AbortPipe(OUT) finishes every pending write, not only this one. */
static void abort_write(Slot *s)
{
    (void)s;
    abort_pipe(0);
}

/* Finishes every posted read with AbortPipe(IN). Returns 0 if one would not
   finish (closing the handle may then hang until the adapter is unplugged). */
static int abort_reads(void)
{
    int i, ok = 1;
    abort_pipe(1);
    for (i = 0; i < depth; i++) {
        if (!reads[i].posted) continue;
        if (WaitForSingleObject(reads[i].op.ov.hEvent, READ_TIMEOUT_MS) != WAIT_OBJECT_0) {
            fprintf(stderr, "A posted read did not finish after AbortPipe(IN).\n");
            ok = 0;
        }
        reads[i].posted = 0;
    }
    return ok;
}

#else
/* ---- Linux: libusb ------------------------------------------------------------ */
static volatile sig_atomic_t stop_requested;

static double now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

static void on_signal(int sig)
{
    (void)sig;
    stop_requested = 1;
}

static void install_stop_handler(void)
{
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
}

/* Completion callback, run inside libusb_handle_events: the op is done. */
static void LIBUSB_CALL io_done(struct libusb_transfer *t)
{
    ((IoOp *)t->user_data)->busy = 0;
}

static int io_setup(IoOp *op)
{
    op->t = libusb_alloc_transfer(0);
    op->busy = 0;
    return op->t != NULL;
}

/* Runs libusb's events until op has completed or timeout_ms has passed.
   Returns 1 if it completed. */
static int io_wait(IoOp *op, DWORD timeout_ms)
{
    double deadline = now_us() + timeout_ms * 1000.0;
    while (op->busy) {
        struct timeval tv = { 0, 50000 };
        libusb_handle_events_timeout_completed(usb2lpt_linux_context(), &tv, NULL);
        if (op->busy && now_us() >= deadline) return 0;
    }
    return 1;
}

static int io_submit(IoOp *op, const char *what)
{
    int rc;
    op->busy = 1;
    rc = libusb_submit_transfer(op->t);
    if (rc != 0) {
        op->busy = 0;
        fprintf(stderr, "  %s failed: %s\n", what, libusb_error_name(rc));
        st.failed_calls++;
        return 0;
    }
    return 1;
}

static int post_read(Read *r)
{
    libusb_fill_bulk_transfer(r->op.t, dev, USB2LPT_EP_IN, r->buf, packet_size, io_done, &r->op, 0);
    r->posted = io_submit(&r->op, "Posting an IN-only read");
    return r->posted;
}

static int send_slot(Slot *s)
{
    libusb_fill_bulk_transfer(s->op.t, dev, USB2LPT_EP_OUT, s->pkt.out, (int)s->pkt.outlen,
                              io_done, &s->op, 0);
    s->sent = now_us();
    if (!io_submit(&s->op, "OUT-only write")) return 0;
    st.packets_sent++;
    st.bytes_out += s->pkt.outlen;
    return 1;
}

static int wait_read(Read *r, DWORD timeout_ms, DWORD *n)
{
    if (!io_wait(&r->op, timeout_ms)) return 0;
    r->posted = 0;
    if (r->op.t->status != LIBUSB_TRANSFER_COMPLETED) {
        fprintf(stderr, "  IN-only read failed: %s\n", libusb_error_name(r->op.t->status));
        return -1;
    }
    *n = (DWORD)r->op.t->actual_length;
    return 1;
}

static int wait_write(Slot *s, DWORD timeout_ms)
{
    return io_wait(&s->op, timeout_ms);
}

/* Waits for a slot's write to finish before the slot is reused. */
static void finish_write(Slot *s)
{
    if (!wait_write(s, READ_TIMEOUT_MS) || s->op.t->status != LIBUSB_TRANSFER_COMPLETED
        || s->op.t->actual_length != s->op.t->length)
        st.failed_calls++;
}

static void abort_write(Slot *s)
{
    if (s->op.busy) libusb_cancel_transfer(s->op.t);
}

/* Cancels every posted read and waits for it. Returns 0 if one would not
   finish. */
static int abort_reads(void)
{
    int i, ok = 1;
    for (i = 0; i < depth; i++)
        if (reads[i].posted && reads[i].op.busy) libusb_cancel_transfer(reads[i].op.t);
    for (i = 0; i < depth; i++) {
        if (!reads[i].posted) continue;
        if (!io_wait(&reads[i].op, READ_TIMEOUT_MS)) {
            fprintf(stderr, "A posted read did not finish after cancelling it.\n");
            ok = 0;
        }
        reads[i].posted = 0;
    }
    return ok;
}
#endif


/* Puts the extension into USB2LT48_MODE with LOOPBACK from any state
   (RECOVERY_RESYNC: expected a = 0), sets AssertionCheckIgnoreBits to
   FFFFh, so assertion tests never fail, and with --busy sets
   LoopbackBusyDuration (entering the mode resets it to 0). */
static int resync(void)
{
    BYTE request[12] = {
        OP_CONFIG | OPT_CHANGE_MODE, 0,
        LOBYTE(MODE_USB2LT48 | MODE_LOOPBACK | MODE_RECOVERY_RESYNC), 0x00,
        OP_CONFIG | OPT_IGNORE_BITS, 1, 0xFF, 0xFF,
        OP_CONFIG | OPT_LOOPBACK_BUSY, 2, 0, 0,
    };
    static const BYTE expect[] = { RC_SUCCESS, 0, RC_SUCCESS, 1, RC_SUCCESS, 2 };
    DWORD n = loopback_busy_us ? 12 : 8;
    BYTE reply[PACKET_SIZE];
    DWORD got = 0;
    int r;
    request[10] = LOBYTE(loopback_busy_us);
    request[11] = HIBYTE(loopback_busy_us);
    r = usb2lpt_transact(dev, request, n, reply, &got, READ_TIMEOUT_MS);
    if (r == 1 && got == n / 2 && memcmp(reply, expect, n / 2) == 0) {
        next_seq = (BYTE)(n / 4);       /* one per operation */
        return 1;
    }
    printf("  Resync failed: ");
    if (r == 1) { printf("reply"); print_bytes(reply, got); printf("\n"); }
    else printf("%s\n", r == 0 ? "no reply" : "I/O error");
    return 0;
}

/* Reads and throws away replies still on their way (from packets sent
   before a fault), until none comes for DRAIN_TIMEOUT_MS. */
static void drain(void)
{
    BYTE reply[PACKET_SIZE];
    DWORD got;
    int i;
    for (i = 0; i < 4 * MAX_DEPTH; i++)
        if (usb2lpt_transact(dev, NULL, 0, reply, &got, DRAIN_TIMEOUT_MS) != 1)
            break;
}

/* Brings the pipeline back to a known state after a fault. The packets in
   flight are counted as lost, or as discarded after an injected fault.
   Returns 0 if that failed. */
static int recover(const char *why, int after_injected)
{
    int i;
    if (!after_injected) {
        printf("  Recovering (%s): abort reads, drain, resync\n", why);
        st.recoveries++;
    }
    if (!abort_reads()) return 0;
    for (i = 0; i < in_flight; i++) {
        Slot *s = &slots[(oldest_slot + i) % depth];
        if (!wait_write(s, read_timeout_ms)) {
            abort_write(s);
            wait_write(s, READ_TIMEOUT_MS);
        }
        if (after_injected) st.discarded++; else st.lost++;
    }
    in_flight = 0;
    oldest_slot = 0;
    next_read = 0;
    drain();
    if (!resync()) return 0;
    for (i = 0; i < depth; i++)
        if (!post_read(&reads[i])) return 0;
    return 1;
}

/* Matches a reply to a packet in flight and checks it. Returns 0 if the
   pipeline needs a recovery; *injected is set if that is expected (the
   reply was the error of an injected fault). */
static int check_reply(const BYTE *reply, DWORD n, double now, int *injected)
{
    int k, i;
    Slot *s;
    double us;

    *injected = 0;
    st.bytes_in += n;
    /* A reply starts with the SequenceNumber of its packet's first operation. */
    for (k = 0; k < in_flight && n >= 2; k++)
        if (slots[(oldest_slot + k) % depth].pkt.out[1] == reply[1]) break;
    if (n < 2 || k == in_flight) {
        st.unexpected++;
        if (want_details()) {
            printf("  Unexpected reply of %lu bytes (matches no packet in flight):", (unsigned long)n);
            print_bytes(reply, n);
            printf("\n");
        }
        return 0;
    }
    for (i = 0; i < k; i++) {
        s = &slots[oldest_slot];
        if (want_details())
            printf("  Packet #%llu lost (packet #%llu answered first)\n",
                   s->number, slots[(oldest_slot + k) % depth].number);
        finish_write(s);
        st.lost++;
        oldest_slot = (oldest_slot + 1) % depth;
        in_flight--;
    }

    s = &slots[oldest_slot];
    finish_write(s);
    *injected = 0;
    if (s->injected && n == s->pkt.expectlen && memcmp(reply, s->pkt.expect, n) == 0
        && now - s->sent >= s->min_us) {
        st.injected++;
        *injected = 1;
        oldest_slot = (oldest_slot + 1) % depth;
        in_flight--;
        return 0;
    }
    us = now - s->sent;
    for (i = 0; i < N_LATENCY_BINS - 1 && us >= latency_limits_us[i]; i++) {}
    st.latency[i]++;
    if (us > st.latency_max_us) st.latency_max_us = us;

    if (n != s->pkt.expectlen) {
        st.length_errors++;
        if (want_details()) {
            printf("  Packet #%llu: reply of %lu bytes, expected %lu\n    got     ",
                   s->number, (unsigned long)n, (unsigned long)s->pkt.expectlen);
            print_bytes(reply, n);
            printf("\n    expected");
            print_bytes(s->pkt.expect, s->pkt.expectlen);
            printf("\n");
        }
    } else if (memcmp(reply, s->pkt.expect, n) != 0) {
        DWORD j, first = n, bad_bytes = 0;
        int bits = 0;
        for (j = 0; j < n; j++)
            if (reply[j] != s->pkt.expect[j]) {
                if (first == n) first = j;
                bad_bytes++;
                bits += bit_count((BYTE)(reply[j] ^ s->pkt.expect[j]));
            }
        st.data_errors++;
        st.bit_errors += (ULONGLONG)bits;
        if (want_details())
            printf("  Packet #%llu: %lu wrong byte(s), %d bit error(s); first at offset %lu:"
                   " got %02X, expected %02X (xor %02X)\n",
                   s->number, (unsigned long)bad_bytes, bits, (unsigned long)first,
                   reply[first], s->pkt.expect[first], reply[first] ^ s->pkt.expect[first]);
    } else {
        st.replies_ok++;
    }
    oldest_slot = (oldest_slot + 1) % depth;
    in_flight--;

    /* An error ReturnCode toggles the extension's expected a, so the packets
       after it would be discarded: resync. */
    if (reply[0] != RC_SUCCESS) {
        st.error_codes++;
        if (want_details())
            printf("  ReturnCode %02X in the reply above\n", reply[0]);
        return 0;
    }
    return 1;
}

/* ---- Reports ----------------------------------------------------------------- */
static void print_progress(double seconds)
{
    double s = seconds > 0 ? seconds : 1;
    printf("[%6.0f s] packets %llu  out %.1f MB (%.0f KB/s)  in %.1f MB (%.0f KB/s)  faults %llu\n",
           seconds, st.packets_sent,
           st.bytes_out / 1e6, st.bytes_out / 1e3 / s, st.bytes_in / 1e6, st.bytes_in / 1e3 / s,
           faults());
}

static void print_summary(double seconds, DWORD seed)
{
    int i;
    double s = seconds > 0 ? seconds : 1;
    printf("\nSummary after %.1f s (seed %lu, depth %d):\n", seconds, (unsigned long)seed, depth);
    printf("  packets sent        %llu (%.0f per second)\n", st.packets_sent, st.packets_sent / s);
    printf("  replies correct     %llu\n", st.replies_ok);
    printf("  bytes out           %llu (%.0f KB/s)\n", st.bytes_out, st.bytes_out / 1e3 / s);
    printf("  bytes in            %llu (%.0f KB/s)\n", st.bytes_in, st.bytes_in / 1e3 / s);
    printf("  wrong bytes         %llu replies, %llu bit errors\n", st.data_errors, st.bit_errors);
    printf("  wrong lengths       %llu\n", st.length_errors);
    printf("  lost packets        %llu\n", st.lost);
    printf("  unexpected replies  %llu\n", st.unexpected);
    printf("  error ReturnCodes   %llu\n", st.error_codes);
    printf("  read timeouts       %llu\n", st.timeouts);
    printf("  failed calls        %llu\n", st.failed_calls);
    printf("  recoveries          %llu\n", st.recoveries);
    if (st.injected)
        printf("  injected faults     %llu recovered, %llu packets discarded after them\n",
               st.injected, st.discarded);
    printf("  reply latency (OUT submitted to reply complete), max %.0f us:\n", st.latency_max_us);
    for (i = 0; i < N_LATENCY_BINS; i++) {
        if (i < N_LATENCY_BINS - 1)
            printf("    < %6.0f us  %llu\n", latency_limits_us[i], st.latency[i]);
        else
            printf("    >= %5.0f us  %llu\n", latency_limits_us[i - 1], st.latency[i]);
    }
    printf(faults() ? "RESULT: FAULTS FOUND\n" : "RESULT: no faults\n");
}

/* ---- The extension ----------------------------------------------------------- */
#define VERSION_ADDR    0x0008
#define HOOK_ADDR       0x002F
#define MIN_VERSION     0x001B      /* 0.27: SequenceNumbers are checked */

static int extension_ok(unsigned min_version)
{
    BYTE v[3], hook[2];
    unsigned version;
    if (!usb2lpt_xram_read(dev, VERSION_ADDR, v, sizeof v)
        || !usb2lpt_xram_read(dev, HOOK_ADDR, hook, sizeof hook)) {
        usb2lpt_report_error(dev, "Reading the extension's version (XRAM read, A3h)");
        return 0;
    }
    version = v[0] | (v[1] << 8);
    if ((BYTE)(v[0] ^ 0xA5) != v[2] || (hook[0] == 0xD3 && hook[1] == 0x22)) {
        fprintf(stderr, "The USB2LT48 extension is not loaded. Run usb2lt48_load first.\n");
        return 0;
    }
    if (version < min_version) {
        fprintf(stderr, "Extension version %u.%u is loaded; this test needs %u.%u or later.\n",
                version >> 8, version & 0xFF, min_version >> 8, min_version & 0xFF);
        return 0;
    }
    printf("Extension version %u.%u is loaded.\n", version >> 8, version & 0xFF);
    return 1;
}

/* Leaves USB2LT48_MODE (RECOVERY_RESYNC: accepted whatever the opcode "a" bit). */
static void leave_mode(void)
{
    static const BYTE request[] = { OP_CONFIG | OPT_CHANGE_MODE, 0xFD, LOBYTE(MODE_LEAVE | MODE_RECOVERY_RESYNC), 0x00 };
    BYTE reply[PACKET_SIZE];
    DWORD got = 0;
    if (usb2lpt_transact(dev, request, sizeof request, reply, &got, READ_TIMEOUT_MS) != 1
        || got != 2 || reply[0] != RC_SUCCESS || reply[1] != 0xFD)
        printf("Leaving USB2LT48_MODE did not answer as expected.\n");
}

/* ---- Opening and closing (per system) ------------------------------------------ */
#ifdef _WIN32
static int index_option = -1;           /* --index */

/* Finds, claims and opens the adapter. Returns 1, or 0 (message printed). */
static int open_device(void)
{
    Usb2lptAdapter adapters[8];
    int found = usb2lpt_find_adapters(adapters, 8);
    int chosen = usb2lpt_choose_adapter(adapters, found, index_option);
    if (chosen < 0) return 0;
    dev = usb2lpt_open(&adapters[chosen]);
    if (dev == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Opening adapter %d failed: Win32 error %lu\n", chosen, (unsigned long)GetLastError());
        return 0;
    }
    return 1;
}

static void close_device(void)
{
    CloseHandle(dev);
}

static DWORD clock_seed(void)
{
    return GetTickCount() ^ (GetCurrentProcessId() << 16);
}
#else
static int open_device(void)
{
    dev = usb2lpt_linux_open();
    return dev != NULL;
}

static void close_device(void)
{
    for (int i = 0; i < MAX_DEPTH; i++) {    /* none is pending any more */
        if (reads[i].op.t && !reads[i].op.busy) libusb_free_transfer(reads[i].op.t);
        if (slots[i].op.t && !slots[i].op.busy) libusb_free_transfer(slots[i].op.t);
        reads[i].op.t = slots[i].op.t = NULL;
    }
    usb2lpt_linux_close(dev);
}

static DWORD clock_seed(void)
{
    return (DWORD)time(NULL) ^ ((DWORD)getpid() << 16);
}
#endif

/* ---- main ------------------------------------------------------------------------ */
int main(int argc, char **argv)
{
    int full_only = 0, stop_on_error = 0, interval = 10, i, ok = 1;
    unsigned inject_every = 0, inject_timeout_every = 0, inject_drop_every = 0;
    DWORD seed = clock_seed();
    ULONGLONG max_packets = 0, next_number = 0;
    double max_seconds = 0, next_report, start, now;

#ifdef _WIN32
    usb2lpt_accept_hwids_from_environment();
#endif
    for (i = 1; i < argc; i++) {
#ifdef _WIN32
        if (!strcmp(argv[i], "--index") && i + 1 < argc) index_option = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--accept-hwid") && i + 1 < argc) usb2lpt_accept_hwid(argv[++i]);
        else
#endif
        if (!strcmp(argv[i], "--depth") && i + 1 < argc) depth = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) max_seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--packets") && i + 1 < argc) max_packets = strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--interval") && i + 1 < argc) interval = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--full")) full_only = 1;
        else if (!strcmp(argv[i], "--stop-on-error")) stop_on_error = 1;
        else if (!strcmp(argv[i], "--inject-faults") && i + 1 < argc) inject_every = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--inject-timeouts") && i + 1 < argc) inject_timeout_every = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--inject-drops") && i + 1 < argc) inject_drop_every = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--busy") && i + 1 < argc) {
            unsigned long us = strtoul(argv[++i], NULL, 0);
            if (us == 0 || us >= LOOPBACK_BUSY_NEVER) {
                fprintf(stderr, "--busy must be 1..%u microseconds\n", LOOPBACK_BUSY_NEVER - 1);
                return 2;
            }
            loopback_busy_us = (WORD)us;
        } else {
            fprintf(stderr, "usage: %s [--index K] [--accept-hwid ID] [--depth N] [--seconds N] [--packets N]\n"
                            "          [--seed N] [--full] [--interval N] [--stop-on-error] [--inject-faults N]\n"
                            "          [--busy US] [--inject-timeouts N] [--inject-drops N]\n",
                    argv[0]);
            return 2;
        }
    }
    if (depth < 1 || depth > MAX_DEPTH) {
        fprintf(stderr, "--depth must be 1..%d\n", MAX_DEPTH);
        return 2;
    }
    if (interval < 1) interval = 1;
    /* Every packet in flight may take its strobes times the Busy time. */
    read_timeout_ms = READ_TIMEOUT_MS
        + (DWORD)depth * MAX_STROBES_PER_PACKET * ((DWORD)loopback_busy_us + BUSY_ROUNDING_US) / 1000;
    if (seed == 0) seed = 1;

    if (!open_device()) return 1;
    packet_size = usb2lpt_packet_size(dev);
    if (!packet_size) {
        fprintf(stderr, "Reading the USB speed failed\n");
        close_device();
        return 1;
    }
    printf("USB %s speed: %d-byte packets\n", packet_size == 512 ? "high" : "full", packet_size);
    if (!usb2lpt_check_firmware(dev)
        || !extension_ok(MIN_VERSION)) {
        close_device();
        return 1;
    }

    for (i = 0; i < MAX_DEPTH; i++) {
        if (!io_setup(&reads[i].op) || !io_setup(&slots[i].op)) {
            fprintf(stderr, "Setting up the I/O failed\n");
            close_device();
            return 1;
        }
    }

    drain();
    if (!resync()) { close_device(); return 1; }
    for (i = 0; i < depth; i++)
        if (!post_read(&reads[i])) { abort_reads(); close_device(); return 1; }

    install_stop_handler();
    printf("Stress test in loopback: seed %lu, depth %d, %s packets", (unsigned long)seed, depth,
           full_only ? "full 512-byte" : "mixed");
    if (loopback_busy_us) printf(", Busy %u us per strobe", loopback_busy_us);
    printf(". Ctrl+C stops.\n");
    start = now_us();
    next_report = interval;

    for (;;) {
        Read *r;
        DWORD n = 0;
        double t;
        int limit_reached, drop, rr;

        now = now_us();
        t = (now - start) / 1e6;
        if (t >= next_report) {
            print_progress(t);
            next_report += interval;
        }
        limit_reached = stop_requested
                     || (max_seconds > 0 && t >= max_seconds)
                     || (max_packets > 0 && next_number >= max_packets);
        if (stop_on_error && faults()) limit_reached = 1;

        /* Keep `depth` packets in flight. */
        while (!limit_reached && in_flight < depth) {
            Slot *s = &slots[(oldest_slot + in_flight) % depth];
            drop = inject_drop_every > 0 && next_number % inject_drop_every == inject_drop_every - 1;
            if (drop) next_seq += 3;            /* a packet of 3 operations lost */
            build_packet(&s->pkt, seed, next_number, full_only);
            s->injected = inject_every > 0 && next_number % inject_every == inject_every - 1;
            s->min_us = 0;
            if (drop) {
                s->pkt.expect[0] = RC_SEQUENCE_ERROR;
                s->pkt.expect[1] = s->pkt.out[1];
                s->pkt.expect[2] = 1;
                s->pkt.expect[3] = 0;
                s->pkt.expectlen = 4;
                s->injected = 1;
            } else if (!s->injected && inject_timeout_every > 0
                && next_number % inject_timeout_every == inject_timeout_every - 1) {
                /* A Busy that never clears, a 1 ms timeout, then FinalWait
                   with one strobe: BUSY_TIMEOUT after that strobe. */
                static const BYTE request[] = {
                    OP_CONFIG | OPT_LOOPBACK_BUSY, 0, LOBYTE(LOOPBACK_BUSY_NEVER), HIBYTE(LOOPBACK_BUSY_NEVER),
                    OP_CONFIG | OPT_BUSY_TIMEOUT, 1, LOBYTE(INJECTED_TIMEOUT), HIBYTE(INJECTED_TIMEOUT),
                    OP_FINAL_WAIT_NO_NIBBLES, 2, 0x02, 0x01, 0x5A,
                };
                static const BYTE expect[] = { RC_SUCCESS, 0, RC_SUCCESS, 1, RC_BUSY_TIMEOUT, 2, 0x01, 0x01 };
                BYTE seq = s->pkt.out[1];
                memcpy(s->pkt.out, request, sizeof request);
                memcpy(s->pkt.expect, expect, sizeof expect);
                s->pkt.out[1] = seq;     s->pkt.expect[1] = seq;
                s->pkt.out[5] += seq;    s->pkt.expect[3] += seq;
                s->pkt.out[9] += seq;    s->pkt.expect[5] += seq;
                s->pkt.outlen = sizeof request;
                s->pkt.expectlen = sizeof expect;
                s->injected = 1;
                s->min_us = INJECTED_TIMEOUT * 4.0;
            } else if (s->injected) {
                /* PacketLength 0 in the first operation: the whole packet
                   ends in BAD_PACKING with StrobeCount 0. */
                BYTE seq = s->pkt.out[1];
                s->pkt.out[2] = 0;
                s->pkt.outlen = 3;
                s->pkt.expect[0] = RC_BAD_PACKING;
                s->pkt.expect[1] = seq;
                s->pkt.expect[2] = 1;
                s->pkt.expect[3] = 0;
                s->pkt.expectlen = 4;
            }
            s->number = next_number++;
            if (!send_slot(s)) break;
            in_flight++;
            if (max_packets > 0 && next_number >= max_packets) limit_reached = 1;
        }
        if (in_flight == 0) break;              /* finished, all answered */

        /* The oldest posted read gets the next reply. */
        r = &reads[next_read];
        rr = wait_read(r, read_timeout_ms, &n);
        if (rr == 0) {
            st.timeouts++;
            if (want_details())
                printf("  No reply within %lu ms (%d packet(s) in flight, oldest #%llu)\n",
                       (unsigned long)read_timeout_ms, in_flight, slots[oldest_slot].number);
            if (stop_on_error || !recover("timeout", 0)) { ok = 0; break; }
            continue;
        }
        now = now_us();
        if (rr < 0) {
            st.failed_calls++;
            if (stop_on_error || !recover("failed read", 0)) { ok = 0; break; }
            continue;
        }
        {
            int injected;
            if (!check_reply(r->buf, n, now, &injected)) {
                if ((stop_on_error && !injected) || !recover("unexpected reply or error code", injected)) {
                    ok = 0;
                    break;
                }
                continue;
            }
        }
        if (!post_read(r)) {
            if (stop_on_error || !recover("failed to post a read", 0)) { ok = 0; break; }
            continue;
        }
        next_read = (next_read + 1) % depth;
    }

    now = now_us();
    if (!abort_reads()) ok = 0;
    for (i = 0; i < in_flight; i++) {           /* only after a failed recovery */
        Slot *s = &slots[(oldest_slot + i) % depth];
        if (!wait_write(s, READ_TIMEOUT_MS)) {
            abort_write(s);
            wait_write(s, READ_TIMEOUT_MS);
        }
    }
    if (ok) leave_mode();
    print_summary((now - start) / 1e6, seed);
    close_device();
    return (ok && faults() == 0) ? 0 : 1;
}
