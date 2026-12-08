/*
 * u48_msgpack.h - the part of MessagePack the LT48 Server RPC Protocol uses
 * (docs/specs/LT48 Server RPC Protocol Specification (draft).md, section
 * 2): nil, bool, integers, str, bin, array and map. Floats and ext values
 * are read (and skipped) but never written.
 *
 * Our own code, plain C with no OS calls, for the LT48 server and for the shim's
 * client (which must build for Windows XP).
 *
 * Writing: an MpWriter grows a malloc'd buffer; mp_w_* append one value or
 * one array/map header. Reading: mp_measure finds where a message ends in a
 * stream of bytes; mp_decode turns a complete message into a tree of MpVal
 * in one malloc'd block; mp_map_get and the mp_get_* helpers read it.
 */
#ifndef U48_MSGPACK_H
#define U48_MSGPACK_H

#include <stddef.h>
#include <stdint.h>

/* ---- Writing ---------------------------------------------------------------- */
typedef struct {
    unsigned char *p;
    size_t len, cap;
    int failed;                 /* out of memory: the buffer is incomplete */
} MpWriter;

void mp_w_init(MpWriter *w);
void mp_w_free(MpWriter *w);
void mp_w_nil(MpWriter *w);
void mp_w_bool(MpWriter *w, int b);
void mp_w_int(MpWriter *w, int64_t v);      /* shortest encoding */
void mp_w_str(MpWriter *w, const char *s);  /* UTF-8, zero-terminated */
void mp_w_strn(MpWriter *w, const char *s, size_t n);
void mp_w_bin(MpWriter *w, const void *p, size_t n);
void mp_w_array(MpWriter *w, uint32_t n);   /* then n values */
void mp_w_map(MpWriter *w, uint32_t n);     /* then n key, value pairs */
void mp_w_raw(MpWriter *w, const void *p, size_t n);   /* bytes already encoded */

/* ---- Reading ---------------------------------------------------------------- */
enum { MP_NIL, MP_BOOL, MP_INT, MP_FLOAT, MP_STR, MP_BIN, MP_ARRAY, MP_MAP, MP_EXT };

typedef struct MpVal {
    int type;
    union {
        int b;                                  /* MP_BOOL */
        struct { int64_t i; int is_big; } n;    /* MP_INT; is_big: a uint64 above INT64_MAX */
        double f;                               /* MP_FLOAT */
        struct { const unsigned char *p; uint32_t len; } s;   /* MP_STR, MP_BIN, MP_EXT data */
        struct { struct MpVal *items; uint32_t n; } a;        /* MP_ARRAY; MP_MAP: 2n items, key then value */
    } u;
} MpVal;

#define MP_MAX_DEPTH 32

/* How long the message at the start of buf is. Returns 1 with *n set if it
   is complete, 0 if more bytes are needed, -1 if it is not MessagePack (or
   nests deeper than MP_MAX_DEPTH). */
int mp_measure(const unsigned char *buf, size_t len, size_t *n);

/* Decodes a complete message of n bytes (from mp_measure). Returns the root
   value in one malloc'd block (free() it; str/bin point into buf, which
   must outlive it), or NULL if out of memory. */
MpVal *mp_decode(const unsigned char *buf, size_t n);

/* The value under a string key of a map, or NULL. */
const MpVal *mp_map_get(const MpVal *map, const char *key);

/* 1 if v is a string equal to s */
int mp_is_str(const MpVal *v, const char *s);

/* An integer value of a map key, or dflt if absent or not an integer. */
int64_t mp_get_int(const MpVal *map, const char *key, int64_t dflt);
int mp_get_bool(const MpVal *map, const char *key, int dflt);

#endif
