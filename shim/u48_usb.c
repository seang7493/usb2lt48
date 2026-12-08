/*
 * u48_usb.c - the real transport: USB packets through USB2LPT.SYS
 * (shim spec, section 2).
 *
 * Requests go out as OUT-only IOCTL_VLPT_OutIn calls. Replies come in
 * through a pool of IN-only reads of exactly one maximum packet, posted in
 * advance; they complete in the order the FX2 sends its replies. A read
 * whose reply never comes is finished with IOCTL_VLPT_AbortPipe on the IN
 * pipe (pipe 1, with a 4-byte output buffer: two driver bugs).
 *
 * The extension: the shim carries its own copy (build\usb2lt48.hex, built
 * into the DLL by tools\embed_hex.py), or loads the HEX file named by the
 * environment variable USB2LT48_EXTENSION. On connecting it is loaded
 * unless the same one (version block and stored CRC) is already hooked in;
 * whether it is intact is checked by CHECK_EXTENSION when the session
 * enters the mode, and a damaged one is loaded again (reload).
 *
 * Disconnects: when the adapter disappears, USB2LT48.SYS fails every call
 * on the old handle at once (ERROR_DEVICE_REMOVED; it never works again).
 * After a failed call the adapter is probed with an XRAM read; if it is
 * gone, the handle is closed and the adapter looked for: first quietly for
 * a short while (a bumped cable is usually back within a second), then
 * through ask() (Retry / Ignore). A disconnect recovered without the user
 * clicking past a box (quietly, or by a Retry the box pressed by itself
 * when the adapter came back) is still reported through tell() (OK): the
 * user should know that the link broke and that data may have been lost.
 * Not if the transfer carried on: with our extension still loaded the FX2
 * kept running, and the session picks up where it was (usb_resume,
 * u48_session.c), so nothing was lost. After Ignore, every call fails at once,
 * and the adapter is looked for again quietly at most once a second, so it
 * is picked up when it is plugged back in. The transfer that hit the fault
 * always fails: how much of it reached the LT48 is not known.
 *
 * While no transfer runs, the driver interface's watcher thread calls
 * u48_usb_idle: an adapter that goes then is closed quietly, and connected
 * again as soon as it is back; nothing was in flight, so nothing is shown.
 * A transfer that finds it still gone looks for it and asks as above, but
 * without saying that anything failed, and runs if it comes back. After a
 * reconnection, prepare tells the session to enter the mode again.
 *
 * Halted pipes: after a failed bulk transfer (a STALL, or a transfer
 * corrupted by a bumped cable) Windows halts its end of the pipe until the
 * driver resets it, which USB2LPT.SYS never does: every read and write on
 * it would hang. With the adapter still there, a failed transfer, or a
 * timeout with a reply waiting in the FX2, is taken for a halted pipe: if
 * our extension (0.28 or later) is hooked in, the shim sets DISCON and the
 * extension connects the adapter again 100 ms later (shim spec 4.4.1,
 * "Reconnecting"). Windows builds the device again with new pipes, and it
 * goes on as after a bumped cable.
 */
#include "u48_usb.h"
#include "usb2lpt_dev.h"
#include "u48_ext.h"
#include "u48_capture.h"
#include "u48_bundled.h"            /* generated: build\shim\u48_bundled.h */

#include <string.h>

#define READS 4
#define KEPT (2 * READS)
#define WRITE_TIMEOUT_MS 120000     /* the FX2 takes a packet once it has room */
#define ABORT_WAIT_MS 2000
#define CANCEL_WAIT_MS 500
#define QUIET_SEARCH_MS 2000        /* look for a bumped adapter before asking */
#define SEARCH_STEP_MS 250
#define IGNORED_RETRY_MS 1000       /* after Ignore: look again at most this often */
#define MAX_ADAPTERS 8
#define LATE_REPLY_MS 200           /* a reply waiting in the FX2 after a timeout */
#define GONE_WAIT_MS 3000           /* after setting DISCON: the adapter leaves the bus */

/* FX2 registers, read and written through IOCTL_VLPT_Xram* */
#define FX2_USBCS 0xE680
#define USBCS_DISCON 0x08           /* the D+ pull-up off: disconnected */
#define USBCS_KEEP 0x06             /* NOSYNSOF and RENUM, written back as they are */
#define FX2_EP6CS 0xE6A5            /* the reply endpoint */
#define EP6CS_EMPTY 0x04
#define FX2_EP2CS 0xE6A3            /* the request endpoint */
#define EP2CS_EMPTY 0x04
#define EXT_RECONNECTS 0x001C       /* the extension version that clears DISCON (0.28) */

#define LOG(args) do { if (u48_log) u48_log args; } while (0)

typedef struct {
    OVERLAPPED ov;
    BYTE buf[USB2LPT_MAX_PACKET];
    int posted;
} Read;

struct U48Usb {
    HANDLE h;                       /* INVALID_HANDLE_VALUE while disconnected */
    Read reads[READS];
    int next;                       /* the read the next reply lands in */
    OVERLAPPED write_ov;
    U48Transport transport;
    U48AskRetry ask;
    U48Tell tell;
    U48Confirm confirm;
    int ignored;                    /* the user chose Ignore: no more questions */
    DWORD last_search;              /* GetTickCount of the last quiet search */
    int reconnected;                /* connected again since prepare last asked */
    char idle_note[300];            /* the last reason logged while idle */
    /* Carrying on after a dropout (u48_session.c) */
    BYTE kept[KEPT][USB2LPT_MAX_PACKET];    /* replies received before the dropout, not yet taken */
    int kept_len[KEPT], kept_first, kept_n;
    int keep_replies;               /* connecting during a transfer: no draining */
    int fx2_kept;                   /* the last connect found our extension still loaded */
    int resumable;                  /* connected again after a loss with the FX2 still running */
    int tell_pending;               /* came back without a click: tell, unless nothing was lost */
};

/* The extension the shim manages (read once) */
static U48Extension extension;
static int extension_ready;

/* ---- The extension ------------------------------------------------------------ */
static int get_extension(char *why, int why_size)
{
    char path[MAX_PATH];
    if (extension_ready) return 1;
    if (GetEnvironmentVariableA("USB2LT48_EXTENSION", path, sizeof path) && path[0]) {
        if (!u48_ext_read_file(&extension, path, why, why_size)) return 0;
        LOG(("u48: extension %u.%u from %s (USB2LT48_EXTENSION)\n",
             extension.version >> 8, extension.version & 0xFF, path));
    } else {
        if (!u48_ext_parse(&extension, U48_BUNDLED_HEX, U48_BUNDLED_NAME, why, why_size)) return 0;
        LOG(("u48: extension %u.%u, %s\n", extension.version >> 8, extension.version & 0xFF, U48_BUNDLED_NAME));
    }
    if (extension.version < 0x001B) {   /* 0.27: numbers from 0 after an error */
        _snprintf(why, (size_t)why_size, "The USB2LT48 firmware extension must be version 0.27 or later "
                  "(this one is %u.%u).", extension.version >> 8, extension.version & 0xFF);
        return 0;
    }
    extension_ready = 1;
    return 1;
}

/* ---- Reads and writes ------------------------------------------------------------ */
static int post_read(U48Usb *u, Read *r)
{
    DWORD dummy = 0;
    ResetEvent(r->ov.hEvent);
    r->ov.Internal = r->ov.InternalHigh = 0;
    if (!DeviceIoControl(u->h, IOCTL_VLPT_OutIn, NULL, 0, r->buf, (DWORD)u->transport.max_packet,
                         &dummy, &r->ov)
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

/* Waits for the next reply on a connected adapter: 1, 0 on a timeout, -1. */
static int receive_one(U48Usb *u, u8 *reply, int *len, u32 timeout_ms)
{
    Read *r = &u->reads[u->next];
    DWORD n = 0;
    if (u->kept_n) {                /* received before a dropout */
        *len = u->kept_len[u->kept_first];
        memcpy(reply, u->kept[u->kept_first], (size_t)*len);
        u48_capture_usb(1, reply, (DWORD)*len, 0);
        u->kept_first = (u->kept_first + 1) % KEPT;
        u->kept_n--;
        return 1;
    }
    if (!r->posted && !post_read(u, r)) return -1;
    if (WaitForSingleObject(r->ov.hEvent, timeout_ms) != WAIT_OBJECT_0) return 0;
    r->posted = 0;
    if (!GetOverlappedResult(u->h, &r->ov, &n, FALSE)) {
        DWORD err = GetLastError();
        post_read(u, r);
        SetLastError(err);
        return -1;
    }
    memcpy(reply, r->buf, n);
    *len = (int)n;
    u48_capture_usb(1, r->buf, n, 0);
    post_read(u, r);
    u->next = (u->next + 1) % READS;
    return 1;
}

/* Throws away replies still on their way: from before a reset or a
   reconnection, or left in the FX2 by a process that ended with packets in
   flight. */
static void drain_replies(U48Usb *u)
{
    int i;
    u->kept_n = 0;
    for (i = 0; i < 4 * READS; i++) {
        u8 b[USB2LPT_MAX_PACKET];
        int n;
        if (receive_one(u, b, &n, 100) != 1) break;
    }
}

/* ---- Connecting and disconnecting ------------------------------------------------- */
/* Which adapter. The process claims one (usb2lpt_claim: no other program
   can use it) and stays with it until it ends. The choice is remembered
   per Windows user and program file, as the device instance ID: Windows
   ties it to the adapter's serial number, or without one to the USB port.
   All of this outlives a U48Usb: the application closes and opens the
   plug-in several times. */
#define SAVED_KEY L"Software\\USB2LT48\\Adapters"   /* HKCU; value name = program path */
#define MAX_OTHERS 32

typedef WCHAR Instance[MAX_DEVICE_ID_LEN];

static Instance bound;              /* the process's adapter, "" = none yet */
static int settled;                 /* a Driver Board was found on it: never try others */
static int save_choice;             /* save it once a Driver Board is found */
static Instance others[MAX_OTHERS]; /* plugged in beside it: never taken in its place */
static int other_count;
static Instance rejected[MAX_ADAPTERS];     /* no Driver Board, in this KP_OPEN */
static int rejected_count;

static int in_list(Instance *list, int count, const WCHAR *instance)
{
    int i;
    for (i = 0; i < count; i++)
        if (usb2lpt_same_adapter(list[i], instance)) return 1;
    return 0;
}

/* The supported adapters plugged in now; returns how many. */
static int list_adapters(Usb2lptAdapter *list)
{
    int n = usb2lpt_find_adapters(list, MAX_ADAPTERS), i, kept = 0;
    if (n > MAX_ADAPTERS) n = MAX_ADAPTERS;
    for (i = 0; i < n; i++)
        if (list[i].supported) list[kept++] = list[i];
    return kept;
}

/* Notes the adapters plugged in beside the process's own. */
static void note_others(void)
{
    Usb2lptAdapter list[MAX_ADAPTERS];
    int n = list_adapters(list), i;
    for (i = 0; i < n; i++)
        if (!usb2lpt_same_adapter(list[i].instance, bound) && other_count < MAX_OTHERS
            && !in_list(others, other_count, list[i].instance))
            wcscpy(others[other_count++], list[i].instance);
}

static void read_saved(WCHAR *instance)
{
    WCHAR program[MAX_PATH];
    DWORD type = 0, size = (MAX_DEVICE_ID_LEN - 1) * sizeof(WCHAR), n;
    HKEY key;
    memset(instance, 0, sizeof(Instance));
    n = GetModuleFileNameW(NULL, program, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SAVED_KEY, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return;
    if (RegQueryValueExW(key, program, NULL, &type, (BYTE *)instance, &size) != ERROR_SUCCESS || type != REG_SZ)
        instance[0] = 0;
    RegCloseKey(key);
}

static void write_saved(const WCHAR *instance)
{
    WCHAR program[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, program, MAX_PATH);
    HKEY key;
    if (n == 0 || n >= MAX_PATH) return;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, SAVED_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, program, 0, REG_SZ, (const BYTE *)instance, (DWORD)((wcslen(instance) + 1) * sizeof(WCHAR)));
    RegCloseKey(key);
    LOG(("u48: adapter remembered for this program: %ls\n", instance));
}

#define CONNECT_IN_USE (-2)         /* select_adapter / connect: held by another program */

static const char IN_USE_TEXT[] =
    "The USB2LPT adapter is in use by another program. Close that program and try again.";

/* The process has an adapter: that one, or one that was not there before
   (the same adapter, moved to another USB port). */
static int select_bound(Usb2lptAdapter *list, int n, Usb2lptAdapter *found, char *why, int why_size)
{
    int i;
    for (i = 0; i < n; i++)
        if (usb2lpt_same_adapter(list[i].instance, bound)) {
            if (!usb2lpt_claim(&list[i])) {
                _snprintf(why, (size_t)why_size, "%s", IN_USE_TEXT);
                return CONNECT_IN_USE;
            }
            *found = list[i];
            return 1;
        }
    for (i = 0; i < n; i++)
        if (!in_list(others, other_count, list[i].instance) && usb2lpt_claim(&list[i])) {
            *found = list[i];
            return 1;
        }
    _snprintf(why, (size_t)why_size, n ?
              "The USB2LPT adapter this program uses is not plugged in. Another one is, but it may belong "
              "to another LabTool-48. To use that one, close this program and start it again." :
              "No supported USB2LPT 1.7 (FX2) adapter is plugged in.");
    return -1;
}

/* The process's first adapter: the remembered one if it is free. If it is
   in use, any free one. If it is missing (or has no Driver Board): the only
   one left, or ask. */
static int select_first(U48Usb *u, Usb2lptAdapter *list, int n, Usb2lptAdapter *found, char *why, int why_size)
{
    Instance saved;
    int i, pick, usable, free_count, first_free, saved_at, tries;

    read_saved(saved);
    for (tries = 0; tries < MAX_ADAPTERS; tries++) {    /* again if another program is quicker */
        usable = free_count = 0;
        first_free = saved_at = -1;
        for (i = 0; i < n; i++) {
            if (in_list(rejected, rejected_count, list[i].instance)) continue;
            usable++;
            if (saved[0] && usb2lpt_same_adapter(list[i].instance, saved)) saved_at = i;
            if (usb2lpt_in_use(&list[i])) continue;
            free_count++;
            if (first_free < 0) first_free = i;
        }
        if (!free_count) {
            _snprintf(why, (size_t)why_size, "%s", usable <= 1 ? IN_USE_TEXT :
                      "All USB2LPT adapters are in use by other programs. Close one of them and try again.");
            return CONNECT_IN_USE;
        }
        pick = first_free;
        save_choice = !saved[0];
        if (saved_at >= 0) {
            if (!usb2lpt_in_use(&list[saved_at])) pick = saved_at;
        } else if (saved[0] && free_count == 1) {
            save_choice = usable == 1;
        } else if (saved[0] && u->confirm) {
            for (pick = -1, i = 0; i < n && pick < 0; i++) {
                char text[900];
                if (in_list(rejected, rejected_count, list[i].instance) || usb2lpt_in_use(&list[i])) continue;
                _snprintf(text, sizeof text, "The USB2LPT adapter this program used last time is not available, "
                          "and several others are plugged in.\n\nUse this one from now on?\n\n%ls\n%ls\n\n"
                          "No: the next one.", list[i].name, list[i].instance);
                text[sizeof text - 1] = 0;
                if (u->confirm(text)) pick = i;
            }
            if (pick < 0) {
                why[0] = 0;         /* the user wants none of them */
                return 0;
            }
            save_choice = 1;
        }
        if (usb2lpt_claim(&list[pick])) {
            *found = list[pick];
            return 1;
        }
    }
    _snprintf(why, (size_t)why_size, "%s", IN_USE_TEXT);
    return CONNECT_IN_USE;
}

/* Finds and claims the adapter to connect to. Returns 1, -1 if it is not
   plugged in, CONNECT_IN_USE if it is held by another program, 0 if it
   cannot be used (reason in why). */
static int select_adapter(U48Usb *u, Usb2lptAdapter *found, char *why, int why_size)
{
    Usb2lptAdapter list[MAX_ADAPTERS];
    int n = list_adapters(list);
    if (bound[0]) return select_bound(list, n, found, why, why_size);
    if (n == 0) {
        _snprintf(why, (size_t)why_size, "No supported USB2LPT 1.7 (FX2) adapter is plugged in.");
        return -1;
    }
    return select_first(u, list, n, found, why, why_size);
}

/* Also called by the Retry / Ignore box's thread, while this one waits. */
int u48_usb_adapter_present(void)
{
    Usb2lptAdapter list[MAX_ADAPTERS];
    int n = list_adapters(list), i;
    if (!bound[0]) return n > 0;
    for (i = 0; i < n; i++)
        if (usb2lpt_same_adapter(list[i].instance, bound)
            || (!in_list(others, other_count, list[i].instance) && !usb2lpt_in_use(&list[i])))
            return 1;
    return 0;
}

/* Connected: this is the process's adapter from now on. */
static void bind_adapter(const Usb2lptAdapter *a)
{
    if (bound[0] && !usb2lpt_same_adapter(bound, a->instance)) {
        Instance saved;
        LOG(("u48: the adapter has moved: was %ls\n", bound));
        read_saved(saved);
        if (usb2lpt_same_adapter(saved, bound)) write_saved(a->instance);
        usb2lpt_release(bound);
    }
    wcscpy(bound, a->instance);
    note_others();
    LOG(("u48: using adapter %ls\n", bound));
}

/* The stock firmware in RAM against the boot EEPROM. The EEPROM image is
   read on every connect (read_eeprom = 1; another adapter may have been
   plugged in) and kept for the check after EXTENSION_CORRUPT. Returns 0
   (reason in why) only for a known build whose RAM differs: that firmware
   is damaged and only unplugging restores it. A check that cannot be made,
   or differences in a forced unknown build, are only logged. */
static U48StockImage stock;
static int stock_ready, stock_known;

static int check_stock(HANDLE h, int known_build, int read_eeprom, char *why, int why_size)
{
    char text[300];
    unsigned differences = 0;
    DWORD t0 = GetTickCount();
    int r;
    if (read_eeprom) {
        stock_known = known_build;
        stock_ready = u48_stock_read_eeprom(h, &stock, text, sizeof text);
        if (!stock_ready) {
            LOG(("u48: stock firmware not checked: %s\n", text));
            return 1;
        }
    }
    if (!stock_ready) return 1;
    r = u48_stock_compare(h, &stock, stock_known, &differences, text, sizeof text);
    if (r == 1) {
        LOG(("u48: stock firmware matches the EEPROM (%u bytes, %lu ms)\n", stock.bytes,
             (unsigned long)(GetTickCount() - t0)));
        return 1;
    }
    LOG(("u48: %s\n", text));
    if (r == -1 || !stock_known) return 1;
    _snprintf(why, (size_t)why_size, "The USB2LPT adapter's firmware is damaged: %s. "
              "Unplug the adapter and plug it in again (this reloads its firmware).", text);
    return 0;
}

/* Opens the claimed adapter, loads the extension if it is not there, posts
   the reads. Returns 1, or 0 with the reason in why. */
static int connect_to(U48Usb *u, const Usb2lptAdapter *adapter, char *why, int why_size)
{
    HANDLE h;
    int i, known_build;

    h = usb2lpt_open(adapter);
    if (h == INVALID_HANDLE_VALUE) {
        _snprintf(why, (size_t)why_size, "The USB2LPT adapter could not be opened (Win32 error %lu).",
                  (unsigned long)GetLastError());
        return 0;
    }
    known_build = usb2lpt_check_firmware(h);
    switch (known_build) {
    case 0:
        _snprintf(why, (size_t)why_size, "The USB2LPT adapter does not run the firmware USB2LT48 needs "
                  "(USB2LPT2 of 2011-09-22). To try anyway, at your own risk, set "
                  "USB2LT48_FORCE_FIRMWARE=1 (usb2lt48_run --force-firmware).");
        CloseHandle(h);
        return 0;
    case 2:
        LOG(("u48: unknown stock firmware, forced by USB2LT48_FORCE_FIRMWARE\n"));
        known_build = 0;
        break;
    }
    if (!check_stock(h, known_build, 1, why, why_size)) {
        CloseHandle(h);
        return 0;
    }
    u->fx2_kept = 0;
    if (u48_ext_matches(h, &extension)) {
        LOG(("u48: the extension is already loaded\n"));
        u->fx2_kept = 1;            /* no power loss: the FX2 has kept running */
    } else {
        char load_why[300];
        if (!u48_ext_load(h, &extension, load_why, sizeof load_why)) {
            _snprintf(why, (size_t)why_size, "The USB2LT48 firmware extension could not be loaded "
                      "into the adapter: %s", load_why);
            CloseHandle(h);
            return 0;
        }
        LOG(("u48: extension %u.%u loaded\n", extension.version >> 8, extension.version & 0xFF));
    }

    /* The reads must be exactly one packet long, so this comes first. */
    u->transport.max_packet = usb2lpt_packet_size(h);
    if (!u->transport.max_packet) {
        _snprintf(why, (size_t)why_size, "The USB speed of the USB2LPT adapter could not be read "
                  "(Win32 error %lu).", (unsigned long)GetLastError());
        CloseHandle(h);
        return 0;
    }
    u->h = h;
    u->next = 0;
    for (i = 0; i < READS; i++) post_read(u, &u->reads[i]);
    if (!u->keep_replies) drain_replies(u);     /* during a transfer they may be its own */
    u->ignored = 0;
    u->reconnected = 1;
    return 1;
}

/* Finds the adapter and connects to it. Returns 1, -1 if it is not plugged
   in, 0 on another failure (reason in why). */
static int connect(U48Usb *u, char *why, int why_size)
{
    static Usb2lptAdapter adapter;
    int r = select_adapter(u, &adapter, why, why_size);
    if (r != 1) return r;
    if (!connect_to(u, &adapter, why, why_size)) {
        if (!usb2lpt_same_adapter(adapter.instance, bound)) usb2lpt_release(adapter.instance);
        return 0;
    }
    bind_adapter(&adapter);
    return 1;
}

/* Closes the handle of an adapter that has gone. Its posted reads have
   failed or are cancelled; closing a handle with reads still pending would
   hang until the adapter is unplugged, so they are waited for first. */
static void disconnect(U48Usb *u)
{
    int i;
    int keeping = 1;
    if (u->h == INVALID_HANDLE_VALUE) return;
    CancelIo(u->h);                 /* the reads were posted by this thread */
    for (i = 0; i < READS; i++)
        if (u->reads[i].posted) WaitForSingleObject(u->reads[i].ov.hEvent, CANCEL_WAIT_MS);
    /* Replies that came in before the loss, in order from the next read,
       are kept: the transfer may carry on (usb_resume). */
    for (i = 0; i < READS; i++) {
        Read *r = &u->reads[(u->next + i) % READS];
        DWORD n = 0;
        if (keeping && r->posted && u->kept_n < KEPT && GetOverlappedResult(u->h, &r->ov, &n, FALSE) && n) {
            int at = (u->kept_first + u->kept_n++) % KEPT;
            memcpy(u->kept[at], r->buf, n);
            u->kept_len[at] = (int)n;
        } else {
            keeping = 0;
        }
        r->posted = 0;
    }
    u->next = 0;
    CloseHandle(u->h);
    u->h = INVALID_HANDLE_VALUE;
    note_others();                  /* plugged in since connecting */
}

/* After a failed or timed-out call: has the adapter gone? err is the
   call's Win32 error (0 for a timeout). */
static int adapter_gone(U48Usb *u, DWORD err)
{
    BYTE b;
    if (err == ERROR_DEVICE_REMOVED || err == ERROR_DEVICE_NOT_CONNECTED) return 1;
    return !usb2lpt_xram_read(u->h, 0x0006, &b, 1);
}

/* The adapter has gone: close it, look for it quietly for a moment, then
   ask (Retry / Ignore) until it is back or the user chooses Ignore. */
static const char RECOVERED_TEXT[] =
    "The USB link to the USB2LPT adapter was interrupted (a bumped cable?) and has been recovered.\n\n"
    "The operation in progress failed, and data may have been corrupted. "
    "If a device was being programmed, verify it or program it again.";

/* With the adapter disconnected: looks for it quietly for a moment, then
   asks with text (Retry / Ignore) until it is back or the user chooses
   Ignore. Returns 2 if connected without the user clicking past a box
   (found quietly, or Retry pressed by itself when it came back), 1 if
   connected after a click on Retry, 0 after Ignore. */
static int find_again(U48Usb *u, const char *first_text)
{
    char why[400], text[600];
    DWORD start = GetTickCount();
    int r, answer, failed = 0;

    /* Just back on the bus, an adapter may be listed before it can be used,
       so a failed connect is tried again until the time is up. */
    do {
        Sleep(SEARCH_STEP_MS);
        if (u48_usb_adapter_present()) {
            r = connect(u, why, sizeof why);
            if (r == 1) {
                LOG(("u48: the adapter is back after %lu ms\n", (unsigned long)(GetTickCount() - start)));
                return 2;
            }
            if ((r == 0 || r == CONNECT_IN_USE) && !failed++)
                LOG(("u48: the adapter is listed again after %lu ms, but: %s\n",
                     (unsigned long)(GetTickCount() - start), why));
        }
    } while (GetTickCount() - start < QUIET_SEARCH_MS);
    if (failed > 1) LOG(("u48: %d connects failed while looking quietly\n", failed));

    _snprintf(text, sizeof text, "%s", first_text);
    for (;;) {
        answer = u->ask ? u->ask(text) : 0;
        if (!answer) {
            LOG(("u48: Ignore: carrying on without the adapter\n"));
            u->ignored = 1;
            u->last_search = GetTickCount();
            return 0;
        }
        r = connect(u, why, sizeof why);
        if (r == 1) {
            LOG(("u48: Retry (%s): the adapter is back\n", answer == 2 ? "pressed by itself" : "clicked"));
            return answer == 2 ? 2 : 1;
        }
        LOG(("u48: Retry: %s\n", why));
        _snprintf(text, sizeof text, "%s\n\nRetry: look again. Ignore: carry on without the adapter.", why);
    }
}

static void lost_adapter(U48Usb *u, DWORD err)
{
    int r;
    LOG(("u48: the adapter has gone (Win32 error %lu)\n", (unsigned long)err));
    disconnect(u);
    u->resumable = 0;
    if (u->ignored) return;
    /* The replies kept by disconnect, and any still in the FX2, may belong
       to the transfer, which may carry on (usb_resume): no draining. */
    u->keep_replies = 1;
    r = find_again(u, "The USB2LPT adapter was disconnected. The operation in progress "
                      "may have failed, and data may have been corrupted: if a device was being "
                      "programmed, verify it or program it again.\n\n"
                      "Reconnect it: the USB2LT48 shim finds it again by itself (Retry).\n"
                      "Ignore: carry on without it. Transfers fail until it is plugged in again.");
    u->keep_replies = 0;
    if (!r) return;
    u->resumable = u->fx2_kept;
    /* Only a user who clicked past the box is known to have read it: if the
       adapter came back quietly, or Retry was pressed by itself, the user
       may not know, so the transfer's failure is told with a box that waits
       for OK (usb_reset); not if the transfer carried on (usb_resumed). */
    if (r == 2) u->tell_pending = 1;
}

/* A pending "recovered" box: the transfer failed after all. */
static void tell_if_pending(U48Usb *u)
{
    if (!u->tell_pending) return;
    u->tell_pending = 0;
    if (u->tell) u->tell(RECOVERED_TEXT);
}

/* Before any call: 1 if the adapter is connected. If it went while nothing
   was running (closed by u48_usb_idle), nothing has been lost yet: look for
   it and ask as after a fault, but without saying that anything failed, and
   go on if it comes back. After Ignore, looks for it quietly at most once a
   second. */
static int ready(U48Usb *u)
{
    char why[400];
    if (u->h != INVALID_HANDLE_VALUE) return 1;
    if (!u->ignored)
        return find_again(u, "The USB2LPT adapter is disconnected.\n\n"
                             "Reconnect it: the USB2LT48 shim finds it again by itself (Retry).\n"
                             "Ignore: carry on without it. Transfers fail until it is plugged in again.") != 0;
    if (GetTickCount() - u->last_search < IGNORED_RETRY_MS) return 0;
    u->last_search = GetTickCount();
    if (!u48_usb_adapter_present()) return 0;
    if (connect(u, why, sizeof why) == 1) {
        LOG(("u48: the adapter is back (found quietly after Ignore)\n"));
        return 1;
    }
    LOG(("u48: the adapter is back, but: %s\n", why));
    return 0;
}

int u48_usb_ready(U48Usb *u)
{
    return ready(u);
}

/* Logs a note from the idle check once, not every second. */
static void idle_note(U48Usb *u, const char *text)
{
    if (strcmp(u->idle_note, text) == 0) return;
    strncpy(u->idle_note, text, sizeof u->idle_note - 1);
    LOG(("u48: %s\n", text));
}

void u48_usb_idle(U48Usb *u)
{
    char why[400], text[450];
    int i;

    if (u->h != INVALID_HANDLE_VALUE) {
        /* The posted reads fail at once when the adapter goes (Win32 error
           31 or ERROR_DEVICE_REMOVED); a reply that came in while idle is
           left for the next receive. */
        for (i = 0; i < READS; i++) {
            Read *r = &u->reads[i];
            DWORD n = 0, err;
            if (!r->posted || WaitForSingleObject(r->ov.hEvent, 0) != WAIT_OBJECT_0) continue;
            if (GetOverlappedResult(u->h, &r->ov, &n, FALSE)) continue;
            err = GetLastError();
            if (adapter_gone(u, err)) {
                LOG(("u48: the adapter has gone while idle (Win32 error %lu)\n", (unsigned long)err));
                disconnect(u);
                u->ignored = 0;             /* the next transfer looks for it and asks */
                u->last_search = GetTickCount();
                u->idle_note[0] = 0;
            }
            return;
        }
        return;
    }
    /* Disconnected (gone while idle, or after Ignore): connect again as
       soon as it is back, before the application needs it. */
    if (GetTickCount() - u->last_search < IGNORED_RETRY_MS) return;
    u->last_search = GetTickCount();
    if (!u48_usb_adapter_present()) return;
    if (connect(u, why, sizeof why) == 1) {
        LOG(("u48: the adapter is back (found while idle); the next transfer enters the mode again\n"));
        u->idle_note[0] = 0;
        return;
    }
    _snprintf(text, sizeof text, "the adapter is back, but: %s", why);
    idle_note(u, text);
}

/* A bulk pipe that Windows has halted (see the top of this file): makes the
   adapter leave the bus and come back through the extension. Only with our
   extension hooked in (0.28 on: without it nothing would ever clear DISCON)
   on the known stock firmware (the extension resets its USB variables).
   Returns 1 if the adapter has left the bus: lost_adapter's search follows. */
static int reconnect_halted(U48Usb *u, const char *what)
{
    BYTE usbcs, b;
    DWORD start;
    if (!stock_known || extension.version < EXT_RECONNECTS || !u48_ext_matches(u->h, &extension)) {
        LOG(("u48: %s with the adapter still there; the extension cannot reconnect it\n", what));
        return 0;
    }
    if (!usb2lpt_xram_read(u->h, FX2_USBCS, &usbcs, 1)) return 0;
    LOG(("u48: %s with the adapter still there: a halted pipe; reconnecting the adapter\n", what));
    usbcs = (BYTE)((usbcs & USBCS_KEEP) | USBCS_DISCON);
    usb2lpt_xram_write(u->h, FX2_USBCS, &usbcs, 1);     /* may fail: the adapter leaves during it */
    start = GetTickCount();
    do {
        if (!usb2lpt_xram_read(u->h, 0x0006, &b, 1)) return 1;
        Sleep(20);
    } while (GetTickCount() - start < GONE_WAIT_MS);
    LOG(("u48: the adapter did not leave the bus\n"));
    return 0;
}

/* After a receive that failed (r < 0) or timed out (r = 0) with the adapter
   still there: is the IN pipe halted? A failed read halts it; after a
   timeout it is halted if a reply waits in the FX2 and still does not come.
   A late reply is returned (1 with the reply). Returns -2 for a halted pipe,
   else r. */
static int check_halted_in(U48Usb *u, int r, u8 *reply, int *len)
{
    BYTE cs;
    if (r == 0) {
        if (!usb2lpt_xram_read(u->h, FX2_EP6CS, &cs, 1) || (cs & EP6CS_EMPTY)) return 0;
        r = receive_one(u, reply, len, LATE_REPLY_MS);
        if (r == 1) return 1;
    }
    return -2;
}

/* ---- The transport ------------------------------------------------------------------ */
static int usb_send(void *ctx, const u8 *packet, int len)
{
    U48Usb *u = ctx;
    DWORD n = 0, err;
    if (!ready(u)) return 0;
    ResetEvent(u->write_ov.hEvent);
    u->write_ov.Internal = u->write_ov.InternalHigh = 0;
    u48_capture_usb(0, packet, (DWORD)len, 0);
    if (DeviceIoControl(u->h, IOCTL_VLPT_OutIn, (void *)packet, (DWORD)len, NULL, 0, &n, &u->write_ov))
        return 1;
    err = GetLastError();
    if (err == ERROR_IO_PENDING) {
        if (WaitForSingleObject(u->write_ov.hEvent, WRITE_TIMEOUT_MS) != WAIT_OBJECT_0) {
            abort_pipe(u, 0);
            WaitForSingleObject(u->write_ov.hEvent, ABORT_WAIT_MS);
            if (adapter_gone(u, 0) || reconnect_halted(u, "a send timed out")) lost_adapter(u, 0);
            return 0;
        }
        if (GetOverlappedResult(u->h, &u->write_ov, &n, FALSE)) return 1;
        err = GetLastError();
    }
    if (adapter_gone(u, err)) lost_adapter(u, err);
    else if (reconnect_halted(u, "sending failed")) lost_adapter(u, 0);
    return 0;
}

static int usb_receive(void *ctx, u8 *reply, int *len, u32 timeout_ms)
{
    U48Usb *u = ctx;
    int r;
    if (!ready(u)) return -1;
    r = receive_one(u, reply, len, timeout_ms);
    if (r != 1) {
        DWORD err = r < 0 ? GetLastError() : 0;
        int halted;
        if (adapter_gone(u, err)) {
            lost_adapter(u, err);
            return -1;
        }
        halted = check_halted_in(u, r, reply, len);
        if (halted == 1) return 1;                              /* a late reply */
        if (halted == -2
            && reconnect_halted(u, r < 0 ? "receiving failed" : "no reply, one waiting in the FX2")) {
            lost_adapter(u, 0);
            return -1;
        }
    }
    return r;
}

static int usb_reset(void *ctx)
{
    U48Usb *u = ctx;
    int i, ok;
    u->resumable = 0;
    tell_if_pending(u);
    if (!ready(u)) return 0;
    ok = finish_reads(u);
    u->next = 0;
    for (i = 0; i < READS; i++) post_read(u, &u->reads[i]);
    drain_replies(u);
    return ok;
}

/* After a failed send or receive: connected again (by lost_adapter, in
   that call) with our extension still loaded, so the FX2 has kept running
   and the transfer can carry on (u48_session.c). */
static int usb_resume(void *ctx)
{
    U48Usb *u = ctx;
    if (u->h == INVALID_HANDLE_VALUE || !u->resumable) return 0;
    u->resumable = 0;
    u->reconnected = 0;             /* nothing to enter again */
    return 1;
}

static int usb_request_waiting(void *ctx)
{
    U48Usb *u = ctx;
    BYTE cs;
    if (u->h == INVALID_HANDLE_VALUE || !usb2lpt_xram_read(u->h, FX2_EP2CS, &cs, 1)) return -1;
    return !(cs & EP2CS_EMPTY);
}

static void usb_resumed(void *ctx)
{
    U48Usb *u = ctx;
    if (u->tell_pending) LOG(("u48: the transfer carried on: no box\n"));
    u->tell_pending = 0;
}

static int usb_prepare(void *ctx)
{
    U48Usb *u = ctx;
    tell_if_pending(u);             /* from a call that neither carried on nor failed */
    if (!ready(u)) return -1;
    if (!u->reconnected) return 0;
    u->reconnected = 0;
    return 1;
}

/* After EXTENSION_CORRUPT. The damaged extension is unhooked without being
   asked to leave the mode (its own code is not trusted; it has switched
   the Driver Board off), so the pins stay as they are and the new one
   takes them over by re-entering. */
static int usb_reload(void *ctx)
{
    U48Usb *u = ctx;
    char why[300];
    if (!ready(u)) return 0;
    /* Whatever damaged the extension may have damaged the stock firmware */
    if (!check_stock(u->h, 0, 0, why, sizeof why)) return 0;
    if (!u48_ext_unhook(u->h) || !u48_ext_load(u->h, &extension, why, sizeof why)) {
        LOG(("u48: loading the extension again failed: %s\n", why));
        return 0;
    }
    LOG(("u48: extension loaded again\n"));
    drain_replies(u);
    return 1;
}

/* ---- Adapters without a Driver Board ------------------------------------------------- */
/* Is there another free adapter that has not been tried? */
static int untried_adapter(void)
{
    Usb2lptAdapter list[MAX_ADAPTERS];
    int n = list_adapters(list), i;
    for (i = 0; i < n; i++)
        if (!usb2lpt_same_adapter(list[i].instance, bound)
            && !in_list(rejected, rejected_count, list[i].instance) && !usb2lpt_in_use(&list[i]))
            return 1;
    return 0;
}

int u48_usb_has_next(U48Usb *u)
{
    return !settled && u->h != INVALID_HANDLE_VALUE && rejected_count < MAX_ADAPTERS
           && (rejected_count > 0 || untried_adapter());
}

int u48_usb_next(U48Usb *u)
{
    char why[400];
    Instance saved;
    int untried = untried_adapter();

    LOG(("u48: no Driver Board on %ls\n", bound));
    finish_reads(u);
    CloseHandle(u->h);
    u->h = INVALID_HANDLE_VALUE;
    usb2lpt_release(bound);
    wcscpy(rejected[rejected_count++], bound);
    bound[0] = 0;
    other_count = 0;
    if (untried && connect(u, why, sizeof why) == 1) return 1;

    /* None has one: back to the first, which is the one to report */
    wcscpy(bound, rejected[0]);
    rejected_count = 0;
    read_saved(saved);
    save_choice = !saved[0];
    if (connect(u, why, sizeof why) != 1) LOG(("u48: %s\n", why));
    return 0;
}

void u48_usb_keep(U48Usb *u)
{
    (void)u;
    settled = 1;
    if (save_choice) write_saved(bound);
    save_choice = 0;
}

/* ---- Opening and closing ------------------------------------------------------------- */
U48Usb *u48_usb_open(U48AskRetry ask, U48AskInUse ask_in_use, U48Tell tell, U48Confirm confirm,
                     char *why, int why_size)
{
    U48Usb *u;
    int i, r;

    usb2lpt_accept_hwids_from_environment();
    if (!get_extension(why, why_size)) return NULL;
    u = calloc(1, sizeof *u);
    if (!u) return NULL;
    u->h = INVALID_HANDLE_VALUE;
    u->ask = ask;
    u->tell = tell;
    u->confirm = confirm;
    rejected_count = 0;
    u->write_ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    for (i = 0; i < READS; i++) u->reads[i].ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    u->transport.ctx = u;
    u->transport.max_packet = 512;
    u->transport.depth = 3;
    u->transport.send = usb_send;
    u->transport.receive = usb_receive;
    u->transport.reset = usb_reset;
    u->transport.reload = usb_reload;
    u->transport.prepare = usb_prepare;
    u->transport.resume = usb_resume;
    u->transport.request_waiting = usb_request_waiting;
    u->transport.resumed = usb_resumed;

    for (;;) {
        char text[600];
        r = connect(u, why, why_size);
        if (r == -1 && ask) {
            _snprintf(text, sizeof text, "%s\n\nPlug it in: the USB2LT48 shim finds it by itself (Retry).\n"
                      "Ignore: carry on without it.", why);
            if (ask(text)) continue;
        } else if (r == CONNECT_IN_USE && ask_in_use) {
            _snprintf(text, sizeof text, "%s\n\nAbort: end this program (perhaps it was started twice).\n"
                      "Retry: try again.\nIgnore: carry on without the adapter.", why);
            if (ask_in_use(text)) continue;     /* Abort does not return */
        } else {
            break;
        }
        why[0] = 0;                 /* Ignore */
        break;
    }
    if (r != 1) {
        u48_usb_close(u);
        return NULL;
    }
    u->reconnected = 0;             /* the first connection: the session enters anyway */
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
    if (u->h != INVALID_HANDLE_VALUE) {
        finish_reads(u);
        CloseHandle(u->h);
    }
    for (i = 0; i < READS; i++) CloseHandle(u->reads[i].ov.hEvent);
    CloseHandle(u->write_ov.hEvent);
    free(u);
}
