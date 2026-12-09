/*
 * u48_client.c - a client of the LT48 server. See u48_client.h.
 */
#include "u48_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
/* Winsock 2 (ws2_32.dll): only functions Windows XP has */
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET Socket;
typedef int SockResult;
#define NO_SOCKET           INVALID_SOCKET
#define close_socket        closesocket
#define SEND_FLAGS          0
#define last_socket_error() WSAGetLastError()
#define interrupted(e)      ((e) == WSAEINTR)
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int Socket;
typedef ssize_t SockResult;
#define NO_SOCKET           (-1)
#define close_socket        close
#define SEND_FLAGS          MSG_NOSIGNAL    /* a closed link is an error, not SIGPIPE */
#define last_socket_error() errno
#define interrupted(e)      ((e) == EINTR)
#endif

#define CLIENT_MAX_MESSAGE (1u << 20)
#define FIRST_LIMIT 65536               /* the LT48 server's limit until hello (draft 3) */
#define HELLO_WAIT_MS 5000              /* hello's answer: a server that accepts but does
                                           not answer is stuck or busy (not an endless wait) */

struct U48Client {
    Socket fd;
    int link_failed;                    /* sending or receiving failed: give up */
    int last_code;                      /* the last transfer's error status code, 0 if none */
    int adapter_lost;                   /* the last transfer's adapter_lost */
    int wait_ms;                        /* 0, or how long to wait for an answer */
    int timed_out;                      /* no answer within wait_ms */
    uint32_t next_msgid;
    uint32_t server_max;
    unsigned char *buf;                 /* bytes received, not yet taken */
    size_t have, cap;
};

/* ---- Link ----------------------------------------------------------------------- */
static int send_all(Socket fd, const unsigned char *p, size_t n)
{
    while (n > 0) {
        int chunk = n > 0x40000000u ? 0x40000000 : (int)n;
        SockResult r = send(fd, (const char *)p, chunk, SEND_FLAGS);
        if (r < 0 && interrupted(last_socket_error())) continue;
        if (r <= 0) return 0;
        p += r;
        n -= (size_t)r;
    }
    return 1;
}

/* next_message - waits for one complete message; returns its length (it
   starts at c->buf), or 0 if the link failed or sent something that is not
   MessagePack. */
static size_t next_message(U48Client *c)
{
    for (;;) {
        size_t n, room;
        SockResult got;
        int r = mp_measure(c->buf, c->have, &n);
        if (r == 1) return n;
        if (r < 0 || c->have > CLIENT_MAX_MESSAGE) return 0;
        if (c->cap - c->have < 65536) {
            size_t ncap = c->cap ? c->cap * 2 : 131072;
            unsigned char *p = realloc(c->buf, ncap);
            if (!p) return 0;
            c->buf = p;
            c->cap = ncap;
        }
        room = c->cap - c->have;
        if (c->wait_ms) {               /* select: Winsock and POSIX alike */
            fd_set ready;
            struct timeval tv;
            int s;
            FD_ZERO(&ready);
            FD_SET(c->fd, &ready);
            tv.tv_sec = c->wait_ms / 1000;
            tv.tv_usec = (c->wait_ms % 1000) * 1000;
            s = select((int)c->fd + 1, &ready, NULL, NULL, &tv);
            if (s < 0 && interrupted(last_socket_error())) continue;
            if (s == 0) c->timed_out = 1;
            if (s <= 0) return 0;
        }
        got = recv(c->fd, (char *)c->buf + c->have, room > 0x40000000u ? 0x40000000 : (int)room, 0);
        if (got < 0 && interrupted(last_socket_error())) continue;
        if (got <= 0) return 0;
        c->have += (size_t)got;
    }
}

static void take(U48Client *c, size_t n)
{
    memmove(c->buf, c->buf + n, c->have - n);
    c->have -= n;
}

/* ---- Requests -------------------------------------------------------------------------- */
void u48c_reply_free(U48Reply *r)
{
    free(r->root);
    free(r->bytes);
    r->root = NULL;
    r->bytes = NULL;
}

int u48c_call(U48Client *c, const char *method, const MpWriter *params, U48Reply *r)
{
    MpWriter w;
    uint32_t msgid = c->next_msgid++;
    int ok;

    memset(r, 0, sizeof *r);
    if (c->link_failed) {
        snprintf(r->text, sizeof r->text, "the link to the LT48 server failed earlier");
        return 0;
    }
    mp_w_init(&w);
    mp_w_array(&w, 4);
    mp_w_int(&w, 0);
    mp_w_int(&w, msgid);
    mp_w_str(&w, method);
    if (params && params->len) mp_w_raw(&w, params->p, params->len);
    else mp_w_array(&w, 0);
    if (w.failed || w.len > c->server_max) {
        snprintf(r->text, sizeof r->text, w.failed ? "out of memory" : "request larger than the LT48 server takes");
        mp_w_free(&w);
        return 0;
    }
    ok = send_all(c->fd, w.p, w.len);
    mp_w_free(&w);
    if (!ok) {
        c->link_failed = 1;
        snprintf(r->text, sizeof r->text, "the link to the LT48 server failed (sending)");
        return 0;
    }
    for (;;) {
        size_t n = next_message(c);
        MpVal *m;
        if (!n) {
            c->link_failed = 1;
            if (c->timed_out)
                snprintf(r->text, sizeof r->text, "no answer within %d s; it may be busy with another program "
                         "or not an LT48 server", c->wait_ms / 1000);
            else
                snprintf(r->text, sizeof r->text, "the link to the LT48 server failed (receiving)");
            return 0;
        }
        /* keep the bytes: str and bin values point into them */
        r->bytes = malloc(n);
        if (!r->bytes) return 0;
        memcpy(r->bytes, c->buf, n);
        take(c, n);
        m = mp_decode(r->bytes, n);
        if (!m) {
            u48c_reply_free(r);
            snprintf(r->text, sizeof r->text, "out of memory");
            return 0;
        }
        if (m->type == MP_ARRAY && m->u.a.n == 4 && m->u.a.items[0].type == MP_INT && m->u.a.items[0].u.n.i == 1
            && m->u.a.items[1].type == MP_INT && (uint32_t)m->u.a.items[1].u.n.i == msgid) {
            const MpVal *err = &m->u.a.items[2];
            r->root = m;
            if (err->type == MP_ARRAY && err->u.a.n >= 2 && err->u.a.items[0].type == MP_INT) {
                r->code = (int)err->u.a.items[0].u.n.i;
                if (err->u.a.items[1].type == MP_STR)
                    snprintf(r->text, sizeof r->text, "%.*s", (int)err->u.a.items[1].u.s.len,
                             (const char *)err->u.a.items[1].u.s.p);
            } else if (err->type != MP_NIL) {
                r->code = -1;
                snprintf(r->text, sizeof r->text, "an error that is not [code, text]");
            } else {
                r->result = &m->u.a.items[3];
            }
            return 1;
        }
        /* a notification, or not ours: skipped in this first cut */
        free(m);
        free(r->bytes);
        r->bytes = NULL;
    }
}

/* ---- Connecting -------------------------------------------------------------------------- */
U48Client *u48c_connect(const char *host, int port, const char *name, char *why, int why_size)
{
    struct addrinfo hints, *ai = NULL, *p;
    char service[16];
    U48Client *c;
    MpWriter w;
    U48Reply r;
    int one = 1, error, ok;
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        snprintf(why, (size_t)why_size, "Winsock could not be started");
        return NULL;
    }
#endif

    c = calloc(1, sizeof *c);
    if (!c) {
#ifdef _WIN32
        WSACleanup();
#endif
        return NULL;
    }
    c->fd = NO_SOCKET;
    c->server_max = FIRST_LIMIT;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(service, sizeof service, "%d", port);
    if (getaddrinfo(host, service, &hints, &ai) != 0) {
        snprintf(why, (size_t)why_size, "LT48 server address %s not found", host);
        u48c_close(c);
        return NULL;
    }
    error = 0;
    for (p = ai; p && c->fd == NO_SOCKET; p = p->ai_next) {
        c->fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (c->fd != NO_SOCKET && connect(c->fd, p->ai_addr, (int)p->ai_addrlen) != 0) {
            error = last_socket_error();
            close_socket(c->fd);
            c->fd = NO_SOCKET;
        }
    }
    freeaddrinfo(ai);
    if (c->fd == NO_SOCKET) {
#ifdef _WIN32
        snprintf(why, (size_t)why_size, "no LT48 server at %s:%d (Winsock error %d)", host, port, error);
#else
        snprintf(why, (size_t)why_size, "no LT48 server at %s:%d (%s)", host, port, strerror(error));
#endif
        u48c_close(c);
        return NULL;
    }
    setsockopt(c->fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);

    mp_w_init(&w);
    mp_w_array(&w, 1);
    mp_w_map(&w, 3);
    mp_w_str(&w, "protocol");
    mp_w_array(&w, 2);
    mp_w_int(&w, 0);
    mp_w_int(&w, 5);             /* protocol draft 0.5 */
    mp_w_str(&w, "max_message");
    mp_w_int(&w, CLIENT_MAX_MESSAGE);
    mp_w_str(&w, "name");
    mp_w_str(&w, name);
    c->wait_ms = HELLO_WAIT_MS;
    ok = u48c_call(c, "hello", &w, &r);
    c->wait_ms = 0;                     /* transfers take as long as they take */
    if (!ok || r.code) {
        snprintf(why, (size_t)why_size, "hello: %s", r.text);
        mp_w_free(&w);
        u48c_reply_free(&r);
        u48c_close(c);
        return NULL;
    }
    mp_w_free(&w);
    {
        int64_t max = mp_get_int(r.result, "max_message", FIRST_LIMIT);
        c->server_max = max > 0xFFFFFFFFLL ? 0xFFFFFFFFu : (uint32_t)max;
    }
    u48c_reply_free(&r);
    return c;
}

void u48c_close(U48Client *c)
{
    if (!c) return;
    if (c->fd != NO_SOCKET) close_socket(c->fd);
    free(c->buf);
    free(c);
#ifdef _WIN32
    WSACleanup();                       /* one for the WSAStartup in u48c_connect */
#endif
}

int u48c_link_failed(const U48Client *c)
{
    return c->link_failed;
}

int u48c_transfer_code(const U48Client *c)
{
    return c->last_code;
}

int u48c_adapter_lost(const U48Client *c)
{
    return c->adapter_lost;
}

int u48c_set_timeout(U48Client *c, int tt, u32 timeout, char *problem, int problem_size)
{
    MpWriter w;
    U48Reply r;
    int ok;
    if (problem && problem_size) problem[0] = 0;
    mp_w_init(&w);
    mp_w_array(&w, 3);
    mp_w_int(&w, tt);
    mp_w_map(&w, 1);
    mp_w_str(&w, "ConfigTimeout"); mp_w_int(&w, timeout);
    mp_w_bin(&w, NULL, 0);
    ok = u48c_call(c, "transfer", &w, &r) && !r.code;
    if (!ok && problem) snprintf(problem, (size_t)problem_size, "transfer TT %02X: %s (code %d)", tt, r.text, r.code);
    mp_w_free(&w);
    u48c_reply_free(&r);
    return ok;
}

/* ---- Transfers ------------------------------------------------------------------------- */
/* The resume types of test vectors (both generations): they read
   ResumeData. */
static int is_resume_tt(int tt)
{
    return tt == 0x3F || tt == 0x41 || tt == 0x23 || tt == 0x25;
}

/* not_run - the result of a transfer that could not be sent: a timeout at
   the first wait, as u48_session_transfer gives then. */
static u32 not_run(int tt, U48Transfer *x)
{
    U48Job j;
    u8 bus = 0xFF;
    u48_job_start(&j, tt, x, bus);
    j.rc = RC_BUSY_TIMEOUT;
    return u48_job_finish(&j, &bus);
}

u32 u48c_transfer(U48Client *c, int tt, U48Transfer *x, char *problem, int problem_size)
{
    MpWriter w;
    U48Reply r;
    u32 extent = u48_buffer_extent(tt, x), result;
    const MpVal *f, *in;
    int64_t off;

    if (problem && problem_size) problem[0] = 0;
    c->last_code = 0;
    c->adapter_lost = 0;
    mp_w_init(&w);
    mp_w_array(&w, 3);
    mp_w_int(&w, tt);
    /* the fields the transfer reads (draft 5.8); ResumeData only for the
       resume types */
    mp_w_map(&w, is_resume_tt(tt) ? 10 : 9);
    if (is_resume_tt(tt)) { mp_w_str(&w, "ResumeData"); mp_w_int(&w, x->return_data); }
    mp_w_str(&w, "PaddingByte"); mp_w_int(&w, x->padding_byte);
    mp_w_str(&w, "OpcodeByte"); mp_w_int(&w, x->opcode_byte);
    mp_w_str(&w, "ParamByte_1"); mp_w_int(&w, x->param[0]);
    mp_w_str(&w, "ParamByte_2"); mp_w_int(&w, x->param[1]);
    mp_w_str(&w, "ParamByte_3"); mp_w_int(&w, x->param[2]);
    mp_w_str(&w, "TestVecSize"); mp_w_int(&w, x->test_vec_size);
    mp_w_str(&w, "RequestSize"); mp_w_int(&w, x->request_size);
    mp_w_str(&w, "CheckFailed"); mp_w_int(&w, x->check_failed);
    mp_w_str(&w, "CheckBitsIgnore"); mp_w_int(&w, x->check_bits_ignore);
    mp_w_bin(&w, x->buffer, extent);
    if (!u48c_call(c, "transfer", &w, &r) || r.code) {
        if (problem) snprintf(problem, (size_t)problem_size, "transfer TT %02X: %s (code %d)", tt, r.text, r.code);
        c->last_code = r.code ? r.code : -1;
        mp_w_free(&w);
        u48c_reply_free(&r);
        return not_run(tt, x);
    }
    mp_w_free(&w);

    result = (u32)mp_get_int(r.result, "dw_result", 0);
    c->adapter_lost = mp_get_bool(r.result, "adapter_lost", 0);
    f = mp_map_get(r.result, "fields");
    /* only the fields the transfer wrote; ReturnData is one byte, ResumeData
       one WORD (draft 5.8) */
    x->written = 0;
    if (mp_map_get(f, "ReturnData")) {
        x->return_data = (x->return_data & 0xFFFFFF00UL) | (u32)(mp_get_int(f, "ReturnData", 0) & 0xFF);
        x->written |= U48_WROTE_RETURN_DATA;
    }
    if (mp_map_get(f, "ResumeData")) {
        x->return_data = (x->return_data & 0xFFFF0000UL) | (u32)(mp_get_int(f, "ResumeData", 0) & 0xFFFF);
        x->written |= U48_WROTE_RESUME_DATA;
    }
    if (mp_map_get(f, "RequestSize")) {
        x->request_size = (u16)mp_get_int(f, "RequestSize", 0);
        x->written |= U48_WROTE_REQUEST_SIZE;
    }
    if (mp_map_get(f, "CheckFailed")) {
        x->check_failed = (u32)mp_get_int(f, "CheckFailed", 0);
        x->written |= U48_WROTE_CHECK_FAILED;
    }
    if (mp_map_get(f, "CheckBitsActual")) {
        x->check_bits_actual = (u8)mp_get_int(f, "CheckBitsActual", 0);
        x->written |= U48_WROTE_CHECK_BITS_ACTUAL;
    }
    x->buffer_advance = (long)mp_get_int(r.result, "buffer_advance", 0);
    in = mp_map_get(r.result, "in_data");
    off = mp_get_int(r.result, "in_offset", 0);
    if (in && in->type == MP_BIN && in->u.s.len) {
        if (off < 0 || (uint64_t)off + in->u.s.len > extent) {
            if (problem) snprintf(problem, (size_t)problem_size, "transfer TT %02X: in_data outside the extent", tt);
        } else {
            memcpy(x->buffer + off, in->u.s.p, in->u.s.len);
        }
    }
    u48c_reply_free(&r);
    return result;
}
