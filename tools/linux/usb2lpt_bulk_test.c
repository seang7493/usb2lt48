/*
 * usb2lpt_bulk_test.c - Linux, libusb: the first packets through the bulk
 * pipes (EP 02h OUT, EP 86h IN), and their round-trip time.
 *
 * Sends only fixed stock-firmware read opcodes (10h..12h: IN from the
 * data, status and control registers), so nothing on the adapter changes.
 * Opcodes 00h..0Fh write, and 0Fh writes the feature register into the
 * boot EEPROM: this program never sends them.
 *
 * Steps: find the adapter (VID/PID), claim interface 0, throw away replies
 * still queued in the FX2 (as usb2lpt_drain on Windows), check that the
 * stock firmware is there (A3h read at 0000h), then
 *   1. one packet "10 11 12" -> three register bytes, printed;
 *   2. ROUNDS packets "11" (one status read) one after another, timed;
 *   3. ROUNDS packets of 60 status reads, timed;
 * the same tests as the 2026-11-23 Windows measurements (findings), done
 * synchronously (OUT finished, then IN asked for); then both again with
 * the reads posted in advance (libusb's async API, as the shim's read
 * pool) and 1, 2, 4 and 8 packets in flight.
 *
 * Build (Ubuntu: build-essential, pkg-config, libusb-1.0-0-dev):
 *   gcc -Wall -Wextra -O2 -o usb2lpt_bulk_test usb2lpt_bulk_test.c \
 *       $(pkg-config --cflags --libs libusb-1.0)
 * Run: ./usb2lpt_bulk_test [ROUNDS]     (default 300)
 * Exit code: 0 all replies as expected, 1 not, 2 setup failed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <libusb.h>

#define USB2LPT_VID          0x16C0
#define USB2LPT_PID          0x06B3
#define USB2LPT_INTERFACE    0
#define EP_OUT               0x02
#define EP_IN                0x86
#define MAX_PACKET           512        /* high speed; 64 at full speed */

#define REQUEST_TYPE_VENDOR_IN 0xC0
#define REQUEST_XRAM           0xA3

#define OP_READ_DATA         0x10       /* IN base+0 */
#define OP_READ_STATUS       0x11       /* IN base+1 */
#define OP_READ_CONTROL      0x12       /* IN base+2 */
#define READS_PER_BIG_PACKET 60

#define TIMEOUT_MS           1000
#define DRAIN_TIMEOUT_MS     100

static int packet_size = MAX_PACKET;

/* ---------------------------------------------------------------------------
 * now_us - monotonic time in microseconds.
 * ------------------------------------------------------------------------ */
static double now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

/* ---------------------------------------------------------------------------
 * transact - one packet out on EP 02h, one reply packet in on EP 86h.
 * In: out[outlen] (outlen <= packet_size). Out: reply (packet_size bytes),
 * *got. Returns 1 ok, 0 timeout (no reply), -1 error (message printed).
 * The IN transfer asks for exactly one packet, as the shim does.
 * ------------------------------------------------------------------------ */
static int transact(libusb_device_handle *h, const unsigned char *out, int outlen,
                    unsigned char *reply, int *got)
{
    int sent = 0, rc;
    rc = libusb_bulk_transfer(h, EP_OUT, (unsigned char *)out, outlen, &sent, TIMEOUT_MS);
    if (rc != 0 || sent != outlen) {
        fprintf(stderr, "bulk OUT: %s, %d of %d bytes\n", libusb_error_name(rc), sent, outlen);
        return -1;
    }
    rc = libusb_bulk_transfer(h, EP_IN, reply, packet_size, got, TIMEOUT_MS);
    if (rc == LIBUSB_ERROR_TIMEOUT) return 0;
    if (rc != 0) {
        fprintf(stderr, "bulk IN: %s\n", libusb_error_name(rc));
        return -1;
    }
    return 1;
}

/* ---------------------------------------------------------------------------
 * drain - read and throw away replies still queued in the FX2, until none
 * comes within DRAIN_TIMEOUT_MS. Returns how many were thrown away.
 * ------------------------------------------------------------------------ */
static int drain(libusb_device_handle *h)
{
    unsigned char buf[MAX_PACKET];
    int got, count = 0;
    while (libusb_bulk_transfer(h, EP_IN, buf, packet_size, &got, DRAIN_TIMEOUT_MS) == 0)
        count++;
    return count;
}

static int compare_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* ---------------------------------------------------------------------------
 * time_packets - send the same packet `rounds` times, one at a time, and
 * print min / median / p99 / max of the round trip.
 * In: packet, its length, expected reply length. Out: 1 if every reply had
 * that length, else 0.
 * ------------------------------------------------------------------------ */
static int time_packets(libusb_device_handle *h, const char *name,
                        const unsigned char *out, int outlen, int want, int rounds)
{
    double *t = malloc(sizeof(double) * (size_t)rounds);
    unsigned char reply[MAX_PACKET];
    int got, bad = 0;
    if (t == NULL) return 0;
    for (int i = 0; i < rounds; i++) {
        double t0 = now_us();
        int rc = transact(h, out, outlen, reply, &got);
        t[i] = now_us() - t0;
        if (rc != 1 || got != want) {
            if (bad++ == 0)
                fprintf(stderr, "%s, round %d: %s, %d bytes (want %d)\n", name, i,
                        rc == 0 ? "no reply" : rc < 0 ? "error" : "reply", got, want);
            if (rc <= 0) { rounds = i + 1; break; }
        }
    }
    qsort(t, (size_t)rounds, sizeof t[0], compare_double);
    printf("%-26s %4d runs: min %6.0f  median %6.0f  p99 %6.0f  max %6.0f us%s\n",
           name, rounds, t[0], t[rounds / 2], t[(rounds * 99) / 100], t[rounds - 1],
           bad ? "  (FAILURES)" : "");
    free(t);
    return bad == 0;
}

/* ===========================================================================
 * Posted reads (libusb's async API)
 *
 * A pool of IN transfers of one packet each is submitted before any OUT, so
 * the host asks the FX2 for replies all the time, as the shim does with its
 * read pool on Windows. Replies arrive in the order the packets were sent,
 * and the IN transfers complete in the order they were submitted.
 * ======================================================================== */
#define MAX_DEPTH 8

typedef struct {
    struct libusb_transfer *t;
    volatile int busy;                  /* submitted and not yet completed */
} Slot;

static libusb_context *ctx;

/* Completion callback: the slot is free again. */
static void LIBUSB_CALL on_done(struct libusb_transfer *t)
{
    ((Slot *)t->user_data)->busy = 0;
}

/* ---------------------------------------------------------------------------
 * submit - submit a slot's transfer. Out: 1 ok, 0 failed (message printed).
 * ------------------------------------------------------------------------ */
static int submit(Slot *s)
{
    int rc;
    s->busy = 1;
    rc = libusb_submit_transfer(s->t);
    if (rc != 0) {
        s->busy = 0;
        fprintf(stderr, "submit to EP %02Xh: %s\n", s->t->endpoint, libusb_error_name(rc));
        return 0;
    }
    return 1;
}

/* ---------------------------------------------------------------------------
 * wait_free - run libusb's events until the slot's transfer has completed.
 * In: slot, deadline (now_us() time). Out: 1 completed, 0 deadline passed.
 * ------------------------------------------------------------------------ */
static int wait_free(Slot *s, double deadline)
{
    while (s->busy) {
        struct timeval tv = { 0, 100000 };
        libusb_handle_events_timeout_completed(ctx, &tv, NULL);
        if (s->busy && now_us() > deadline) return 0;
    }
    return 1;
}

/* ---------------------------------------------------------------------------
 * time_posted - send `rounds` copies of a packet with `depth` packets in
 * flight and IN transfers posted in advance. Prints the latency of each
 * packet (OUT submitted -> its reply in) and the time per packet overall.
 * In: packet, length, expected reply length, depth (1..MAX_DEPTH), rounds.
 * Out: 1 if every reply came with that length, else 0.
 * Every transfer still pending at the end is cancelled before returning.
 * ------------------------------------------------------------------------ */
static int time_posted(libusb_device_handle *h, const char *name,
                       const unsigned char *out, int outlen, int want,
                       int depth, int rounds)
{
    Slot in[MAX_DEPTH], outs[MAX_DEPTH];
    static unsigned char in_buf[MAX_DEPTH][MAX_PACKET];
    unsigned char out_buf[MAX_PACKET];
    double *sent_at = malloc(sizeof(double) * (size_t)rounds);
    double *lat = malloc(sizeof(double) * (size_t)rounds);
    int posted = 0, sent = 0, received = 0, ok = 1;
    double t0, total;

    memset(in, 0, sizeof in);
    memset(outs, 0, sizeof outs);
    memcpy(out_buf, out, (size_t)outlen);
    if (sent_at == NULL || lat == NULL) { ok = 0; goto out; }
    for (int i = 0; i < depth; i++) {
        in[i].t = libusb_alloc_transfer(0);
        outs[i].t = libusb_alloc_transfer(0);
        if (in[i].t == NULL || outs[i].t == NULL) { ok = 0; goto out; }
        libusb_fill_bulk_transfer(in[i].t, h, EP_IN, in_buf[i], packet_size,
                                  on_done, &in[i], 0);
        libusb_fill_bulk_transfer(outs[i].t, h, EP_OUT, out_buf, outlen,
                                  on_done, &outs[i], 0);
    }

    /* Reads first, then the first `depth` packets. */
    for (; posted < depth && posted < rounds; posted++)
        if (!submit(&in[posted])) { ok = 0; goto out; }
    t0 = now_us();
    for (; sent < depth && sent < rounds; sent++) {
        sent_at[sent] = now_us();
        if (!submit(&outs[sent])) { ok = 0; goto out; }
    }

    while (received < rounds) {
        Slot *s = &in[received % depth];
        if (!wait_free(s, now_us() + TIMEOUT_MS * 1000.0)) {
            fprintf(stderr, "%s, depth %d: no reply to packet %d\n", name, depth, received);
            ok = 0;
            break;
        }
        lat[received] = now_us() - sent_at[received];
        if (s->t->status != LIBUSB_TRANSFER_COMPLETED || s->t->actual_length != want) {
            fprintf(stderr, "%s, depth %d, packet %d: status %d, %d bytes (want %d)\n",
                    name, depth, received, s->t->status, s->t->actual_length, want);
            ok = 0;
            break;
        }
        received++;
        if (posted < rounds) {                  /* keep `depth` reads posted */
            if (!submit(s)) { ok = 0; break; }
            posted++;
        }
        if (sent < rounds) {                    /* one more packet in flight */
            Slot *o = &outs[sent % depth];
            if (!wait_free(o, now_us() + TIMEOUT_MS * 1000.0)) { ok = 0; break; }
            sent_at[sent] = now_us();
            if (!submit(o)) { ok = 0; break; }
            sent++;
        }
    }
    total = now_us() - t0;

    if (received > 0) {
        qsort(lat, (size_t)received, sizeof lat[0], compare_double);
        printf("%-16s depth %d %4d runs: latency min %6.0f  median %6.0f  p99 %6.0f  max %6.0f us;"
               " %6.1f us per packet%s\n",
               name, depth, received, lat[0], lat[received / 2], lat[(received * 99) / 100],
               lat[received - 1], total / received, ok ? "" : "  (FAILURES)");
    }

out:
    /* Cancel whatever is still pending and wait for it, then free. */
    for (int i = 0; i < depth; i++) {
        if (in[i].busy) libusb_cancel_transfer(in[i].t);
        if (outs[i].busy) libusb_cancel_transfer(outs[i].t);
    }
    for (int i = 0; i < depth; i++) {
        double deadline = now_us() + TIMEOUT_MS * 1000.0;
        if (!wait_free(&in[i], deadline) || !wait_free(&outs[i], deadline))
            fprintf(stderr, "a cancelled transfer did not finish (not freed)\n");
        if (in[i].t && !in[i].busy) libusb_free_transfer(in[i].t);
        if (outs[i].t && !outs[i].busy) libusb_free_transfer(outs[i].t);
    }
    free(sent_at);
    free(lat);
    return ok;
}

int main(int argc, char **argv)
{
    static const int depths[] = { 1, 2, 4, 8 };
    libusb_device_handle *h;
    unsigned char m[0x40], reply[MAX_PACKET];
    unsigned char big[READS_PER_BIG_PACKET];
    static const unsigned char three_reads[] = { OP_READ_DATA, OP_READ_STATUS, OP_READ_CONTROL };
    static const unsigned char one_read[] = { OP_READ_STATUS };
    int rounds = argc > 1 ? atoi(argv[1]) : 300;
    int rc, got, ok = 1, drained;

    if (rounds < 1) {
        fprintf(stderr, "usage: %s [ROUNDS]\n", argv[0]);
        return 2;
    }
    if (libusb_init_context(&ctx, NULL, 0) != 0) return 2;
    h = libusb_open_device_with_vid_pid(ctx, USB2LPT_VID, USB2LPT_PID);
    if (h == NULL) {
        fprintf(stderr, "No USB2LPT found, or no access to it.\n");
        libusb_exit(ctx);
        return 2;
    }
    rc = libusb_claim_interface(h, USB2LPT_INTERFACE);
    if (rc != 0) {
        fprintf(stderr, "Cannot claim interface 0: %s\n", libusb_error_name(rc));
        goto fail;
    }

    /* The stock firmware must be there: the opcodes mean nothing to another. */
    if (libusb_control_transfer(h, REQUEST_TYPE_VENDOR_IN, REQUEST_XRAM, 0x0000, 0,
                                m, sizeof m, TIMEOUT_MS) != (int)sizeof m
        || !(m[0x00] == 0x02 && m[0x06] == 0x36 && m[0x07] == 0x3F
             && m[0x33] == 0xC2 && m[0x34] == 0xDC && m[0x35] == 0x32)) {
        fprintf(stderr, "Not the USB2LPT2 firmware of 2011-09-22 (or the read failed).\n");
        goto fail_release;
    }
    /* The bulk IN endpoint's wMaxPacketSize, from the host's descriptors */
    packet_size = libusb_get_max_packet_size(libusb_get_device(h), EP_IN);
    if (packet_size < 1 || packet_size > MAX_PACKET) {
        fprintf(stderr, "The bulk IN endpoint's packet size could not be read (%d).\n", packet_size);
        goto fail_release;
    }
    printf("Stock firmware found; %s speed, packets of %d bytes.\n",
           packet_size == 512 ? "high" : "full", packet_size);

    drained = drain(h);
    printf("Stale replies thrown away: %d\n", drained);

    rc = transact(h, three_reads, sizeof three_reads, reply, &got);
    if (rc != 1 || got != 3) {
        fprintf(stderr, "Packet 10 11 12: %s, %d bytes\n", rc == 0 ? "no reply" : "failed", got);
        goto fail_release;
    }
    printf("> 10 11 12\n< %02X %02X %02X   (data, status, control registers)\n",
           reply[0], reply[1], reply[2]);

    memset(big, OP_READ_STATUS, sizeof big);
    ok &= time_packets(h, "1 status read", one_read, sizeof one_read, 1, rounds);
    ok &= time_packets(h, "60 status reads", big, sizeof big, READS_PER_BIG_PACKET, rounds);

    printf("Reads posted in advance:\n");
    for (size_t d = 0; d < sizeof depths / sizeof depths[0]; d++) {
        if (!time_posted(h, "1 status read", one_read, sizeof one_read, 1, depths[d], rounds)) {
            ok = 0;
            printf("Stale replies thrown away: %d\n", drain(h));
        }
    }
    for (size_t d = 0; d < sizeof depths / sizeof depths[0]; d++) {
        if (!time_posted(h, "60 status reads", big, sizeof big, READS_PER_BIG_PACKET,
                         depths[d], rounds)) {
            ok = 0;
            printf("Stale replies thrown away: %d\n", drain(h));
        }
    }

    libusb_release_interface(h, USB2LPT_INTERFACE);
    libusb_close(h);
    libusb_exit(ctx);
    return ok ? 0 : 1;

fail_release:
    libusb_release_interface(h, USB2LPT_INTERFACE);
fail:
    libusb_close(h);
    libusb_exit(ctx);
    return 2;
}
