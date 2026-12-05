/*
 * u48_usb_linux.c - the shim session's transport through libusb. See
 * u48_usb_linux.h; the Windows counterpart is shim/u48_usb.c.
 */
#include "u48_usb_linux.h"
#include "u48_ext.h"                /* takes usb2lpt_dev_linux.h when not _WIN32 */

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define READS 4                     /* IN-only reads posted in advance */
#define DEPTH 3                     /* packets in flight, as the Windows shim */
#define WRITE_TIMEOUT_MS 120000     /* the FX2 takes a packet once it has room */
#define CANCEL_WAIT_MS 2000
#define DRAIN_WAIT_MS 100
#define MIN_EXTENSION 0x001B        /* 0.27: sequence numbers checked */

#define LOG(args) do { if (u48_log) u48_log args; } while (0)

typedef struct {
    struct libusb_transfer *t;
    BYTE buf[USB2LPT_MAX_PACKET];
    volatile int busy;              /* submitted, callback not yet run */
    int posted;                     /* submitted and its result not yet taken */
} Read;

struct U48UsbLinux {
    HANDLE h;
    Read reads[READS];
    int next;                       /* the read the next reply lands in */
    U48Extension extension;
    U48StockImage stock;
    int stock_ready, stock_known;
    U48Transport transport;
};

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* ---- Reads ---------------------------------------------------------------------- */
/* Completion callback, run inside libusb_handle_events. */
static void LIBUSB_CALL read_done(struct libusb_transfer *t)
{
    ((Read *)t->user_data)->busy = 0;
}

static int post_read(U48UsbLinux *u, Read *r)
{
    libusb_fill_bulk_transfer(r->t, u->h, USB2LPT_EP_IN, r->buf, u->transport.max_packet,
                              read_done, r, 0);
    r->busy = 1;
    if (libusb_submit_transfer(r->t) != 0) {
        r->busy = 0;
        r->posted = 0;
        return 0;
    }
    r->posted = 1;
    return 1;
}

/* Runs libusb's events until r has completed or timeout_ms has passed.
   Returns 1 if it completed. */
static int wait_read(Read *r, u32 timeout_ms)
{
    double deadline = now_ms() + (double)timeout_ms;
    while (r->busy) {
        struct timeval tv = { 0, 50000 };
        libusb_handle_events_timeout_completed(usb2lpt_linux_context(), &tv, NULL);
        if (r->busy && now_ms() >= deadline) return 0;
    }
    return 1;
}

/* Cancels every posted read and waits for it. Returns 0 if one would not
   finish. */
static int finish_reads(U48UsbLinux *u)
{
    int i, ok = 1;
    for (i = 0; i < READS; i++)
        if (u->reads[i].posted && u->reads[i].busy) libusb_cancel_transfer(u->reads[i].t);
    for (i = 0; i < READS; i++) {
        if (!u->reads[i].posted) continue;
        if (!wait_read(&u->reads[i], CANCEL_WAIT_MS)) ok = 0;
        u->reads[i].posted = 0;
    }
    return ok;
}

/* Waits for the next reply: 1, 0 on a timeout (the read stays posted), -1. */
static int receive_one(U48UsbLinux *u, u8 *reply, int *len, u32 timeout_ms)
{
    Read *r = &u->reads[u->next];
    if (!r->posted && !post_read(u, r)) return -1;
    if (!wait_read(r, timeout_ms)) return 0;
    r->posted = 0;
    if (r->t->status != LIBUSB_TRANSFER_COMPLETED) {
        LOG(("u48: IN-only read failed (libusb transfer status %d)\n", (int)r->t->status));
        post_read(u, r);
        return -1;
    }
    *len = r->t->actual_length;
    memcpy(reply, r->buf, (size_t)*len);
    post_read(u, r);
    u->next = (u->next + 1) % READS;
    return 1;
}

/* Throws away replies still on their way (from before a reset, or left in
   the FX2 by a program that ended with packets in flight). */
static void drain_replies(U48UsbLinux *u)
{
    int i;
    for (i = 0; i < 4 * READS; i++) {
        u8 b[USB2LPT_MAX_PACKET];
        int n;
        if (receive_one(u, b, &n, DRAIN_WAIT_MS) != 1) break;
    }
}

static void post_all(U48UsbLinux *u)
{
    int i;
    u->next = 0;
    for (i = 0; i < READS; i++) post_read(u, &u->reads[i]);
}

/* ---- The stock firmware (as shim/u48_usb.c) ----------------------------------------- */
static int check_stock(U48UsbLinux *u, int known_build, int read_eeprom, char *why, int why_size)
{
    char text[300];
    unsigned differences = 0;
    int r;
    if (read_eeprom) {
        u->stock_known = known_build;
        u->stock_ready = u48_stock_read_eeprom(u->h, &u->stock, text, sizeof text);
        if (!u->stock_ready) {
            LOG(("u48: stock firmware not checked: %s\n", text));
            return 1;
        }
    }
    if (!u->stock_ready) return 1;
    r = u48_stock_compare(u->h, &u->stock, u->stock_known, &differences, text, sizeof text);
    if (r == 1) {
        LOG(("u48: stock firmware matches the EEPROM (%u bytes)\n", u->stock.bytes));
        return 1;
    }
    LOG(("u48: %s\n", text));
    if (r == -1 || !u->stock_known) return 1;
    snprintf(why, (size_t)why_size, "The USB2LPT adapter's firmware is damaged: %s. "
             "Unplug the adapter and plug it in again (this reloads its firmware).", text);
    return 0;
}

/* ---- The transport ------------------------------------------------------------------- */
static int usb_send(void *ctx, const u8 *packet, int len)
{
    U48UsbLinux *u = ctx;
    int sent = 0, rc;
    rc = libusb_bulk_transfer(u->h, USB2LPT_EP_OUT, (unsigned char *)packet, len, &sent, WRITE_TIMEOUT_MS);
    if (rc != 0 || sent != len) {
        LOG(("u48: OUT-only write failed: %s\n", libusb_error_name(rc)));
        return 0;
    }
    return 1;
}

static int usb_receive(void *ctx, u8 *reply, int *len, u32 timeout_ms)
{
    return receive_one(ctx, reply, len, timeout_ms);
}

static int usb_reset(void *ctx)
{
    U48UsbLinux *u = ctx;
    int ok = finish_reads(u);
    post_all(u);
    drain_replies(u);
    return ok;
}

/* After EXTENSION_CORRUPT: unhook the damaged extension without asking it
   to leave the mode, and load it again (as shim/u48_usb.c). */
static int usb_reload(void *ctx)
{
    U48UsbLinux *u = ctx;
    char why[300];
    if (!check_stock(u, 0, 0, why, sizeof why)) return 0;
    if (!u48_ext_unhook(u->h) || !u48_ext_load(u->h, &u->extension, why, sizeof why)) {
        LOG(("u48: loading the extension again failed: %s\n", why));
        return 0;
    }
    LOG(("u48: extension loaded again\n"));
    drain_replies(u);
    return 1;
}

/* ---- Opening and closing ----------------------------------------------------------------- */
U48UsbLinux *u48_usb_linux_open(const char *instance, const char *hex_path, int force_firmware,
                                int *reason, char *why, int why_size)
{
    U48UsbLinux *u;
    const char *env = getenv("USB2LT48_EXTENSION");
    int i, known_build, why_open, dummy;

    if (!reason) reason = &dummy;
    *reason = U48L_FAILED;
    u = calloc(1, sizeof *u);
    if (!u) {
        snprintf(why, (size_t)why_size, "out of memory");
        return NULL;
    }
    if (env && *env) hex_path = env;
    *reason = U48L_EXTENSION_FAILED;
    if (!u48_ext_read_file(&u->extension, hex_path, why, why_size)) goto fail;
    if (u->extension.version < MIN_EXTENSION) {
        snprintf(why, (size_t)why_size, "The USB2LT48 firmware extension must be version 0.27 or later "
                 "(%s is %u.%u).", hex_path, u->extension.version >> 8, u->extension.version & 0xFF);
        goto fail;
    }
    *reason = U48L_FAILED;
    for (i = 0; i < READS; i++) {
        u->reads[i].t = libusb_alloc_transfer(0);
        if (!u->reads[i].t) {
            snprintf(why, (size_t)why_size, "out of memory");
            goto fail;
        }
    }
    u->h = usb2lpt_linux_open_instance(instance, &why_open);
    if (!u->h) {
        *reason = why_open == USB2LPT_OPEN_NONE ? U48L_NO_ADAPTER
                : why_open == USB2LPT_OPEN_IN_USE ? U48L_IN_USE : U48L_FAILED;
        snprintf(why, (size_t)why_size, "%s",
                 *reason == U48L_NO_ADAPTER ? "No supported USB2LPT 1.7 (FX2) adapter is plugged in."
                 : *reason == U48L_IN_USE ? "The USB2LPT adapter is in use by another program."
                 : "The USB2LPT adapter could not be opened.");
        goto fail;
    }
    usb2lpt_force_firmware_set(force_firmware);
    known_build = usb2lpt_check_firmware(u->h);
    if (!known_build) {
        *reason = U48L_FIRMWARE_UNKNOWN;
        snprintf(why, (size_t)why_size, "The USB2LPT adapter does not run the firmware USB2LT48 needs "
                 "(USB2LPT2 of 2011-09-22).");
        goto fail;
    }
    if (!check_stock(u, known_build == 1, 1, why, why_size)) {
        *reason = U48L_FIRMWARE_MODIFIED;
        goto fail;
    }
    if (u48_ext_matches(u->h, &u->extension)) {
        LOG(("u48: the extension is already loaded\n"));
    } else {
        char load_why[300];
        if (!u48_ext_load(u->h, &u->extension, load_why, sizeof load_why)) {
            *reason = U48L_EXTENSION_FAILED;
            snprintf(why, (size_t)why_size, "The USB2LT48 firmware extension could not be loaded: %s",
                     load_why);
            goto fail;
        }
        LOG(("u48: extension %u.%u loaded from %s\n", u->extension.version >> 8,
             u->extension.version & 0xFF, hex_path));
    }
    /* The reads must be exactly one packet long, so this comes first. */
    u->transport.max_packet = usb2lpt_packet_size(u->h);
    if (!u->transport.max_packet) {
        snprintf(why, (size_t)why_size, "The USB speed of the adapter could not be read.");
        goto fail;
    }
    u->transport.ctx = u;
    u->transport.depth = DEPTH;
    u->transport.send = usb_send;
    u->transport.receive = usb_receive;
    u->transport.reset = usb_reset;
    u->transport.reload = usb_reload;
    u->transport.prepare = NULL;    /* no reconnection yet */
    post_all(u);
    drain_replies(u);
    *reason = U48L_OK;
    return u;

fail:
    u48_usb_linux_close(u);
    return NULL;
}

const char *u48_usb_linux_instance(U48UsbLinux *u)
{
    (void)u;
    return usb2lpt_linux_instance();
}

unsigned u48_usb_linux_extension_version(U48UsbLinux *u)
{
    return u->extension.version;
}

int u48_usb_linux_high_speed(U48UsbLinux *u)
{
    return u->transport.max_packet == 512;
}

U48Transport *u48_usb_linux_transport(U48UsbLinux *u)
{
    return &u->transport;
}

void u48_usb_linux_close(U48UsbLinux *u)
{
    int i;
    if (!u) return;
    if (u->h) finish_reads(u);
    for (i = 0; i < READS; i++)
        if (u->reads[i].t) libusb_free_transfer(u->reads[i].t);
    usb2lpt_linux_close(u->h);
    free(u);
}
