/*
 * lt48d.c - the LT48 server (first cut): owns the USB2LPT adapter
 * and the LT48 session, and runs its client's transfers through the shim's
 * core and session, over the LT48 Server RPC Protocol (docs/specs/LT48
 * Server RPC Protocol Specification (draft).md: MessagePack-RPC over TCP).
 *
 * This first cut, against draft 0.5:
 * - each connection is served by a process of its own (forked on accept;
 *   up to MAX_CLIENTS at once). The kernel lets one process at a time
 *   claim an adapter's interface, so a second client asking for a held
 *   adapter gets IN_USE at once, and another client can claim another
 *   adapter. The boot EEPROM images are kept in files under
 *   $XDG_RUNTIME_DIR/lt48d/, shared by the processes;
 * - one thread per connection: its requests are carried out in order, so
 *   abort always answers NOT_FOUND and a running transfer cannot be ended
 *   early;
 * - an unplugged adapter (draft 5.8.2, 6): a request that needs it
 *   answers NO_ADAPTER while it is missing; one lost during a transfer
 *   gives the timeout result and adapter_lost. While waiting for the
 *   client, the LT48 server watches the claimed adapter 10 times a second
 *   (u48_usb_linux_idle): adapter_gone when it goes, and when it is back
 *   at the same place it is opened again, its firmware checked, the
 *   extension loaded again if needed, and adapter_back sent; the next
 *   transfer enters the mode again. No other notifications;
 * - list_adapters gives extension_version only for the claimed adapter,
 *   and state 0 for every other (an adapter another client or program
 *   holds shows up when claim fails with IN_USE); no holder map;
 * - transfer returns exactly the result fields the core marks as
 *   written (U48Transfer.written; draft 0.4).
 *
 * Process titles (ps, top, systemctl --user status lt48d): the listener
 * shows "lt48d: listening on ADDRESS", each connection's process
 * "lt48d: ADAPTER for CLIENT (PEER)", ADAPTER "no adapter" until a claim;
 * its short name (comm) is lt48d-conn.
 *
 * Port 14848 (draft: below the ports systems give outgoing connections,
 * unassigned at IANA). Listens on
 * 127.0.0.1 only. Started by systemd socket activation (lt48d.socket), it
 * takes the listening socket systemd passes (LISTEN_PID, LISTEN_FDS: fd 3)
 * and --port does nothing; started any other way it opens its own.
 *
 * SIGINT (Ctrl+C), SIGTERM and SIGHUP (its terminal closed) stop it
 * cleanly: each connection process leaves the mode and releases its
 * adapter. It opens no log file (everything goes to stderr, or syslog),
 * so there is nothing to reopen on SIGHUP.
 *
 * Usage: lt48d [--port N] [--extension HEX] [--resume-wait MS] [-v]
 *              [--daemon] [--pidfile FILE] [--syslog] [--user NAME]
 *              [--image-dir DIR] [--inetd] [--idle-exit SECONDS] [--ready-fd N]
 *   --resume-wait: how long a transfer waits for an adapter that dropped
 *   out, to carry on with it (default 3000 ms; usbipd under WSL is slower)
 * For init systems other than systemd (a SysV init script: lt48d.init):
 *   --daemon     once listening, goes into the background (fork, new
 *                session, working folder /, stdin/stdout/stderr to
 *                /dev/null) and logs to syslog; errors before that (a port
 *                in use, a bad user) still go to stderr with exit code 1
 *   --pidfile    the listening process's PID is written there (by the
 *                parent with --daemon, so it exists when lt48d returns);
 *                removed when it stops cleanly
 *   --syslog     log to syslog (ident lt48d, facility daemon) instead of
 *                stderr; --daemon implies it
 *   --user       started as root: becomes this user (its groups too, for
 *                plugdev) before anything else; the pidfile and image
 *                folder must then be writable by that user
 *   --image-dir  the folder for the EEPROM images (default
 *                $XDG_RUNTIME_DIR/lt48d; without either, memory only:
 *                each connection reads the EEPROM again)
 *   --inetd      takes the listening socket from stdin, as inetd and
 *                xinetd pass it to a "wait" service; logs to syslog
 *   --idle-exit  exits cleanly once no connection has been served for
 *                SECONDS; for a socket that systemd or inetd holds, which
 *                then starts it again for the next connection (with its
 *                own socket, nothing would)
 *   --ready-fd   once listening, writes a newline to fd N and closes it
 *                (readiness for s6's notification-fd, dinit's pipefd)
 * server/README.md, "Service managers", says what each manager needs.
 * Build (from the repository root, Linux):
 *   gcc -Wall -Wextra -O2 -I shim -I tools/linux -I tools/common
 *       -o /tmp/usb2lt48/lt48d server/lt48d.c shim/u48_session.c
 *       shim/u48_core.c tools/linux/u48_usb_linux.c
 *       tools/linux/usb2lpt_dev_linux.c tools/common/u48_ext.c
 *       tools/common/u48_msgpack.c $(pkg-config --cflags --libs libusb-1.0)
 */
#include "u48_usb_linux.h"
#include "u48_msgpack.h"
#include "usb2lpt_dev_linux.h"

#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <arpa/inet.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <syslog.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PROTOCOL_MAJOR 0
#define PROTOCOL_MINOR 5
#define SERVER_NAME "lt48d 0.2 (first cut)"
#define DEFAULT_PORT 14848              /* the draft's port */
#define FIRST_MESSAGE_MAX 65536         /* until hello is answered (draft 3) */
#define OWN_MAX_MESSAGE (1u << 20)      /* what this server accepts after hello */
#define MIN_MAX_MESSAGE 131072          /* the least a client may give (draft 5.1) */
#define DEFAULT_TIMEOUT 20000
#define MAX_ADAPTERS 8
#define IDLE_CHECK_MS 100              /* the claimed adapter is watched this often while idle */
#define MAX_CLIENTS 32                  /* connections served at once, one process each */

/* Status codes (draft section 4) */
enum {
    E_BAD_MESSAGE = 1, E_UNKNOWN_METHOD, E_VERSION_MISMATCH, E_BAD_STATE, E_NO_ADAPTER,
    E_IN_USE, E_FIRMWARE_UNKNOWN, E_FIRMWARE_MODIFIED, E_EXTENSION_FAILED, E_TOO_LARGE,
    E_NOT_FOUND, E_INTERNAL, E_REFUSED
};

static volatile sig_atomic_t stop_requested;
static volatile sig_atomic_t child_ended;   /* SIGCHLD: reap in the accept loop */
static pid_t children[MAX_CLIENTS];         /* the parent's: one per connection, 0 = free */
static int verbose;
static const char *hex_path = "build/usb2lt48.hex";
static int resume_wait_ms = -1;         /* --resume-wait: -1 = the transport's default */
static int use_syslog;                  /* --syslog, --daemon */

/* One client connection: one session (draft 3). */
typedef struct {
    int fd;
    char peer[64];
    int hello_done;
    uint32_t client_max;            /* the client's max_message */
    char client_name[80];
    int close_after;                /* VERSION_MISMATCH: close once answered */
    /* the claimed adapter and its session */
    U48UsbLinux *usb;
    U48Session session;
    int entered;                    /* enter has been asked for (the session re-enters itself) */
    int last_rc;                    /* the last FX2 ReturnCode other than SUCCESS, or -1 */
    unsigned long transfers, errors;
} Conn;

/* ---- Process title ---------------------------------------------------------------- */
/* The title ps shows is the memory of the original arguments; the
   environment strings follow them, so they are copied elsewhere first and
   their space is used too (as other daemons do). /proc/PID/environ then
   shows the title's leftovers. */
extern char **environ;
static char *title_area;                /* argv[0]: the start of the arguments */
static size_t title_size;               /* contiguous bytes from there */

/* title_init - frees the argument and environment space for set_title.
   The caller must have copied every argv string it keeps (they are
   overwritten). Out of memory: titles stay as they are. */
static void title_init(int argc, char **argv)
{
    char *end, **copy;
    int i, n;
    if (argc < 1 || !argv[0]) return;
    end = argv[0] + strlen(argv[0]);
    for (i = 1; i < argc; i++)
        if (argv[i] == end + 1) end = argv[i] + strlen(argv[i]);
    for (n = 0; environ[n]; n++) {}
    copy = malloc((n + 1) * sizeof *copy);
    if (!copy) return;
    for (i = 0; i < n; i++) {
        if (environ[i] == end + 1) end = environ[i] + strlen(environ[i]);
        if ((copy[i] = strdup(environ[i])) == NULL) return;
    }
    copy[n] = NULL;
    environ = copy;
    title_area = argv[0];
    title_size = (size_t)(end - argv[0]) + 1;
}

/* set_title - the process's title (cut to the space there is) and short
   name (comm: at most 15 characters). */
static void set_title(const char *comm, const char *format, ...)
{
    va_list ap;
    size_t used;
    if (comm) prctl(PR_SET_NAME, comm, 0, 0, 0);
    if (!title_area) return;
    va_start(ap, format);
    vsnprintf(title_area, title_size, format, ap);
    va_end(ap);
    used = strlen(title_area);
    memset(title_area + used, 0, title_size - used);
}

/* ---- Log ------------------------------------------------------------------------ */
static void log_line(const char *format, ...)
{
    va_list ap;
    struct timespec t;
    struct tm tm;
    if (use_syslog) {                   /* syslog adds time and PID; no newline */
        char text[1024];
        size_t n;
        va_start(ap, format);
        vsnprintf(text, sizeof text, format, ap);
        va_end(ap);
        n = strlen(text);
        if (n && text[n - 1] == '\n') text[n - 1] = 0;
        syslog(LOG_INFO, "%s", text);
        return;
    }
    clock_gettime(CLOCK_REALTIME, &t);
    localtime_r(&t.tv_sec, &tm);
    fprintf(stderr, "%02d:%02d:%02d.%03ld [%ld] ", tm.tm_hour, tm.tm_min, tm.tm_sec, t.tv_nsec / 1000000,
            (long)getpid());
    va_start(ap, format);
    vfprintf(stderr, format, ap);
    va_end(ap);
}

/* ---- Sending ---------------------------------------------------------------------- */
static int send_all(int fd, const unsigned char *p, size_t n)
{
    while (n > 0) {
        ssize_t r = send(fd, p, n, MSG_NOSIGNAL);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return 0;
        p += r;
        n -= (size_t)r;
    }
    return 1;
}

/* respond - sends [1, msgid, error, result]. code 0: error nil and the
   result as encoded in *result (NULL: nil). Otherwise [code, text] and a
   nil result. A response the client cannot take becomes TOO_LARGE. */
static int respond(Conn *c, uint32_t msgid, int code, const char *text, const MpWriter *result)
{
    MpWriter w;
    int ok;
    mp_w_init(&w);
    mp_w_array(&w, 4);
    mp_w_int(&w, 1);
    mp_w_int(&w, msgid);
    if (code) {
        mp_w_array(&w, 2);
        mp_w_int(&w, code);
        mp_w_str(&w, text);
        mp_w_nil(&w);
    } else {
        mp_w_nil(&w);
        if (result && result->len) {
            mp_w_raw(&w, result->p, result->len);   /* already encoded */
        } else {
            mp_w_nil(&w);
        }
    }
    if (w.failed) {
        mp_w_free(&w);
        return respond(c, msgid, E_INTERNAL, "out of memory", NULL);
    }
    if (c->hello_done && w.len > c->client_max) {
        mp_w_free(&w);
        return respond(c, msgid, E_TOO_LARGE, "the response would exceed the client's max_message", NULL);
    }
    if (verbose && code) log_line("%s: msgid %u -> error %d: %s\n", c->peer, msgid, code, text);
    ok = send_all(c->fd, w.p, w.len);
    mp_w_free(&w);
    return ok;
}

static int error(Conn *c, uint32_t msgid, int code, const char *text)
{
    return respond(c, msgid, code, text, NULL);
}

/* notify - sends the notification [2, method, [instance_id]] (draft 6). */
static int notify(Conn *c, const char *method)
{
    MpWriter w;
    int ok;
    mp_w_init(&w);
    mp_w_array(&w, 3);
    mp_w_int(&w, 2);
    mp_w_str(&w, method);
    mp_w_array(&w, 1);
    mp_w_str(&w, u48_usb_linux_instance(c->usb));
    ok = !w.failed && send_all(c->fd, w.p, w.len);
    mp_w_free(&w);
    return ok;
}

/* For a request that needs the claimed adapter: 1 if it is connected (or
   has just been connected again: the session enters the mode again by
   itself). Otherwise answers BAD_STATE or NO_ADAPTER (draft 5.8.2: nothing
   is done) and returns 0, with *ok the result of sending that. */
static int adapter_ready(Conn *c, uint32_t msgid, int *ok)
{
    if (!c->usb) {
        *ok = error(c, msgid, E_BAD_STATE, "no adapter claimed");
        return 0;
    }
    if (!u48_usb_linux_ready(c->usb)) {
        *ok = error(c, msgid, E_NO_ADAPTER, "the claimed adapter is unplugged");
        return 0;
    }
    return 1;
}

/* conn_title - a connection's process title: its adapter, client, peer. */
static void conn_title(Conn *c)
{
    set_title(NULL, "lt48d: %s for %s (%s)", c->usb ? u48_usb_linux_instance(c->usb) : "no adapter",
              c->client_name[0] ? c->client_name : "a client", c->peer);
}

/* ---- The adapter -------------------------------------------------------------------- */
static void release_adapter(Conn *c)
{
    if (!c->usb) return;
    if (c->entered && u48_usb_linux_connected(c->usb)) u48_session_leave(&c->session);
    u48_usb_linux_close(c->usb);
    log_line("%s: released %s\n", c->peer, "the adapter");
    c->usb = NULL;
    c->entered = 0;
    conn_title(c);
}

/* ---- Methods ------------------------------------------------------------------------ */
static int m_hello(Conn *c, uint32_t msgid, const MpVal *params)
{
    const MpVal *info = params->u.a.n >= 1 ? &params->u.a.items[0] : NULL;
    const MpVal *proto = mp_map_get(info, "protocol"), *name = mp_map_get(info, "name");
    MpWriter r;
    int64_t major, max;
    int ok;

    if (c->hello_done) return error(c, msgid, E_BAD_STATE, "a second hello");
    if (!info || info->type != MP_MAP || !proto || proto->type != MP_ARRAY || proto->u.a.n < 2
        || proto->u.a.items[0].type != MP_INT)
        return error(c, msgid, E_BAD_MESSAGE, "hello: info.protocol [major, minor] missing");
    major = proto->u.a.items[0].u.n.i;
    if (major != PROTOCOL_MAJOR) {
        c->close_after = 1;
        return error(c, msgid, E_VERSION_MISMATCH, "the LT48 server speaks protocol 0.x");
    }
    max = mp_get_int(info, "max_message", 0);
    if (max < MIN_MAX_MESSAGE)
        return error(c, msgid, E_BAD_MESSAGE, "hello: max_message below 131072");
    c->client_max = max > 0xFFFFFFFFLL ? 0xFFFFFFFFu : (uint32_t)max;
    if (name && name->type == MP_STR)
        snprintf(c->client_name, sizeof c->client_name, "%.*s", (int)name->u.s.len, (const char *)name->u.s.p);
    log_line("%s: hello from \"%s\", max_message %u\n", c->peer, c->client_name, c->client_max);
    conn_title(c);

    mp_w_init(&r);
    mp_w_map(&r, 4);
    mp_w_str(&r, "protocol");
    mp_w_array(&r, 2);
    mp_w_int(&r, PROTOCOL_MAJOR);
    mp_w_int(&r, PROTOCOL_MINOR);
    mp_w_str(&r, "max_message");
    mp_w_int(&r, OWN_MAX_MESSAGE);
    mp_w_str(&r, "name");
    mp_w_str(&r, SERVER_NAME);
    mp_w_str(&r, "features");
    mp_w_array(&r, 0);
    c->hello_done = 1;
    ok = respond(c, msgid, 0, NULL, &r);
    mp_w_free(&r);
    return ok;
}

static int m_list_adapters(Conn *c, uint32_t msgid)
{
    Usb2lptLinuxAdapter list[MAX_ADAPTERS];
    const char *mine = c->usb ? u48_usb_linux_instance(c->usb) : "";
    int n = usb2lpt_linux_list(list, MAX_ADAPTERS), i, ok;
    MpWriter r;
    mp_w_init(&r);
    mp_w_array(&r, (uint32_t)n);
    for (i = 0; i < n; i++) {
        int claimed = c->usb && strcmp(mine, list[i].instance) == 0;
        mp_w_map(&r, claimed ? 5 : 4);
        mp_w_str(&r, "instance_id");
        mp_w_str(&r, list[i].instance);
        mp_w_str(&r, "hardware_ids");
        mp_w_array(&r, 1);
        mp_w_str(&r, list[i].hwid);
        mp_w_str(&r, "state");
        mp_w_int(&r, claimed ? 1 : 0);
        mp_w_str(&r, "high_speed");
        mp_w_bool(&r, list[i].high_speed);
        if (claimed) {
            mp_w_str(&r, "extension_version");
            mp_w_int(&r, u48_usb_linux_extension_version(c->usb));
        }
    }
    ok = respond(c, msgid, 0, NULL, &r);
    mp_w_free(&r);
    return ok;
}

static int m_claim(Conn *c, uint32_t msgid, const MpVal *params)
{
    static const int codes[] = { 0, E_NO_ADAPTER, E_IN_USE, E_FIRMWARE_UNKNOWN, E_FIRMWARE_MODIFIED,
                                 E_EXTENSION_FAILED, E_INTERNAL };
    const MpVal *id = params->u.a.n >= 1 ? &params->u.a.items[0] : NULL;
    const MpVal *options = params->u.a.n >= 2 ? &params->u.a.items[1] : NULL;
    char instance[64] = "", why[600];
    int reason, ok;
    MpWriter r;

    if (c->usb) return error(c, msgid, E_BAD_STATE, "an adapter is already claimed");
    if (!id || id->type != MP_STR || id->u.s.len >= sizeof instance)
        return error(c, msgid, E_BAD_MESSAGE, "claim: instance_id must be a string");
    memcpy(instance, id->u.s.p, id->u.s.len);
    c->usb = u48_usb_linux_open(instance, hex_path, mp_get_bool(options, "force_firmware", 0),
                                &reason, why, sizeof why);
    if (!c->usb) {
        log_line("%s: claim failed: %s\n", c->peer, why);
        return error(c, msgid, codes[reason], why);
    }
    if (resume_wait_ms >= 0) u48_usb_linux_set_resume_wait(c->usb, (unsigned)resume_wait_ms);
    u48_session_init(&c->session, u48_usb_linux_transport(c->usb), MODE_USB2LT48 | MODE_DRIVER_POWER,
                     DEFAULT_TIMEOUT);
    c->entered = 0;
    c->last_rc = -1;
    c->transfers = c->errors = 0;
    log_line("%s: claimed %s (extension %u.%u)\n", c->peer, u48_usb_linux_instance(c->usb),
             u48_usb_linux_extension_version(c->usb) >> 8, u48_usb_linux_extension_version(c->usb) & 0xFF);
    conn_title(c);
    mp_w_init(&r);
    mp_w_map(&r, 1);
    mp_w_str(&r, "instance_id");
    mp_w_str(&r, u48_usb_linux_instance(c->usb));
    ok = respond(c, msgid, 0, NULL, &r);
    mp_w_free(&r);
    return ok;
}

static void note_rc(Conn *c, int rc)
{
    if (rc > 0) c->last_rc = rc;
}

static int return_code_result(Conn *c, uint32_t msgid, int rc)
{
    MpWriter r;
    int ok;
    if (rc < 0) return error(c, msgid, E_INTERNAL, "the FX2 did not answer");
    note_rc(c, rc);
    mp_w_init(&r);
    mp_w_map(&r, 1);
    mp_w_str(&r, "return_code");
    mp_w_int(&r, rc);
    ok = respond(c, msgid, 0, NULL, &r);
    mp_w_free(&r);
    return ok;
}

static int m_enter(Conn *c, uint32_t msgid, const MpVal *params)
{
    const MpVal *options = params->u.a.n >= 1 ? &params->u.a.items[0] : NULL;
    int loopback = mp_get_bool(options, "loopback", 0), reset = mp_get_bool(options, "reset_lt48", 0);
    int64_t timeout = mp_get_int(options, "busy_duration_timeout", DEFAULT_TIMEOUT);
    int rc, ok;
    if (!adapter_ready(c, msgid, &ok)) return ok;
    if (loopback && reset) return error(c, msgid, E_BAD_MESSAGE, "reset_lt48 is not allowed with loopback");
    if (timeout < 0 || timeout > 0xFFFFFFFFLL) return error(c, msgid, E_BAD_MESSAGE, "busy_duration_timeout");
    c->session.mode = (u16)(MODE_USB2LT48 | (loopback ? MODE_LOOPBACK : MODE_DRIVER_POWER));
    u48_session_set_timeout(&c->session, (u32)timeout);
    if (reset) u48_session_request_reset(&c->session);
    rc = u48_session_enter(&c->session);
    c->entered = 1;
    log_line("%s: enter (%s%s) -> %d\n", c->peer, loopback ? "loopback" : "Driver Board",
             reset ? ", LT48 reset" : "", rc);
    return return_code_result(c, msgid, rc);
}

static int m_leave(Conn *c, uint32_t msgid)
{
    int rc, ok;
    if (!adapter_ready(c, msgid, &ok)) return ok;
    rc = u48_session_leave(&c->session);
    c->entered = 0;
    if (rc < 0) return error(c, msgid, E_INTERNAL, "the FX2 did not answer");
    note_rc(c, rc);
    return respond(c, msgid, 0, NULL, NULL);
}

static int m_reset_lt48(Conn *c, uint32_t msgid)
{
    int ok;
    if (!adapter_ready(c, msgid, &ok)) return ok;
    if (!(c->session.mode & MODE_DRIVER_POWER)) return error(c, msgid, E_BAD_STATE, "not with loopback");
    c->entered = 1;
    return return_code_result(c, msgid, u48_session_reset(&c->session));
}

static int m_release(Conn *c, uint32_t msgid)
{
    if (!c->usb) return error(c, msgid, E_BAD_STATE, "no adapter claimed");
    release_adapter(c);
    return respond(c, msgid, 0, NULL, NULL);
}

static int m_status(Conn *c, uint32_t msgid)
{
    MpWriter r;
    int ok;
    mp_w_init(&r);
    mp_w_map(&r, 9);
    mp_w_str(&r, "claimed");
    mp_w_bool(&r, c->usb != NULL);
    mp_w_str(&r, "connected");
    mp_w_bool(&r, c->usb && u48_usb_linux_connected(c->usb));
    mp_w_str(&r, "in_mode");
    mp_w_bool(&r, c->usb && u48_usb_linux_connected(c->usb) && c->entered && !c->session.need_init);
    mp_w_str(&r, "running");
    mp_w_bool(&r, 0);
    mp_w_str(&r, "last_return_code");
    mp_w_int(&r, c->last_rc);
    mp_w_str(&r, "high_speed");
    mp_w_bool(&r, c->usb && u48_usb_linux_high_speed(c->usb));
    mp_w_str(&r, "extension_version");
    mp_w_int(&r, c->usb ? u48_usb_linux_extension_version(c->usb) : 0);
    mp_w_str(&r, "transfers");
    mp_w_int(&r, (int64_t)c->transfers);
    mp_w_str(&r, "errors");
    mp_w_int(&r, (int64_t)c->errors);
    ok = respond(c, msgid, 0, NULL, &r);
    mp_w_free(&r);
    return ok;
}

static int m_transfer(Conn *c, uint32_t msgid, const MpVal *params)
{
    const MpVal *fields, *out;
    U48Transfer x;
    MpWriter r;
    unsigned char *buf, *orig;
    u32 extent, result, first, last;
    int tt, n_fields, ok, rc_before, lost;
    int64_t v;

    if (params->u.a.n < 3 || params->u.a.items[0].type != MP_INT || params->u.a.items[1].type != MP_MAP
        || params->u.a.items[2].type != MP_BIN)
        return error(c, msgid, E_BAD_MESSAGE, "transfer: [transfer_type, fields, out_data]");
    v = params->u.a.items[0].u.n.i;
    fields = &params->u.a.items[1];
    out = &params->u.a.items[2];
    if (v < 0 || v > 0xFFFF) return error(c, msgid, E_BAD_MESSAGE, "transfer_type out of range");
    tt = (int)v;

    switch (tt) {
    case 0x0E: case 0x2A: case 0x13: case 0x2F:
        return error(c, msgid, E_BAD_MESSAGE, "base address and plug-in version are answered by the client");
    }
    if (!c->usb) return error(c, msgid, E_BAD_STATE, "no adapter claimed");

    mp_w_init(&r);
    if (tt == 0x0F || tt == 0x2B) {                 /* timeout for the transfers that follow */
        u48_session_set_timeout(&c->session, (u32)mp_get_int(fields, "ConfigTimeout", 0));
        mp_w_map(&r, 4);
        mp_w_str(&r, "dw_result"); mp_w_int(&r, 1);
        mp_w_str(&r, "fields"); mp_w_map(&r, 0);
        mp_w_str(&r, "buffer_advance"); mp_w_int(&r, 0);
        mp_w_str(&r, "in_data"); mp_w_bin(&r, NULL, 0);
        ok = respond(c, msgid, 0, NULL, &r);
        mp_w_free(&r);
        return ok;
    }
    if (!u48_is_hardware_tt(tt)) {
        mp_w_map(&r, 4);
        mp_w_str(&r, "dw_result"); mp_w_int(&r, TT_UNDEFINED_RESULT);
        mp_w_str(&r, "fields"); mp_w_map(&r, 0);
        mp_w_str(&r, "buffer_advance"); mp_w_int(&r, 0);
        mp_w_str(&r, "in_data"); mp_w_bin(&r, NULL, 0);
        ok = respond(c, msgid, 0, NULL, &r);
        mp_w_free(&r);
        return ok;
    }

    if (!adapter_ready(c, msgid, &ok)) {
        mp_w_free(&r);
        return ok;
    }
    u48_usb_linux_take_lost(c->usb);            /* only a loss during this transfer counts */

    memset(&x, 0, sizeof x);
    x.return_data = (u32)mp_get_int(fields, "ResumeData", 0);    /* read by the resume types */
    /* the byte fields: only the low byte, as the old driver (protocol 5.8) */
    x.padding_byte = (u8)mp_get_int(fields, "PaddingByte", 0);
    x.opcode_byte = (u8)mp_get_int(fields, "OpcodeByte", 0);
    x.param[0] = (u8)mp_get_int(fields, "ParamByte_1", 0);
    x.param[1] = (u8)mp_get_int(fields, "ParamByte_2", 0);
    x.param[2] = (u8)mp_get_int(fields, "ParamByte_3", 0);
    x.test_vec_size = (u16)mp_get_int(fields, "TestVecSize", 0);
    x.request_size = (u16)mp_get_int(fields, "RequestSize", 0);
    x.check_failed = (u32)mp_get_int(fields, "CheckFailed", 0);
    x.check_bits_ignore = (u8)mp_get_int(fields, "CheckBitsIgnore", 0);
    extent = u48_buffer_extent(tt, &x);
    if (out->u.s.len != extent) {
        char text[120];
        mp_w_free(&r);
        snprintf(text, sizeof text, "out_data is %u bytes, the transfer's extent is %u",
                 (unsigned)out->u.s.len, (unsigned)extent);
        return error(c, msgid, E_BAD_MESSAGE, text);
    }
    /* in_data is at most the extent: refuse now what could not be answered */
    if ((uint64_t)extent + 512 > c->client_max) {
        mp_w_free(&r);
        return error(c, msgid, E_TOO_LARGE, "the response could exceed the client's max_message");
    }
    /* the buffer, and a copy to see what the transfer wrote */
    buf = malloc((size_t)extent + 16);
    orig = malloc((size_t)extent + 16);
    if (!buf || !orig) {
        free(buf); free(orig); mp_w_free(&r);
        return error(c, msgid, E_INTERNAL, "out of memory");
    }
    memset(buf, 0, (size_t)extent + 16);
    if (extent) memcpy(buf, out->u.s.p, extent);
    memcpy(orig, buf, (size_t)extent + 16);
    x.buffer = buf;

    rc_before = c->session.last_rc;
    c->session.last_rc = -1;
    result = u48_session_transfer(&c->session, tt, &x);
    c->transfers++;
    {
        int rc = c->session.last_rc;
        if (rc > 0) {
            c->last_rc = rc;
            if (rc != RC_ASSERT_FAILED && rc != RC_BUSY_TIMEOUT) c->errors++;
        } else {
            c->session.last_rc = rc_before;
        }
        /* the fields the transfer wrote (draft 5.8: the client keeps the
           others); ReturnData is the byte returned */
        n_fields = !!(x.written & U48_WROTE_RETURN_DATA) + !!(x.written & U48_WROTE_RESUME_DATA)
                 + !!(x.written & U48_WROTE_REQUEST_SIZE) + !!(x.written & U48_WROTE_CHECK_FAILED)
                 + !!(x.written & U48_WROTE_CHECK_BITS_ACTUAL);
        lost = u48_usb_linux_take_lost(c->usb);
        if (lost) log_line("%s: the adapter was lost during TT %02X\n", c->peer, (unsigned)tt);
        mp_w_map(&r, 7);
        mp_w_str(&r, "dw_result"); mp_w_int(&r, result);
        mp_w_str(&r, "fields"); mp_w_map(&r, (uint32_t)n_fields);
        if (x.written & U48_WROTE_RETURN_DATA) { mp_w_str(&r, "ReturnData"); mp_w_int(&r, x.return_data & 0xFF); }
        if (x.written & U48_WROTE_RESUME_DATA) { mp_w_str(&r, "ResumeData"); mp_w_int(&r, x.return_data & 0xFFFF); }
        if (x.written & U48_WROTE_REQUEST_SIZE) { mp_w_str(&r, "RequestSize"); mp_w_int(&r, x.request_size); }
        if (x.written & U48_WROTE_CHECK_FAILED) { mp_w_str(&r, "CheckFailed"); mp_w_int(&r, x.check_failed); }
        if (x.written & U48_WROTE_CHECK_BITS_ACTUAL) {
            mp_w_str(&r, "CheckBitsActual"); mp_w_int(&r, x.check_bits_actual);
        }
        mp_w_str(&r, "buffer_advance"); mp_w_int(&r, x.buffer_advance);
        /* in_data: one range covering every byte that changed */
        for (first = 0; first < extent && buf[first] == orig[first]; first++)
            ;
        for (last = extent; last > first && buf[last - 1] == orig[last - 1]; last--)
            ;
        mp_w_str(&r, "in_offset"); mp_w_int(&r, first);
        mp_w_str(&r, "in_data"); mp_w_bin(&r, buf + first, last - first);
        mp_w_str(&r, "fx2_return_code"); mp_w_int(&r, rc > 0 ? rc : 0);
        mp_w_str(&r, "adapter_lost"); mp_w_bool(&r, lost);
    }
    if (verbose)
        log_line("%s: TT %02X extent %u -> %u\n", c->peer, (unsigned)tt, (unsigned)extent, (unsigned)result);
    free(buf);
    free(orig);
    ok = respond(c, msgid, 0, NULL, &r);
    mp_w_free(&r);
    return ok;
}

/* ---- One request --------------------------------------------------------------------- */
static int handle(Conn *c, const MpVal *m)
{
    const MpVal *method, *params;
    uint32_t msgid;
    if (m->type != MP_ARRAY || m->u.a.n < 1 || m->u.a.items[0].type != MP_INT) {
        log_line("%s: a message that is not a request; ignored\n", c->peer);
        return 1;
    }
    if (m->u.a.items[0].u.n.i != 0 || m->u.a.n != 4 || m->u.a.items[1].type != MP_INT
        || m->u.a.items[1].u.n.i < 0 || m->u.a.items[1].u.n.i > 0xFFFFFFFFLL) {
        if (m->u.a.n >= 2 && m->u.a.items[1].type == MP_INT && m->u.a.items[1].u.n.i >= 0
            && m->u.a.items[1].u.n.i <= 0xFFFFFFFFLL)
            return error(c, (uint32_t)m->u.a.items[1].u.n.i, E_BAD_MESSAGE, "not a request [0, msgid, method, params]");
        log_line("%s: a message without a msgid that can be read; ignored\n", c->peer);
        return 1;
    }
    msgid = (uint32_t)m->u.a.items[1].u.n.i;
    method = &m->u.a.items[2];
    params = &m->u.a.items[3];
    if (method->type != MP_STR || params->type != MP_ARRAY)
        return error(c, msgid, E_BAD_MESSAGE, "method must be a string and params an array");
    if (!c->hello_done && !mp_is_str(method, "hello"))
        return error(c, msgid, E_BAD_STATE, "the first request must be hello");
    if (verbose) log_line("%s: %.*s (msgid %u)\n", c->peer, (int)method->u.s.len, method->u.s.p, msgid);
    if (mp_is_str(method, "hello")) return m_hello(c, msgid, params);
    if (mp_is_str(method, "transfer")) return m_transfer(c, msgid, params);
    if (mp_is_str(method, "list_adapters")) return m_list_adapters(c, msgid);
    if (mp_is_str(method, "claim")) return m_claim(c, msgid, params);
    if (mp_is_str(method, "release")) return m_release(c, msgid);
    if (mp_is_str(method, "enter")) return m_enter(c, msgid, params);
    if (mp_is_str(method, "leave")) return m_leave(c, msgid);
    if (mp_is_str(method, "reset_lt48")) return m_reset_lt48(c, msgid);
    if (mp_is_str(method, "status")) return m_status(c, msgid);
    if (mp_is_str(method, "abort"))
        return error(c, msgid, E_NOT_FOUND, "nothing runs while a request is answered (first cut)");
    return error(c, msgid, E_UNKNOWN_METHOD, "no such method");
}

/* ---- One connection ---------------------------------------------------------------------- */
static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static void serve(int fd, const char *peer)
{
    Conn c;
    unsigned char *buf = NULL;
    size_t have = 0, cap = 0;
    double last_idle;

    memset(&c, 0, sizeof c);
    c.fd = fd;
    c.last_rc = -1;
    snprintf(c.peer, sizeof c.peer, "%s", peer);
    log_line("%s: connected\n", c.peer);
    set_title("lt48d-conn", "lt48d");
    conn_title(&c);

    last_idle = now_ms();
    while (!stop_requested && !c.close_after) {
        size_t limit = c.hello_done ? OWN_MAX_MESSAGE : FIRST_MESSAGE_MAX, n;
        ssize_t got;
        int r;
        /* every complete message in the buffer */
        while ((r = mp_measure(buf, have, &n)) == 1) {
            MpVal *m;
            if (n > limit) { r = -2; break; }
            m = mp_decode(buf, n);
            if (!m) { r = -3; break; }
            if (!handle(&c, m)) { free(m); r = -4; break; }
            free(m);
            memmove(buf, buf + n, have - n);
            have -= n;
            if (c.close_after) break;
        }
        if (r < 0 || c.close_after) {
            if (r == -1) log_line("%s: not MessagePack; closing\n", c.peer);
            if (r == -2) log_line("%s: a message over the size limit; closing\n", c.peer);
            break;
        }
        if (have >= limit) {
            log_line("%s: a message over the size limit; closing\n", c.peer);
            break;
        }
        if (cap - have < 65536) {
            size_t ncap = cap ? cap * 2 : 131072;
            unsigned char *p;
            if (ncap > limit + 65536) ncap = limit + 65536;
            p = realloc(buf, ncap);
            if (!p) break;
            buf = p;
            cap = ncap;
        }
        /* between requests: watch the claimed adapter (draft 6) every
           IDLE_CHECK_MS, also while requests keep coming (a client asking
           for status a few times a second while it waits for the adapter
           must see it come back) */
        {
            struct pollfd pfd;
            int pr, wait = -1;
            if (c.usb) {
                double due = last_idle + IDLE_CHECK_MS - now_ms();
                if (due <= 0) {
                    int change = u48_usb_linux_idle(c.usb);
                    last_idle = now_ms();
                    if (change < 0) {
                        log_line("%s: the adapter was unplugged\n", c.peer);
                        if (!notify(&c, "adapter_gone")) break;
                    } else if (change > 0) {
                        log_line("%s: the adapter is back\n", c.peer);
                        if (!notify(&c, "adapter_back")) break;
                    }
                    due = IDLE_CHECK_MS;
                }
                wait = (int)due + 1;
            }
            pfd.fd = fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            pr = poll(&pfd, 1, wait);
            if (pr < 0 && errno == EINTR) continue;
            if (pr == 0) continue;
        }
        got = recv(fd, buf + have, cap - have, 0);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        have += (size_t)got;
    }
    /* draft 3: leave the mode, release the adapter */
    release_adapter(&c);
    free(buf);
    close(fd);
    log_line("%s: closed\n", c.peer);
}

static void on_signal(int sig)
{
    if (sig == SIGCHLD) child_ended = 1;
    else stop_requested = 1;
}

/* reap - collects ended children; logs one that did not end normally. */
static void reap(void)
{
    int status, i;
    pid_t pid;
    child_ended = 0;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        for (i = 0; i < MAX_CLIENTS; i++)
            if (children[i] == pid) children[i] = 0;
        if (WIFSIGNALED(status))
            log_line("connection process %ld ended by signal %d\n", (long)pid, WTERMSIG(status));
        else if (WIFEXITED(status) && WEXITSTATUS(status) != 0)
            log_line("connection process %ld ended with exit code %d\n", (long)pid, WEXITSTATUS(status));
    }
}

/* free_slot - a free entry in children, or -1 if MAX_CLIENTS are served. */
static int free_slot(void)
{
    int i;
    for (i = 0; i < MAX_CLIENTS; i++)
        if (!children[i]) return i;
    return -1;
}

/* stop_children - passes the stop on to the connection processes and
   waits for them (each releases its adapter, leaving the mode first). */
static void stop_children(void)
{
    int i, any = 0;
    for (i = 0; i < MAX_CLIENTS; i++)
        if (children[i]) {
            kill(children[i], SIGTERM);
            any = 1;
        }
    while (any) {
        int status;
        pid_t pid = waitpid(-1, &status, 0);
        if (pid < 0 && errno == EINTR) continue;
        if (pid < 0) break;
        for (any = 0, i = 0; i < MAX_CLIENTS; i++) {
            if (children[i] == pid) children[i] = 0;
            any |= children[i] != 0;
        }
    }
}

/* is_listening - 1 if fd is a listening stream socket. */
static int is_listening(int fd)
{
    int type = 0, listening = 0;
    socklen_t len = sizeof type;
    if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) != 0) return 0;
    len = sizeof listening;
    if (getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &listening, &len) != 0) return 0;
    return type == SOCK_STREAM && listening;
}

/* systemd_socket - the listening socket systemd passed (socket activation:
   LISTEN_PID is this process, LISTEN_FDS 1, the socket is fd 3), or -1 if
   none was passed. The variables are removed, so the connection processes
   do not see them. Written from the documented protocol (sd_listen_fds(3)),
   without libsystemd. */
static int systemd_socket(void)
{
    const char *pid = getenv("LISTEN_PID"), *fds = getenv("LISTEN_FDS");
    int n;
    if (!pid || !fds || strtol(pid, NULL, 10) != (long)getpid()) return -1;
    n = atoi(fds);
    unsetenv("LISTEN_PID");
    unsetenv("LISTEN_FDS");
    unsetenv("LISTEN_FDNAMES");
    if (n != 1) {
        log_line("systemd passed %d sockets; expected 1 (one ListenStream in lt48d.socket)\n", n);
        return -1;
    }
    if (!is_listening(3)) {
        log_line("the socket systemd passed is not a listening stream socket\n");
        return -1;
    }
    fcntl(3, F_SETFD, FD_CLOEXEC);
    return 3;
}

/* inetd_socket - --inetd: the listening socket inetd or xinetd passed on
   stdin (a "wait" service: inetd listens again once the server has
   ended). It is moved off fd 0, and stdin, stdout and stderr (inetd
   points all three at the socket) go to /dev/null; the caller logs to
   syslog. Returns the socket, or -1 with a message on stderr if fd 0 is
   not a listening stream socket. */
static int inetd_socket(void)
{
    int s, null;
    if (!is_listening(0)) {
        fprintf(stderr, "lt48d: --inetd: stdin is not a listening stream socket "
                        "(the service must be \"wait\", not \"nowait\")\n");
        return -1;
    }
    s = fcntl(0, F_DUPFD_CLOEXEC, 3);
    null = open("/dev/null", O_RDWR);
    if (s < 0 || null < 0) {
        perror("lt48d: --inetd");
        return -1;
    }
    dup2(null, 0);
    dup2(null, 1);
    dup2(null, 2);
    if (null > 2) close(null);
    return s;
}

/* serving - how many connection processes are running. */
static int serving(void)
{
    int i, n = 0;
    for (i = 0; i < MAX_CLIENTS; i++)
        if (children[i]) n++;
    return n;
}

/* signal_ready - --ready-fd: a newline written to fd, which is then
   closed (the s6 notification-fd and dinit pipefd convention). */
static void signal_ready(int fd)
{
    if (fd < 0) return;
    if (write(fd, "\n", 1) != 1) log_line("--ready-fd %d: write failed (%s)\n", fd, strerror(errno));
    close(fd);
}

/* become_user - started as root: takes on user name's IDs and groups
   (plugdev for the adapter). Returns 0 with a message on stderr if it
   cannot. */
static int become_user(const char *name)
{
    struct passwd *pw = getpwnam(name);
    if (!pw) {
        fprintf(stderr, "lt48d: no user %s\n", name);
        return 0;
    }
    if (getuid() == pw->pw_uid && geteuid() == pw->pw_uid) return 1;    /* already */
    if (initgroups(pw->pw_name, pw->pw_gid) != 0 || setgid(pw->pw_gid) != 0
        || setuid(pw->pw_uid) != 0) {
        fprintf(stderr, "lt48d: cannot become user %s (%s); --user needs root\n", name,
                strerror(errno));
        return 0;
    }
    return 1;
}

/* absolute - path made absolute against the working folder (--daemon
   changes it to /). Returns a malloc'd copy, or path itself on failure. */
static const char *absolute(const char *path)
{
    char here[PATH_MAX], *out;
    if (!path || path[0] == '/' || !getcwd(here, sizeof here)) return path;
    out = malloc(strlen(here) + strlen(path) + 2);
    if (!out) return path;
    sprintf(out, "%s/%s", here, path);
    return out;
}

/* write_pidfile - pid into path. Returns 0 with a message on stderr if
   it cannot. */
static int write_pidfile(const char *path, pid_t pid)
{
    FILE *f = fopen(path, "w");
    if (!f || fprintf(f, "%ld\n", (long)pid) < 0 || fclose(f) != 0) {
        fprintf(stderr, "lt48d: cannot write %s (%s)\n", path, strerror(errno));
        return 0;
    }
    return 1;
}

/* daemonize - into the background: the parent writes pidfile (if any)
   with the child's PID and exits 0 (1 if it could not write it, after
   stopping the child); the child leads a new session, works in /, has
   stdin, stdout and stderr on /dev/null, and logs to syslog. */
static void daemonize(const char *pidfile)
{
    pid_t pid;
    int null;
    fflush(stdout);
    fflush(stderr);
    pid = fork();
    if (pid < 0) {
        perror("lt48d: fork");
        exit(1);
    }
    if (pid > 0) {
        if (pidfile && !write_pidfile(pidfile, pid)) {
            kill(pid, SIGTERM);
            _exit(1);
        }
        _exit(0);
    }
    setsid();
    if (chdir("/") != 0) { /* / is always there */ }
    null = open("/dev/null", O_RDWR);
    if (null >= 0) {
        dup2(null, 0);
        dup2(null, 1);
        dup2(null, 2);
        if (null > 2) close(null);
    }
}

int main(int argc, char **argv)
{
    struct sockaddr_in a;
    struct sigaction sa;
    int port = DEFAULT_PORT, s, one = 1, i, daemon_mode = 0, inetd = 0, idle_exit_s = 0;
    int ready_fd = -1, was_serving = 0;
    double last_busy;
    const char *pidfile = NULL, *user = NULL, *image_dir = NULL;
    char where[80], folder[PATH_MAX];

    /* the arguments are overwritten by the process title: keep copies */
    {
        char **copy = malloc((argc + 1) * sizeof *copy);
        if (copy) {
            for (i = 0; i < argc; i++)
                if ((copy[i] = strdup(argv[i])) == NULL) break;
            if (i == argc) {
                copy[argc] = NULL;
                title_init(argc, argv);
                argv = copy;
            }
        }
    }
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--port") && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--extension") && i + 1 < argc) hex_path = argv[++i];
        else if (!strcmp(argv[i], "--resume-wait") && i + 1 < argc) resume_wait_ms = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-v")) verbose = 1;
        else if (!strcmp(argv[i], "--daemon")) daemon_mode = use_syslog = 1;
        else if (!strcmp(argv[i], "--syslog")) use_syslog = 1;
        else if (!strcmp(argv[i], "--pidfile") && i + 1 < argc) pidfile = argv[++i];
        else if (!strcmp(argv[i], "--user") && i + 1 < argc) user = argv[++i];
        else if (!strcmp(argv[i], "--image-dir") && i + 1 < argc) image_dir = argv[++i];
        else if (!strcmp(argv[i], "--inetd")) inetd = use_syslog = 1;
        else if (!strcmp(argv[i], "--idle-exit") && i + 1 < argc) idle_exit_s = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ready-fd") && i + 1 < argc) ready_fd = atoi(argv[++i]);
        else {
            fprintf(stderr, "usage: lt48d [--port N] [--extension HEX] [--resume-wait MS] [-v]\n"
                            "             [--daemon] [--pidfile FILE] [--syslog] [--user NAME]\n"
                            "             [--image-dir DIR] [--inetd] [--idle-exit SECONDS]\n"
                            "             [--ready-fd N]\n");
            return 2;
        }
    }
    if (inetd && daemon_mode) {
        fprintf(stderr, "lt48d: --inetd and --daemon do not go together (inetd waits for it)\n");
        return 2;
    }
    if (user && !become_user(user)) return 1;
    hex_path = absolute(hex_path);      /* --daemon works in / */
    pidfile = absolute(pidfile);
    image_dir = absolute(image_dir);
    if (use_syslog) openlog("lt48d", LOG_PID, LOG_DAEMON);
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;          /* no SA_RESTART: accept and recv return EINTR */
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);       /* its terminal closed: a clean stop, not the default kill */
    sigaction(SIGCHLD, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    u48_log = log_line;          /* the session's lines end in a newline */

    if (inetd && (s = inetd_socket()) < 0) return 1;
    if (!inetd) s = getenv("LISTEN_FDS") ? systemd_socket() : -1;
    if (s >= 0) {
        socklen_t len = sizeof a;
        memset(&a, 0, sizeof a);
        getsockname(s, (struct sockaddr *)&a, &len);
        snprintf(where, sizeof where, "%s:%u (socket from %s)", inet_ntoa(a.sin_addr),
                 ntohs(a.sin_port), inetd ? "inetd" : "systemd");
    } else {
        s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) { perror("lt48d: socket"); return 1; }
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons((uint16_t)port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);     /* 127.0.0.1 only (draft 3) */
        if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || listen(s, 4) != 0) {
            perror("lt48d: bind/listen");
            return 1;
        }
        snprintf(where, sizeof where, "127.0.0.1:%d", port);
    }
    if (daemon_mode) daemonize(pidfile);
    else if (pidfile && !write_pidfile(pidfile, getpid())) return 1;
    {
        /* the EEPROM images, shared by the connection processes */
        const char *run = getenv("XDG_RUNTIME_DIR");
        folder[0] = 0;
        if (image_dir) snprintf(folder, sizeof folder, "%s", image_dir);
        else if (run && *run) snprintf(folder, sizeof folder, "%s/lt48d", run);
        if (folder[0]) u48_usb_linux_keep_images_in(folder);
        set_title(NULL, "lt48d: listening on %s", where);
        log_line("%s listening on %s, extension %s, EEPROM images %s\n", SERVER_NAME, where,
                 hex_path, folder[0] ? folder : "in memory only (no XDG_RUNTIME_DIR)");
        if (idle_exit_s > 0)
            log_line("exits after %d s without a connection (--idle-exit)\n", idle_exit_s);
    }
    signal_ready(ready_fd);
    last_busy = now_ms();

    /* Each connection is served by a process of its own, so a second
       client is answered at once (IN_USE from claim when the adapter is
       held: the kernel lets one process claim its interface), and another
       client can claim another adapter. The parent never touches libusb,
       which must not be used across fork. */
    while (!stop_requested) {
        struct sockaddr_in peer;
        socklen_t len = sizeof peer;
        char name[64];
        int fd, slot;
        pid_t pid;
        if (child_ended) reap();
        if (idle_exit_s > 0) {
            /* --idle-exit: while no connection is served, wait for one at
               most until idle_exit_s after the last one ended. Whoever
               passed the socket (systemd, inetd) keeps listening and starts
               the server again for the next connection. */
            int busy = serving() > 0;
            if (busy || was_serving) last_busy = now_ms();
            was_serving = busy;
            if (!busy) {
                double left = last_busy + idle_exit_s * 1000.0 - now_ms();
                struct pollfd p;
                int ready;
                if (left <= 0) {
                    log_line("no connection for %d s: exiting (--idle-exit)\n", idle_exit_s);
                    break;
                }
                p.fd = s;
                p.events = POLLIN;
                ready = poll(&p, 1, left > 60000 ? 60000 : (int)left);
                if (ready <= 0) continue;       /* time up, or a signal: look again */
            }
        }
        fd = accept(s, (struct sockaddr *)&peer, &len);
        if (fd < 0) {
            if (errno == EINTR) continue;
            log_line("accept failed (%s)\n", strerror(errno));
            break;
        }
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);
        snprintf(name, sizeof name, "%s:%u", inet_ntoa(peer.sin_addr), ntohs(peer.sin_port));
        if (child_ended) reap();
        slot = free_slot();
        if (slot < 0) {
            log_line("%s: refused, %d connections are served already\n", name, MAX_CLIENTS);
            close(fd);
            continue;
        }
        fflush(stdout);                 /* nothing buffered may be written twice */
        fflush(stderr);
        pid = fork();
        if (pid < 0) {
            log_line("%s: refused, fork failed (%s)\n", name, strerror(errno));
            close(fd);
            continue;
        }
        if (pid == 0) {                 /* the connection's process */
            struct sigaction dfl;
            close(s);
            memset(&dfl, 0, sizeof dfl);
            dfl.sa_handler = SIG_DFL;
            sigaction(SIGCHLD, &dfl, NULL);
            serve(fd, name);
            fflush(stdout);
            _exit(0);
        }
        children[slot] = pid;
        close(fd);
    }
    close(s);
    stop_children();
    if (pidfile) unlink(pidfile);
    log_line("stopped\n");
    return 0;
}
