/*
 * test_server_protocol.c - the LT48 server's answers to wrong and unusual
 * requests (LT48 Server RPC Protocol draft, sections 3..5), against a running
 * lt48d with the adapter free. Uses loopback only: the Driver Board stays
 * off, no strobe reaches the LT48.
 *
 * Checks: a request before hello, a protocol major that differs, bytes
 * that are not MessagePack, a message that is not a request, an unknown
 * method, requests before claim, a second claim, an adapter held by
 * another program (IN_USE), a second client while the first holds it
 * (IN_USE at once; lt48d serves each connection in a process of its
 * own), TTs the client answers itself, an undefined
 * TT, out_data of the wrong length, list_adapters and status while
 * claimed, abort, and enter in loopback.
 *
 * Usage: test_server_protocol [PORT]   (default 14848)
 */
#include "u48_msgpack.h"
#include "usb2lpt_dev_linux.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static int port = 14848, checks, failures;
static uint32_t next_msgid = 1;

static void check(int ok, const char *what)
{
    checks++;
    printf("%s %s\n", ok ? "  ok  " : "FAIL  ", what);
    if (!ok) failures++;
}

static int connect_server(void)
{
    struct sockaddr_in a;
    struct timeval tv = { 10, 0 };
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        perror("connect");
        exit(1);
    }
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    return fd;
}

/* A response: its error code (0 for nil, -1 none came) and result. */
typedef struct {
    int code;
    MpVal *root;
    const MpVal *result;
    unsigned char buf[1 << 16];
} Reply;

/* receive - one message into r; returns 0 if the connection closed. */
static int receive(int fd, Reply *r)
{
    size_t have = 0, n;
    memset(r, 0, sizeof *r - sizeof r->buf);
    r->code = -1;
    while (mp_measure(r->buf, have, &n) != 1) {
        ssize_t got = recv(fd, r->buf + have, sizeof r->buf - have, 0);
        if (got <= 0) return 0;
        have += (size_t)got;
    }
    r->root = mp_decode(r->buf, n);
    if (r->root && r->root->type == MP_ARRAY && r->root->u.a.n == 4) {
        const MpVal *e = &r->root->u.a.items[2];
        r->code = e->type == MP_NIL ? 0 : e->type == MP_ARRAY ? (int)e->u.a.items[0].u.n.i : -2;
        r->result = &r->root->u.a.items[3];
    }
    return 1;
}

/* call - sends [0, msgid, method, params] (params encoded, NULL: []) and
   waits for the response. */
static int call(int fd, const char *method, const MpWriter *params, Reply *r)
{
    MpWriter w;
    mp_w_init(&w);
    mp_w_array(&w, 4);
    mp_w_int(&w, 0);
    mp_w_int(&w, next_msgid++);
    mp_w_str(&w, method);
    if (params) mp_w_raw(&w, params->p, params->len);
    else mp_w_array(&w, 0);
    send(fd, w.p, w.len, MSG_NOSIGNAL);
    mp_w_free(&w);
    return receive(fd, r);
}

static void done(Reply *r)
{
    free(r->root);
    r->root = NULL;
}

static void hello(int fd, int major, Reply *r)
{
    MpWriter w;
    mp_w_init(&w);
    mp_w_array(&w, 1);
    mp_w_map(&w, 3);
    mp_w_str(&w, "protocol"); mp_w_array(&w, 2); mp_w_int(&w, major); mp_w_int(&w, 4);
    mp_w_str(&w, "max_message"); mp_w_int(&w, 1 << 20);
    mp_w_str(&w, "name"); mp_w_str(&w, "test_server_protocol");
    call(fd, "hello", &w, r);
    mp_w_free(&w);
}

/* closed - 1 if the LT48 server has closed the connection */
static int closed(int fd)
{
    char b;
    return recv(fd, &b, 1, 0) == 0;
}

static int transfer(int fd, int tt, size_t out_len, Reply *r)
{
    MpWriter w;
    static unsigned char zeros[64];
    int ok;
    mp_w_init(&w);
    mp_w_array(&w, 3);
    mp_w_int(&w, tt);
    mp_w_map(&w, 1);
    mp_w_str(&w, "RequestSize"); mp_w_int(&w, 4);
    mp_w_bin(&w, zeros, out_len);
    ok = call(fd, "transfer", &w, r);
    mp_w_free(&w);
    return ok;
}

int main(int argc, char **argv)
{
    Reply *r = malloc(sizeof *r);
    MpWriter w;
    int fd, fd2;
    HANDLE own;
    struct timeval t0, t1;
    double ms;

    if (argc > 1) port = atoi(argv[1]);

    printf("Connection rules (draft 3)\n");
    fd = connect_server();
    call(fd, "status", NULL, r);
    check(r->code == 4, "a request before hello: BAD_STATE");
    done(r);
    hello(fd, 1, r);
    check(r->code == 3, "hello with major 1: VERSION_MISMATCH");
    done(r);
    check(closed(fd), "... and the LT48 server closes the connection");
    close(fd);

    fd = connect_server();
    send(fd, "\xC1", 1, MSG_NOSIGNAL);
    check(closed(fd), "bytes that are not MessagePack: connection closed");
    close(fd);

    fd = connect_server();
    hello(fd, 0, r);
    check(r->code == 0 && mp_get_int(r->result, "max_message", 0) >= 131072, "hello: result with max_message");
    done(r);
    hello(fd, 0, r);
    check(r->code == 4, "a second hello: BAD_STATE");
    done(r);
    mp_w_init(&w);
    mp_w_array(&w, 3);                  /* [0, msgid, method]: no params */
    mp_w_int(&w, 0); mp_w_int(&w, 99); mp_w_str(&w, "status");
    send(fd, w.p, w.len, MSG_NOSIGNAL);
    mp_w_free(&w);
    receive(fd, r);
    check(r->code == 1, "a request of 3 elements: BAD_MESSAGE");
    done(r);
    call(fd, "frobnicate", NULL, r);
    check(r->code == 2, "an unknown method: UNKNOWN_METHOD");
    done(r);

    printf("Before claim (draft 5)\n");
    transfer(fd, 0x1D, 0, r);
    check(r->code == 4, "transfer: BAD_STATE");
    done(r);
    call(fd, "enter", NULL, r);
    check(r->code == 4, "enter: BAD_STATE");
    done(r);
    call(fd, "release", NULL, r);
    check(r->code == 4, "release: BAD_STATE");
    done(r);
    call(fd, "status", NULL, r);
    check(r->code == 0 && !mp_get_bool(r->result, "claimed", 1), "status: claimed false");
    done(r);
    call(fd, "list_adapters", NULL, r);
    check(r->code == 0 && r->result->type == MP_ARRAY && r->result->u.a.n >= 1
          && mp_get_int(&r->result->u.a.items[0], "state", -1) == 0, "list_adapters: one free adapter");
    done(r);

    printf("Another program holds the adapter\n");
    own = usb2lpt_linux_open();
    check(own != NULL, "this test opens the adapter itself");
    mp_w_init(&w);
    mp_w_array(&w, 2); mp_w_str(&w, ""); mp_w_map(&w, 0);
    call(fd, "claim", &w, r);
    check(r->code == 6, "claim: IN_USE");
    done(r);
    usb2lpt_linux_close(own);

    printf("Claimed (loopback only)\n");
    call(fd, "claim", &w, r);
    check(r->code == 0 && mp_map_get(r->result, "instance_id") != NULL, "claim: instance_id");
    done(r);
    call(fd, "claim", &w, r);
    check(r->code == 4, "a second claim: BAD_STATE");
    done(r);
    mp_w_free(&w);
    check(usb2lpt_linux_open() == NULL, "while claimed, this test cannot open it");
    usb2lpt_linux_close(NULL);
    call(fd, "list_adapters", NULL, r);
    check(r->code == 0 && mp_get_int(&r->result->u.a.items[0], "state", -1) == 1
          && mp_get_int(&r->result->u.a.items[0], "extension_version", 0) >= 0x1B,
          "list_adapters: state 1, extension_version");
    done(r);

    printf("A second client while the first holds the adapter\n");
    fd2 = connect_server();
    gettimeofday(&t0, NULL);
    hello(fd2, 0, r);
    check(r->code == 0, "second client: hello answered");
    done(r);
    mp_w_init(&w);
    mp_w_array(&w, 2); mp_w_str(&w, ""); mp_w_map(&w, 0);
    call(fd2, "claim", &w, r);
    gettimeofday(&t1, NULL);
    ms = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_usec - t0.tv_usec) / 1000.0;
    printf("        (hello and claim answered in %.0f ms)\n", ms);
    check(r->code == 6 && ms < 2000, "second client: claim IN_USE, at once");
    done(r);
    mp_w_free(&w);

    mp_w_init(&w);
    mp_w_array(&w, 1); mp_w_map(&w, 2);
    mp_w_str(&w, "loopback"); mp_w_bool(&w, 1);
    mp_w_str(&w, "reset_lt48"); mp_w_bool(&w, 1);
    call(fd, "enter", &w, r);
    check(r->code == 1, "enter with loopback and reset_lt48: BAD_MESSAGE");
    done(r);
    mp_w_free(&w);
    mp_w_init(&w);
    mp_w_array(&w, 1); mp_w_map(&w, 1);
    mp_w_str(&w, "loopback"); mp_w_bool(&w, 1);
    call(fd, "enter", &w, r);
    check(r->code == 0 && mp_get_int(r->result, "return_code", -1) == 0, "enter loopback: return_code 0");
    done(r);
    mp_w_free(&w);
    call(fd, "reset_lt48", NULL, r);
    check(r->code == 4, "reset_lt48 in loopback: BAD_STATE");
    done(r);
    transfer(fd, 0x2A, 0, r);
    check(r->code == 1, "TT 2A (base address, the client's): BAD_MESSAGE");
    done(r);
    transfer(fd, 0x50, 0, r);
    check(r->code == 0 && mp_get_int(r->result, "dw_result", 0) == 0x1000, "undefined TT 50: dw_result 1000h");
    done(r);
    transfer(fd, 0x2C, 3, r);
    check(r->code == 1, "TT 2C, RequestSize 4 with 3 bytes of out_data: BAD_MESSAGE");
    done(r);
    transfer(fd, 0x2C, 4, r);
    check(r->code == 0 && mp_get_int(r->result, "dw_result", 0) == 1
          && mp_get_int(r->result, "buffer_advance", 0) == 4, "TT 2C in loopback: dw_result 1, buffer_advance 4");
    done(r);
    mp_w_init(&w);
    mp_w_array(&w, 1); mp_w_int(&w, 12345);
    call(fd, "abort", &w, r);
    check(r->code == 11, "abort of an unknown msgid: NOT_FOUND");
    done(r);
    mp_w_free(&w);
    call(fd, "status", NULL, r);
    check(r->code == 0 && mp_get_bool(r->result, "claimed", 0) && mp_get_bool(r->result, "in_mode", 0)
          && mp_get_int(r->result, "transfers", 0) == 1, "status: claimed, in_mode, 1 transfer");
    done(r);
    call(fd, "release", NULL, r);
    check(r->code == 0, "release");
    done(r);
    mp_w_init(&w);
    mp_w_array(&w, 2); mp_w_str(&w, ""); mp_w_map(&w, 0);
    call(fd2, "claim", &w, r);
    check(r->code == 0, "after the release, the second client's claim succeeds");
    done(r);
    mp_w_free(&w);
    call(fd2, "release", NULL, r);
    check(r->code == 0, "second client: release");
    done(r);
    close(fd2);
    own = usb2lpt_linux_open();
    check(own != NULL, "after release, this test can open the adapter");
    usb2lpt_linux_close(own);
    close(fd);

    printf("%d checks, %d failed\n", checks, failures);
    printf(failures ? "RESULT: FAILURES\n" : "RESULT: all pass\n");
    free(r);
    return failures != 0;
}
