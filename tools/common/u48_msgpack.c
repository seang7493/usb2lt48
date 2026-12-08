/*
 * u48_msgpack.c - MessagePack, the subset the LT48 Server RPC Protocol uses. See
 * u48_msgpack.h. Format: https://github.com/msgpack/msgpack/blob/master/spec.md
 */
#include "u48_msgpack.h"

#include <stdlib.h>
#include <string.h>

/* ---- Writing ---------------------------------------------------------------- */
void mp_w_init(MpWriter *w)
{
    memset(w, 0, sizeof *w);
}

void mp_w_free(MpWriter *w)
{
    free(w->p);
    memset(w, 0, sizeof *w);
}

/* put - appends n bytes, growing the buffer. */
static void put(MpWriter *w, const void *data, size_t n)
{
    if (w->failed) return;
    if (w->len + n > w->cap) {
        size_t cap = w->cap ? w->cap : 256;
        unsigned char *p;
        while (cap < w->len + n) cap *= 2;
        p = realloc(w->p, cap);
        if (!p) {
            w->failed = 1;
            return;
        }
        w->p = p;
        w->cap = cap;
    }
    memcpy(w->p + w->len, data, n);
    w->len += n;
}

/* put_be - a tag byte, then value as a big-endian number of size bytes. */
static void put_be(MpWriter *w, unsigned char tag, uint64_t value, int size)
{
    unsigned char b[9];
    int i;
    b[0] = tag;
    for (i = 0; i < size; i++) b[1 + i] = (unsigned char)(value >> (8 * (size - 1 - i)));
    put(w, b, (size_t)(1 + size));
}

void mp_w_nil(MpWriter *w)
{
    unsigned char b = 0xC0;
    put(w, &b, 1);
}

void mp_w_bool(MpWriter *w, int v)
{
    unsigned char b = v ? 0xC3 : 0xC2;
    put(w, &b, 1);
}

void mp_w_int(MpWriter *w, int64_t v)
{
    if (v >= 0) {
        uint64_t u = (uint64_t)v;
        if (u <= 0x7F) { unsigned char b = (unsigned char)u; put(w, &b, 1); }
        else if (u <= 0xFF) put_be(w, 0xCC, u, 1);
        else if (u <= 0xFFFF) put_be(w, 0xCD, u, 2);
        else if (u <= 0xFFFFFFFFu) put_be(w, 0xCE, u, 4);
        else put_be(w, 0xCF, u, 8);
    } else {
        if (v >= -32) { unsigned char b = (unsigned char)(0xE0 | (v & 0x1F)); put(w, &b, 1); }
        else if (v >= -128) put_be(w, 0xD0, (uint64_t)v, 1);
        else if (v >= -32768) put_be(w, 0xD1, (uint64_t)v, 2);
        else if (v >= -2147483647 - 1) put_be(w, 0xD2, (uint64_t)v, 4);
        else put_be(w, 0xD3, (uint64_t)v, 8);
    }
}

void mp_w_strn(MpWriter *w, const char *s, size_t n)
{
    if (n <= 31) { unsigned char b = (unsigned char)(0xA0 | n); put(w, &b, 1); }
    else if (n <= 0xFF) put_be(w, 0xD9, n, 1);
    else if (n <= 0xFFFF) put_be(w, 0xDA, n, 2);
    else put_be(w, 0xDB, n, 4);
    put(w, s, n);
}

void mp_w_str(MpWriter *w, const char *s)
{
    mp_w_strn(w, s, strlen(s));
}

void mp_w_bin(MpWriter *w, const void *p, size_t n)
{
    if (n <= 0xFF) put_be(w, 0xC4, n, 1);
    else if (n <= 0xFFFF) put_be(w, 0xC5, n, 2);
    else put_be(w, 0xC6, n, 4);
    if (n) put(w, p, n);
}

void mp_w_array(MpWriter *w, uint32_t n)
{
    if (n <= 15) { unsigned char b = (unsigned char)(0x90 | n); put(w, &b, 1); }
    else if (n <= 0xFFFF) put_be(w, 0xDC, n, 2);
    else put_be(w, 0xDD, n, 4);
}

void mp_w_map(MpWriter *w, uint32_t n)
{
    if (n <= 15) { unsigned char b = (unsigned char)(0x80 | n); put(w, &b, 1); }
    else if (n <= 0xFFFF) put_be(w, 0xDE, n, 2);
    else put_be(w, 0xDF, n, 4);
}

void mp_w_raw(MpWriter *w, const void *p, size_t n)
{
    put(w, p, n);
}

/* ---- Reading ---------------------------------------------------------------- */
/* What one head (the bytes before any items) says. */
typedef struct {
    int type;
    uint64_t count;                 /* array items, map pairs */
    uint64_t raw;                   /* integers: the bits as read */
    int is_signed, size;            /* integers and floats: how they were stored */
    const unsigned char *data;      /* str, bin, ext: the bytes */
    uint32_t data_len;
    size_t head_len;                /* the head and any str/bin/ext data */
} Head;

static uint64_t be(const unsigned char *p, int size)
{
    uint64_t v = 0;
    int i;
    for (i = 0; i < size; i++) v = (v << 8) | p[i];
    return v;
}

/* read_head - the value starting at buf (len bytes available). Returns 1,
   0 if more bytes are needed, -1 if the byte is not a valid tag. */
static int read_head(const unsigned char *buf, size_t len, Head *h)
{
    unsigned char t;
    int size = 0;
    size_t data_at = 0;
    if (len < 1) return 0;
    t = buf[0];
    memset(h, 0, sizeof *h);
    h->head_len = 1;
    if (t <= 0x7F) { h->type = MP_INT; h->raw = t; return 1; }
    if (t >= 0xE0) { h->type = MP_INT; h->raw = (uint64_t)(int64_t)(signed char)t; h->is_signed = 1; h->size = 8; return 1; }
    if (t <= 0x8F) { h->type = MP_MAP; h->count = t & 0x0F; return 1; }
    if (t <= 0x9F) { h->type = MP_ARRAY; h->count = t & 0x0F; return 1; }
    if (t <= 0xBF) { h->type = MP_STR; h->data_len = t & 0x1F; data_at = 1; goto data; }
    switch (t) {
    case 0xC0: h->type = MP_NIL; return 1;
    case 0xC2: case 0xC3: h->type = MP_BOOL; h->raw = t & 1; return 1;
    case 0xC4: case 0xC5: case 0xC6:
        h->type = MP_BIN; size = 1 << (t - 0xC4); goto sized;
    case 0xD9: case 0xDA: case 0xDB:
        h->type = MP_STR; size = 1 << (t - 0xD9); goto sized;
    case 0xC7: case 0xC8: case 0xC9:
        h->type = MP_EXT; size = 1 << (t - 0xC7);
        if (len < (size_t)(1 + size)) return 0;
        h->data_len = (uint32_t)be(buf + 1, size);
        data_at = (size_t)(1 + size + 1);       /* the ext type byte */
        goto data;
    case 0xD4: case 0xD5: case 0xD6: case 0xD7: case 0xD8:
        h->type = MP_EXT; h->data_len = 1u << (t - 0xD4); data_at = 2; goto data;
    case 0xCA: case 0xCB:
        h->type = MP_FLOAT; h->size = t == 0xCA ? 4 : 8; goto number;
    case 0xCC: case 0xCD: case 0xCE: case 0xCF:
        h->type = MP_INT; h->size = 1 << (t - 0xCC); goto number;
    case 0xD0: case 0xD1: case 0xD2: case 0xD3:
        h->type = MP_INT; h->size = 1 << (t - 0xD0); h->is_signed = 1; goto number;
    case 0xDC: case 0xDD:
        h->type = MP_ARRAY; size = t == 0xDC ? 2 : 4; goto counted;
    case 0xDE: case 0xDF:
        h->type = MP_MAP; size = t == 0xDE ? 2 : 4; goto counted;
    default:
        return -1;                  /* C1h: never used */
    }
number:
    if (len < (size_t)(1 + h->size)) return 0;
    h->raw = be(buf + 1, h->size);
    if (h->is_signed && h->size < 8) {      /* sign-extend */
        uint64_t sign = (uint64_t)1 << (8 * h->size - 1);
        h->raw = (h->raw ^ sign) - sign;
    }
    h->head_len = (size_t)(1 + h->size);
    return 1;
counted:
    if (len < (size_t)(1 + size)) return 0;
    h->count = be(buf + 1, size);
    h->head_len = (size_t)(1 + size);
    return 1;
sized:
    if (len < (size_t)(1 + size)) return 0;
    h->data_len = (uint32_t)be(buf + 1, size);
    data_at = (size_t)(1 + size);
data:
    if (len < data_at + h->data_len) return 0;
    h->data = buf + data_at;
    h->head_len = data_at + h->data_len;
    return 1;
}

/* walk - measures the value at buf and counts the values in it (itself
   included). Returns 1, 0 or -1 as mp_measure. */
static int walk(const unsigned char *buf, size_t len, int depth, size_t *n, uint64_t *values)
{
    Head h;
    size_t pos;
    uint64_t i, items;
    int r = read_head(buf, len, &h);
    if (r <= 0) return r;
    (*values)++;
    pos = h.head_len;
    if (h.type != MP_ARRAY && h.type != MP_MAP) {
        *n = pos;
        return 1;
    }
    if (depth >= MP_MAX_DEPTH) return -1;
    items = h.type == MP_MAP ? 2 * h.count : h.count;
    for (i = 0; i < items; i++) {
        size_t one;
        /* every item takes at least one byte: a count beyond the bytes
           there are can only finish later */
        r = walk(buf + pos, len - pos, depth + 1, &one, values);
        if (r <= 0) return r;
        pos += one;
    }
    *n = pos;
    return 1;
}

int mp_measure(const unsigned char *buf, size_t len, size_t *n)
{
    uint64_t values = 0;
    return walk(buf, len, 0, n, &values);
}

/* fill - decodes the value at buf into *v, its items into pool slots from
   *next on. Returns the bytes used. Only called on a measured message. */
static size_t fill(const unsigned char *buf, MpVal *v, MpVal *pool, size_t *next)
{
    Head h;
    size_t pos;
    uint64_t i, items;
    read_head(buf, (size_t)-1 / 2, &h);
    memset(v, 0, sizeof *v);
    v->type = h.type;
    switch (h.type) {
    case MP_BOOL:
        v->u.b = (int)h.raw;
        break;
    case MP_INT:
        v->u.n.i = (int64_t)h.raw;
        v->u.n.is_big = !h.is_signed && h.raw > (uint64_t)INT64_MAX;
        break;
    case MP_FLOAT:
        if (h.size == 4) {
            uint32_t bits = (uint32_t)h.raw;
            float f;
            memcpy(&f, &bits, sizeof f);
            v->u.f = f;
        } else {
            memcpy(&v->u.f, &h.raw, sizeof v->u.f);
        }
        break;
    case MP_STR: case MP_BIN: case MP_EXT:
        v->u.s.p = h.data;
        v->u.s.len = h.data_len;
        break;
    }
    pos = h.head_len;
    if (h.type == MP_ARRAY || h.type == MP_MAP) {
        items = h.type == MP_MAP ? 2 * h.count : h.count;
        v->u.a.n = (uint32_t)h.count;
        v->u.a.items = pool + *next;
        *next += (size_t)items;
        for (i = 0; i < items; i++) pos += fill(buf + pos, &v->u.a.items[i], pool, next);
    }
    return pos;
}

MpVal *mp_decode(const unsigned char *buf, size_t n)
{
    uint64_t values = 0;
    size_t len, next = 1;
    MpVal *pool;
    if (walk(buf, n, 0, &len, &values) != 1 || len != n) return NULL;
    pool = malloc((size_t)values * sizeof *pool);
    if (!pool) return NULL;
    fill(buf, &pool[0], pool, &next);
    return pool;
}

int mp_is_str(const MpVal *v, const char *s)
{
    size_t n = strlen(s);
    return v && v->type == MP_STR && v->u.s.len == n && memcmp(v->u.s.p, s, n) == 0;
}

const MpVal *mp_map_get(const MpVal *map, const char *key)
{
    uint32_t i;
    if (!map || map->type != MP_MAP) return NULL;
    for (i = 0; i < map->u.a.n; i++)
        if (mp_is_str(&map->u.a.items[2 * i], key)) return &map->u.a.items[2 * i + 1];
    return NULL;
}

int64_t mp_get_int(const MpVal *map, const char *key, int64_t dflt)
{
    const MpVal *v = mp_map_get(map, key);
    return v && v->type == MP_INT && !v->u.n.is_big ? v->u.n.i : dflt;
}

int mp_get_bool(const MpVal *map, const char *key, int dflt)
{
    const MpVal *v = mp_map_get(map, key);
    return v && v->type == MP_BOOL ? v->u.b : dflt;
}
