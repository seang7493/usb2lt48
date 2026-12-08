/*
 * test_msgpack.c - tests of tools/common/u48_msgpack.c: every integer
 * boundary, strings and bins at their size steps, nesting, a request as
 * the LT48 Server RPC Protocol sends it, byte-exact encodings from the
 * MessagePack spec, values cut short (mp_measure must ask for more) and
 * invalid input.
 *
 * Usage: test_msgpack      (no hardware)
 */
#include "u48_msgpack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

static void check(int ok, const char *what)
{
    checks++;
    if (!ok) {
        failures++;
        printf("FAIL %s\n", what);
    }
}

/* Every prefix of a complete message must measure as incomplete. */
static void check_prefixes(const MpWriter *w, const char *what)
{
    size_t k, n;
    int all = 1;
    for (k = 0; k < w->len; k++)
        if (mp_measure(w->p, k, &n) != 0) all = 0;
    check(all, what);
}

static void test_int(int64_t v)
{
    MpWriter w;
    MpVal *m;
    size_t n;
    char what[80];
    mp_w_init(&w);
    mp_w_int(&w, v);
    snprintf(what, sizeof what, "int %lld round trip", (long long)v);
    m = mp_measure(w.p, w.len, &n) == 1 && n == w.len ? mp_decode(w.p, n) : NULL;
    check(m && m->type == MP_INT && m->u.n.i == v && !m->u.n.is_big, what);
    snprintf(what, sizeof what, "int %lld prefixes", (long long)v);
    check_prefixes(&w, what);
    free(m);
    mp_w_free(&w);
}

/* encoding of v must be exactly the bytes given */
static void test_bytes(int64_t v, const char *hex)
{
    MpWriter w;
    unsigned char want[16];
    size_t n = 0;
    char what[80];
    while (hex[2 * n]) {
        unsigned b;
        sscanf(hex + 2 * n, "%2x", &b);
        want[n++] = (unsigned char)b;
    }
    mp_w_init(&w);
    mp_w_int(&w, v);
    snprintf(what, sizeof what, "int %lld encodes as %s", (long long)v, hex);
    check(w.len == n && memcmp(w.p, want, n) == 0, what);
    mp_w_free(&w);
}

static void test_sizes(size_t len)
{
    MpWriter w;
    MpVal *m;
    size_t n, i;
    char *s = malloc(len + 1), what[80];
    for (i = 0; i < len; i++) s[i] = (char)('a' + i % 26);
    s[len] = 0;
    mp_w_init(&w);
    mp_w_array(&w, 2);
    mp_w_strn(&w, s, len);
    mp_w_bin(&w, s, len);
    m = mp_measure(w.p, w.len, &n) == 1 && n == w.len ? mp_decode(w.p, n) : NULL;
    snprintf(what, sizeof what, "str and bin of %zu bytes", len);
    check(m && m->type == MP_ARRAY && m->u.a.n == 2
          && m->u.a.items[0].type == MP_STR && m->u.a.items[0].u.s.len == len
          && memcmp(m->u.a.items[0].u.s.p, s, len) == 0
          && m->u.a.items[1].type == MP_BIN && m->u.a.items[1].u.s.len == len
          && memcmp(m->u.a.items[1].u.s.p, s, len) == 0, what);
    free(m);
    mp_w_free(&w);
    free(s);
}

static void test_request(void)
{
    MpWriter w;
    MpVal *m;
    const MpVal *fields;
    unsigned char data[300];
    size_t n;
    int i;
    for (i = 0; i < 300; i++) data[i] = (unsigned char)i;
    mp_w_init(&w);
    mp_w_array(&w, 4);
    mp_w_int(&w, 0);
    mp_w_int(&w, 4000000000LL);
    mp_w_str(&w, "transfer");
    mp_w_array(&w, 3);
    mp_w_int(&w, 0x2D);
    mp_w_map(&w, 17);                   /* map16 */
    for (i = 0; i < 16; i++) {
        char key[8];
        snprintf(key, sizeof key, "k%d", i);
        mp_w_str(&w, key);
        mp_w_int(&w, -i * 1000);
    }
    mp_w_str(&w, "RequestSize");
    mp_w_int(&w, 65535);
    mp_w_bin(&w, data, sizeof data);
    check_prefixes(&w, "request prefixes are incomplete");
    m = mp_measure(w.p, w.len, &n) == 1 && n == w.len ? mp_decode(w.p, n) : NULL;
    check(m != NULL, "request decodes");
    if (!m) return;
    check(m->u.a.n == 4 && m->u.a.items[1].u.n.i == 4000000000LL, "msgid above 2^31");
    check(mp_is_str(&m->u.a.items[2], "transfer"), "method name");
    fields = &m->u.a.items[3].u.a.items[1];
    check(mp_get_int(fields, "RequestSize", -1) == 65535, "map key lookup");
    check(mp_get_int(fields, "k15", 0) == -15000, "negative value in a map16");
    check(mp_get_int(fields, "absent", 77) == 77, "absent key gives the default");
    check(m->u.a.items[3].u.a.items[2].u.s.len == 300
          && memcmp(m->u.a.items[3].u.a.items[2].u.s.p, data, 300) == 0, "bin16 payload");
    free(m);
    mp_w_free(&w);
}

static void test_invalid(void)
{
    static const unsigned char c1[] = { 0xC1 };
    static const unsigned char deep[40] = {
        0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91,
        0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91,
        0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0xC0 };
    static const unsigned char two[] = { 0x01, 0x02 };
    static const unsigned char floats[] = { 0x92, 0xCA, 0x3F, 0x80, 0, 0, 0xCB, 0x40, 0, 0, 0, 0, 0, 0, 0 };
    static const unsigned char big[] = { 0xCF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    static const unsigned char ext[] = { 0x92, 0xD4, 0x01, 0x02, 0xC7, 0x02, 0x05, 0xAA, 0xBB };
    static const unsigned char huge[] = { 0xDD, 0xFF, 0xFF, 0xFF, 0xFF, 0xC0 };
    size_t n;
    MpVal *m;
    check(mp_measure(c1, sizeof c1, &n) == -1, "C1h is invalid");
    check(mp_measure(deep, sizeof deep, &n) == -1, "nesting deeper than MP_MAX_DEPTH is refused");
    check(mp_measure(two, sizeof two, &n) == 1 && n == 1, "measure stops after one value");
    check(mp_decode(two, sizeof two) == NULL, "decode refuses trailing bytes");
    m = mp_decode(floats, sizeof floats);
    check(m && m->u.a.items[0].type == MP_FLOAT && m->u.a.items[0].u.f == 1.0
          && m->u.a.items[1].u.f == 2.0, "float32 and float64 read");
    free(m);
    m = mp_decode(big, sizeof big);
    check(m && m->type == MP_INT && m->u.n.is_big, "uint64 above INT64_MAX is marked big");
    free(m);
    m = mp_decode(ext, sizeof ext);
    check(m && m->u.a.items[0].type == MP_EXT && m->u.a.items[0].u.s.len == 1
          && m->u.a.items[1].type == MP_EXT && m->u.a.items[1].u.s.len == 2
          && m->u.a.items[1].u.s.p[0] == 0xAA, "fixext and ext8 skipped as MP_EXT");
    free(m);
    check(mp_measure(huge, sizeof huge, &n) == 0, "a count beyond the bytes asks for more");
}

int main(void)
{
    static const int64_t ints[] = {
        0, 1, 127, 128, 255, 256, 65535, 65536, 4294967295LL, 4294967296LL, INT64_MAX,
        -1, -32, -33, -128, -129, -32768, -32769, -2147483648LL, -2147483649LL, INT64_MIN };
    static const size_t sizes[] = { 0, 1, 31, 32, 255, 256, 65535, 65536, 100000 };
    size_t i;
    for (i = 0; i < sizeof ints / sizeof ints[0]; i++) test_int(ints[i]);
    /* from the MessagePack spec's format table */
    test_bytes(0, "00");
    test_bytes(127, "7F");
    test_bytes(128, "CC80");
    test_bytes(256, "CD0100");
    test_bytes(65536, "CE00010000");
    test_bytes(4294967296LL, "CF0000000100000000");
    test_bytes(-1, "FF");
    test_bytes(-32, "E0");
    test_bytes(-33, "D0DF");
    test_bytes(-129, "D1FF7F");
    test_bytes(-32769, "D2FFFF7FFF");
    for (i = 0; i < sizeof sizes / sizeof sizes[0]; i++) test_sizes(sizes[i]);
    test_request();
    test_invalid();
    printf("%d checks, %d failed\n", checks, failures);
    printf(failures ? "RESULT: FAILURES\n" : "RESULT: all pass\n");
    return failures != 0;
}
