/*
 * u48_usb.c - the real transport: USB packets through USB2LPT.SYS
 * (shim spec, section 2).
 *
 * Requests go out as OUT-only IOCTL_VLPT_OutIn calls. Replies come in
 * through a pool of IN-only reads of exactly one maximum packet, posted in
 * advance; they complete in the order the FX2 sends its replies. A read
 * whose reply never comes is finished with IOCTL_VLPT_AbortPipe on the IN
 * pipe (pipe 1, with a 4-byte output buffer: two driver bugs).
 */
#include "u48_usb.h"
#include "usb2lpt_dev.h"

#include <string.h>

#define READS 4
#define WRITE_TIMEOUT_MS 120000     /* the FX2 takes a packet once it has room */
#define ABORT_WAIT_MS 2000

typedef struct {
    OVERLAPPED ov;
    BYTE buf[USB2LPT_MAX_PACKET];
    int posted;
} Read;

struct U48Usb {
    HANDLE h;
    Read reads[READS];
    int next;                       /* the read the next reply lands in */
    OVERLAPPED write_ov;
    U48Transport transport;
};

static int post_read(U48Usb *u, Read *r)
{
    DWORD dummy = 0;
    ResetEvent(r->ov.hEvent);
    r->ov.Internal = r->ov.InternalHigh = 0;
    if (!DeviceIoControl(u->h, IOCTL_VLPT_OutIn, NULL, 0, r->buf, USB2LPT_MAX_PACKET, &dummy, &r->ov)
        && GetLastError() != ERROR_IO_PENDING) {
        r->posted = 0;
        return 0;
    }
    r->posted = 1;
    return 1;
}

static void abort_pipe(U48Usb *u, DWORD pipe)
{
    /* Only ever pipe 0 or 1: the driver does not check the index. */
    DWORD unused = 0, dummy = 0;
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ov.hEvent) return;
    if (DeviceIoControl(u->h, IOCTL_VLPT_AbortPipe, &pipe, sizeof pipe, &unused, sizeof unused, &dummy, &ov)
        || GetLastError() == ERROR_IO_PENDING)
        GetOverlappedResult(u->h, &ov, &dummy, TRUE);
    CloseHandle(ov.hEvent);
}

/* Finishes every posted read. Returns 0 if one would not finish. */
static int finish_reads(U48Usb *u)
{
    int i, ok = 1;
    abort_pipe(u, 1);
    for (i = 0; i < READS; i++) {
        if (!u->reads[i].posted) continue;
        if (WaitForSingleObject(u->reads[i].ov.hEvent, ABORT_WAIT_MS) != WAIT_OBJECT_0) ok = 0;
        u->reads[i].posted = 0;
    }
    return ok;
}

static int usb_send(void *ctx, const u8 *packet, int len)
{
    U48Usb *u = ctx;
    DWORD n = 0;
    ResetEvent(u->write_ov.hEvent);
    u->write_ov.Internal = u->write_ov.InternalHigh = 0;
    if (!DeviceIoControl(u->h, IOCTL_VLPT_OutIn, (void *)packet, (DWORD)len, NULL, 0, &n, &u->write_ov)) {
        if (GetLastError() != ERROR_IO_PENDING) return 0;
        if (WaitForSingleObject(u->write_ov.hEvent, WRITE_TIMEOUT_MS) != WAIT_OBJECT_0) {
            abort_pipe(u, 0);
            WaitForSingleObject(u->write_ov.hEvent, ABORT_WAIT_MS);
            return 0;
        }
        if (!GetOverlappedResult(u->h, &u->write_ov, &n, FALSE)) return 0;
    }
    return 1;
}

static int usb_receive(void *ctx, u8 *reply, int *len, u32 timeout_ms)
{
    U48Usb *u = ctx;
    Read *r = &u->reads[u->next];
    DWORD n = 0;
    if (!r->posted && !post_read(u, r)) return -1;
    if (WaitForSingleObject(r->ov.hEvent, timeout_ms) != WAIT_OBJECT_0) return 0;
    r->posted = 0;
    if (!GetOverlappedResult(u->h, &r->ov, &n, FALSE)) {
        post_read(u, r);
        return -1;
    }
    memcpy(reply, r->buf, n);
    *len = (int)n;
    post_read(u, r);
    u->next = (u->next + 1) % READS;
    return 1;
}

/* Throws away replies still on their way: from before a reset, or left in
   the FX2 by a process that ended with packets in flight. */
static void drain_replies(U48Usb *u)
{
    int i;
    for (i = 0; i < 4 * READS; i++) {
        u8 b[USB2LPT_MAX_PACKET];
        int n;
        if (usb_receive(u, b, &n, 100) != 1) break;
    }
}

static int usb_reset(void *ctx)
{
    U48Usb *u = ctx;
    int i, ok = finish_reads(u);
    u->next = 0;
    for (i = 0; i < READS; i++) post_read(u, &u->reads[i]);
    drain_replies(u);
    return ok;
}

/* Reads the extension's version block and checks that the hook at 002Fh is
   patched (shim spec section 2, "Extension version"). */
static unsigned extension_version(HANDLE h)
{
    BYTE v[3], hook[2];
    if (!usb2lpt_xram_read(h, 0x0008, v, sizeof v) || !usb2lpt_xram_read(h, 0x002F, hook, sizeof hook))
        return 0;
    if ((BYTE)(v[0] ^ 0xA5) != v[2] || (hook[0] == 0xD3 && hook[1] == 0x22)) return 0;
    return v[0] | (v[1] << 8);
}

U48Usb *u48_usb_open(char *why, int why_size)
{
    Usb2lptAdapter adapters[8];
    U48Usb *u;
    int found, chosen, i;
    unsigned version;
    BYTE usbcs = 0;

    usb2lpt_accept_hwids_from_environment();
    found = usb2lpt_find_adapters(adapters, 8);
    chosen = usb2lpt_choose_adapter(adapters, found, -1);
    if (chosen < 0) {
        _snprintf(why, (size_t)why_size, "No supported USB2LPT 1.7 (FX2) adapter was found.");
        return NULL;
    }
    u = calloc(1, sizeof *u);
    if (!u) return NULL;
    u->h = usb2lpt_open(&adapters[chosen]);
    if (u->h == INVALID_HANDLE_VALUE) {
        _snprintf(why, (size_t)why_size, "The USB2LPT adapter could not be opened (Win32 error %lu).",
                  (unsigned long)GetLastError());
        free(u);
        return NULL;
    }
    if (!usb2lpt_check_firmware(u->h)) {
        _snprintf(why, (size_t)why_size, "The USB2LPT adapter does not run the firmware USB2LT48 needs "
                  "(USB2LPT2 of 2011-09-22).");
        CloseHandle(u->h);
        free(u);
        return NULL;
    }
    version = extension_version(u->h);
    if (version < 0x0006) {
        _snprintf(why, (size_t)why_size, "The USB2LT48 firmware extension (version 0.6 or later) is not "
                  "loaded into the adapter. Run usb2lt48_load.exe first%s.",
                  version ? " (an older version is loaded)" : "");
        CloseHandle(u->h);
        free(u);
        return NULL;
    }

    u->write_ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    for (i = 0; i < READS; i++) {
        u->reads[i].ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        post_read(u, &u->reads[i]);
    }
    /* USBCS bit 7: high speed (512-byte packets), else full speed (64) */
    usb2lpt_xram_read(u->h, 0xE680, &usbcs, 1);
    u->transport.ctx = u;
    u->transport.max_packet = (usbcs & 0x80) ? 512 : 64;
    u->transport.depth = 3;
    u->transport.send = usb_send;
    u->transport.receive = usb_receive;
    u->transport.reset = usb_reset;
    drain_replies(u);
    return u;
}

U48Transport *u48_usb_transport(U48Usb *u)
{
    return &u->transport;
}

void u48_usb_close(U48Usb *u)
{
    int i;
    if (!u) return;
    finish_reads(u);
    for (i = 0; i < READS; i++) CloseHandle(u->reads[i].ov.hEvent);
    CloseHandle(u->write_ov.hEvent);
    CloseHandle(u->h);
    free(u);
}
