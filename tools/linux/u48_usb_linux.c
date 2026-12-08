/*
 * u48_usb_linux.c - the shim session's transport through libusb. See
 * u48_usb_linux.h; the Windows counterpart is shim/u48_usb.c.
 */
#include "u48_usb_linux.h"
#include "u48_ext.h"                /* takes usb2lpt_dev_linux.h when not _WIN32 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define READS 4                     /* IN-only reads posted in advance */
#define DEPTH 3                     /* packets in flight, as the Windows shim */
#define WRITE_TIMEOUT_MS 120000     /* the FX2 takes a packet once it has room */
#define CANCEL_WAIT_MS 2000
#define DRAIN_WAIT_MS 100
#define SEARCH_STEP_MS 100          /* while disconnected: is it listed again? */
#define SETTLE_MS 500               /* listed this long without a gap before it is opened */
#define RETRY_MS 1000               /* after it was opened and refused: try again after this */
#define FORGET_MS 2000              /* the lost device's address is ignored at most this long */
#define MIN_EXTENSION 0x001B        /* 0.27: sequence numbers checked */
#define MAX_ADAPTERS 16
#define KEPT (2 * READS)
#define RESUME_WAIT_MS 3000         /* during a transfer: wait this long for a dropped adapter */

#define LOG(args) do { if (u48_log) u48_log args; } while (0)

typedef struct {
    struct libusb_transfer *t;
    BYTE buf[USB2LPT_MAX_PACKET];
    volatile int busy;              /* submitted, callback not yet run */
    int posted;                     /* submitted and its result not yet taken */
} Read;

struct U48UsbLinux {
    HANDLE h;                       /* NULL while disconnected */
    Read reads[READS];
    int next;                       /* the read the next reply lands in */
    U48Extension extension;
    const char *hex_path;           /* for the log */
    int force_firmware;
    U48StockImage stock;
    int stock_ready, stock_known;
    char instance[40];              /* the adapter's place: the one connected again */
    int address;                    /* its USB address while connected */
    int lost_address;               /* after a loss: a device still listed with it is the
                                       one that went; 0 once forgotten */
    double lost_at;
    int high_speed;                 /* kept while disconnected */
    int reconnected;                /* connected again since prepare last asked */
    int in_failed, out_failed;      /* a bulk transfer failed: clear the pipe's halt on reset */
    int lost;                       /* gone since u48_usb_linux_take_lost last asked */
    double next_search;             /* while disconnected: look again from this time */
    double listed_since;            /* listed again without a gap since, 0 if not listed */
    char note[400];                 /* the last "back, but" line, logged once */
    /* Carrying on after a dropout (shim/u48_session.c) */
    BYTE kept[KEPT][USB2LPT_MAX_PACKET];    /* replies received before the dropout, not yet taken */
    int kept_len[KEPT], kept_first, kept_n;
    int keep_replies;               /* connecting during a transfer: no draining */
    int fx2_kept;                   /* the last connect found our extension still loaded */
    u32 resume_wait_ms;
    U48Transport transport;
};

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static void sleep_ms(int ms)
{
    struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&t, NULL);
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
static int cancel_reads(U48UsbLinux *u)
{
    int i, ok = 1;
    for (i = 0; i < READS; i++)
        if (u->reads[i].posted && u->reads[i].busy) libusb_cancel_transfer(u->reads[i].t);
    for (i = 0; i < READS; i++) {
        if (!u->reads[i].posted) continue;
        if (!wait_read(&u->reads[i], CANCEL_WAIT_MS)) ok = 0;
    }
    return ok;
}

static int finish_reads(U48UsbLinux *u)
{
    int i, ok = cancel_reads(u);
    for (i = 0; i < READS; i++) u->reads[i].posted = 0;
    return ok;
}

/* finish_reads, keeping the replies that had come in, in order from the
   next read: after a dropout the transfer may carry on (usb_resume). */
static int finish_reads_keeping(U48UsbLinux *u)
{
    int i, keeping = 1, ok = cancel_reads(u);
    for (i = 0; i < READS; i++) {
        Read *r = &u->reads[(u->next + i) % READS];
        if (keeping && r->posted && r->t->status == LIBUSB_TRANSFER_COMPLETED && r->t->actual_length > 0
            && u->kept_n < KEPT) {
            int at = (u->kept_first + u->kept_n++) % KEPT;
            memcpy(u->kept[at], r->buf, (size_t)r->t->actual_length);
            u->kept_len[at] = r->t->actual_length;
        } else {
            keeping = 0;
        }
#ifdef U48_TRACE_RESUME
        LOG(("u48: trace read %d (next %d): posted %d busy %d status %d length %d -> kept %d\n",
             (u->next + i) % READS, u->next, r->posted, r->busy, (int)r->t->status,
             r->t->actual_length, u->kept_n));
#endif
        r->posted = 0;
    }
    return ok;
}

/* Waits for the next reply: 1, 0 on a timeout (the read stays posted), -1
   (*status the libusb transfer status, or -1 if no read could be posted). */
static int receive_one(U48UsbLinux *u, u8 *reply, int *len, u32 timeout_ms, int *status)
{
    Read *r = &u->reads[u->next];
    *status = -1;
    if (u->kept_n) {                /* received before a dropout */
        *len = u->kept_len[u->kept_first];
        memcpy(reply, u->kept[u->kept_first], (size_t)*len);
        u->kept_first = (u->kept_first + 1) % KEPT;
        u->kept_n--;
        return 1;
    }
    if (!r->posted && !post_read(u, r)) return -1;
    if (!wait_read(r, timeout_ms)) return 0;
    r->posted = 0;
    if (r->t->status != LIBUSB_TRANSFER_COMPLETED) {
        *status = (int)r->t->status;
        LOG(("u48: IN-only read failed (libusb transfer status %d)\n", *status));
        /* The pipe may now be halted on this side: reads posted to it would
           never complete, the FX2's IN buffers would fill and it would stop
           taking requests. usb_reset clears the halt; not posted again here. */
        u->in_failed = 1;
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
    int i, status;
    u->kept_n = 0;
    for (i = 0; i < 4 * READS; i++) {
        u8 b[USB2LPT_MAX_PACKET];
        int n;
        if (receive_one(u, b, &n, DRAIN_WAIT_MS, &status) != 1) break;
    }
}

static void post_all(U48UsbLinux *u)
{
    int i;
    u->next = 0;
    for (i = 0; i < READS; i++) {
        u->reads[i].posted = 0;
        post_read(u, &u->reads[i]);
    }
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

/* The boot EEPROM's image, read once per adapter place for the life of
   the process, or of the folder given to u48_usb_linux_keep_images_in.
   The stock firmware reads the EEPROM over I2C in loops that wait without
   a time limit, so a read that meets a stuck I2C bus hangs the FX2 until
   it is unplugged; every read avoided is a chance less. */
#define IMAGE_MAGIC "USB2LT48 EEPROM image 1"

typedef struct {
    char magic[24];
    char instance[40];
    int known_build;
    unsigned size;                  /* sizeof (U48StockImage): the same build reads it */
    U48StockImage stock;
} KeptImage;

static KeptImage kept;
static int kept_valid;
static char image_folder[200];

void u48_usb_linux_keep_images_in(const char *folder)
{
    snprintf(image_folder, sizeof image_folder, "%s", folder ? folder : "");
}

/* image_file - folder/eeprom-<place>, the place's odd characters as '_'.
   Returns 0 if no folder is set. */
static int image_file(char *out, size_t size, const char *instance)
{
    char name[48];
    size_t i;
    if (!image_folder[0]) return 0;
    for (i = 0; instance[i] && i < sizeof name - 1; i++) {
        char ch = instance[i];
        name[i] = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
                  || ch == '-' || ch == '.' ? ch : '_';
    }
    name[i] = 0;
    return snprintf(out, size, "%s/eeprom-%s", image_folder, name) < (int)size;
}

/* load_kept - the image kept in a file for this place, if there is one
   (made by this build). Returns 1 if kept now holds it. */
static int load_kept(const char *here, int known_build)
{
    char path[300];
    FILE *f;
    int ok;
    if (!image_file(path, sizeof path, here) || (f = fopen(path, "rb")) == NULL) return 0;
    ok = fread(&kept, sizeof kept, 1, f) == 1
         && memcmp(kept.magic, IMAGE_MAGIC, sizeof IMAGE_MAGIC) == 0
         && kept.size == sizeof kept.stock && kept.known_build == known_build
         && strncmp(kept.instance, here, sizeof kept.instance) == 0;
    fclose(f);
    kept_valid = ok;
    if (ok) LOG(("u48: EEPROM image of %s taken from %s\n", here, path));
    return ok;
}

/* save_kept - writes kept to its place's file (a temporary file renamed
   over it, so a reader never sees half of one). */
static void save_kept(void)
{
    char path[300], temp[320];
    FILE *f;
    int ok;
    if (!image_file(path, sizeof path, kept.instance)) return;
    if (mkdir(image_folder, 0700) != 0 && errno != EEXIST) {
        LOG(("u48: cannot make %s (%s); the EEPROM image is kept in memory only\n", image_folder,
             strerror(errno)));
        return;
    }
    snprintf(temp, sizeof temp, "%s.%ld", path, (long)getpid());
    if ((f = fopen(temp, "wb")) == NULL) return;
    ok = fwrite(&kept, sizeof kept, 1, f) == 1;
    ok = fclose(f) == 0 && ok;
    if (!ok || rename(temp, path) != 0) {
        LOG(("u48: cannot write %s; the EEPROM image is kept in memory only\n", path));
        unlink(temp);
    }
}

/* forget_kept - after the RAM differed from the kept image. */
static void forget_kept(const char *here)
{
    char path[300];
    kept_valid = 0;
    if (image_file(path, sizeof path, here)) unlink(path);
}

/* check_stock at a connection, with the kept image if there is one for
   this place. Another adapter may have been plugged in there, so a RAM
   that differs from the kept image is compared again with a fresh read of
   the EEPROM before anything is called damaged. */
static int check_stock_kept(U48UsbLinux *u, int known_build, char *why, int why_size)
{
    const char *here = usb2lpt_linux_instance();
    char text[300];
    unsigned differences = 0;
    int r;
    if (!(kept_valid && kept.known_build == known_build && strcmp(kept.instance, here) == 0))
        load_kept(here, known_build);
    if (kept_valid && kept.known_build == known_build && strcmp(kept.instance, here) == 0) {
        u->stock = kept.stock;
        u->stock_known = known_build;
        u->stock_ready = 1;
        r = u48_stock_compare(u->h, &u->stock, known_build, &differences, text, sizeof text);
        if (r == 1) {
            LOG(("u48: stock firmware matches the EEPROM image kept from %s (%u bytes; EEPROM not read)\n",
                 here, u->stock.bytes));
            return 1;
        }
        if (r == -1) {
            LOG(("u48: %s\n", text));
            return 1;
        }
        LOG(("u48: the stock firmware differs from the kept EEPROM image (%s); reading the EEPROM again\n",
             text));
    }
    forget_kept(here);
    if (!check_stock(u, known_build, 1, why, why_size)) return 0;
    if (u->stock_ready) {
        memset(&kept, 0, sizeof kept);
        memcpy(kept.magic, IMAGE_MAGIC, sizeof IMAGE_MAGIC);
        snprintf(kept.instance, sizeof kept.instance, "%s", here);
        kept.known_build = known_build;
        kept.size = sizeof kept.stock;
        kept.stock = u->stock;
        kept_valid = 1;
        save_kept();
    }
    return 1;
}

/* ---- Connecting and losing the adapter --------------------------------------------- */
/* Opens the adapter at u->instance ("" the first free one), checks its
   firmware, loads the extension unless the same one is there, and posts
   the reads. Returns U48L_OK, or a reason with a text in why. */
static int connect_adapter(U48UsbLinux *u, char *why, int why_size)
{
    int known_build, why_open, reason;

    u->h = usb2lpt_linux_open_instance(u->instance, &why_open);
    if (!u->h) {
        reason = why_open == USB2LPT_OPEN_NONE ? U48L_NO_ADAPTER
               : why_open == USB2LPT_OPEN_IN_USE ? U48L_IN_USE : U48L_FAILED;
        snprintf(why, (size_t)why_size, "%s",
                 reason == U48L_NO_ADAPTER ? "No supported USB2LPT 1.7 (FX2) adapter is plugged in."
                 : reason == U48L_IN_USE ? "The USB2LPT adapter is in use by another program."
                 : "The USB2LPT adapter could not be opened.");
        return reason;
    }
    usb2lpt_force_firmware_set(u->force_firmware);
    known_build = usb2lpt_check_firmware(u->h);
    if (!known_build) {
        reason = U48L_FIRMWARE_UNKNOWN;
        snprintf(why, (size_t)why_size, "The USB2LPT adapter does not run the firmware USB2LT48 needs "
                 "(USB2LPT2 of 2011-09-22).");
        goto fail;
    }
    if (!check_stock_kept(u, known_build == 1, why, why_size)) {
        reason = U48L_FIRMWARE_MODIFIED;
        goto fail;
    }
    u->fx2_kept = 0;
    if (u48_ext_matches(u->h, &u->extension)) {
        LOG(("u48: the extension is already loaded\n"));
        u->fx2_kept = 1;            /* no power loss: the FX2 has kept running */
    } else {
        char load_why[300];
        if (!u48_ext_load(u->h, &u->extension, load_why, sizeof load_why)) {
            reason = U48L_EXTENSION_FAILED;
            snprintf(why, (size_t)why_size, "The USB2LT48 firmware extension could not be loaded: %s",
                     load_why);
            goto fail;
        }
        LOG(("u48: extension %u.%u loaded from %s\n", u->extension.version >> 8,
             u->extension.version & 0xFF, u->hex_path));
    }
    /* The reads must be exactly one packet long, so this comes first. */
    u->transport.max_packet = usb2lpt_packet_size(u->h);
    if (!u->transport.max_packet) {
        reason = U48L_FAILED;
        snprintf(why, (size_t)why_size, "The USB speed of the adapter could not be read.");
        goto fail;
    }
    u->high_speed = u->transport.max_packet == 512;
    snprintf(u->instance, sizeof u->instance, "%s", usb2lpt_linux_instance());
    u->address = libusb_get_device_address(libusb_get_device(u->h));
    u->in_failed = u->out_failed = 0;
    post_all(u);
    if (!u->keep_replies) drain_replies(u);     /* during a transfer they may be its own */
    return U48L_OK;

fail:
    usb2lpt_linux_close(u->h);
    u->h = NULL;
    return reason;
}

/* Is the adapter at u->instance plugged in again? Not if the device there
   still has the address of the one that went: it is still being removed
   (seen for some ms after an unplug). The address is forgotten as soon as
   nothing is listed there (the USB stack can give it out again once it is
   free), or after FORGET_MS, in case the old device is still listed then
   for another reason. Opens nothing, prints nothing. */
static int adapter_present(U48UsbLinux *u)
{
    Usb2lptLinuxAdapter list[MAX_ADAPTERS];
    int n = usb2lpt_linux_list(list, MAX_ADAPTERS), i;
    for (i = 0; i < n; i++) {
        if (strcmp(list[i].instance, u->instance) != 0) continue;
        if (u->lost_address && list[i].address == u->lost_address) {
            if (now_ms() - u->lost_at < FORGET_MS) return 0;
            LOG(("u48: a device at %s still has the lost adapter's address after %d ms: "
                 "taking it as plugged in again\n", u->instance, FORGET_MS));
            u->lost_address = 0;
        }
        return 1;
    }
    u->lost_address = 0;
    return 0;
}

/* Closes the handle of an adapter that has gone. Its posted reads complete
   at once with an error, or are cancelled. */
static void disconnect(U48UsbLinux *u)
{
    if (!u->h) return;
    finish_reads_keeping(u);
    usb2lpt_linux_close(u->h);
    u->h = NULL;
    u->lost = 1;
    u->lost_address = u->address;
    u->lost_at = now_ms();
    u->next_search = now_ms();
    u->listed_since = 0;
    u->note[0] = 0;
}

/* After a failed or timed-out call: has the adapter gone? rc is a libusb
   error (0 if none), status a failed read's libusb transfer status (-1 if
   none). Otherwise asks the FX2 for one byte of its RAM over endpoint 0,
   which answers while the bulk pipes wait. */
static int adapter_gone(U48UsbLinux *u, int rc, int status)
{
    BYTE b;
    if (rc == LIBUSB_ERROR_NO_DEVICE || status == LIBUSB_TRANSFER_NO_DEVICE) return 1;
    return !usb2lpt_xram_read(u->h, 0x0006, &b, 1);
}

static void lost_adapter(U48UsbLinux *u, const char *how)
{
    LOG(("u48: the adapter has gone (%s)\n", how));
    disconnect(u);
}

/* After a failed bulk transfer with the adapter still there (a bumped
   cable): clears the pipe's halt with CLEAR_FEATURE(ENDPOINT_HALT), which
   also resets the data toggle on both sides (the stock firmware clears the
   endpoint's STALL and its toggle, nothing else). The posted reads must be
   finished first. Returns 0 if the adapter went (closed then). */
static int clear_halts(U48UsbLinux *u)
{
    static const struct { unsigned char ep; const char *name; } pipes[] = {
        { USB2LPT_EP_IN, "IN" }, { USB2LPT_EP_OUT, "OUT" } };
    int i, rc;
    for (i = 0; i < 2; i++) {
        int *failed = i == 0 ? &u->in_failed : &u->out_failed;
        if (!*failed) continue;
        *failed = 0;
        rc = libusb_clear_halt(u->h, pipes[i].ep);
        LOG(("u48: clearing the halt of the bulk %s pipe: %s\n", pipes[i].name, libusb_error_name(rc)));
        if (rc != 0 && adapter_gone(u, rc, -1)) {
            lost_adapter(u, "while clearing a halt");
            return 0;
        }
    }
    return 1;
}

/* While disconnected, at most every SEARCH_STEP_MS: is the adapter back at
   its place? A contact that is just being made can come and go, so it is
   opened only once it has been listed for SETTLE_MS without a gap; then
   its firmware is checked and the extension loaded if needed. Returns 1
   if connected. Quiet unless something is wrong with it. */
static int search(U48UsbLinux *u)
{
    char why[400];
    double now = now_ms();
    int r;
    if (now < u->next_search) return 0;
    u->next_search = now + SEARCH_STEP_MS;
    if (!adapter_present(u)) {
        if (u->listed_since != 0)
            LOG(("u48: the adapter went again after %.0f ms; waiting for it\n", now - u->listed_since));
        u->listed_since = 0;
        return 0;
    }
    if (u->listed_since == 0) {
        LOG(("u48: the adapter is listed again at %s; opening it once it has stayed %d ms\n",
             u->instance, SETTLE_MS));
        u->listed_since = now;
    }
    if (now - u->listed_since < SETTLE_MS) return 0;
    r = connect_adapter(u, why, sizeof why);
    if (r != U48L_OK) u->next_search = now_ms() + RETRY_MS;
    if (r == U48L_OK) {
        if (u->keep_replies) LOG(("u48: the adapter is back at %s\n", u->instance));
        else LOG(("u48: the adapter is back at %s; the next transfer enters the mode again\n", u->instance));
        u->reconnected = 1;
        u->note[0] = 0;
        return 1;
    }
    if (strcmp(u->note, why) != 0) {
        snprintf(u->note, sizeof u->note, "%s", why);
        LOG(("u48: the adapter is back, but: %s\n", why));
    }
    return 0;
}

int u48_usb_linux_ready(U48UsbLinux *u)
{
    return u->h != NULL || search(u);
}

int u48_usb_linux_connected(U48UsbLinux *u)
{
    return u->h != NULL;
}

int u48_usb_linux_take_lost(U48UsbLinux *u)
{
    int lost = u->lost;
    u->lost = 0;
    return lost;
}

int u48_usb_linux_idle(U48UsbLinux *u)
{
    int i;
    if (u->h) {
        struct timeval tv = { 0, 0 };
        libusb_handle_events_timeout_completed(usb2lpt_linux_context(), &tv, NULL);
        /* A posted read fails as soon as the adapter goes; a reply that
           came in while idle stays there for the next receive. */
        for (i = 0; i < READS; i++) {
            Read *r = &u->reads[i];
            if (!r->posted || r->busy || r->t->status == LIBUSB_TRANSFER_COMPLETED) continue;
            if (adapter_gone(u, 0, (int)r->t->status)) {
                lost_adapter(u, "noticed while idle");
                return -1;
            }
            /* A read failed but the adapter is there (a bumped cable): clear
               the halt now, before the FX2's IN buffers fill. */
            LOG(("u48: IN-only read failed while idle (libusb transfer status %d)\n", (int)r->t->status));
            u->in_failed = 1;
            finish_reads(u);
            if (!clear_halts(u)) return u->h ? 0 : -1;
            post_all(u);
            break;
        }
        return 0;
    }
    return search(u) ? 1 : 0;
}

/* ---- The transport ------------------------------------------------------------------- */
static int usb_send(void *ctx, const u8 *packet, int len)
{
    U48UsbLinux *u = ctx;
    int sent = 0, rc;
    if (!u48_usb_linux_ready(u)) return 0;
    rc = libusb_bulk_transfer(u->h, USB2LPT_EP_OUT, (unsigned char *)packet, len, &sent, WRITE_TIMEOUT_MS);
    if (rc != 0 || sent != len) {
        LOG(("u48: OUT-only write failed: %s\n", libusb_error_name(rc)));
#ifdef U48_TRACE_RESUME
        /* Test only: as if the adapter had still answered the check (the
           race in usb_resume's comment), so its halt is cleared. */
        if (getenv("U48_TEST_HALT_RACE") && rc != LIBUSB_ERROR_TIMEOUT) {
            LOG(("u48: test: taking the failed write for a halted pipe\n"));
            u->out_failed = 1;
            return 0;
        }
#endif
        if (adapter_gone(u, rc, -1)) lost_adapter(u, libusb_error_name(rc));
        else if (rc != 0 && rc != LIBUSB_ERROR_TIMEOUT) u->out_failed = 1;   /* may be halted */
        return 0;
    }
    return 1;
}

static int usb_receive(void *ctx, u8 *reply, int *len, u32 timeout_ms)
{
    U48UsbLinux *u = ctx;
    int r, status;
    if (!u48_usb_linux_ready(u)) return -1;
    r = receive_one(u, reply, len, timeout_ms, &status);
    if (r != 1 && adapter_gone(u, 0, status)) {
        lost_adapter(u, r == 0 ? "no reply" : "a read failed");
        return -1;
    }
    return r;
}

static int usb_reset(void *ctx)
{
    U48UsbLinux *u = ctx;
    int ok;
    if (!u48_usb_linux_ready(u)) return 0;
    ok = finish_reads(u);
    if (!clear_halts(u)) return 0;
    post_all(u);
    drain_replies(u);
    return ok;
}

/* After a failed send or receive (shim/u48_session.c): can the transfer
   carry on? If the adapter went, waits up to resume_wait_ms for it to come
   back at its place; it can if our extension is still loaded there (no
   power loss: the FX2 kept running). If it is still there, a bulk pipe
   failed (a bumped cable): the halts are cleared, the replies already in
   kept. An adapter that is just leaving the bus (DISCON) can still answer
   the check after the failed transfer and then go while its halt is
   cleared (seen under usbipd): it is then waited for like any other. */
static int usb_resume(void *ctx)
{
    U48UsbLinux *u = ctx;
    double deadline;
    if (u->h) {
        if (!u->in_failed && !u->out_failed) return 0;
        finish_reads_keeping(u);
        if (clear_halts(u)) {
            post_all(u);
            LOG(("u48: the bulk pipes work again\n"));
            return 1;
        }
        /* clear_halts closed it: gone after all, so wait for it below */
    }
    deadline = now_ms() + (double)u->resume_wait_ms;
    u->keep_replies = 1;
    while (!search(u) && now_ms() < deadline) sleep_ms(20);
    u->keep_replies = 0;
    if (!u->h || !u->fx2_kept) {
        if (u->h) drain_replies(u);     /* a fresh FX2: the mode is entered again */
        return 0;
    }
    u->reconnected = 0;             /* nothing to enter again */
    return 1;
}

static int usb_request_waiting(void *ctx)
{
    U48UsbLinux *u = ctx;
    BYTE cs;
    if (!u->h || !usb2lpt_xram_read(u->h, 0xE6A3, &cs, 1)) return -1;    /* EP2CS */
    return !(cs & 0x04);                                                    /* EMPTY */
}

/* The transfer carried on to its end: the loss cost nothing, so it is not
   reported as adapter_lost. */
static void usb_resumed(void *ctx)
{
    U48UsbLinux *u = ctx;
    u->lost = 0;
}

void u48_usb_linux_set_resume_wait(U48UsbLinux *u, unsigned ms)
{
    u->resume_wait_ms = ms;
}

/* Before a transfer or a mode entry: 1 if connected again since the last
   call (the session enters the mode again), 0, -1 if the adapter is
   missing. */
static int usb_prepare(void *ctx)
{
    U48UsbLinux *u = ctx;
    if (!u48_usb_linux_ready(u)) return -1;
    if (!u->reconnected) return 0;
    u->reconnected = 0;
    return 1;
}

/* After EXTENSION_CORRUPT: unhook the damaged extension without asking it
   to leave the mode, and load it again (as shim/u48_usb.c). */
static int usb_reload(void *ctx)
{
    U48UsbLinux *u = ctx;
    char why[300];
    if (!u48_usb_linux_ready(u)) return 0;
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
    int i, dummy;

    if (!reason) reason = &dummy;
    *reason = U48L_FAILED;
    u = calloc(1, sizeof *u);
    if (!u) {
        snprintf(why, (size_t)why_size, "out of memory");
        return NULL;
    }
    if (env && *env) hex_path = env;
    u->hex_path = hex_path;
    u->force_firmware = force_firmware;
    snprintf(u->instance, sizeof u->instance, "%s", instance ? instance : "");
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
    u->transport.ctx = u;
    u->transport.depth = DEPTH;
    u->transport.send = usb_send;
    u->transport.receive = usb_receive;
    u->transport.reset = usb_reset;
    u->transport.reload = usb_reload;
    u->transport.prepare = usb_prepare;
    u->transport.resume = usb_resume;
    u->transport.request_waiting = usb_request_waiting;
    u->transport.resumed = usb_resumed;
    u->resume_wait_ms = RESUME_WAIT_MS;
    *reason = connect_adapter(u, why, why_size);
    if (*reason != U48L_OK) goto fail;
    return u;

fail:
    u48_usb_linux_close(u);
    return NULL;
}

const char *u48_usb_linux_instance(U48UsbLinux *u)
{
    return u->instance;
}

unsigned u48_usb_linux_extension_version(U48UsbLinux *u)
{
    return u->extension.version;
}

int u48_usb_linux_high_speed(U48UsbLinux *u)
{
    return u->high_speed;
}

U48Transport *u48_usb_linux_transport(U48UsbLinux *u)
{
    return &u->transport;
}

void u48_usb_linux_close(U48UsbLinux *u)
{
    int i;
    if (!u) return;
    if (u->h) {
        finish_reads(u);
        usb2lpt_linux_close(u->h);
    }
    for (i = 0; i < READS; i++)
        if (u->reads[i].t) libusb_free_transfer(u->reads[i].t);
    free(u);
}
